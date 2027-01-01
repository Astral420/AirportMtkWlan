#!/usr/bin/env bash
# AirportMtkWlan / SimpleMtkWlan Continuous Live Monitor (MT7902 & MT792x)
#
# Two-tier capture architecture (compact agent-first digest + preserved raw archive):
#   - Primary compact files (DIGEST.md, SUMMARY.txt, 00-startup/, 99-finish/, live/):
#       * DIGEST.md: auto-generated compact triage report (read this first!)
#       * Scoped, deduplicated IORegistry paths & shallow (-d 1) driver properties
#       * Startup vs finish diffs for both IORegistry paths and telemetry properties
#       * State-transition events timeline (live/events-timeline.log)
#       * Strictly incremental post-startup MtkDebugLog deltas (live/mtkdebuglog-delta.log)
#       * Filtered, repeat-squashed kernel/Wi-Fi events (live/kernel-wifi-events.log)
#   - Raw archive (raw/):
#       * Full unified log stream (raw/kernel-wifi-stream.raw.log)
#       * Per-second ping log (raw/ping-<target>.log)
#       * Full per-poll timeline (raw/wifi-driver-timeline.raw.log)
#       * Full network snapshots (ifconfig -a, netstat -rn, scutil --nwi, SPAirPortDataType)
#       * IORegistry path timeline on change (or every poll with --verbose-raw)
#
# Runs indefinitely until you stop it (Ctrl-C / SIGINT or SIGTERM).
# Never deletes or overwrites existing session files.

set -u
umask 022

PATH="/usr/bin:/bin:/usr/sbin:/sbin"
export PATH

SCRIPT_VERSION="2.0.0"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd -P)"
SUMMARIZER_SCRIPT="$SCRIPT_DIR/mt7902-summarize-capture.py"

PING_TARGET="1.1.1.1"
PING_INTERVAL="1"
POLL_INTERVAL="5"
OUT_DIR=""
EXPLICIT_IFACE=""
BIND_WIFI=0
ENABLE_LOG_STREAM=1
VERBOSE_RAW=0
ENABLE_DIGEST=1

usage() {
    cat <<'EOF'
Usage: mt7902-live-monitor.sh [options]

Continuously logs IORegistry paths, ping to 1.1.1.1, Wi-Fi state, MtkDebugLog,
and kernel/Wi-Fi daemon streams until you press Ctrl-C, then generates a compact
DIGEST.md while preserving all raw logs under raw/.

Options:
  --out <dir>              Fresh output directory (default: ~/Desktop/mt7902-monitor-<timestamp>)
  --target <host>          Ping target host/IP (default: 1.1.1.1)
  --ping-interval <sec>    Seconds between pings (default: 1)
  --poll-interval <sec>    Seconds between ioreg/Wi-Fi/driver polls (default: 5)
  --iface <enX>            Explicit Wi-Fi interface (default: auto-detect dynamically)
  --bind-wifi              Bind ping source address (-S) to Wi-Fi interface IPv4 when present
  --no-log-stream          Disable background `/usr/bin/log stream` capture
  --verbose-raw            Also dump full ioreg-paths on every unchanged poll into raw/
  --no-digest              Skip automatic DIGEST.md / kernel-wifi-events.log generation on exit
  -h, --help               Show this help message
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --out)
            [ "$#" -ge 2 ] || { echo "ERROR: --out requires a directory path" >&2; exit 2; }
            OUT_DIR="$2"; shift 2 ;;
        --target)
            [ "$#" -ge 2 ] || { echo "ERROR: --target requires a host/IP" >&2; exit 2; }
            PING_TARGET="$2"; shift 2 ;;
        --ping-interval)
            [ "$#" -ge 2 ] || { echo "ERROR: --ping-interval requires a number" >&2; exit 2; }
            PING_INTERVAL="$2"; shift 2 ;;
        --poll-interval)
            [ "$#" -ge 2 ] || { echo "ERROR: --poll-interval requires a number" >&2; exit 2; }
            POLL_INTERVAL="$2"; shift 2 ;;
        --iface)
            [ "$#" -ge 2 ] || { echo "ERROR: --iface requires an interface name" >&2; exit 2; }
            EXPLICIT_IFACE="$2"; shift 2 ;;
        --bind-wifi)
            BIND_WIFI=1; shift ;;
        --no-log-stream)
            ENABLE_LOG_STREAM=0; shift ;;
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

# Validate numeric intervals (positive integers or decimals for ping)
case "$POLL_INTERVAL" in
    ''|*[!0-9]*|0) echo "ERROR: --poll-interval must be a positive integer" >&2; exit 2 ;;
esac
case "$PING_INTERVAL" in
    ''|*[!0-9.]*) echo "ERROR: --ping-interval must be numeric" >&2; exit 2 ;;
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
    printf '%s/mt7902-monitor-%s' "$base_dir" "$stamp"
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
MTKLOG_DELTA="$OUT_DIR/live/mtkdebuglog-delta.log"
KERNEL_EVENTS="$OUT_DIR/live/kernel-wifi-events.log"
DIGEST_FILE="$OUT_DIR/DIGEST.md"

# Preserved raw outputs
PING_LOG="$OUT_DIR/raw/ping-${PING_TARGET}.log"
IOREG_TIMELINE="$OUT_DIR/raw/ioreg-paths-timeline.log"
WIFI_TIMELINE_RAW="$OUT_DIR/raw/wifi-driver-timeline.raw.log"
KERNEL_STREAM_RAW="$OUT_DIR/raw/kernel-wifi-stream.raw.log"

# Internal state files (kept out of primary live/ directory)
PING_EXEC_PID_FILE="$STATE_DIR/state-ping-exec.pid"
PREV_IOREG_PATHS_FILE="$STATE_DIR/state-ioreg-paths-prev.txt"
CURR_IOREG_PATHS_FILE="$STATE_DIR/state-ioreg-paths-curr.txt"
POLL_PCI_DUMP_FILE="$STATE_DIR/state-ioreg-pci-poll.txt"
CURR_MTKLOG_FILE="$STATE_DIR/state-mtkdebuglog-curr.txt"

STOP_REQUESTED=0
FINALIZED=0
PING_PID=""
LOG_STREAM_PID=""
SLEEP_PID=""

# Counters & state (Bash 3.2 safe globals)
POLL_COUNT=0
EVENT_LOG_COUNT=0
IOREG_CHANGE_COUNT=0
PREV_MTKLOG_LINES=0
PREV_MTKLOG_LAST=""
PREV_IFACE=""
PREV_NET_IBYTES=""
PREV_NET_OBYTES=""
PREV_NET_IPKTS=""
PREV_NET_OPKTS=""
PREV_NET_IERRS=""
PREV_NET_OERRS=""
PREV_STATE_SIG=""

log_console() {
    local line
    line="$*"
    printf '%s\n' "$line" | tee -a "$CONSOLE_LOG"
}

# Detect Wi-Fi BSD interface dynamically (never blindly assumes en1)
detect_wifi_iface() {
    if [ -n "$EXPLICIT_IFACE" ]; then
        printf '%s' "$EXPLICIT_IFACE"
        return 0
    fi
    local iface=""
    # 1. Look up Wi-Fi / AirPort hardware port via networksetup
    iface="$(/usr/sbin/networksetup -listallhardwareports 2>/dev/null | awk '
        /Hardware Port: (Wi-Fi|AirPort)/ { found=1; next }
        found && /Device: / { print $2; exit }
        found && /^$/ { found=0 }
    ')"
    # 2. Fallback: look for BSD Name under AirportItlwm / SimpleMtkWlan / IO80211Interface in ioreg
    if [ -z "$iface" ]; then
        iface="$(/usr/sbin/ioreg -r -c AirportItlwm -l -w0 2>/dev/null | awk -F'"' '/"BSD Name" = / { print $4; exit }')"
    fi
    if [ -z "$iface" ]; then
        iface="$(/usr/sbin/ioreg -r -c SimpleMtkWlan -l -w0 2>/dev/null | awk -F'"' '/"BSD Name" = / { print $4; exit }')"
    fi
    if [ -z "$iface" ]; then
        iface="$(/usr/sbin/ioreg -r -c IO80211Interface -l -w0 2>/dev/null | awk -F'"' '/"BSD Name" = / { print $4; exit }')"
    fi
    printf '%s' "$iface"
}

get_iface_ipv4() {
    local iface="$1"
    [ -n "$iface" ] || return 0
    /sbin/ifconfig "$iface" 2>/dev/null | awk '/^[[:space:]]*inet / { print $2; exit }'
}

# Capture a single atomic IOPCIDevice dump to reuse across summary, health, and MtkDebugLog parsers
capture_pci_ioreg_dump() {
    local outfile="$1"
    /usr/sbin/ioreg -p IOService -r -c IOPCIDevice -l -w0 2>/dev/null > "$outfile"
}

# Extract full hierarchical IORegistry paths scoped to MediaTek / Wi-Fi / 80211 / driver nodes
# (avoids unrelated PCIe/Ethernet/USB/GPU bloat).
extract_ioreg_paths() {
    local plane="$1"
    local wifi_iface="${2:-}"
    /usr/sbin/ioreg -p "$plane" -w0 2>/dev/null | awk -v wiface="$wifi_iface" '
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
        stack[depth] = node
        path = ""
        for (i = 0; i <= depth; i++) {
            if (stack[i] != "") {
                path = path "/" stack[i]
            }
        }
        for (i = depth + 1; i <= maxd; i++) {
            stack[i] = ""
        }
        if (depth > maxd) maxd = depth

        low = tolower(path " " cls)
        is_match = (low ~ /(airport|simplemtk|mtk|itlwm|80211|wlan|arpt|wifi|pci14c3|7902|7922|7921|7961|0608|0616|awdl|llw0)/)
        if (!is_match && wiface != "" && node == wiface) {
            is_match = 1
        }
        if (is_match) {
            if (depth > 0 && parent_printed[depth - 1] != stack[depth - 1]) {
                ppath = ""
                for (i = 0; i < depth; i++) {
                    if (stack[i] != "") ppath = ppath "/" stack[i]
                }
                if (ppath != "" && !(ppath in seen)) {
                    seen[ppath] = 1
                    printf "%s  [parent:%s]\n", ppath, cls_stack[depth - 1]
                }
            }
            seen[path] = 1
            if (cls != "")
                printf "%s  [%s]\n", path, cls
            else
                printf "%s\n", path
        }
        cls_stack[depth] = cls
    }'
}

# Extract MediaTek PCI (vendor-id 14c3) summary from an already-captured IOPCIDevice dump
extract_mediatek_pci_summary_from_file() {
    local src="$1"
    awk '
    /^\+-o / || / \+-o / {
        if (in_mtk && hdr != "") {
            printf "NODE: %s\n%s\n", hdr, props
        }
        in_mtk = 0
        hdr = $0
        props = ""
        next
    }
    /"vendor-id" = <c3140000>/ {
        in_mtk = 1
    }
    /"(vendor-id|device-id|subsystem-vendor-id|subsystem-id|revision-id|IOName|pcidebug|compatible|IOClass|CFBundleIdentifier|CFBundleVersion|BSD Name|IOMACAddress|IOLinkStatus|MTKWiFi|MTKSysPM|MTKSleep|MTKWake|MtkAwdl|MtkThroughput)"/ {
        props = props "  " $0 "\n"
    }
    END {
        if (in_mtk && hdr != "") {
            printf "NODE: %s\n%s\n", hdr, props
        }
    }' "$src"
}

extract_mtk_health_from_file() {
    local src="$1"
    grep -E '"(MTKWiFi(DMAStalls|FullResets|SEREvents|RxDeafResets|MCUTimeouts|LastMCUCmd|Country|FFFirstErrPhase|FFLastPhase|RxNormalMCUPackets)|MTKSysPM(Suspends|Resumes|Failures|Suspended))" =' "$src" 2>/dev/null \
        | sed 's/^[[:space:]|]*//' \
        | tr '\n' ' ' \
        | tr -s ' '
}

extract_mtkdebuglog_from_file() {
    local src="$1"
    awk '
        /"MtkDebugLog" = "/ {
            f = 1
            sub(/^.*"MtkDebugLog" = "/, "")
            if (sub(/"$/, "")) {
                if ($0 != "") print
                exit
            }
            print
            next
        }
        f {
            if (/^[| ]*(\+-o |\}|"[A-Za-z0-9_.-]+" = )/) exit
            if (sub(/"$/, "")) {
                if ($0 != "") print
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

# Capture normalized IORegistry paths snapshot to a target file using a pre-captured PCI dump
capture_ioreg_paths_file() {
    local outfile="$1"
    local pci_dump="$2"
    local wifi_iface="${3:-}"
    {
        echo "# === MediaTek PCI (14c3) Nodes ==="
        extract_mediatek_pci_summary_from_file "$pci_dump"
        echo ""
        echo "# === IOService Paths (MediaTek / Wi-Fi / 80211 / Driver) ==="
        extract_ioreg_paths "IOService" "$wifi_iface"
        echo ""
        echo "# === IODeviceTree Paths (MediaTek / Wi-Fi / 80211) ==="
        extract_ioreg_paths "IODeviceTree" "$wifi_iface"
    } > "$outfile"
}

# Capture deduplicated shallow (-d 1) IORegistry properties for MediaTek PCI & driver classes
# (eliminates 4-6x recursive duplication and CCPipe/CCLogStream noise).
capture_ioreg_properties_file() {
    local outfile="$1"
    local pci_dump="$2"
    {
        echo "=== Timestamp: $(ts_iso) ==="
        echo ""
        echo "=== MediaTek PCI (14c3) Telemetry & Identity Properties ==="
        extract_mediatek_pci_summary_from_file "$pci_dump"
        echo ""
        echo "=== Driver & IO80211 Objects (shallow -d 1, deduplicated by object id, MtkDebugLog omitted) ==="
        for cls in AirportItlwm SimpleMtkWlan AirportItlwmSkywalkInterface AirportItlwmEthernetInterface MtkAWDLInterface IOPCIEDeviceWrapper IO80211AWDLPeerManager IO80211Controller IO80211InfraInterface IO80211Interface; do
            /usr/sbin/ioreg -r -c "$cls" -d 1 -l -w0 2>/dev/null
        done | awk '
            /\+-o / {
                id = ""
                if (match($0, /id 0x[0-9a-fA-F]+/)) {
                    id = substr($0, RSTART, RLENGTH)
                }
                if (id != "" && (id in seen)) {
                    skip = 1
                } else {
                    if (id != "") seen[id] = 1
                    skip = 0
                }
                in_dbg = 0
            }
            skip { next }
            /"MtkDebugLog" = "/ {
                in_dbg = 1
                if (/"MtkDebugLog" = "([^"\\]|\\.)*"$/) in_dbg = 0
                next
            }
            in_dbg {
                if (/^[| ]*(\+-o |\}|"[A-Za-z0-9_.-]+" = )/) {
                    in_dbg = 0
                } else {
                    if (/^[[:space:]]*"$/) in_dbg = 0
                    next
                }
            }
            { print }
        '
    } > "$outfile"
}

# Extract normalized sorted telemetry/driver key=value pairs for clean startup-vs-finish diffing
extract_normalized_properties() {
    local props_file="$1"
    awk '
        /"(MTKWiFi|MTKSysPM|MTKSleep|MTKWake|MtkAwdl|MtkThroughput|IO80211|IOMACAddress|IOLinkStatus|BSD Name|CFBundleVersion)"/ {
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
        echo "Uptime: $(uptime 2>/dev/null || true)"
        echo "Boot args: $(nvram boot-args 2>/dev/null || echo '(unreadable or unset)')"
        echo ""
        echo "=== Loaded Wi-Fi / MTK / PCI Kexts (kmutil showloaded) ==="
        /usr/bin/kmutil showloaded --list-only 2>&1 | grep -iE 'mtk|airport|itlwm|80211|skywalk|lilu|pci|vtd' || echo "(none or unavailable)"
        echo ""
        echo "=== IOClass Counts ==="
        for cls in SimpleMtkWlan AirportItlwm MtkAWDLInterface AirportItlwmSkywalkInterface AirportItlwmEthernetInterface IOPCIEDeviceWrapper IO80211Controller IO80211InfraInterface IO80211Interface Apple80211; do
            printf '%-34s %s\n' "$cls" "$(/usr/sbin/ioclasscount "$cls" 2>/dev/null || echo '?')"
        done
    } > "$outfile"
}

# Split network info into a compact Wi-Fi-focused summary + full raw host dump
capture_network_wifi_info() {
    local compact_out="$1"
    local raw_out="$2"
    local iface sp_tmp nearby_cnt
    iface="$(detect_wifi_iface)"

    # Compact primary file: Wi-Fi interface + route + wdutil only
    {
        echo "=== Timestamp: $(ts_iso) ==="
        echo "Detected Wi-Fi Interface: ${iface:-<NONE>}"
        echo ""
        echo "=== networksetup -listallhardwareports ==="
        /usr/sbin/networksetup -listallhardwareports 2>&1 || true
        echo ""
        if [ -n "$iface" ]; then
            echo "=== networksetup Wi-Fi state ($iface) ==="
            /usr/sbin/networksetup -getairportpower "$iface" 2>&1 || true
            /usr/sbin/networksetup -getairportnetwork "$iface" 2>&1 || true
            echo ""
            echo "=== ipconfig getsummary $iface ==="
            /usr/sbin/ipconfig getsummary "$iface" 2>&1 || true
            echo ""
            echo "=== ifconfig $iface ==="
            /sbin/ifconfig "$iface" 2>&1 || true
            echo ""
            echo "=== netstat -I $iface -b ==="
            /usr/sbin/netstat -I "$iface" -b 2>&1 || true
            echo ""
        fi
        echo "=== route -n get $PING_TARGET ==="
        /sbin/route -n get "$PING_TARGET" 2>&1 || true
        echo ""
        echo "=== wdutil info ==="
        if [ "$(id -u)" -eq 0 ] && command -v /usr/bin/wdutil >/dev/null 2>&1; then
            /usr/bin/wdutil info 2>&1 || true
        else
            echo "(skipped: wdutil info requires root; run with sudo if you want wdutil output)"
        fi
    } > "$compact_out"

    # Full raw host network dump preserved under raw/
    {
        echo "=== Timestamp: $(ts_iso) ==="
        echo "Detected Wi-Fi Interface: ${iface:-<NONE>}"
        echo ""
        echo "=== ifconfig -a ==="
        /sbin/ifconfig -a 2>&1 || true
        echo ""
        echo "=== netstat -rn ==="
        /usr/sbin/netstat -rn 2>&1 || true
        echo ""
        echo "=== scutil --nwi ==="
        /usr/sbin/scutil --nwi 2>&1 || true
        echo ""
        echo "=== system_profiler SPAirPortDataType ==="
        /usr/sbin/system_profiler SPAirPortDataType 2>&1 || true
    } > "$raw_out"

    nearby_cnt="$(awk '/Other Local Wi-Fi Networks:/ { f=1; next } f && /PHY Mode:/ { c++ } END { print c + 0 }' "$raw_out" 2>/dev/null || echo 0)"
    printf '\n=== SPAirPortDataType Nearby Networks Count ===\nnearby_networks=%s (full output in %s)\n' \
        "$nearby_cnt" "${raw_out#$OUT_DIR/}" >> "$compact_out"
}

# Capture strictly incremental post-startup MtkDebugLog lines without duplicating 00-startup
poll_mtkdebuglog() {
    local now="$1"
    local pci_dump="$2"
    local total_lines new_count last_line prev_at_pos anchored_out
    MTKLOG_GREW=0

    extract_mtkdebuglog_from_file "$pci_dump" > "$CURR_MTKLOG_FILE"
    total_lines="$(wc -l < "$CURR_MTKLOG_FILE" | tr -d ' ')"

    if [ "$total_lines" -eq 0 ]; then
        return 0
    fi

    last_line="$(mtklog_last_nonempty_line "$CURR_MTKLOG_FILE")"

    if [ "$PREV_MTKLOG_LINES" -eq 0 ]; then
        # Only happens if startup had 0 lines and MtkDebugLog appeared later
        MTKLOG_GREW="$total_lines"
        {
            echo "=== [$now] +$total_lines new MtkDebugLog lines (appeared after startup) ==="
            cat "$CURR_MTKLOG_FILE"
            echo ""
        } >> "$MTKLOG_DELTA"
    elif [ "$total_lines" -gt "$PREV_MTKLOG_LINES" ] && [ -n "$PREV_MTKLOG_LAST" ]; then
        # Fast path when no ring wrap occurred: previous anchor still sits at PREV_MTKLOG_LINES
        prev_at_pos="$(sed -n "${PREV_MTKLOG_LINES}p" "$CURR_MTKLOG_FILE")"
        if [ "$prev_at_pos" = "$PREV_MTKLOG_LAST" ]; then
            new_count=$((total_lines - PREV_MTKLOG_LINES))
            MTKLOG_GREW="$new_count"
            {
                echo "=== [$now] +$new_count new MtkDebugLog lines (total $total_lines) ==="
                tail -n "$new_count" "$CURR_MTKLOG_FILE"
                echo ""
            } >> "$MTKLOG_DELTA"
        else
            # Ring wrapped and grew past PREV_MTKLOG_LINES within a single poll
            anchored_out="$(ANCHOR="$PREV_MTKLOG_LAST" awk '
                BEGIN { anchor = ENVIRON["ANCHOR"]; idx = 0 }
                { lines[NR] = $0; if ($0 == anchor) idx = NR }
                END {
                    if (idx > 0 && idx < NR) {
                        for (i = idx + 1; i <= NR; i++) print lines[i]
                    }
                }
            ' "$CURR_MTKLOG_FILE")"
            if [ -n "$anchored_out" ]; then
                MTKLOG_GREW="$(printf '%s\n' "$anchored_out" | wc -l | tr -d ' ')"
                {
                    echo "=== [$now] +$MTKLOG_GREW new MtkDebugLog lines after ring wrap (total $total_lines) ==="
                    printf '%s\n' "$anchored_out"
                    echo ""
                } >> "$MTKLOG_DELTA"
            else
                MTKLOG_GREW="$total_lines"
                {
                    echo "=== [$now] MtkDebugLog ring wrapped beyond anchor (full $total_lines lines) ==="
                    cat "$CURR_MTKLOG_FILE"
                    echo ""
                } >> "$MTKLOG_DELTA"
            fi
        fi
    elif [ "$total_lines" -gt "$PREV_MTKLOG_LINES" ]; then
        new_count=$((total_lines - PREV_MTKLOG_LINES))
        MTKLOG_GREW="$new_count"
        {
            echo "=== [$now] +$new_count new MtkDebugLog lines (total $total_lines) ==="
            tail -n "$new_count" "$CURR_MTKLOG_FILE"
            echo ""
        } >> "$MTKLOG_DELTA"
    elif [ -n "$last_line" ] && [ "$last_line" != "$PREV_MTKLOG_LAST" ]; then
        # Ring buffer wrapped or reset: anchor on last seen non-empty line to avoid duplicating unchanged tail
        anchored_out="$(ANCHOR="$PREV_MTKLOG_LAST" awk '
            BEGIN { anchor = ENVIRON["ANCHOR"]; idx = 0 }
            { lines[NR] = $0; if ($0 == anchor) idx = NR }
            END {
                if (idx > 0 && idx < NR) {
                    for (i = idx + 1; i <= NR; i++) print lines[i]
                }
            }
        ' "$CURR_MTKLOG_FILE")"
        if [ -n "$anchored_out" ]; then
            MTKLOG_GREW="$(printf '%s\n' "$anchored_out" | wc -l | tr -d ' ')"
            {
                echo "=== [$now] +$MTKLOG_GREW new MtkDebugLog lines after ring wrap (total $total_lines) ==="
                printf '%s\n' "$anchored_out"
                echo ""
            } >> "$MTKLOG_DELTA"
        else
            MTKLOG_GREW="$total_lines"
            {
                echo "=== [$now] MtkDebugLog ring wrapped beyond anchor (full $total_lines lines) ==="
                cat "$CURR_MTKLOG_FILE"
                echo ""
            } >> "$MTKLOG_DELTA"
        fi
    fi

    PREV_MTKLOG_LINES="$total_lines"
    PREV_MTKLOG_LAST="$last_line"
}

# Background ping loop: keeps running even if network drops/changes IP, logs timestamps on every line
start_ping_monitor() {
    printf '# Started: %s  Target: %s  Interval: %ss  BindWiFi: %s\n' \
        "$(ts_iso)" "$PING_TARGET" "$PING_INTERVAL" "$BIND_WIFI" >> "$PING_LOG"

    if [ "$BIND_WIFI" -eq 0 ]; then
        (
            sh -c 'echo "$$" > "$1"; shift; exec "$@"' _ "$PING_EXEC_PID_FILE" \
                /sbin/ping -i "$PING_INTERVAL" -W 2000 "$PING_TARGET" 2>&1 \
            | while IFS= read -r line; do
                printf '[%s] %s\n' "$(ts_iso)" "$line" >> "$PING_LOG"
            done
        ) &
        PING_PID=$!
    else
        (
            trap 'exit 0' TERM INT
            # Bound-to-Wi-Fi-IP mode: re-check Wi-Fi IPv4 each ping so we distinguish
            # "no Wi-Fi IPv4" from "packet timeout" and automatically adapt across DHCP renewals.
            local seq=0
            while true; do
                seq=$((seq + 1))
                local iface ip out rc
                iface="$(detect_wifi_iface)"
                ip="$(get_iface_ipv4 "$iface")"
                if [ -z "$iface" ]; then
                    printf '[%s] seq=%d BIND_ERROR no_wifi_interface\n' "$(ts_iso)" "$seq" >> "$PING_LOG"
                elif [ -z "$ip" ]; then
                    printf '[%s] seq=%d BIND_ERROR iface=%s no_ipv4_address\n' "$(ts_iso)" "$seq" "$iface" >> "$PING_LOG"
                else
                    out="$(/sbin/ping -c 1 -W 2000 -S "$ip" "$PING_TARGET" 2>&1)"
                    rc=$?
                    local reply
                    reply="$(printf '%s\n' "$out" | grep -E 'bytes from|Request timeout|No route|Host is down|sendmsg|cannot assign' | head -n 1)"
                    [ -n "$reply" ] || reply="$(printf '%s\n' "$out" | tail -n 1)"
                    printf '[%s] seq=%d iface=%s src=%s rc=%d %s\n' "$(ts_iso)" "$seq" "$iface" "$ip" "$rc" "$reply" >> "$PING_LOG"
                fi
                sleep "$PING_INTERVAL" &
                echo "$!" > "$PING_EXEC_PID_FILE"
                wait "$!" 2>/dev/null || true
            done
        ) &
        PING_PID=$!
    fi
}

start_kernel_log_stream() {
    if [ "$ENABLE_LOG_STREAM" -eq 0 ]; then
        printf '# log stream disabled via --no-log-stream\n' > "$KERNEL_STREAM_RAW"
        return 0
    fi
    local pred
    # Tightened kernel predicate avoids unrelated non-Wi-Fi firmware/Skywalk noise while
    # preserving full MTK/80211/WCL kernel events and Wi-Fi daemon streams in raw/.
    pred='(process == "kernel" AND (eventMessage CONTAINS[c] "mtk" OR eventMessage CONTAINS[c] "mwx" OR eventMessage CONTAINS[c] "AirportMtk" OR eventMessage CONTAINS[c] "SimpleMtk" OR eventMessage CONTAINS[c] "AirportItlwm" OR eventMessage CONTAINS[c] "itlwm" OR eventMessage CONTAINS[c] "80211" OR eventMessage CONTAINS[c] "WCL" OR eventMessage CONTAINS[c] "IO80211Skywalk" OR eventMessage CONTAINS[c] "pci14c3" OR sender CONTAINS[c] "Mtk" OR sender CONTAINS[c] "80211")) OR process == "airportd" OR process == "WiFiAgent" OR process == "wifivelocityd" OR (process == "kernelmanagerd" AND (eventMessage CONTAINS[c] "mtk" OR eventMessage CONTAINS[c] "airport" OR eventMessage CONTAINS[c] "80211"))'
    {
        printf '# Started: %s\n' "$(ts_iso)"
        printf '# Predicate: %s\n' "$pred"
    } > "$KERNEL_STREAM_RAW"

    /usr/bin/log stream --style compact --predicate "$pred" >> "$KERNEL_STREAM_RAW" 2>&1 &
    LOG_STREAM_PID=$!
}

classify_ping_line() {
    case "$1" in
        *"bytes from"*) printf 'OK' ;;
        *"BIND_ERROR"*) printf 'BIND_ERR' ;;
        *"waiting"*)    printf 'WAIT' ;;
        *)              printf 'FAIL' ;;
    esac
}

# One periodic poll cycle: single atomic PCI ioreg capture -> paths diff, Wi-Fi status,
# netstat deltas, driver health, incremental MtkDebugLog, transition-filtered events log.
run_poll_cycle() {
    POLL_COUNT=$((POLL_COUNT + 1))
    local now short_now iface ipv4 link_status route_if route_gw ssid bssid rssi_line
    local net_line ibytes obytes ipkts opkts ierrs oerrs d_ipkts d_opkts d_ierrs d_oerrs
    local pci_mtk_cnt drv_cls_summary health_summary ping_last ping_bucket ioreg_changed
    local state_sig log_reason

    now="$(ts_iso)"
    short_now="$(ts_short)"
    iface="$(detect_wifi_iface)"

    # 1. Single atomic IOPCIDevice capture reused for paths, health, and MtkDebugLog
    capture_pci_ioreg_dump "$POLL_PCI_DUMP_FILE"
    ioreg_changed="no"
    if [ -s "$POLL_PCI_DUMP_FILE" ]; then
        capture_ioreg_paths_file "$CURR_IOREG_PATHS_FILE" "$POLL_PCI_DUMP_FILE" "$iface"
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

        # Only append full ioreg-paths snapshot to raw timeline on poll #1, on change, or --verbose-raw
        if [ "$POLL_COUNT" -eq 1 ] || [ "$ioreg_changed" = "YES" ] || [ "$VERBOSE_RAW" -eq 1 ]; then
            {
                echo "=== [$now] Poll #$POLL_COUNT (ioreg_changed=$ioreg_changed) ==="
                cat "$CURR_IOREG_PATHS_FILE"
                echo ""
            } >> "$IOREG_TIMELINE"
        fi
    else
        ioreg_changed="empty_read"
    fi

    # 2. Interface, IP, route, netstat, Wi-Fi link metadata
    ipv4=""
    link_status="MISSING"
    ssid=""
    bssid=""
    rssi_line=""
    d_ipkts="0"; d_opkts="0"; d_ierrs="0"; d_oerrs="0"

    if [ -n "$iface" ] && /sbin/ifconfig "$iface" >/dev/null 2>&1; then
        ipv4="$(get_iface_ipv4 "$iface")"
        link_status="$(/sbin/ifconfig "$iface" 2>/dev/null | awk '/^[[:space:]]*status:/ { print $2; exit }')"
        [ -n "$link_status" ] || link_status="present"

        net_line="$(/usr/sbin/netstat -I "$iface" -b 2>/dev/null | awk '$3 ~ /^<Link#/ { print $5, $6, $7, $8, $9, $10; exit }')"
        if [ -n "$net_line" ]; then
            set -- $net_line
            ipkts="${1:-0}"; ierrs="${2:-0}"; ibytes="${3:-0}"
            opkts="${4:-0}"; oerrs="${5:-0}"; obytes="${6:-0}"
            if [ "$iface" = "$PREV_IFACE" ] && [ -n "$PREV_NET_IPKTS" ]; then
                d_ipkts=$((ipkts - PREV_NET_IPKTS))
                d_opkts=$((opkts - PREV_NET_OPKTS))
                d_ierrs=$((ierrs - PREV_NET_IERRS))
                d_oerrs=$((oerrs - PREV_NET_OERRS))
            fi
            PREV_IFACE="$iface"
            PREV_NET_IPKTS="$ipkts"; PREV_NET_OPKTS="$opkts"
            PREV_NET_IERRS="$ierrs"; PREV_NET_OERRS="$oerrs"
            PREV_NET_IBYTES="$ibytes"; PREV_NET_OBYTES="$obytes"
        fi

        local ipcfg_sum
        ipcfg_sum="$(/usr/sbin/ipconfig getsummary "$iface" 2>/dev/null || true)"
        if [ -n "$ipcfg_sum" ]; then
            ssid="$(printf '%s\n' "$ipcfg_sum" | awk -F' : ' '/^[[:space:]]*SSID :/ { print $2; exit }')"
            bssid="$(printf '%s\n' "$ipcfg_sum" | awk -F' : ' '/^[[:space:]]*BSSID :/ { print $2; exit }')"
            rssi_line="$(printf '%s\n' "$ipcfg_sum" | awk -F' : ' '/^[[:space:]]*(RSSI|Noise|LinkRate|Channel) :/ { printf "%s=%s ", $1, $2 }' | tr -s ' ')"
        fi
        if [ -z "$ssid" ]; then
            ssid="$(/usr/sbin/networksetup -getairportnetwork "$iface" 2>/dev/null | sed 's/^Current Wi-Fi Network: //')"
        fi
    fi

    route_if="$(/sbin/route -n get "$PING_TARGET" 2>/dev/null | awk '/interface:/ { print $2; exit }')"
    route_gw="$(/sbin/route -n get "$PING_TARGET" 2>/dev/null | awk '/gateway:/ { print $2; exit }')"

    # 3. PCI presence, IOClass counts, MTKWiFi telemetry (from same atomic PCI dump)
    if [ -f "$CURR_IOREG_PATHS_FILE" ]; then
        pci_mtk_cnt="$(grep -c '^NODE:' "$CURR_IOREG_PATHS_FILE" 2>/dev/null || true)"
    else
        pci_mtk_cnt="0"
    fi
    drv_cls_summary="$(printf 'AirportItlwm=%s SimpleMtkWlan=%s Skywalk=%s IO80211=%s' \
        "$(/usr/sbin/ioclasscount AirportItlwm 2>/dev/null | awk '{print $NF}')" \
        "$(/usr/sbin/ioclasscount SimpleMtkWlan 2>/dev/null | awk '{print $NF}')" \
        "$(/usr/sbin/ioclasscount AirportItlwmSkywalkInterface 2>/dev/null | awk '{print $NF}')" \
        "$(/usr/sbin/ioclasscount IO80211InfraInterface 2>/dev/null | awk '{print $NF}')")"

    health_summary="$(extract_mtk_health_from_file "$POLL_PCI_DUMP_FILE")"

    # 4. Incremental MtkDebugLog (from same atomic PCI dump)
    MTKLOG_GREW=0
    if [ -s "$POLL_PCI_DUMP_FILE" ]; then
        poll_mtkdebuglog "$now" "$POLL_PCI_DUMP_FILE"
    fi

    # 5. Latest ping line
    ping_last="$(tail -n 1 "$PING_LOG" 2>/dev/null | sed 's/^\[[^]]*\] //' || true)"
    [ -n "$ping_last" ] || ping_last="(waiting for ping)"
    ping_bucket="$(classify_ping_line "$ping_last")"

    # Always preserve full poll entry in raw/
    {
        echo "=== [$now] Poll #$POLL_COUNT ==="
        echo "iface=${iface:-NONE} status=$link_status ipv4=${ipv4:-NONE} route_if=${route_if:-NONE} route_gw=${route_gw:-NONE}"
        echo "ssid=${ssid:-NONE} bssid=${bssid:-NONE} radio=${rssi_line:-NONE}"
        echo "netstat_delta: rx_pkts=+$d_ipkts tx_pkts=+$d_opkts rx_errs=+$d_ierrs tx_errs=+$d_oerrs (total rx=${PREV_NET_IPKTS:-0} tx=${PREV_NET_OPKTS:-0})"
        echo "mtk_pci_nodes=$pci_mtk_cnt ioreg_changed=$ioreg_changed classes: $drv_cls_summary"
        echo "health: ${health_summary:-none}"
        echo "mtkdebuglog_lines=$PREV_MTKLOG_LINES"
        echo "ping_latest: $ping_last"
        echo ""
    } >> "$WIFI_TIMELINE_RAW"

    # Compact transition-only events log in live/ (first poll, state change, errors, new MtkDebugLog, or 60s heartbeat)
    state_sig="${iface:-NONE}|${link_status}|${ipv4:-NONE}|${route_if:-NONE}|${route_gw:-NONE}|${ssid:-NONE}|${bssid:-NONE}|${pci_mtk_cnt}|${drv_cls_summary}|${health_summary}|${ping_bucket}"
    log_reason=""
    if [ "$POLL_COUNT" -eq 1 ]; then
        log_reason="initial"
    elif [ "$state_sig" != "$PREV_STATE_SIG" ]; then
        log_reason="state_change"
    elif [ "$ioreg_changed" = "YES" ]; then
        log_reason="ioreg_change"
    elif [ "$MTKLOG_GREW" -gt 0 ]; then
        log_reason="mtklog+${MTKLOG_GREW}"
    elif [ "$d_ierrs" -gt 0 ] || [ "$d_oerrs" -gt 0 ]; then
        log_reason="net_errors"
    elif [ $((POLL_COUNT % 12)) -eq 0 ]; then
        log_reason="heartbeat"
    fi

    if [ -n "$log_reason" ]; then
        EVENT_LOG_COUNT=$((EVENT_LOG_COUNT + 1))
        {
            echo "=== [$now] Poll #$POLL_COUNT ($log_reason) ==="
            echo "iface=${iface:-NONE} status=$link_status ipv4=${ipv4:-NONE} route_if=${route_if:-NONE} route_gw=${route_gw:-NONE}"
            echo "ssid=${ssid:-NONE} bssid=${bssid:-NONE} radio=${rssi_line:-NONE}"
            echo "netstat_delta: rx_pkts=+$d_ipkts tx_pkts=+$d_opkts rx_errs=+$d_ierrs tx_errs=+$d_oerrs (total rx=${PREV_NET_IPKTS:-0} tx=${PREV_NET_OPKTS:-0})"
            echo "mtk_pci_nodes=$pci_mtk_cnt ioreg_changed=$ioreg_changed classes: $drv_cls_summary"
            echo "health: ${health_summary:-none}"
            echo "mtkdebuglog_lines=$PREV_MTKLOG_LINES"
            echo "ping_latest: $ping_last"
            echo ""
        } >> "$EVENTS_TIMELINE"
    fi
    PREV_STATE_SIG="$state_sig"

    # Compact live status line in terminal
    log_console "[$short_now] #${POLL_COUNT} iface=${iface:-NONE}(${link_status}) ip=${ipv4:-none} via=${route_if:-none} pci14c3=${pci_mtk_cnt} ioreg_chg=${ioreg_changed} rx/tx=+${d_ipkts}/+${d_opkts} err=+${d_ierrs}/+${d_oerrs} log=${PREV_MTKLOG_LINES}L | ${ping_last}"
}

write_summary() {
    local end_iso end_epoch duration_s ping_stats
    end_iso="$(ts_iso)"
    end_epoch="$(epoch_now)"
    duration_s=$((end_epoch - START_EPOCH))

    ping_stats="$(awk '
        /^#/ { next }
        /bytes from/ {
            recv++
            if (match($0, /time=[0-9.]+/)) {
                t = substr($0, RSTART + 5, RLENGTH - 5) + 0
                sum += t
                sumsq += t * t
                if (min == "" || t < min) min = t
                if (max == "" || t > max) max = t
            }
            if (cur_fail > max_fail) max_fail = cur_fail
            cur_fail = 0
            next
        }
        /Request timeout|No route|Host is down|BIND_ERROR|sendmsg|cannot assign|100(\.0)?% packet loss/ {
            fail++
            cur_fail++
            if (cur_fail > max_fail) max_fail = cur_fail
            if (/BIND_ERROR/) bind_err++
            next
        }
        END {
            tot = recv + fail
            loss = (tot > 0) ? (fail * 100.0 / tot) : 0
            avg = (recv > 0) ? (sum / recv) : 0
            printf "samples=%d received=%d failed=%d (bind_errors=%d) loss=%.2f%% max_consecutive_failures=%d", tot, recv, fail, bind_err + 0, loss, max_fail + 0
            if (recv > 0) {
                printf " rtt_ms(min/avg/max)=%.2f/%.2f/%.2f", min, avg, max
            }
            printf "\n"
        }
    ' "$PING_LOG" 2>/dev/null || echo "(unavailable)")"

    {
        echo "======================================================================"
        echo "AirportMtkWlan / MT7902 Live Monitor Session Summary (v${SCRIPT_VERSION})"
        echo "======================================================================"
        if [ -f "$DIGEST_FILE" ]; then
            echo "AGENT DIGEST:      $DIGEST_FILE  <-- READ THIS FIRST"
        fi
        if [ -f "$KERNEL_EVENTS" ]; then
            echo "FILTERED EVENTS:   $KERNEL_EVENTS"
        fi
        echo "Output Directory:  $OUT_DIR"
        echo "Started:           $START_ISO"
        echo "Finished:          $end_iso"
        echo "Duration:          ${duration_s}s"
        echo "Polls Completed:   $POLL_COUNT (interval ${POLL_INTERVAL}s; $EVENT_LOG_COUNT transition/heartbeat entries)"
        echo "Ping Target:       $PING_TARGET (interval ${PING_INTERVAL}s, bind_wifi=${BIND_WIFI})"
        echo "Ping Stats:        $ping_stats"
        echo "IORegistry Diffs:  $IOREG_CHANGE_COUNT transition(s) detected during run"
        echo "MtkDebugLog Lines: $PREV_MTKLOG_LINES (final ring buffer line count)"
        echo ""
        echo "=== Startup vs Finish Telemetry Property Diff ==="
        if [ -s "$OUT_DIR/99-finish/ioreg-properties-startup-vs-finish.diff" ]; then
            head -n 60 "$OUT_DIR/99-finish/ioreg-properties-startup-vs-finish.diff"
        else
            echo "(no differences in tracked telemetry/driver properties)"
        fi
        echo ""
        echo "=== Startup vs Finish IORegistry Path Diff Summary ==="
        if [ -s "$OUT_DIR/99-finish/ioreg-startup-vs-finish.diff" ]; then
            head -n 60 "$OUT_DIR/99-finish/ioreg-startup-vs-finish.diff"
        else
            echo "(no differences between startup and finish IORegistry paths)"
        fi
        echo ""
        echo "=== Saved Files ==="
        (cd "$OUT_DIR" && find . -type f -not -path './raw/.state/*' | sort | while IFS= read -r f; do
            sz="$(wc -c < "$f" | tr -d ' ')"
            lc="$(wc -l < "$f" | tr -d ' ')"
            printf '  %-44s %7s lines %10s bytes\n' "$f" "$lc" "$sz"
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
    log_console "[$(ts_short)] Stop requested — stopping background monitors and capturing final snapshot..."

    if [ -n "$SLEEP_PID" ]; then
        kill -TERM "$SLEEP_PID" 2>/dev/null || true
    fi
    if [ -f "$PING_EXEC_PID_FILE" ]; then
        local ping_exec_pid
        ping_exec_pid="$(cat "$PING_EXEC_PID_FILE" 2>/dev/null || true)"
        if [ -n "$ping_exec_pid" ]; then
            kill -TERM "$ping_exec_pid" 2>/dev/null || true
        fi
    fi
    if [ -n "$PING_PID" ]; then
        kill -TERM "$PING_PID" 2>/dev/null || true
        wait "$PING_PID" 2>/dev/null || true
    fi
    if [ -n "$LOG_STREAM_PID" ]; then
        kill -TERM "$LOG_STREAM_PID" 2>/dev/null || true
        wait "$LOG_STREAM_PID" 2>/dev/null || true
    fi

    # Final snapshots (single atomic PCI ioreg capture)
    local finish_iface finish_pci_dump start_norm finish_norm
    finish_iface="$(detect_wifi_iface)"
    finish_pci_dump="$STATE_DIR/state-ioreg-pci-finish.txt"
    capture_pci_ioreg_dump "$finish_pci_dump"

    capture_system_info "$OUT_DIR/99-finish/system-finish.txt"
    capture_ioreg_paths_file "$OUT_DIR/99-finish/ioreg-paths.txt" "$finish_pci_dump" "$finish_iface"
    capture_ioreg_properties_file "$OUT_DIR/99-finish/ioreg-properties.txt" "$finish_pci_dump"
    extract_mtkdebuglog_from_file "$finish_pci_dump" > "$OUT_DIR/99-finish/mtkdebuglog.txt"
    capture_network_wifi_info "$OUT_DIR/99-finish/network-wifi.txt" "$OUT_DIR/raw/99-finish-network-full.txt"

    diff -u "$OUT_DIR/00-startup/ioreg-paths.txt" "$OUT_DIR/99-finish/ioreg-paths.txt" \
        > "$OUT_DIR/99-finish/ioreg-startup-vs-finish.diff" || true

    start_norm="$STATE_DIR/state-props-start-norm.txt"
    finish_norm="$STATE_DIR/state-props-finish-norm.txt"
    extract_normalized_properties "$OUT_DIR/00-startup/ioreg-properties.txt" > "$start_norm"
    extract_normalized_properties "$OUT_DIR/99-finish/ioreg-properties.txt" > "$finish_norm"
    diff -u "$start_norm" "$finish_norm" \
        > "$OUT_DIR/99-finish/ioreg-properties-startup-vs-finish.diff" || true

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
log_console "MT7902 / AirportMtkWlan Continuous Live Monitor v${SCRIPT_VERSION}"
log_console "Started:       $START_ISO"
log_console "Session Dir:   $OUT_DIR"
log_console "Ping Target:   $PING_TARGET (every ${PING_INTERVAL}s, bind_wifi=${BIND_WIFI})"
log_console "Poll Interval: ${POLL_INTERVAL}s"
log_console "Press Ctrl-C at any time to finish and generate DIGEST.md + SUMMARY.txt."
log_console "======================================================================"

log_console "[$(ts_short)] Capturing startup snapshots (system, ioreg paths/properties, MtkDebugLog, Wi-Fi/network)..."
START_IFACE="$(detect_wifi_iface)"
START_PCI_DUMP="$STATE_DIR/state-ioreg-pci-startup.txt"
capture_pci_ioreg_dump "$START_PCI_DUMP"

capture_system_info "$OUT_DIR/00-startup/system-boot.txt"
capture_ioreg_paths_file "$OUT_DIR/00-startup/ioreg-paths.txt" "$START_PCI_DUMP" "$START_IFACE"
capture_ioreg_properties_file "$OUT_DIR/00-startup/ioreg-properties.txt" "$START_PCI_DUMP"
extract_mtkdebuglog_from_file "$START_PCI_DUMP" > "$OUT_DIR/00-startup/mtkdebuglog.txt"
capture_network_wifi_info "$OUT_DIR/00-startup/network-wifi.txt" "$OUT_DIR/raw/00-startup-network-full.txt"

# Seed delta tracking from startup so live/mtkdebuglog-delta.log never duplicates 00-startup
cp "$OUT_DIR/00-startup/ioreg-paths.txt" "$PREV_IOREG_PATHS_FILE"
PREV_MTKLOG_LINES="$(wc -l < "$OUT_DIR/00-startup/mtkdebuglog.txt" | tr -d ' ')"
if [ "$PREV_MTKLOG_LINES" -gt 0 ]; then
    PREV_MTKLOG_LAST="$(mtklog_last_nonempty_line "$OUT_DIR/00-startup/mtkdebuglog.txt")"
fi

start_ping_monitor
start_kernel_log_stream

log_console "[$(ts_short)] Background monitors running (ping pid=${PING_PID}, log_stream pid=${LOG_STREAM_PID:-off})."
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
