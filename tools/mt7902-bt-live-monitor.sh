#!/usr/bin/env bash
# AirportMtkWlan / MT7902 & MT792x Continuous Bluetooth Live Monitor
#
# Two-tier capture architecture (compact agent-first digest + preserved raw archive):
#   - Primary compact files (DIGEST.md, SUMMARY.txt, 00-startup/, 99-finish/, live/):
#       * DIGEST.md: auto-generated compact triage report (read this first!)
#       * Scoped, deduplicated IORegistry paths (IOService & IOUSB) & driver properties
#       * Startup vs finish diffs for IORegistry paths and telemetry/USB/BT properties
#       * State-transition events timeline (live/events-timeline.log)
#       * Ring-wrap-aware incremental MtkBtFwLog & MtkBtPatcherLog deltas
#       * Filtered, repeat-squashed BT stack & HCI wire events (via summarizer)
#   - Raw archive (raw/):
#       * Full unified BT stack/daemon log stream (raw/bt-stack-stream.raw.log)
#       * Dedicated HCI wire protocol log stream (raw/hci-wire-stream.raw.log)
#       * Full per-poll timeline (raw/bt-stack-timeline.raw.log)
#       * Full SPBluetoothDataType startup/finish snapshots
#       * IORegistry path timeline on change (or every poll with --verbose-raw)
#       * Archived copies of .pklg / .btsnoop PacketLogger captures (raw/hci-pklg/)
#
# Runs indefinitely until you stop it (Ctrl-C / SIGINT or SIGTERM).
# Never deletes or overwrites existing session files.

set -u
umask 022

PATH="/usr/bin:/bin:/usr/sbin:/sbin"
export PATH

SCRIPT_VERSION="1.0.0"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd -P)"
SUMMARIZER_SCRIPT="$SCRIPT_DIR/mt7902-bt-summarize-capture.py"

POLL_INTERVAL="5"
OUT_DIR=""
ENABLE_LOG_STREAM=1
ENABLE_HCI_STREAM=1
WATCH_PKLG=0
VERBOSE_RAW=0
ENABLE_DIGEST=1

usage() {
    cat <<'EOF'
Usage: mt7902-bt-live-monitor.sh [options]

Continuously monitors MediaTek MT7902/MT792x Bluetooth IORegistry state,
MtkBtFwLog/MtkBtPatcherLog deltas, stack/daemon stability, and HCI wire
protocol traffic until you press Ctrl-C, then generates a compact DIGEST.md
while preserving all raw logs under raw/.

Options:
  --out <dir>              Fresh output directory (default: ~/Desktop/mt7902-bt-monitor-<timestamp>)
  --poll-interval <sec>    Seconds between ioreg/BT/daemon polls (default: 5)
  --no-log-stream          Skip background BT stack/daemon `/usr/bin/log stream`
  --no-hci-stream          Skip dedicated HCI wire protocol `/usr/bin/log stream`
  --watch-pklg             Monitor /Library/Logs/Bluetooth and ~/Library/Logs/Bluetooth
                           for .pklg/.btsnoop captures and copy into raw/hci-pklg/ on exit
  --verbose-raw            Also dump full ioreg-paths on every unchanged poll into raw/
  --no-digest              Skip automatic DIGEST.md / filtered events generation on exit
  -h, --help               Show this help message
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --out)
            [ "$#" -ge 2 ] || { echo "ERROR: --out requires a directory path" >&2; exit 2; }
            OUT_DIR="$2"; shift 2 ;;
        --poll-interval)
            [ "$#" -ge 2 ] || { echo "ERROR: --poll-interval requires a number" >&2; exit 2; }
            POLL_INTERVAL="$2"; shift 2 ;;
        --no-log-stream)
            ENABLE_LOG_STREAM=0; shift ;;
        --no-hci-stream)
            ENABLE_HCI_STREAM=0; shift ;;
        --watch-pklg)
            WATCH_PKLG=1; shift ;;
        --verbose-raw)
            VERBOSE_RAW=1; shift ;;
        --no-digest)
            ENABLE_DIGEST=0; shift ;;
        -h|--help)
            usage; exit 0 ;;
        *)
            echo "ERROR: unknown option: $1" >&2
            usage >&2
            exit 2 ;;
    esac
done

case "$POLL_INTERVAL" in
    ''|*[!0-9]*|0) echo "ERROR: --poll-interval must be a positive integer" >&2; exit 2 ;;
esac

ts_iso() {
    date '+%Y-%m-%dT%H:%M:%S%z'
}

ts_short() {
    date '+%H:%M:%S'
}

epoch_now() {
    date '+%s'
}

resolve_default_out_dir() {
    local stamp base_dir
    stamp="$(date '+%Y%m%d-%H%M%S')"
    if [ -n "${HOME:-}" ] && [ -d "$HOME/Desktop" ] && [ -w "$HOME/Desktop" ]; then
        base_dir="$HOME/Desktop"
    elif [ -n "${HOME:-}" ] && [ -w "$HOME" ]; then
        base_dir="$HOME"
    else
        base_dir="${TMPDIR:-/tmp}"
    fi
    printf '%s/mt7902-bt-monitor-%s' "$base_dir" "$stamp"
}

if [ -z "$OUT_DIR" ]; then
    OUT_DIR="$(resolve_default_out_dir)"
fi

if [ -e "$OUT_DIR" ]; then
    echo "ERROR: output directory already exists: $OUT_DIR (never overwrites existing logs)" >&2
    exit 1
fi

mkdir -p "$OUT_DIR/00-startup" "$OUT_DIR/live" "$OUT_DIR/99-finish" "$OUT_DIR/raw/.state" || {
    echo "ERROR: could not create output directory: $OUT_DIR" >&2
    exit 1
}

START_ISO="$(ts_iso)"
START_EPOCH="$(epoch_now)"
STATE_DIR="$OUT_DIR/raw/.state"

# Primary compact outputs
CONSOLE_LOG="$OUT_DIR/live/terminal-console.log"
IOREG_CHANGES="$OUT_DIR/live/ioreg-changes.log"
EVENTS_TIMELINE="$OUT_DIR/live/events-timeline.log"
BTFWLOG_DELTA="$OUT_DIR/live/mtkbtfwlog-delta.log"
BTPATCHLOG_DELTA="$OUT_DIR/live/mtkbtpatcherlog-delta.log"
BT_STACK_EVENTS="$OUT_DIR/live/bt-stack-events.log"
HCI_WIRE_EVENTS="$OUT_DIR/live/hci-wire-events.log"
DIGEST_FILE="$OUT_DIR/DIGEST.md"

# Preserved raw outputs
IOREG_TIMELINE="$OUT_DIR/raw/ioreg-paths-timeline.log"
BT_TIMELINE_RAW="$OUT_DIR/raw/bt-stack-timeline.raw.log"
BT_STACK_STREAM_RAW="$OUT_DIR/raw/bt-stack-stream.raw.log"
HCI_WIRE_STREAM_RAW="$OUT_DIR/raw/hci-wire-stream.raw.log"
PKLG_ARCHIVE_DIR="$OUT_DIR/raw/hci-pklg"

# Internal state files (kept out of primary live/ directory)
PREV_IOREG_PATHS_FILE="$STATE_DIR/state-ioreg-paths-prev.txt"
CURR_IOREG_PATHS_FILE="$STATE_DIR/state-ioreg-paths-curr.txt"
POLL_USB_DUMP_FILE="$STATE_DIR/state-ioreg-usb-poll.txt"
POLL_BTFW_DUMP_FILE="$STATE_DIR/state-ioreg-btfw-poll.txt"
POLL_PATCH_DUMP_FILE="$STATE_DIR/state-ioreg-patch-poll.txt"
POLL_WIFI_DUMP_FILE="$STATE_DIR/state-ioreg-wifi-poll.txt"
POLL_IOBT_DUMP_FILE="$STATE_DIR/state-ioreg-iobt-poll.txt"
POLL_PORT_DUMP_FILE="$STATE_DIR/state-ioreg-usbport-poll.txt"
POLL_IOSVC_TREE_FILE="$STATE_DIR/state-ioreg-ioservice-tree-poll.txt"
CURR_BTFWLOG_FILE="$STATE_DIR/state-mtkbtfwlog-curr.txt"
CURR_BTPATCHLOG_FILE="$STATE_DIR/state-mtkbtpatcherlog-curr.txt"
PKLG_BASELINE_FILE="$STATE_DIR/state-pklg-baseline.txt"
PKLG_SEEN_FILE="$STATE_DIR/state-pklg-seen.txt"

STOP_REQUESTED=0
FINALIZED=0
BT_LOG_STREAM_PID=""
HCI_LOG_STREAM_PID=""
SLEEP_PID=""

# Counters & state (Bash 3.2 safe globals)
POLL_COUNT=0
EVENT_LOG_COUNT=0
IOREG_CHANGE_COUNT=0
PREV_BTFWLOG_LINES=0
PREV_BTFWLOG_LAST=""
PREV_BTPATCHLOG_LINES=0
PREV_BTPATCHLOG_LAST=""
BTFWLOG_GREW=0
BTPATCHLOG_GREW=0
PREV_BTD_PID=""
BTD_RESTART_COUNT=0
PREV_WAKETIME=""
SLEEP_WAKE_COUNT=0
LAST_MTK_PORT_NUM=""
LAST_MTK_PORT_NAME=""
PREV_POLL_EPOCH=0
PREV_STATE_SIG=""
PKLG_NEW_COUNT=0

# Known BT/Continuity daemons to track
BT_DAEMONS="bluetoothd BlueTool sharingd rapportd wirelessproxd bluetoothuserd"

log_console() {
    local line
    line="$*"
    printf '%s\n' "$line" | tee -a "$CONSOLE_LOG"
}

get_waketime() {
    /usr/sbin/sysctl -n kern.waketime 2>/dev/null || true
}

# Capture atomic IORegistry dumps for BT-relevant classes so parsers share one consistent snapshot
capture_bt_ioreg_dumps() {
    local usb_out="$1"
    local btfw_out="$2"
    local wifi_out="$3"
    local iobt_out="$4"
    local port_out="$5"
    local patch_out="$6"

    /usr/sbin/ioreg -p IOService -r -c IOUSBHostDevice -l -w0 2>/dev/null > "$usb_out"
    /usr/sbin/ioreg -p IOService -r -c AirportMtkBtFw -l -w0 2>/dev/null > "$btfw_out"
    /usr/sbin/ioreg -p IOService -r -c AirportItlwm -l -w0 2>/dev/null > "$wifi_out"
    /usr/sbin/ioreg -p IOService -r -c IOBluetoothHostController -l -w0 2>/dev/null > "$iobt_out"
    /usr/sbin/ioreg -p IOService -r -c AppleUSBHostPort -l -w0 2>/dev/null > "$port_out"
    if grep -q '"MtkBtPatcherLog" = ' "$usb_out" 2>/dev/null; then
        cp "$usb_out" "$patch_out"
    else
        /usr/sbin/ioreg -p IOService -r -l -k MtkBtPatcherLog -w0 2>/dev/null > "$patch_out"
    fi
}

# Extract an OSString log property (e.g. MtkBtFwLog / MtkBtPatcherLog) from an ioreg dump.
# Handles both real multi-line strings and single-line escaped "\n" strings.
extract_ioreg_log_prop_from_file() {
    local prop="$1"
    local src="$2"
    PROP_NAME="$prop" awk '
        function ends_unescaped_quote(s,    n, bs) {
            n = length(s)
            if (n == 0 || substr(s, n, 1) != "\"") return 0
            bs = 0
            while (n - 1 - bs >= 1 && substr(s, n - 1 - bs, 1) == "\\") bs++
            return (bs % 2 == 0)
        }
        function emit_unescaped(s) {
            gsub(/\\r/, "", s)
            gsub(/\\n/, "\n", s)
            gsub(/\\t/, "\t", s)
            gsub(/\\"/, "\"", s)
            gsub(/\\\\/, "\\", s)
            sub(/\n$/, "", s)
            if (s != "") print s
        }
        BEGIN {
            pat = "\"" ENVIRON["PROP_NAME"] "\" = \""
            in_prop = 0
        }
        !in_prop {
            pos = index($0, pat)
            if (pos > 0) {
                in_prop = 1
                val = substr($0, pos + length(pat))
                if (ends_unescaped_quote(val)) {
                    val = substr(val, 1, length(val) - 1)
                    emit_unescaped(val)
                    exit
                }
                if (val != "") print val
            }
            next
        }
        in_prop {
            if (/^[| ]*(\+-o |\}|"[A-Za-z0-9_.-]+" = )/) exit
            if (ends_unescaped_quote($0)) {
                val = substr($0, 1, length($0) - 1)
                if (val != "") print val
                exit
            }
            print
        }
    ' "$src"
}

mtklog_last_nonempty_line() {
    local src="$1"
    awk 'NF { last = $0 } END { print last }' "$src"
}

# Ring-wrap-aware incremental delta tracker for a named IORegistry log property.
# Uses globals PREV_LOG_LINES / PREV_LOG_LAST / LOG_GREW so Bash 3.2 needs no namerefs.
poll_named_log() {
    local label="$1"
    local prop_name="$2"
    local now="$3"
    local src_dump="$4"
    local curr_file="$5"
    local delta_file="$6"
    local total_lines new_count last_line prev_at_pos anchored_out
    LOG_GREW=0

    extract_ioreg_log_prop_from_file "$prop_name" "$src_dump" > "$curr_file"
    total_lines="$(wc -l < "$curr_file" | tr -d ' ')"

    if [ "$total_lines" -eq 0 ]; then
        return 0
    fi

    last_line="$(mtklog_last_nonempty_line "$curr_file")"

    if [ "$PREV_LOG_LINES" -eq 0 ]; then
        LOG_GREW="$total_lines"
        {
            echo "=== [$now] +$total_lines new $label lines (appeared after startup) ==="
            cat "$curr_file"
            echo ""
        } >> "$delta_file"
    elif [ "$total_lines" -gt "$PREV_LOG_LINES" ] && [ -n "$PREV_LOG_LAST" ]; then
        # Fast path when no ring wrap occurred: previous anchor still sits at PREV_LOG_LINES
        prev_at_pos="$(sed -n "${PREV_LOG_LINES}p" "$curr_file")"
        if [ "$prev_at_pos" = "$PREV_LOG_LAST" ]; then
            new_count=$((total_lines - PREV_LOG_LINES))
            LOG_GREW="$new_count"
            {
                echo "=== [$now] +$new_count new $label lines (total $total_lines) ==="
                tail -n "$new_count" "$curr_file"
                echo ""
            } >> "$delta_file"
        else
            # Ring wrapped and grew past PREV_LOG_LINES within a single poll
            anchored_out="$(ANCHOR="$PREV_LOG_LAST" awk '
                BEGIN { anchor = ENVIRON["ANCHOR"]; idx = 0 }
                { lines[NR] = $0; if ($0 == anchor) idx = NR }
                END {
                    if (idx > 0 && idx < NR) {
                        for (i = idx + 1; i <= NR; i++) print lines[i]
                    }
                }
            ' "$curr_file")"
            if [ -n "$anchored_out" ]; then
                LOG_GREW="$(printf '%s\n' "$anchored_out" | wc -l | tr -d ' ')"
                {
                    echo "=== [$now] +$LOG_GREW new $label lines after ring wrap (total $total_lines) ==="
                    printf '%s\n' "$anchored_out"
                    echo ""
                } >> "$delta_file"
            else
                LOG_GREW="$total_lines"
                {
                    echo "=== [$now] $label ring wrapped beyond anchor (full $total_lines lines) ==="
                    cat "$curr_file"
                    echo ""
                } >> "$delta_file"
            fi
        fi
    elif [ "$total_lines" -gt "$PREV_LOG_LINES" ]; then
        new_count=$((total_lines - PREV_LOG_LINES))
        LOG_GREW="$new_count"
        {
            echo "=== [$now] +$new_count new $label lines (total $total_lines) ==="
            tail -n "$new_count" "$curr_file"
            echo ""
        } >> "$delta_file"
    elif [ -n "$last_line" ] && [ "$last_line" != "$PREV_LOG_LAST" ]; then
        # Ring buffer wrapped or reset: anchor on last seen non-empty line
        anchored_out="$(ANCHOR="$PREV_LOG_LAST" awk '
            BEGIN { anchor = ENVIRON["ANCHOR"]; idx = 0 }
            { lines[NR] = $0; if ($0 == anchor) idx = NR }
            END {
                if (idx > 0 && idx < NR) {
                    for (i = idx + 1; i <= NR; i++) print lines[i]
                }
            }
        ' "$curr_file")"
        if [ -n "$anchored_out" ]; then
            LOG_GREW="$(printf '%s\n' "$anchored_out" | wc -l | tr -d ' ')"
            {
                echo "=== [$now] +$LOG_GREW new $label lines after ring wrap (total $total_lines) ==="
                printf '%s\n' "$anchored_out"
                echo ""
            } >> "$delta_file"
        else
            LOG_GREW="$total_lines"
            {
                echo "=== [$now] $label ring wrapped beyond anchor (full $total_lines lines) ==="
                cat "$curr_file"
                echo ""
            } >> "$delta_file"
        fi
    fi

    PREV_LOG_LINES="$total_lines"
    PREV_LOG_LAST="$last_line"
}

poll_mtkbt_logs() {
    local now="$1"
    local btfw_dump="$2"
    local patch_dump="$3"
    local usb_dump="${4:-}"
    local fw_src="$btfw_dump"

    # AirportMtkBtFw publishes MtkBtFwLog on IOUSBHostDevice (usb_dump);
    # prefer usb_dump when it contains MtkBtFwLog and fall back to btfw_dump.
    if [ -n "$usb_dump" ] && [ -s "$usb_dump" ] && grep -q '"MtkBtFwLog" = ' "$usb_dump" 2>/dev/null; then
        fw_src="$usb_dump"
    fi

    PREV_LOG_LINES="$PREV_BTFWLOG_LINES"
    PREV_LOG_LAST="$PREV_BTFWLOG_LAST"
    LOG_GREW=0
    poll_named_log "MtkBtFwLog" "MtkBtFwLog" "$now" "$fw_src" "$CURR_BTFWLOG_FILE" "$BTFWLOG_DELTA"
    PREV_BTFWLOG_LINES="$PREV_LOG_LINES"
    PREV_BTFWLOG_LAST="$PREV_LOG_LAST"
    BTFWLOG_GREW="$LOG_GREW"

    PREV_LOG_LINES="$PREV_BTPATCHLOG_LINES"
    PREV_LOG_LAST="$PREV_BTPATCHLOG_LAST"
    LOG_GREW=0
    poll_named_log "MtkBtPatcherLog" "MtkBtPatcherLog" "$now" "$patch_dump" "$CURR_BTPATCHLOG_FILE" "$BTPATCHLOG_DELTA"
    PREV_BTPATCHLOG_LINES="$PREV_LOG_LINES"
    PREV_BTPATCHLOG_LAST="$PREV_LOG_LAST"
    BTPATCHLOG_GREW="$LOG_GREW"
}

# Extract MediaTek / Bluetooth USB device nodes (IOUSBHostDevice only, excluding
# child IOUSBHostInterface nodes and unrelated AzureWave 0x13D3 webcams).
extract_mtk_usb_summary_from_file() {
    local src="$1"
    awk '
    function is_known_mtk_bt_pair(v, p) {
        if (v == 5075 && ((p >= 13667 && p <= 13875) || p == 13718 || p == 13672)) return 1
        if (v == 3725 && (p == 1544 || p == 1558 || p == 31008 || p == 31010 || p == 31073 || p == 42518 || p == 50710 || p == 58902)) return 1
        if (v == 1161 && (p >= 57536 && p <= 57855)) return 1
        if (v == 1226 && (p == 14338 || p == 14340 || p == 14343 || p == 14564)) return 1
        if (v == 13813 && p == 31010) return 1
        return 0
    }
    function flush_block() {
        if (is_dev && (is_bt_strong || is_known_mtk_bt_pair(vid, pid) || (vid == 3725 && dev_cls == 224)) && hdr != "") {
            printf "NODE: %s\n%s\n", hdr, props
        }
        is_dev = 0
        is_bt_strong = 0
        vid = 0
        pid = 0
        dev_cls = -1
        hdr = ""
        props = ""
    }
    /\+-o / {
        flush_block()
        hdr = $0
        is_dev = ($0 ~ /<class IOUSBHostDevice[ ,>]/ || $0 ~ /<class AirportMtkBtFw[ ,>]/)
        low = tolower($0)
        if (is_dev && low ~ /(wireless_device|bluetooth usb host controller|airportmtkbtfw)/) {
            is_bt_strong = 1
        }
        next
    }
    !is_dev { next }
    /"idVendor" = [0-9]+/ {
        s = $0; sub(/^.* = /, "", s); sub(/[^0-9].*$/, "", s); vid = s + 0
    }
    /"idProduct" = [0-9]+/ {
        s = $0; sub(/^.* = /, "", s); sub(/[^0-9].*$/, "", s); pid = s + 0
    }
    /"bDeviceClass" = [0-9]+/ {
        s = $0; sub(/^.* = /, "", s); sub(/[^0-9].*$/, "", s); dev_cls = s + 0
    }
    /"(FirmwareLoaded|MtkBtFwStatus|MtkBtFwResetAttempts|fw_name|MtkBtPatcherLog)" = / {
        is_bt_strong = 1
    }
    /"(idVendor|idProduct|bcdDevice|locationID|PortNum|USB Product Name|USB Vendor Name|USB Address|FirmwareLoaded|MtkBtFwStatus|MtkBtFwResetAttempts|fw_name|kUSBProductString|kUSBVendorString|IOClass|CFBundleVersion)" = / {
        line = $0
        sub(/^[[:space:]|]+/, "", line)
        props = props "  " line "\n"
    }
    END {
        flush_block()
    }' "$src"
}

# Parse a single summary kv line from extract_mtk_usb_summary_from_file
# Output format: vid=0xXXXX pid=0xXXXX fw_loaded=Yes|No|? fw_status=... reset_attempts=... fw_name=... port_num=...
parse_mtk_bt_usb_state() {
    local usb_summary="$1"
    local btfw_dump="$2"
    local vid pid fw_loaded fw_status reset_att fw_name port_num
    vid="$(printf '%s\n' "$usb_summary" | awk -F' = ' '/"idVendor" = / { print $2; exit }' | tr -d ' ,')"
    pid="$(printf '%s\n' "$usb_summary" | awk -F' = ' '/"idProduct" = / { print $2; exit }' | tr -d ' ,')"
    fw_loaded="$(printf '%s\n' "$usb_summary" | awk -F' = ' '/"FirmwareLoaded" = / { print $2; exit }' | tr -d ' ,')"
    fw_status="$(printf '%s\n' "$usb_summary" | awk -F' = ' '/"MtkBtFwStatus" = / { print $2; exit }' | tr -d '"')"
    reset_att="$(printf '%s\n' "$usb_summary" | awk -F' = ' '/"MtkBtFwResetAttempts" = / { print $2; exit }' | tr -d ' ,')"
    fw_name="$(printf '%s\n' "$usb_summary" | awk -F' = ' '/"fw_name" = / { print $2; exit }' | tr -d '"')"
    port_num="$(printf '%s\n' "$usb_summary" | awk -F' = ' '/"PortNum" = / { print $2; exit }' | tr -d ' ,')"
    if [ -z "$fw_name" ] && [ -s "$btfw_dump" ]; then
        fw_name="$(awk -F' = ' '/"fw_name" = / { print $2; exit }' "$btfw_dump" | tr -d '"')"
    fi
    if [ -z "$fw_status" ] && [ -s "$btfw_dump" ]; then
        fw_status="$(awk -F' = ' '/"MtkBtFwStatus" = / { print $2; exit }' "$btfw_dump" | tr -d '"')"
    fi
    if [ -z "$fw_loaded" ] && [ -s "$btfw_dump" ]; then
        fw_loaded="$(awk -F' = ' '/"FirmwareLoaded" = / { print $2; exit }' "$btfw_dump" | tr -d ' ,')"
    fi

    local vid_hex="NONE" pid_hex="NONE"
    case "$vid" in ''|*[!0-9]*) ;; *) vid_hex="$(printf '0x%04x' "$vid")" ;; esac
    case "$pid" in ''|*[!0-9]*) ;; *) pid_hex="$(printf '0x%04x' "$pid")" ;; esac

    printf 'vid_pid=%s:%s fw_loaded=%s fw_status=%s reset_attempts=%s fw_name=%s port_num=%s' \
        "$vid_hex" "$pid_hex" \
        "${fw_loaded:-?}" "${fw_status:-none}" "${reset_att:-0}" "${fw_name:-none}" "${port_num:-}"
}

# Dynamically identify the XHCI AppleUSBHostPort hosting the MTK BT device (no hardcoded port 10).
# Optionally reuses a pre-captured IOService tree file ($2) to avoid redundant ioreg walks.
detect_mtk_usb_port() {
    local usb_summary="$1"
    local iosvc_tree="${2:-}"
    local port_num="" port_name=""

    # 1. Preferred: walk IOService tree to find the enclosing AppleUSBHostPort of the MTK BT node
    local detected
    if [ -n "$iosvc_tree" ] && [ -s "$iosvc_tree" ]; then
        detected="$(awk '
    {
        pos = index($0, "+-o ")
        if (pos == 0) next
        depth = int((pos - 1) / 2)
        rest = substr($0, pos + 4)
        node = rest
        sub(/  <.*$/, "", node)
        cls = ""
        if (match(rest, /<class [^,>]+/)) {
            cls = substr(rest, RSTART + 7, RLENGTH - 7)
        }
        name_stack[depth] = node
        cls_stack[depth] = cls
        for (i = depth + 1; i <= maxd; i++) {
            name_stack[i] = ""
            cls_stack[i] = ""
        }
        if (depth > maxd) maxd = depth
        low = tolower(node " " cls)
        if (low ~ /(airportmtkbtfw|bluetooth usb host controller|wireless_device)/) {
            for (i = depth; i >= 0; i--) {
                if (cls_stack[i] ~ /AppleUSBHostPort|USB.*Port/) {
                    print name_stack[i]
                    exit
                }
            }
        }
    }' "$iosvc_tree")"
    else
        detected="$(/usr/sbin/ioreg -p IOService -w0 2>/dev/null | awk '
    {
        pos = index($0, "+-o ")
        if (pos == 0) next
        depth = int((pos - 1) / 2)
        rest = substr($0, pos + 4)
        node = rest
        sub(/  <.*$/, "", node)
        cls = ""
        if (match(rest, /<class [^,>]+/)) {
            cls = substr(rest, RSTART + 7, RLENGTH - 7)
        }
        name_stack[depth] = node
        cls_stack[depth] = cls
        for (i = depth + 1; i <= maxd; i++) {
            name_stack[i] = ""
            cls_stack[i] = ""
        }
        if (depth > maxd) maxd = depth
        low = tolower(node " " cls)
        if (low ~ /(airportmtkbtfw|bluetooth usb host controller|wireless_device)/) {
            for (i = depth; i >= 0; i--) {
                if (cls_stack[i] ~ /AppleUSBHostPort|USB.*Port/) {
                    print name_stack[i]
                    exit
                }
            }
        }
    }')"
    fi
    if [ -n "$detected" ]; then
        port_name="$detected"
    fi

    # 2. Check PortNum property on the matched IOUSBHostDevice summary
    port_num="$(printf '%s\n' "$usb_summary" | awk -F' = ' '/"PortNum" = / { print $2; exit }' | tr -d ' ,')"

    # 3. Remember last seen port so disconnects during reset still inspect the right XHCI port
    if [ -n "$port_name" ]; then
        LAST_MTK_PORT_NAME="$port_name"
    else
        port_name="$LAST_MTK_PORT_NAME"
    fi
    if [ -n "$port_num" ]; then
        LAST_MTK_PORT_NUM="$port_num"
    else
        port_num="$LAST_MTK_PORT_NUM"
    fi
    printf '%s|%s' "${port_name:-}" "${port_num:-}"
}

extract_xhci_port_status() {
    local port_dump="$1"
    local port_name="$2"
    local port_num="$3"
    [ -s "$port_dump" ] || { printf 'port=unknown\n'; return 0; }

    PORT_NAME="$port_name" PORT_NUM="$port_num" awk '
    function hex_byte_to_int(hx,    s, d, i, val, c) {
        s = tolower(substr(hx, 1, 2))
        d = "0123456789abcdef"
        val = 0
        for (i = 1; i <= length(s); i++) {
            c = index(d, substr(s, i, 1))
            if (c == 0) return -1
            val = val * 16 + (c - 1)
        }
        return val
    }
    function check_block(    matched, pnum_str, st, cc, onms, susms, rst, pwr, ena) {
        if (hdr == "") return
        matched = 0
        if (target_name != "" && node_name == target_name) matched = 1
        if (!matched && target_num != "" && block_port_num == target_num) matched = 1
        if (!matched && target_name == "" && target_num == "") {
            low = tolower(block_text)
            if (low ~ /(wireless_device|bluetooth usb host controller|airportmtkbtfw)/) matched = 1
        }
        if (matched) {
            found = 1
            pnum_str = (block_port_num != "" ? block_port_num : "?")
            st = (match(block_text, /"port-status" = [0-9]+/) ? substr(block_text, RSTART + 16, RLENGTH - 16) : "?")
            cc = (match(block_text, /"kPortStatConnectCount"=[0-9]+/) ? substr(block_text, RSTART + 24, RLENGTH - 24) : "?")
            onms = (match(block_text, /"kPowerStateOn"="[0-9]+ms/) ? substr(block_text, RSTART + 17, RLENGTH - 17) : "?")
            susms = (match(block_text, /"kPowerStateSuspended"="[0-9]+ms/) ? substr(block_text, RSTART + 24, RLENGTH - 24) : "?")
            rst = (match(block_text, /"kPortStatResetCount"=[0-9]+/) ? substr(block_text, RSTART + 22, RLENGTH - 22) : "?")
            pwr = (match(block_text, /"PortPowered" = (Yes|No|[0-9]+)/) ? substr(block_text, RSTART + 16, RLENGTH - 16) : "?")
            ena = (match(block_text, /"PortEnabled" = (Yes|No|[0-9]+)/) ? substr(block_text, RSTART + 16, RLENGTH - 16) : "?")
            printf "port=%s num=%s port-status=%s connect=%s reset=%s powered=%s enabled=%s On=%s Sus=%s\n", node_name, pnum_str, st, cc, rst, pwr, ena, onms, susms
        }
    }
    BEGIN {
        target_name = ENVIRON["PORT_NAME"]
        target_num = ENVIRON["PORT_NUM"]
        hdr = ""; node_name = ""; block_text = ""; block_port_num = ""; found = 0
    }
    /\+-o / {
        check_block()
        hdr = $0
        rest = $0
        sub(/^.*\+-o /, "", rest)
        sub(/  <.*$/, "", rest)
        node_name = rest
        block_text = $0 "\n"
        block_port_num = ""
        next
    }
    {
        block_text = block_text $0 "\n"
        if (block_port_num == "" && match($0, /"port" = <[0-9a-fA-F]+>/)) {
            hx = substr($0, RSTART + 10, RLENGTH - 11)
            v = hex_byte_to_int(hx)
            if (v >= 0) block_port_num = sprintf("%d", v)
        }
    }
    END {
        check_block()
        if (!found) {
            if (target_name != "" || target_num != "")
                printf "port=%s num=%s (not found in AppleUSBHostPort dump)\n", target_name, target_num
            else
                printf "port=none (no MTK BT XHCI port detected)\n"
        }
    }' "$port_dump"
}

extract_airport_mtkbt_props() {
    local wifi_dump="$1"
    [ -s "$wifi_dump" ] || return 0
    grep -oE '"MtkBt[A-Za-z0-9_]*" = [^;]*' "$wifi_dump" 2>/dev/null \
        | sed 's/^[[:space:]]*//' \
        | sort -u || true
}

extract_iobt_summary() {
    local iobt_dump="$1"
    [ -s "$iobt_dump" ] || { printf 'present=0 addr=NONE power=NONE transport=NONE'; return 0; }
    awk '
    BEGIN { present = 0; addr = "NONE"; pwr = "NONE"; trans = "NONE"; cls = "NONE" }
    /\+-o / {
        present = 1
        if (match($0, /<class [^,>]+/)) cls = substr($0, RSTART + 7, RLENGTH - 7)
    }
    /"Address" = / || /"BluetoothAddress" = / {
        if (addr == "NONE") {
            s = $0; sub(/^.* = /, "", s); gsub(/[" ]/, "", s); addr = s
        }
    }
    /"PowerState" = / || /"ControllerPowerState" = / || /"Powered" = / {
        if (pwr == "NONE") {
            s = $0; sub(/^.* = /, "", s); gsub(/[" ,]/, "", s); pwr = s
        }
    }
    /"Transport" = / {
        if (trans == "NONE") {
            s = $0; sub(/^.* = /, "", s); gsub(/[" ,]/, "", s); trans = s
        }
    }
    END {
        printf "present=%d class=%s addr=%s power=%s transport=%s", present, cls, addr, pwr, trans
    }' "$iobt_dump"
}

count_connected_bt_devices() {
    /usr/sbin/ioreg -p IOService -r -c IOBluetoothDevice -d 1 -w0 2>/dev/null \
        | grep -c '+-o ' || true
}

# Scoped, deduplicated IORegistry paths for BT / MediaTek USB / XHCI nodes
extract_bt_ioreg_paths() {
    local plane="$1"
    local tree_file="${2:-}"
    local awk_prog='
    {
        pos = index($0, "+-o ")
        if (pos == 0) next
        depth = int((pos - 1) / 2)
        rest = substr($0, pos + 4)
        node = rest
        sub(/  <.*$/, "", node)
        cls = ""
        if (match(rest, /<class [^,>]+/)) {
            cls = substr($0, index($0, "<class ") + 7)
            sub(/[,>].*$/, "", cls)
        }
        stack[depth] = node
        cls_stack[depth] = cls
        path = ""
        for (i = 0; i <= depth; i++) {
            if (stack[i] != "") path = path "/" stack[i]
        }
        for (i = depth + 1; i <= maxd; i++) {
            stack[i] = ""
            cls_stack[i] = ""
        }
        if (depth > maxd) maxd = depth

        low = tolower(path " " cls)
        is_match = (low ~ /(airportmtkbt|mtkbt|iobluetoothhostcontroller|iobluetoothhcicontroller|bluetooth usb host controller|wireless_device|13d3|0e8d|3596|3568|7902|7922|7921|7961)/)
        if (is_match) {
            if (!(path in seen)) {
                seen[path] = 1
                if (cls != "")
                    printf "%s  [%s]\n", path, cls
                else
                    printf "%s\n", path
            }
        }
    }'
    if [ -n "$tree_file" ] && [ -s "$tree_file" ]; then
        awk "$awk_prog" "$tree_file"
    else
        /usr/sbin/ioreg -p "$plane" -w0 2>/dev/null | awk "$awk_prog"
    fi
}

capture_ioreg_paths_file() {
    local outfile="$1"
    local usb_dump="$2"
    local btfw_dump="$3"
    local wifi_dump="$4"
    local iobt_dump="$5"
    local port_dump="$6"
    local iosvc_tree="${7:-}"
    local usb_summary port_pair port_name port_num

    usb_summary="$(extract_mtk_usb_summary_from_file "$usb_dump")"
    port_pair="$(detect_mtk_usb_port "$usb_summary" "$iosvc_tree")"
    port_name="${port_pair%%|*}"
    port_num="${port_pair#*|}"

    {
        echo "# === MediaTek / BT USB Nodes ==="
        if [ -n "$usb_summary" ]; then
            printf '%s\n' "$usb_summary"
        else
            echo "(no matching MTK BT USB device)"
        fi
        echo ""
        echo "# === Detected XHCI Port ==="
        extract_xhci_port_status "$port_dump" "$port_name" "$port_num"
        echo ""
        echo "# === IOBluetoothHostController Summary ==="
        extract_iobt_summary "$iobt_dump"
        echo ""
        echo ""
        echo "# === AirportItlwm MtkBt* Properties ==="
        extract_airport_mtkbt_props "$wifi_dump"
        echo ""
        echo "# === IOService Paths (BT / MTK USB / XHCI) ==="
        extract_bt_ioreg_paths "IOService" "$iosvc_tree"
        echo ""
        echo "# === IOUSB Paths (BT / MTK USB) ==="
        extract_bt_ioreg_paths "IOUSB"
    } > "$outfile"
}

capture_ioreg_properties_file() {
    local outfile="$1"
    local usb_dump="$2"
    local btfw_dump="$3"
    local wifi_dump="$4"
    local iobt_dump="$5"
    local port_dump="$6"
    local iosvc_tree="${7:-}"
    local usb_summary port_pair port_name port_num

    usb_summary="$(extract_mtk_usb_summary_from_file "$usb_dump")"
    port_pair="$(detect_mtk_usb_port "$usb_summary" "$iosvc_tree")"
    port_name="${port_pair%%|*}"
    port_num="${port_pair#*|}"

    {
        echo "=== Timestamp: $(ts_iso) ==="
        echo ""
        echo "=== MediaTek / BT USB Identity & Firmware Properties ==="
        if [ -n "$usb_summary" ]; then
            printf '%s\n' "$usb_summary"
        else
            echo "(no matching MTK BT USB device)"
        fi
        echo ""
        echo "=== XHCI Port Status ==="
        extract_xhci_port_status "$port_dump" "$port_name" "$port_num"
        echo ""
        echo "=== AirportItlwm MtkBt* Properties ==="
        extract_airport_mtkbt_props "$wifi_dump"
        echo ""
        echo "=== AirportMtkBtFw & IOBluetooth Objects (shallow -d 1, log bodies omitted) ==="
        for cls in AirportMtkBtFw IOBluetoothHostController IOBluetoothHCIController; do
            /usr/sbin/ioreg -r -c "$cls" -d 1 -l -w0 2>/dev/null
        done | awk '
            /\+-o / {
                id = ""
                if (match($0, /id 0x[0-9a-fA-F]+/)) id = substr($0, RSTART, RLENGTH)
                if (id != "" && (id in seen)) skip = 1
                else { if (id != "") seen[id] = 1; skip = 0 }
                in_log = 0
            }
            skip { next }
            /"(MtkBtFwLog|MtkBtPatcherLog|MtkDebugLog)" = "/ {
                in_log = 1
                if (/"(MtkBtFwLog|MtkBtPatcherLog|MtkDebugLog)" = "([^"\\]|\\.)*"$/) in_log = 0
                next
            }
            in_log {
                if (/^[| ]*(\+-o |\}|"[A-Za-z0-9_.-]+" = )/) in_log = 0
                else {
                    if (/^[[:space:]]*"$/) in_log = 0
                    next
                }
            }
            { print }
        '
    } > "$outfile"
}

extract_normalized_properties() {
    local props_file="$1"
    awk '
        /"(idVendor|idProduct|bcdDevice|locationID|PortNum|FirmwareLoaded|MtkBt[A-Za-z0-9_]*|fw_name|CFBundleVersion|Address|BluetoothAddress|PowerState|ControllerPowerState|Powered|Transport|port-status|kPortStatConnectCount|kPortStatResetCount|PortPowered|PortEnabled)"/ || /^port=/ {
            line = $0
            sub(/^[[:space:]|]+/, "", line)
            print line
        }
    ' "$props_file" | sort -u
}

capture_system_info() {
    local outfile="$1"
    {
        echo "=== Timestamp: $(ts_iso) ==="
        echo "Script Version: $SCRIPT_VERSION"
        echo "Host: $(hostname 2>/dev/null || true)"
        echo "Uname: $(uname -a 2>/dev/null || true)"
        echo "macOS:"
        sw_vers 2>/dev/null || true
        echo "Boot time: $(sysctl -n kern.boottime 2>/dev/null || true)"
        echo "Wake time: $(get_waketime)"
        echo "Uptime: $(uptime 2>/dev/null || true)"
        echo "Boot args: $(nvram boot-args 2>/dev/null || echo '(unreadable or unset)')"
        echo ""
        echo "=== Loaded BT / MTK / Lilu / USB Kexts (kmutil showloaded) ==="
        /usr/bin/kmutil showloaded --list-only 2>&1 \
            | grep -iE 'AirportMtk|Mtk|Lilu|Bluetooth|IOUSBHost' \
            || echo "(none or unavailable)"
        echo ""
        echo "=== IOClass Counts ==="
        for cls in AirportMtkBtFw AirportItlwm IOBluetoothHostController IOBluetoothHCIController IOBluetoothDevice IOUSBHostDevice IOUSBHostInterface AppleUSBHostPort; do
            printf '%-32s %s\n' "$cls" "$(/usr/sbin/ioclasscount "$cls" 2>/dev/null || echo '?')"
        done
    } > "$outfile"
}

capture_daemon_status() {
    local ps_snap
    ps_snap="$(/bin/ps -ax -o pid=,ppid=,comm= 2>/dev/null || true)"
    for d in $BT_DAEMONS; do
        local pids
        pids="$(printf '%s\n' "$ps_snap" | awk -v name="$d" '
            {
                cmd = $3
                n = split(cmd, parts, "/")
                base = parts[n]
                if (base == name) {
                    if (out != "") out = out ","
                    out = out $1
                }
            }
            END { print (out != "" ? out : "ABSENT") }
        ')"
        printf '%-20s pid=%s\n' "$d" "$pids"
    done
}

capture_bt_stack_snapshot() {
    local compact_out="$1"
    local raw_sp_out="$2"
    /usr/sbin/system_profiler SPBluetoothDataType > "$raw_sp_out" 2>&1 || true

    {
        echo "=== Timestamp: $(ts_iso) ==="
        echo ""
        echo "=== NVRAM Bluetooth Keys ==="
        for k in boot-args bluetoothInternalControllerInfo bluetoothActiveControllerInfo bluetoothExternalDongleFailed; do
            printf '%-34s %s\n' "$k" "$(/usr/sbin/nvram "$k" 2>/dev/null || echo '(unset)')"
        done
        echo ""
        echo "=== Bluetooth & Continuity Daemons ==="
        capture_daemon_status
        echo ""
        echo "=== SPBluetoothDataType Summary ==="
        grep -iE '(Bluetooth Controller:|Address:|State:|Chipset:|Discoverable:|Firmware Version:|Product ID:|Vendor ID:|Transport:|Connected:|Not Connected:|Minor Type:|Services:|Auto Seek)' "$raw_sp_out" 2>/dev/null | head -n 60 || echo "(empty)"
        echo ""
        echo "=== Power State / Wake Info ==="
        echo "Wake time: $(get_waketime)"
        /usr/bin/pmset -g assertions 2>&1 | head -n 40 || true
    } > "$compact_out"
}

scan_pklg_files() {
    local dir
    for dir in "/Library/Logs/Bluetooth" "${HOME:-}/Library/Logs/Bluetooth"; do
        [ -n "$dir" ] && [ -d "$dir" ] || continue
        find "$dir" -maxdepth 2 -type f \( -name '*.pklg' -o -name '*.btsnoop' \) 2>/dev/null | sort | while IFS= read -r f; do
            local sz mt
            sz="$(wc -c < "$f" 2>/dev/null | tr -d ' ')"
            mt="$(/usr/bin/stat -f '%m' "$f" 2>/dev/null || echo 0)"
            printf '%s|%s|%s\n' "$f" "${sz:-0}" "${mt:-0}"
        done
    done
}

capture_hci_capabilities() {
    local outfile="$1"
    {
        echo "=== Timestamp: $(ts_iso) ==="
        echo "watch_pklg=$WATCH_PKLG"
        echo ""
        echo "=== Capture Tool Availability ==="
        for tool in /usr/bin/log packetlogger btmon /usr/bin/tshark; do
            if command -v "$tool" >/dev/null 2>&1; then
                printf '%-24s FOUND (%s)\n' "$tool" "$(command -v "$tool")"
            else
                printf '%-24s missing\n' "$tool"
            fi
        done
        echo ""
        echo "=== PacketLogger / BTSnoop Log Directories ==="
        for dir in "/Library/Logs/Bluetooth" "${HOME:-}/Library/Logs/Bluetooth"; do
            if [ -n "$dir" ] && [ -d "$dir" ]; then
                echo "DIR: $dir (present)"
            else
                echo "DIR: ${dir:-<HOME unset>} (absent)"
            fi
        done
        echo ""
        echo "=== Existing .pklg / .btsnoop Files at Startup ==="
        if [ -s "$PKLG_BASELINE_FILE" ]; then
            cat "$PKLG_BASELINE_FILE"
        else
            echo "(none found)"
        fi
        echo ""
        echo "=== Tip for Full Raw HCI Hex Payloads ==="
        echo "- Install Apple's Bluetooth for macOS logging profile (writes .pklg to /Library/Logs/Bluetooth) and pass --watch-pklg."
        echo "- Or add boot-arg -mtkbtextscan to log hex payloads in MtkBtPatcherLog (DIAG op=0x...)."
    } > "$outfile"
}

check_pklg_updates() {
    local now="$1"
    local curr_pklg="$STATE_DIR/state-pklg-curr.txt"
    scan_pklg_files > "$curr_pklg"
    if [ ! -s "$curr_pklg" ]; then
        return 0
    fi
    while IFS='|' read -r fpath fsize fmtime; do
        [ -n "$fpath" ] || continue
        local prev_line
        prev_line="$(grep -F "${fpath}|" "$PKLG_SEEN_FILE" 2>/dev/null | tail -n 1 || true)"
        if [ "$prev_line" != "${fpath}|${fsize}|${fmtime}" ]; then
            printf '%s|%s|%s\n' "$fpath" "$fsize" "$fmtime" >> "$PKLG_SEEN_FILE"
            if [ "$WATCH_PKLG" -eq 1 ]; then
                PKLG_NEW_COUNT=$((PKLG_NEW_COUNT + 1))
                log_console "[$(ts_short)] PKLG update: $fpath (${fsize} bytes)"
                printf '=== [%s] PKLG update: %s size=%s mtime=%s ===\n\n' "$now" "$fpath" "$fsize" "$fmtime" >> "$EVENTS_TIMELINE"
            else
                PKLG_NEW_COUNT=$((PKLG_NEW_COUNT + 1))
            fi
        fi
    done < "$curr_pklg"
}

archive_pklg_files() {
    local status_file="$OUT_DIR/99-finish/pklg-archive-status.txt"
    local curr_pklg="$STATE_DIR/state-pklg-finish.txt"
    scan_pklg_files > "$curr_pklg"

    {
        echo "=== Timestamp: $(ts_iso) ==="
        echo "watch_pklg=$WATCH_PKLG"
        echo "pkgl_updates_seen=$PKLG_NEW_COUNT"
        echo ""
    } > "$status_file"

    if [ ! -s "$curr_pklg" ]; then
        echo "(no .pklg or .btsnoop files found in /Library/Logs/Bluetooth or ~/Library/Logs/Bluetooth)" >> "$status_file"
        return 0
    fi

    local copied=0
    while IFS='|' read -r fpath fsize fmtime; do
        [ -n "$fpath" ] && [ -f "$fpath" ] || continue
        local base_line should_copy=0
        base_line="$(grep -F "${fpath}|" "$PKLG_BASELINE_FILE" 2>/dev/null | tail -n 1 || true)"
        if [ "$WATCH_PKLG" -eq 1 ]; then
            should_copy=1
        elif [ "$base_line" != "${fpath}|${fsize}|${fmtime}" ]; then
            # New or modified file appeared during this session even without --watch-pklg
            should_copy=1
        fi
        if [ "$should_copy" -eq 1 ]; then
            mkdir -p "$PKLG_ARCHIVE_DIR"
            local bname dest idx
            bname="$(basename "$fpath")"
            dest="$PKLG_ARCHIVE_DIR/$bname"
            idx=1
            while [ -e "$dest" ]; do
                dest="$PKLG_ARCHIVE_DIR/${idx}-${bname}"
                idx=$((idx + 1))
            done
            if cp -p "$fpath" "$dest" 2>/dev/null; then
                copied=$((copied + 1))
                echo "COPIED: $fpath -> ${dest#$OUT_DIR/} (${fsize} bytes)" >> "$status_file"
            else
                echo "COPY_FAILED: $fpath (permission denied or vanished)" >> "$status_file"
            fi
        else
            echo "SKIPPED_UNCHANGED_PREEXISTING: $fpath (${fsize} bytes)" >> "$status_file"
        fi
    done < "$curr_pklg"

    echo "total_copied=$copied" >> "$status_file"
}

start_bt_stack_stream() {
    if [ "$ENABLE_LOG_STREAM" -eq 0 ]; then
        printf '# bt stack log stream disabled via --no-log-stream\n' > "$BT_STACK_STREAM_RAW"
        return 0
    fi
    local pred
    pred='(process == "bluetoothd" OR process == "BlueTool" OR process == "sharingd" OR process == "rapportd" OR process == "wirelessproxd" OR process == "bluetoothuserd") OR (subsystem BEGINSWITH[c] "com.apple.bluetooth") OR (process == "kernel" AND (eventMessage CONTAINS[c] "AirportMtkBt" OR eventMessage CONTAINS[c] "MtkBt" OR eventMessage CONTAINS[c] "IOBluetooth" OR eventMessage CONTAINS[c] "Bluetooth" OR eventMessage CONTAINS[c] "[BAM]" OR sender CONTAINS[c] "AirportMtkBt" OR sender CONTAINS[c] "IOBluetooth" OR (eventMessage CONTAINS[c] "IOUSBHost" AND (eventMessage CONTAINS[c] "error" OR eventMessage CONTAINS[c] "fail" OR eventMessage CONTAINS[c] "reset" OR eventMessage CONTAINS[c] "abort" OR eventMessage CONTAINS[c] "timeout" OR eventMessage CONTAINS[c] "terminate" OR eventMessage CONTAINS[c] "3596" OR eventMessage CONTAINS[c] "3568")) OR eventMessage CONTAINS[c] "Wake reason" OR eventMessage CONTAINS[c] "Sleep cause" OR eventMessage CONTAINS[c] "Previous sleep"))'
    {
        printf '# Started: %s\n' "$(ts_iso)"
        printf '# Predicate: %s\n' "$pred"
    } > "$BT_STACK_STREAM_RAW"

    /usr/bin/log stream --style compact --info --debug --predicate "$pred" >> "$BT_STACK_STREAM_RAW" 2>&1 &
    BT_LOG_STREAM_PID=$!
}

start_hci_wire_stream() {
    if [ "$ENABLE_HCI_STREAM" -eq 0 ]; then
        printf '# hci wire log stream disabled via --no-hci-stream\n' > "$HCI_WIRE_STREAM_RAW"
        return 0
    fi
    local pred
    pred='((process == "bluetoothd" OR process == "BlueTool" OR subsystem BEGINSWITH[c] "com.apple.bluetooth") AND (eventMessage CONTAINS[c] "HCI" OR eventMessage CONTAINS[c] "Opcode" OR eventMessage CONTAINS[c] "Command Complete" OR eventMessage CONTAINS[c] "Command Status" OR eventMessage CONTAINS[c] "LE Meta" OR eventMessage CONTAINS[c] "Event" OR eventMessage CONTAINS[c] "ACL" OR eventMessage CONTAINS[c] "SCO" OR eventMessage CONTAINS[c] "WMT" OR eventMessage CONTAINS[c] "0x0c03" OR eventMessage CONTAINS[c] "0x1001" OR eventMessage CONTAINS[c] "0x1009" OR eventMessage CONTAINS[c] "0x20" OR eventMessage CONTAINS[c] "0xfc6f")) OR (process == "kernel" AND (eventMessage CONTAINS[c] "HCI op=" OR eventMessage CONTAINS[c] "DIAG op=" OR eventMessage CONTAINS[c] "WMT op=" OR eventMessage CONTAINS[c] "HCI verify" OR eventMessage CONTAINS[c] "Replayed 0x2035" OR eventMessage CONTAINS[c] "Sent 0x2005" OR eventMessage CONTAINS[c] "LE event mask" OR eventMessage CONTAINS[c] "BT shutdown" OR eventMessage CONTAINS[c] "[BAM] Remapped" OR eventMessage CONTAINS[c] "LE Set Default PHY"))'
    {
        printf '# Started: %s\n' "$(ts_iso)"
        printf '# Predicate: %s\n' "$pred"
    } > "$HCI_WIRE_STREAM_RAW"

    /usr/bin/log stream --style compact --info --debug --predicate "$pred" >> "$HCI_WIRE_STREAM_RAW" 2>&1 &
    HCI_LOG_STREAM_PID=$!
}

run_poll_cycle() {
    POLL_COUNT=$((POLL_COUNT + 1))
    local now short_now curr_epoch elapsed
    local usb_summary bt_usb_state port_pair port_name port_num port_status
    local iobt_summary conn_devs ps_snap btd_pid bluetool_pid other_daemons
    local waketime sleep_wake_note btd_restart_note ioreg_changed
    local state_sig log_reason

    now="$(ts_iso)"
    short_now="$(ts_short)"
    curr_epoch="$(epoch_now)"

    # 1. Atomic IORegistry captures (single IOService tree walk reused for paths + port detection)
    capture_bt_ioreg_dumps "$POLL_USB_DUMP_FILE" "$POLL_BTFW_DUMP_FILE" \
        "$POLL_WIFI_DUMP_FILE" "$POLL_IOBT_DUMP_FILE" "$POLL_PORT_DUMP_FILE" "$POLL_PATCH_DUMP_FILE"
    /usr/sbin/ioreg -p IOService -w0 2>/dev/null > "$POLL_IOSVC_TREE_FILE"

    # 2. Path diff tracking
    ioreg_changed="no"
    capture_ioreg_paths_file "$CURR_IOREG_PATHS_FILE" "$POLL_USB_DUMP_FILE" "$POLL_BTFW_DUMP_FILE" \
        "$POLL_WIFI_DUMP_FILE" "$POLL_IOBT_DUMP_FILE" "$POLL_PORT_DUMP_FILE" "$POLL_IOSVC_TREE_FILE"
    if [ -f "$PREV_IOREG_PATHS_FILE" ]; then
        if ! cmp -s "$PREV_IOREG_PATHS_FILE" "$CURR_IOREG_PATHS_FILE"; then
            ioreg_changed="YES"
            IOREG_CHANGE_COUNT=$((IOREG_CHANGE_COUNT + 1))
            {
                echo "=== [$now] IORegistry Path/Node Change #$IOREG_CHANGE_COUNT (Poll #$POLL_COUNT) ==="
                diff -u "$PREV_IOREG_PATHS_FILE" "$CURR_IOREG_PATHS_FILE" || true
                echo ""
            } >> "$IOREG_CHANGES"
        fi
    fi
    cp "$CURR_IOREG_PATHS_FILE" "$PREV_IOREG_PATHS_FILE"

    if [ "$POLL_COUNT" -eq 1 ] || [ "$ioreg_changed" = "YES" ] || [ "$VERBOSE_RAW" -eq 1 ]; then
        {
            echo "=== [$now] Poll #$POLL_COUNT (ioreg_changed=$ioreg_changed) ==="
            cat "$CURR_IOREG_PATHS_FILE"
            echo ""
        } >> "$IOREG_TIMELINE"
    fi

    # 3. USB BT device, dynamic XHCI port, IOBluetooth controller, connected devices
    usb_summary="$(extract_mtk_usb_summary_from_file "$POLL_USB_DUMP_FILE")"
    bt_usb_state="$(parse_mtk_bt_usb_state "$usb_summary" "$POLL_BTFW_DUMP_FILE")"
    port_pair="$(detect_mtk_usb_port "$usb_summary" "$POLL_IOSVC_TREE_FILE")"
    port_name="${port_pair%%|*}"
    port_num="${port_pair#*|}"
    port_status="$(extract_xhci_port_status "$POLL_PORT_DUMP_FILE" "$port_name" "$port_num")"
    iobt_summary="$(extract_iobt_summary "$POLL_IOBT_DUMP_FILE")"
    conn_devs="$(count_connected_bt_devices)"

    # 4. Daemon PID tracking (single ps call)
    ps_snap="$(/bin/ps -ax -o pid=,comm= 2>/dev/null || true)"
    btd_pid="$(printf '%s\n' "$ps_snap" | awk '{ n=split($2,a,"/"); if (a[n]=="bluetoothd") { print $1; exit } }')"
    bluetool_pid="$(printf '%s\n' "$ps_snap" | awk '{ n=split($2,a,"/"); if (a[n]=="BlueTool") { print $1; exit } }')"
    other_daemons="$(printf '%s\n' "$ps_snap" | awk '
        { n=split($2,a,"/"); b=a[n]; if (b=="sharingd"||b=="rapportd"||b=="wirelessproxd"||b=="bluetoothuserd") d[b]=$1 }
        END { printf "sharingd=%s rapportd=%s wirelessproxd=%s bluetoothuserd=%s", (d["sharingd"]?d["sharingd"]:"-"), (d["rapportd"]?d["rapportd"]:"-"), (d["wirelessproxd"]?d["wirelessproxd"]:"-"), (d["bluetoothuserd"]?d["bluetoothuserd"]:"-") }
    ')"

    btd_restart_note=""
    if [ -n "$PREV_BTD_PID" ] && [ -n "$btd_pid" ] && [ "$btd_pid" != "$PREV_BTD_PID" ]; then
        BTD_RESTART_COUNT=$((BTD_RESTART_COUNT + 1))
        btd_restart_note="bluetoothd_restarted:${PREV_BTD_PID}->${btd_pid}"
    elif [ -n "$PREV_BTD_PID" ] && [ -z "$btd_pid" ]; then
        btd_restart_note="bluetoothd_exited:${PREV_BTD_PID}->ABSENT"
    fi
    if [ -n "$btd_pid" ]; then
        PREV_BTD_PID="$btd_pid"
    fi

    # 5. Sleep/wake detection via kern.waketime or wall-clock jump
    waketime="$(get_waketime)"
    sleep_wake_note=""
    if [ -n "$PREV_WAKETIME" ] && [ -n "$waketime" ] && [ "$waketime" != "$PREV_WAKETIME" ]; then
        SLEEP_WAKE_COUNT=$((SLEEP_WAKE_COUNT + 1))
        sleep_wake_note="wake_detected($waketime)"
    elif [ "$PREV_POLL_EPOCH" -gt 0 ]; then
        elapsed=$((curr_epoch - PREV_POLL_EPOCH))
        if [ "$elapsed" -gt $((POLL_INTERVAL + 15)) ]; then
            SLEEP_WAKE_COUNT=$((SLEEP_WAKE_COUNT + 1))
            sleep_wake_note="clock_jump(${elapsed}s)"
        fi
    fi
    PREV_WAKETIME="$waketime"
    PREV_POLL_EPOCH="$curr_epoch"

    # 6. Incremental MtkBtFwLog & MtkBtPatcherLog deltas
    BTFWLOG_GREW=0
    BTPATCHLOG_GREW=0
    poll_mtkbt_logs "$now" "$POLL_BTFW_DUMP_FILE" "$POLL_PATCH_DUMP_FILE" "$POLL_USB_DUMP_FILE"

    # 7. Check for PKLG updates (lightweight find/stat)
    check_pklg_updates "$now"

    # Always write full poll record to raw/
    {
        echo "=== [$now] Poll #$POLL_COUNT ==="
        echo "daemons: bluetoothd=${btd_pid:-ABSENT} BlueTool=${bluetool_pid:-ABSENT} $other_daemons${btd_restart_note:+ [$btd_restart_note]}"
        echo "usb: $bt_usb_state"
        echo "xhci: $port_status"
        echo "iobt: $iobt_summary connected_devs=${conn_devs:-0}"
        echo "ioreg_changed=$ioreg_changed mtkbtfwlog_lines=$PREV_BTFWLOG_LINES mtkbtpatcherlog_lines=$PREV_BTPATCHLOG_LINES"
        if [ -n "$sleep_wake_note" ]; then
            echo "power_event: $sleep_wake_note"
        fi
        echo ""
    } >> "$BT_TIMELINE_RAW"

    # Compact transition-only events log in live/
    state_sig="${btd_pid:-ABSENT}|${bluetool_pid:-ABSENT}|${bt_usb_state}|${iobt_summary}|${conn_devs:-0}|${port_status}|${sleep_wake_note}"
    log_reason=""
    if [ "$POLL_COUNT" -eq 1 ]; then
        log_reason="initial"
    elif [ -n "$btd_restart_note" ]; then
        log_reason="$btd_restart_note"
    elif [ -n "$sleep_wake_note" ]; then
        log_reason="sleep_wake"
    elif [ "$state_sig" != "$PREV_STATE_SIG" ]; then
        log_reason="state_change"
    elif [ "$ioreg_changed" = "YES" ]; then
        log_reason="ioreg_change"
    elif [ "$BTFWLOG_GREW" -gt 0 ] || [ "$BTPATCHLOG_GREW" -gt 0 ]; then
        log_reason="btlog+fw${BTFWLOG_GREW}/patch${BTPATCHLOG_GREW}"
    elif [ $((POLL_COUNT % 12)) -eq 0 ]; then
        log_reason="heartbeat"
    fi

    if [ -n "$log_reason" ]; then
        EVENT_LOG_COUNT=$((EVENT_LOG_COUNT + 1))
        {
            echo "=== [$now] Poll #$POLL_COUNT ($log_reason) ==="
            echo "daemons: bluetoothd=${btd_pid:-ABSENT} BlueTool=${bluetool_pid:-ABSENT} $other_daemons${btd_restart_note:+ [$btd_restart_note]}"
            echo "usb: $bt_usb_state"
            echo "xhci: $port_status"
            echo "iobt: $iobt_summary connected_devs=${conn_devs:-0}"
            echo "ioreg_changed=$ioreg_changed mtkbtfwlog_lines=$PREV_BTFWLOG_LINES mtkbtpatcherlog_lines=$PREV_BTPATCHLOG_LINES"
            if [ -n "$sleep_wake_note" ]; then
                echo "power_event: $sleep_wake_note"
            fi
            echo ""
        } >> "$EVENTS_TIMELINE"
    fi
    PREV_STATE_SIG="$state_sig"

    # Compact live status line
    local short_usb
    short_usb="$(printf '%s' "$bt_usb_state" | sed 's/ port_num=.*$//')"
    log_console "[$short_now] #${POLL_COUNT} btd=${btd_pid:-ABSENT} ${short_usb} devs=${conn_devs:-0} ioreg_chg=${ioreg_changed} fwL=${PREV_BTFWLOG_LINES} patchL=${PREV_BTPATCHLOG_LINES}${btd_restart_note:+ !${btd_restart_note}}${sleep_wake_note:+ !${sleep_wake_note}}"
}

write_summary() {
    local end_iso end_epoch duration_s
    end_iso="$(ts_iso)"
    end_epoch="$(epoch_now)"
    duration_s=$((end_epoch - START_EPOCH))

    {
        echo "======================================================================"
        echo "AirportMtkWlan / MT7902 Bluetooth Live Monitor Summary (v${SCRIPT_VERSION})"
        echo "======================================================================"
        if [ -f "$DIGEST_FILE" ]; then
            echo "AGENT DIGEST:         $DIGEST_FILE  <-- READ THIS FIRST"
        fi
        if [ -f "$BT_STACK_EVENTS" ]; then
            echo "BT STACK EVENTS:      $BT_STACK_EVENTS"
        fi
        if [ -f "$HCI_WIRE_EVENTS" ]; then
            echo "HCI WIRE EVENTS:      $HCI_WIRE_EVENTS"
        fi
        echo "Output Directory:     $OUT_DIR"
        echo "Started:              $START_ISO"
        echo "Finished:             $end_iso"
        echo "Duration:             ${duration_s}s"
        echo "Polls Completed:      $POLL_COUNT (interval ${POLL_INTERVAL}s; $EVENT_LOG_COUNT transition/heartbeat entries)"
        echo "bluetoothd Restarts:  $BTD_RESTART_COUNT"
        echo "Sleep/Wake Events:    $SLEEP_WAKE_COUNT"
        echo "IORegistry Diffs:     $IOREG_CHANGE_COUNT transition(s) detected during run"
        echo "MtkBtFwLog Lines:     $PREV_BTFWLOG_LINES (final ring buffer line count)"
        echo "MtkBtPatcherLog Lines:$PREV_BTPATCHLOG_LINES (final ring buffer line count)"
        echo "PKLG Updates Seen:    $PKLG_NEW_COUNT (watch_pklg=$WATCH_PKLG)"
        echo ""
        echo "=== Startup vs Finish Telemetry/BT Property Diff ==="
        if [ -s "$OUT_DIR/99-finish/ioreg-properties-startup-vs-finish.diff" ]; then
            head -n 60 "$OUT_DIR/99-finish/ioreg-properties-startup-vs-finish.diff"
        else
            echo "(no differences in tracked BT/USB/XHCI properties)"
        fi
        echo ""
        echo "=== Startup vs Finish IORegistry Path Diff Summary ==="
        if [ -s "$OUT_DIR/99-finish/ioreg-paths-startup-vs-finish.diff" ]; then
            head -n 60 "$OUT_DIR/99-finish/ioreg-paths-startup-vs-finish.diff"
        else
            echo "(no differences between startup and finish IORegistry paths)"
        fi
        echo ""
        echo "=== Saved Files ==="
        (cd "$OUT_DIR" && find . -type f -not -path './raw/.state/*' | sort | while IFS= read -r f; do
            local sz lc
            sz="$(wc -c < "$f" | tr -d ' ')"
            lc="$(wc -l < "$f" | tr -d ' ')"
            printf '  %-48s %7s lines %10s bytes\n' "$f" "$lc" "$sz"
        done)
    } > "$OUT_DIR/SUMMARY.txt"
}

generate_digest_if_enabled() {
    if [ "$ENABLE_DIGEST" -eq 0 ]; then
        return 0
    fi
    if [ ! -f "$SUMMARIZER_SCRIPT" ]; then
        log_console "[$(ts_short)] Note: summarizer not found at $SUMMARIZER_SCRIPT (skipping DIGEST.md)"
        return 0
    fi
    local py=""
    for cand in /usr/bin/python3 /opt/homebrew/bin/python3 /usr/local/bin/python3 python3; do
        if command -v "$cand" >/dev/null 2>&1; then
            py="$cand"
            break
        fi
    done
    if [ -z "$py" ]; then
        log_console "[$(ts_short)] Note: python3 not found (skipping DIGEST.md)"
        return 0
    fi
    "$py" -B "$SUMMARIZER_SCRIPT" "$OUT_DIR" --write-events >> "$CONSOLE_LOG" 2>&1 || \
        log_console "[$(ts_short)] Warning: digest generation returned non-zero (raw capture intact)"
}

finalize_and_exit() {
    if [ "$FINALIZED" -eq 1 ]; then
        return 0
    fi
    FINALIZED=1

    echo ""
    log_console "[$(ts_short)] Stop requested — stopping background streams and capturing final BT snapshot..."

    if [ -n "$SLEEP_PID" ]; then
        kill -TERM "$SLEEP_PID" 2>/dev/null || true
    fi
    if [ -n "$BT_LOG_STREAM_PID" ]; then
        kill -TERM "$BT_LOG_STREAM_PID" 2>/dev/null || true
        wait "$BT_LOG_STREAM_PID" 2>/dev/null || true
    fi
    if [ -n "$HCI_LOG_STREAM_PID" ]; then
        kill -TERM "$HCI_LOG_STREAM_PID" 2>/dev/null || true
        wait "$HCI_LOG_STREAM_PID" 2>/dev/null || true
    fi

    # Final atomic snapshots
    local f_usb f_btfw f_wifi f_iobt f_port f_patch f_iosvc start_norm finish_norm
    f_usb="$STATE_DIR/state-ioreg-usb-finish.txt"
    f_btfw="$STATE_DIR/state-ioreg-btfw-finish.txt"
    f_wifi="$STATE_DIR/state-ioreg-wifi-finish.txt"
    f_iobt="$STATE_DIR/state-ioreg-iobt-finish.txt"
    f_port="$STATE_DIR/state-ioreg-usbport-finish.txt"
    f_patch="$STATE_DIR/state-ioreg-patch-finish.txt"
    f_iosvc="$STATE_DIR/state-ioreg-ioservice-tree-finish.txt"
    capture_bt_ioreg_dumps "$f_usb" "$f_btfw" "$f_wifi" "$f_iobt" "$f_port" "$f_patch"
    /usr/sbin/ioreg -p IOService -w0 2>/dev/null > "$f_iosvc"

    capture_system_info "$OUT_DIR/99-finish/system-finish.txt"
    capture_bt_stack_snapshot "$OUT_DIR/99-finish/bt-stack.txt" "$OUT_DIR/raw/99-finish-spbluetooth-full.txt"
    capture_ioreg_paths_file "$OUT_DIR/99-finish/ioreg-paths.txt" "$f_usb" "$f_btfw" "$f_wifi" "$f_iobt" "$f_port" "$f_iosvc"
    capture_ioreg_properties_file "$OUT_DIR/99-finish/ioreg-properties.txt" "$f_usb" "$f_btfw" "$f_wifi" "$f_iobt" "$f_port" "$f_iosvc"
    extract_ioreg_log_prop_from_file "MtkBtFwLog" "$f_usb" > "$OUT_DIR/99-finish/mtkbtfwlog.txt"
    if [ ! -s "$OUT_DIR/99-finish/mtkbtfwlog.txt" ]; then
        extract_ioreg_log_prop_from_file "MtkBtFwLog" "$f_btfw" > "$OUT_DIR/99-finish/mtkbtfwlog.txt"
    fi
    extract_ioreg_log_prop_from_file "MtkBtPatcherLog" "$f_patch" > "$OUT_DIR/99-finish/mtkbtpatcherlog.txt"
    extract_airport_mtkbt_props "$f_wifi" > "$OUT_DIR/99-finish/airportitlwm-mtkbt.txt"

    local f_usb_sum f_port_pair
    f_usb_sum="$(extract_mtk_usb_summary_from_file "$f_usb")"
    f_port_pair="$(detect_mtk_usb_port "$f_usb_sum" "$f_iosvc")"
    extract_xhci_port_status "$f_port" "${f_port_pair%%|*}" "${f_port_pair#*|}" > "$OUT_DIR/99-finish/xhci-port.txt"

    diff -u "$OUT_DIR/00-startup/ioreg-paths.txt" "$OUT_DIR/99-finish/ioreg-paths.txt" \
        > "$OUT_DIR/99-finish/ioreg-paths-startup-vs-finish.diff" || true

    start_norm="$STATE_DIR/state-props-start-norm.txt"
    finish_norm="$STATE_DIR/state-props-finish-norm.txt"
    extract_normalized_properties "$OUT_DIR/00-startup/ioreg-properties.txt" > "$start_norm"
    extract_normalized_properties "$OUT_DIR/99-finish/ioreg-properties.txt" > "$finish_norm"
    diff -u "$start_norm" "$finish_norm" \
        > "$OUT_DIR/99-finish/ioreg-properties-startup-vs-finish.diff" || true

    archive_pklg_files
    generate_digest_if_enabled
    write_summary

    echo ""
    cat "$OUT_DIR/SUMMARY.txt"
    echo ""
    echo "Session saved to: $OUT_DIR"
    if [ -f "$DIGEST_FILE" ]; then
        echo "Agent digest:     $DIGEST_FILE"
    fi
    exit 0
}

on_signal() {
    STOP_REQUESTED=1
    if [ -n "$SLEEP_PID" ]; then
        kill "$SLEEP_PID" 2>/dev/null || true
    fi
}

trap 'on_signal' INT TERM

# --- Startup Banner & Initial Snapshots ---
log_console "======================================================================"
log_console "MT7902 / MT792x Bluetooth Continuous Live Monitor v${SCRIPT_VERSION}"
log_console "Started:       $START_ISO"
log_console "Session Dir:   $OUT_DIR"
log_console "Poll Interval: ${POLL_INTERVAL}s | StackStream=${ENABLE_LOG_STREAM} | HciStream=${ENABLE_HCI_STREAM} | WatchPklg=${WATCH_PKLG}"
log_console "Tip: For full raw HCI hex payloads alongside this live capture, install"
log_console "     Apple's Bluetooth HCI PacketLogger profile (+ --watch-pklg) or"
log_console "     boot with -mtkbtextscan (logs DIAG op=0x... in MtkBtPatcherLog)."
log_console "Press Ctrl-C at any time to finish and generate DIGEST.md + SUMMARY.txt."
log_console "======================================================================"

log_console "[$(ts_short)] Capturing startup snapshots (system, BT stack, ioreg, MtkBtFwLog, MtkBtPatcherLog, XHCI, HCI caps)..."

scan_pklg_files > "$PKLG_BASELINE_FILE"
cp "$PKLG_BASELINE_FILE" "$PKLG_SEEN_FILE"

S_USB="$STATE_DIR/state-ioreg-usb-startup.txt"
S_BTFW="$STATE_DIR/state-ioreg-btfw-startup.txt"
S_WIFI="$STATE_DIR/state-ioreg-wifi-startup.txt"
S_IOBT="$STATE_DIR/state-ioreg-iobt-startup.txt"
S_PORT="$STATE_DIR/state-ioreg-usbport-startup.txt"
S_PATCH="$STATE_DIR/state-ioreg-patch-startup.txt"
S_IOSVC="$STATE_DIR/state-ioreg-ioservice-tree-startup.txt"
capture_bt_ioreg_dumps "$S_USB" "$S_BTFW" "$S_WIFI" "$S_IOBT" "$S_PORT" "$S_PATCH"
/usr/sbin/ioreg -p IOService -w0 2>/dev/null > "$S_IOSVC"

capture_system_info "$OUT_DIR/00-startup/system-boot.txt"
capture_bt_stack_snapshot "$OUT_DIR/00-startup/bt-stack.txt" "$OUT_DIR/raw/00-startup-spbluetooth-full.txt"
capture_ioreg_paths_file "$OUT_DIR/00-startup/ioreg-paths.txt" "$S_USB" "$S_BTFW" "$S_WIFI" "$S_IOBT" "$S_PORT" "$S_IOSVC"
capture_ioreg_properties_file "$OUT_DIR/00-startup/ioreg-properties.txt" "$S_USB" "$S_BTFW" "$S_WIFI" "$S_IOBT" "$S_PORT" "$S_IOSVC"
extract_ioreg_log_prop_from_file "MtkBtFwLog" "$S_USB" > "$OUT_DIR/00-startup/mtkbtfwlog.txt"
if [ ! -s "$OUT_DIR/00-startup/mtkbtfwlog.txt" ]; then
    extract_ioreg_log_prop_from_file "MtkBtFwLog" "$S_BTFW" > "$OUT_DIR/00-startup/mtkbtfwlog.txt"
fi
extract_ioreg_log_prop_from_file "MtkBtPatcherLog" "$S_PATCH" > "$OUT_DIR/00-startup/mtkbtpatcherlog.txt"
extract_airport_mtkbt_props "$S_WIFI" > "$OUT_DIR/00-startup/airportitlwm-mtkbt.txt"

S_USB_SUM="$(extract_mtk_usb_summary_from_file "$S_USB")"
S_PORT_PAIR="$(detect_mtk_usb_port "$S_USB_SUM" "$S_IOSVC")"
extract_xhci_port_status "$S_PORT" "${S_PORT_PAIR%%|*}" "${S_PORT_PAIR#*|}" > "$OUT_DIR/00-startup/xhci-port.txt"
capture_hci_capabilities "$OUT_DIR/00-startup/hci-capture-capabilities.txt"

# Seed delta tracking from startup so deltas never duplicate 00-startup
cp "$OUT_DIR/00-startup/ioreg-paths.txt" "$PREV_IOREG_PATHS_FILE"
PREV_BTFWLOG_LINES="$(wc -l < "$OUT_DIR/00-startup/mtkbtfwlog.txt" | tr -d ' ')"
if [ "$PREV_BTFWLOG_LINES" -gt 0 ]; then
    PREV_BTFWLOG_LAST="$(mtklog_last_nonempty_line "$OUT_DIR/00-startup/mtkbtfwlog.txt")"
fi
PREV_BTPATCHLOG_LINES="$(wc -l < "$OUT_DIR/00-startup/mtkbtpatcherlog.txt" | tr -d ' ')"
if [ "$PREV_BTPATCHLOG_LINES" -gt 0 ]; then
    PREV_BTPATCHLOG_LAST="$(mtklog_last_nonempty_line "$OUT_DIR/00-startup/mtkbtpatcherlog.txt")"
fi
PREV_WAKETIME="$(get_waketime)"
PREV_POLL_EPOCH="$(epoch_now)"

# Initialize empty delta files with clear headers
: > "$BTFWLOG_DELTA"
: > "$BTPATCHLOG_DELTA"

start_bt_stack_stream
start_hci_wire_stream

log_console "[$(ts_short)] Background streams running (bt_stack pid=${BT_LOG_STREAM_PID:-off}, hci_wire pid=${HCI_LOG_STREAM_PID:-off})."
log_console ""

# Main loop: continues indefinitely until user sends Ctrl-C (SIGINT) or SIGTERM
while [ "$STOP_REQUESTED" -eq 0 ]; do
    run_poll_cycle
    if [ "$STOP_REQUESTED" -ne 0 ]; then
        break
    fi
    sleep "$POLL_INTERVAL" &
    SLEEP_PID=$!
    wait "$SLEEP_PID" 2>/dev/null || true
    SLEEP_PID=""
done

finalize_and_exit
