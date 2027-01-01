#!/usr/bin/env python3
"""Host verification suite for MT7902 (0x13D3:0x3596 / dev_id=0x7902) Bluetooth support.

Verifies:
  1. AirportMtkBtFw/Info.plist explicit 0x13D3:0x3596 personality + upstream parity.
  2. MtkBtIds.hpp isolated MT7902 table, allowMt7902 opt-out, 3-arg backward compat,
     and full MT7921/MT7922/MT7920/native-BAM parity under ASan/UBSan.
  3. AirportMtkBtPatcher.cpp -mtkbtno7902srs boot-arg wiring without altering Tahoe 3b/3c/3d.
  4. Production BtMtk.cpp setupUsb(), buildFirmwareName(), and subsystemReset() for
     devId=0x7902 (healthy + failure reset-for-reenum) alongside 0x7922 & 0x7961 parity.
  5. FwBinary.cpp zlib decompression, patch header/section table validity, and exact
     pinned SHA-256 hashes for all 4 blobs (3 unchanged upstream + 1 MT7902).
  6. Negative mutation checks confirming missing/corrupted MT7902 entries fail.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[2]

EXPECTED_BLOBS = {
    "BT_RAM_CODE_MT7922_1_1_hdr.bin": (
        515478, "da48eb99e63b13f7630f5e3bfb542e4faf7a6c17a9671116ff0d67089ae70fee",
    ),
    "BT_RAM_CODE_MT7961_1_2_hdr.bin": (
        532910, "5eaa24adfccaac37daffec8c591e31e7b4a4860e4d6baf6a62d5aae3bfa4f853",
    ),
    "BT_RAM_CODE_MT7961_1a_2_hdr.bin": (
        494321, "42b9acd8b18835c7e06b5288f1d80638ba8cb0206319187be4b8fbac615c9dd1",
    ),
    "BT_RAM_CODE_MT7902_1_1_hdr.bin": (
        509320, "4f53b5e02fbd933172e18caf952bda410a877eaad00561781528cb4aff58dc38",
    ),
}

# All 51 upstream personalities present prior to M3 (must remain untouched).
UPSTREAM_PLIST_PERSONALITIES = {
    "AirportMtkBtFw_MediaTek_Generic",
    "AirportMtkBtFw_MT7921_0489_e0c8",
    "AirportMtkBtFw_MT7921_0489_e0cd",
    "AirportMtkBtFw_MT7921_0489_e0e0",
    "AirportMtkBtFw_MT7921_0489_e0f2",
    "AirportMtkBtFw_MT7921_04ca_3802",
    "AirportMtkBtFw_MT7921_0e8d_0608",
    "AirportMtkBtFw_MT7921_13d3_3563",
    "AirportMtkBtFw_MT7921_13d3_3564",
    "AirportMtkBtFw_MT7921_13d3_3567",
    "AirportMtkBtFw_MT7921_13d3_3576",
    "AirportMtkBtFw_MT7921_13d3_3578",
    "AirportMtkBtFw_MT7921_13d3_3583",
    "AirportMtkBtFw_MT7921_13d3_3606",
    "AirportMtkBtFw_MT7922_13d3_3585",
    "AirportMtkBtFw_MT7922_13d3_3610",
    "AirportMtkBtFw_MT7922A_0489_e0d8",
    "AirportMtkBtFw_MT7922A_0489_e0d9",
    "AirportMtkBtFw_MT7922A_0489_e0e2",
    "AirportMtkBtFw_MT7922A_0489_e0e4",
    "AirportMtkBtFw_MT7922A_0489_e0f1",
    "AirportMtkBtFw_MT7922A_0489_e0f2",
    "AirportMtkBtFw_MT7922A_0489_e0f5",
    "AirportMtkBtFw_MT7922A_0489_e0f6",
    "AirportMtkBtFw_MT7922A_0489_e102",
    "AirportMtkBtFw_MT7922A_0489_e11d",
    "AirportMtkBtFw_MT7922A_0489_e152",
    "AirportMtkBtFw_MT7922A_0489_e153",
    "AirportMtkBtFw_MT7922A_0489_e170",
    "AirportMtkBtFw_MT7922A_0489_e174",
    "AirportMtkBtFw_MT7922A_04ca_3804",
    "AirportMtkBtFw_MT7922A_04ca_3807",
    "AirportMtkBtFw_MT7922A_04ca_38e4",
    "AirportMtkBtFw_MT7922A_13d3_3568",
    "AirportMtkBtFw_MT7922A_13d3_3584",
    "AirportMtkBtFw_MT7922A_13d3_3605",
    "AirportMtkBtFw_MT7922A_13d3_3607",
    "AirportMtkBtFw_MT7922A_13d3_3614",
    "AirportMtkBtFw_MT7922A_13d3_3615",
    "AirportMtkBtFw_MT7922A_13d3_3633",
    "AirportMtkBtFw_MT7922A_35f5_7922",
    "AirportMtkBtFw_MT7922_0e8d_0616",
    "AirportMtkBtFw_MT7922_0e8d_7920",
    "AirportMtkBtFw_MT7920_0489_e134",
    "AirportMtkBtFw_MT7920_0489_e135",
    "AirportMtkBtFw_MT7920_0489_e158",
    "AirportMtkBtFw_MT7922_0e8d_7922",
    "AirportMtkBtFw_MT7921_0e8d_7961",
    "AirportMtkBtFw_MT7922_0e8d_a616",
    "AirportMtkBtFw_MT7922_0e8d_c616",
    "AirportMtkBtFw_MT7922_0e8d_e616",
}


def extract_function(text: str, signature: str) -> str:
    start = text.index(signature)
    brace = text.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def check_info_plist(plist_bytes: bytes) -> dict:
    pl = plistlib.loads(plist_bytes)
    personalities = pl["IOKitPersonalities"]
    keys = set(personalities.keys())
    missing_upstream = UPSTREAM_PLIST_PERSONALITIES - keys
    if missing_upstream:
        raise AssertionError(f"Missing upstream personalities: {sorted(missing_upstream)}")
    extra = keys - UPSTREAM_PLIST_PERSONALITIES
    if extra != {"AirportMtkBtFw_MT7902_13d3_3596"}:
        raise AssertionError(f"Unexpected personality delta: {sorted(extra)}")
    entry = personalities["AirportMtkBtFw_MT7902_13d3_3596"]
    expected_entry = {
        "CFBundleIdentifier": "$(PRODUCT_BUNDLE_IDENTIFIER)",
        "IOClass": "AirportMtkBtFw",
        "IOMatchCategory": "AirportMtkBtFw",
        "IOProbeScore": 4000,
        "IOProviderClass": "IOUSBHostDevice",
        "idVendor": 5075,
        "idProduct": 13718,
    }
    if entry != expected_entry:
        raise AssertionError(f"MT7902 personality mismatch: {entry} != {expected_entry}")
    return {"personalities": len(personalities), "mt7902_vid": 0x13D3, "mt7902_pid": 0x3596}


def check_fw_binary(fw_cpp_text: str, fw_dir: Path | None) -> dict:
    m_num = re.search(r"const\s+int\s+fwNumber\s*=\s*(\d+)\s*;", fw_cpp_text)
    if not m_num or int(m_num.group(1)) != len(EXPECTED_BLOBS):
        raise AssertionError(f"Expected fwNumber={len(EXPECTED_BLOBS)}, got {m_num and m_num.group(1)}")

    ptr_map = dict(re.findall(
        r"const\s+unsigned\s+char\s+\*(\w+)\s*=\s*(firmware_[0-9a-f]+)\s*;", fw_cpp_text
    ))
    entries = re.findall(r'MTK_BT_FW\("([^"]+)",\s*(\w+),\s*(\w+)\)', fw_cpp_text)
    if sorted(name for name, _, _ in entries) != sorted(EXPECTED_BLOBS):
        raise AssertionError(f"fwList mismatch: {[n for n, _, _ in entries]}")

    summary = {}
    for fw_name, ptr_var, size_var in entries:
        if ptr_var not in ptr_map or size_var != f"{ptr_var}_size":
            raise AssertionError(f"Broken FwBinary pointer/size wiring for {fw_name}")
        arr_sym = ptr_map[ptr_var]
        m_arr = re.search(
            rf"const\s+unsigned\s+char\s+{re.escape(arr_sym)}\[\]\s*=\s*\{{([^}}]+)\}}\s*;",
            fw_cpp_text,
        )
        if not m_arr:
            raise AssertionError(f"Missing byte array {arr_sym}")
        comp = bytes.fromhex("".join(re.findall(r"0x([0-9a-fA-F]{2})\b", m_arr.group(1))))
        raw = zlib.decompress(comp)
        digest = hashlib.sha256(raw).hexdigest()
        exp_len, exp_sha = EXPECTED_BLOBS[fw_name]
        if (len(raw), digest) != (exp_len, exp_sha):
            raise AssertionError(
                f"Blob parity failure for {fw_name}: got ({len(raw)}, {digest}), expected ({exp_len}, {exp_sha})"
            )

        # Validate btmtk_patch_header (32B) + btmtk_global_desc (64B) + section_num * 64B maps
        if len(raw) < 96:
            raise AssertionError(f"Firmware too small: {fw_name}")
        datetime_str = raw[:16].rstrip(b"\x00").decode("ascii", errors="strict")
        platform = raw[16:20].decode("ascii", errors="strict")
        hwver, swver, magic = struct.unpack_from("<HHI", raw, 20)
        _, _, _, section_num = struct.unpack_from("<IIII", raw, 32)
        if section_num == 0 or section_num > 16:
            raise AssertionError(f"Invalid section_num={section_num} in {fw_name}")
        dl_sections = 0
        for idx in range(section_num):
            sec_off = 32 + 64 + 64 * idx
            if sec_off + 64 > len(raw):
                raise AssertionError(f"Section map {idx} out of bounds in {fw_name}")
            _, data_off, _ = struct.unpack_from("<III", raw, sec_off)
            _, dl_size = struct.unpack_from("<II", raw, sec_off + 12)
            if dl_size > 0:
                if data_off + dl_size > len(raw):
                    raise AssertionError(f"Section {idx} payload out of bounds in {fw_name}")
                dl_sections += 1
        if dl_sections < 1:
            raise AssertionError(f"No downloadable sections in {fw_name}")

        if fw_dir is not None:
            disk = (fw_dir / fw_name).read_bytes()
            if disk != raw:
                raise AssertionError(f"On-disk firmware differs from FwBinary.cpp: {fw_name}")

        summary[fw_name] = {
            "raw_bytes": len(raw),
            "compressed_bytes": len(comp),
            "sha256": digest,
            "datetime": datetime_str,
            "platform": platform,
            "hwver": f"0x{hwver:04x}",
            "swver": f"0x{swver:04x}",
            "magic": f"0x{magic:08x}",
            "sections": section_num,
            "download_sections": dl_sections,
        }
    return summary


def run_ids_harness(hdr_path: Path, plist_bytes: bytes, workdir: Path, tag: str) -> subprocess.CompletedProcess:
    pl = plistlib.loads(plist_bytes)
    explicit_pairs = set()
    for entry in pl["IOKitPersonalities"].values():
        vid = entry.get("idVendor")
        pid = entry.get("idProduct")
        if vid is not None and pid is not None:
            explicit_pairs.add((int(vid), int(pid)))
    pairs_literal = ", ".join(f"{{0x{v:04X}u, 0x{p:04X}u}}" for v, p in sorted(explicit_pairs))

    cpp = workdir / f"ids_{tag}.cpp"
    exe = workdir / f"ids_{tag}"
    cpp.write_text(f"""
#include "{hdr_path}"
#include <cstdio>
#include <cstdlib>

#define CHECK(cond) do {{ if (!(cond)) {{ fprintf(stderr, "CHECK FAILED line %d: %s\\n", __LINE__, #cond); return 42; }} }} while (0)

struct Pair {{ uint16_t v, p; }};
static constexpr Pair kPlistPairs[] = {{ {pairs_literal} }};

static bool inPlist(uint16_t v, uint16_t p) {{
    for (const auto &e : kPlistPairs)
        if (e.v == v && e.p == p) return true;
    return false;
}}

int main() {{
    using namespace MtkBtIds;

    // 1. MT7902 dedicated table isolation & plist alignment
    CHECK(sizeof(kNonBamMt7902Ids) / sizeof(kNonBamMt7902Ids[0]) == 1);
    CHECK(isNonBamMt7902(0x13D3, 0x3596));
    CHECK(!isNonBamMt7922(0x13D3, 0x3596));
    CHECK(!isNonBamMt7921(0x13D3, 0x3596));
    CHECK(!isNativeBamUsbId(0x13D3, 0x3596));
    CHECK(isKnownMtkBtUsbId(0x13D3, 0x3596));
    CHECK(inPlist(0x13D3, 0x3596));

    // 2. 3-arg backward-compatible & 4-arg opt-out behavior for MT7902
    CHECK(shouldRemapBamUsbId(0x13D3, 0x3596, false));
    CHECK(shouldRemapBamUsbId(0x13D3, 0x3596, true));
    CHECK(shouldRemapBamUsbId(0x13D3, 0x3596, false, true));
    CHECK(shouldRemapBamUsbId(0x13D3, 0x3596, true, true));
    CHECK(!shouldRemapBamUsbId(0x13D3, 0x3596, false, false));
    CHECK(!shouldRemapBamUsbId(0x13D3, 0x3596, true, false));

    // 3. Full parity for MT7922 / MT7920 / MT7921 / native BAM (independent of allowMt7902)
    for (const auto &e : kNonBamMt7922Ids) {{
        CHECK(inPlist(e.vid, e.pid));
        CHECK(!isNonBamMt7902(e.vid, e.pid));
        CHECK(isKnownMtkBtUsbId(e.vid, e.pid));
        CHECK(shouldRemapBamUsbId(e.vid, e.pid, false, false));
        CHECK(shouldRemapBamUsbId(e.vid, e.pid, false, true));
    }}
    for (const auto &e : kNonBamMt7921Ids) {{
        CHECK(inPlist(e.vid, e.pid));
        CHECK(!isNonBamMt7902(e.vid, e.pid));
        CHECK(isKnownMtkBtUsbId(e.vid, e.pid));
        CHECK(!shouldRemapBamUsbId(e.vid, e.pid, false, true));
        CHECK(shouldRemapBamUsbId(e.vid, e.pid, true, false));
        CHECK(shouldRemapBamUsbId(e.vid, e.pid, true, true));
    }}
    const MtkUsbId kNativeBam[] = {{
        {{0x0489, 0xE0D8}}, {{0x0489, 0xE0E0}}, {{0x0489, 0xE0F1}},
        {{0x0489, 0xE0F2}}, {{0x0489, 0xE0F6}}, {{0x0E8D, 0x7922}},
        {{0x13D3, 0x3568}},
    }};
    for (const auto &e : kNativeBam) {{
        CHECK(!isNonBamMt7902(e.vid, e.pid));
        CHECK(isKnownMtkBtUsbId(e.vid, e.pid));
        CHECK(!shouldRemapBamUsbId(e.vid, e.pid, true, true));
        CHECK(!shouldRemapBamUsbId(e.vid, e.pid, true, false));
    }}
    CHECK(!isKnownMtkBtUsbId(0x0A5C, 0x21E8));
    CHECK(!shouldRemapBamUsbId(0x0A5C, 0x21E8, true, true));

    printf("PASS ids_%s\\n", "{tag}");
    return 0;
}}
""")
    subprocess.run(
        [os.environ.get("CXX", "clang++"), "-std=c++17", "-Wall", "-Wextra",
         "-fsanitize=address,undefined", "-fno-sanitize-recover=all", str(cpp), "-o", str(exe)],
        check=True,
    )
    return subprocess.run([str(exe)], capture_output=True, text=True)


def run_btmtk_harness(btmtk_cpp_text: str, btmtk_h_text: str, hci_h_text: str,
                      workdir: Path, tag: str) -> subprocess.CompletedProcess:
    prelude = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "CHECK FAILED line %d: %s\n", __LINE__, #cond); return 42; } } while (0)

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using __le16 = u16;
using __be16 = u16;
using __le32 = u32;
using IOReturn = int;
constexpr int kIOReturnSuccess = 0, kIOReturnTimeout = -1, kMillisecondScale = 1;
#define BIT(n) (1U << (n))

static std::vector<std::string> gLogs;
static void captureLog(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    gLogs.emplace_back(buf);
}
#define XYLog(...) captureLog(__VA_ARGS__)

static bool PE_parse_boot_argn(const char *, void *, int) { return false; }
static void IOSleep(unsigned) {}
#define OSSwapHostToLittleInt16(x) (x)
#define OSSwapLittleToHostInt16(x) (x)
#define OSSwapBigToHostInt16(x) __builtin_bswap16(x)
uint64_t now = 0;
void clock_interval_to_deadline(unsigned ms, int, uint64_t *out) { *out = now + ms * 1000000ULL; }
void clock_get_uptime(uint64_t *out) { *out = now; }
void absolutetime_to_nanoseconds(uint64_t value, uint64_t *out) { *out = value; }
'''
    prelude += hci_h_text[hci_h_text.index("typedef struct"):hci_h_text.index("/* ---- HCI Events")]
    for name in [
        "HCI_COMMAND_HDR_SIZE", "HCI_INIT_TIMEOUT", "HCI_CMD_TIMEOUT",
        "HCI_OP_RESET", "HCI_OP_READ_LOCAL_VERSION", "HCI_OP_READ_BD_ADDR", "HCI_EV_CMD_COMPLETE",
        "HCI_OP_LE_SET_DEFAULT_PHY", "HCI_LE_SET_PHY_1M", "HCI_LE_SET_PHY_2M",
    ]:
        prelude += re.search(r"^#define\s+" + name + r"\s+.*$", hci_h_text, re.M)[0] + "\n"
    for name in [
        "BTMTK_CMD_BUF_SIZE", "BTMTK_WMT_EVENT_SIZE", "BTMTK_HCI_WMT_OPCODE", "HCI_EV_WMT",
        "FIRMWARE_MT7922", "FIRMWARE_MT7961", "FIRMWARE_MT7961_FLAVOR", "FIRMWARE_MT7902",
        "MTK_BT_MISC", "MTK_BT_SUBSYS_RST", "MTK_UDMA_INT_STA_BT", "MTK_UDMA_INT_STA_BT1",
        "MTK_BT_WDT_STATUS", "MTK_EP_RST_OPT", "MTK_EP_RST_IN_OUT_OPT",
        "MTK_BT_RST_DONE", "MTK_BT_READ_DEV_ID",
    ]:
        prelude += re.search(r"^#define\s+" + name + r"\s+.*$", btmtk_h_text, re.M)[0] + "\n"
    prelude += btmtk_h_text[btmtk_h_text.index("enum {"):btmtk_h_text.index("class BtMtk")]
    prelude += r'''
struct USBDeviceController {
    std::vector<uint16_t> sent;
    std::vector<uint8_t> wmt;
    std::deque<std::vector<uint8_t>> events;
    int sendHCIRequest(HciCommandHdr *cmd, unsigned) {
        sent.push_back(cmd->opcode);
        return 0;
    }
    int readWMTEvent(void *out, unsigned cap, u32 *len, unsigned) {
        assert(wmt.size() <= cap);
        *len = (u32)wmt.size();
        memcpy(out, wmt.data(), *len);
        return 0;
    }
    int interruptPipeRead(void *out, unsigned cap, u32 *len, unsigned) {
        now += 1000000ULL;
        if (events.empty()) return kIOReturnTimeout;
        auto ev = events.front();
        events.pop_front();
        assert(ev.size() <= cap);
        *len = (u32)ev.size();
        memcpy(out, ev.data(), *len);
        return 0;
    }
    const char *stringFromReturn(int) { return "mock"; }
};

struct BtMtk {
    USBDeviceController *m_pUSBDeviceController;
    u32 m_devId = 0, m_fwVersion = 0, m_fwFlavor = 0;
    char m_loadedFirmwareName[64] = {};
    const char *m_status = "init";

    u32 mockDevId = 0x7902;
    u32 mockFwVersion = 0;
    u32 mockFwFlavorReg = 0;
    bool failFwDownload = false;
    std::string lastFwRequested;
    std::vector<std::pair<u32, u32>> uhwWrites;
    std::vector<u32> uhwReads;
    int resetDonePolls = 0;

    bool readDeviceId(u32 reg, u32 *val) {
        if (reg == 0x80000008) { *val = 0x8a00; return true; }
        if (reg == MTK_BT_READ_DEV_ID) { *val = mockDevId; return true; }
        if (reg == 0x80021004) { *val = mockFwVersion; return true; }
        if (reg == 0x70010020) { *val = mockFwFlavorReg; return true; }
        return false;
    }
    bool uhwRegRead(u32 reg, u32 *val) {
        uhwReads.push_back(reg);
        if (reg == MTK_BT_MISC) {
            ++resetDonePolls;
            *val = MTK_BT_RST_DONE;
            return true;
        }
        *val = 0;
        return true;
    }
    bool uhwRegWrite(u32 reg, u32 val) {
        uhwWrites.emplace_back(reg, val);
        return true;
    }
    bool setupFirmware79xx(const char *fwname, u32) {
        lastFwRequested = fwname;
        return !failFwDownload;
    }

    bool setupUsb();
    bool setup79xxOnce(const char *, u32);
    bool buildFirmwareName(char *, size_t, u32, u32, u32);
    bool hciWmtSync(btmtk_hci_wmt_params *);
    bool enableBluetoothProtocol(bool);
    bool verifyHciController();
    bool resetDone();
    bool subsystemReset(u32);
};
'''
    main = r'''
static std::vector<u8> complete(u16 opcode, unsigned count) {
    std::vector<u8> e(5 + count, 0);
    e[0] = 0x0e;
    e[1] = (u8)(e.size() - 2);
    e[2] = 1;
    e[3] = (u8)opcode;
    e[4] = (u8)(opcode >> 8);
    if (opcode == 0x1009) e[6] = 0x42;
    return e;
}

static USBDeviceController readyUsb() {
    now = 0;
    USBDeviceController usb;
    usb.wmt = {0xe4, 5, 2, 6, 1, 0, 0};
    usb.events = {complete(0x0c03, 1), complete(0x1001, 9), complete(0x1009, 7)};
    return usb;
}

static bool hasLog(const char *needle) {
    for (const auto &line : gLogs) {
        if (line.find(needle) != std::string::npos) return true;
    }
    return false;
}

int main() {
    // 1. MT7902 healthy boot (fwVersion=0, fwFlavor=0 and fwFlavor=1 both map to FIRMWARE_MT7902)
    for (u32 flavorReg : {0x00000000u, 0x00000080u}) {
        gLogs.clear();
        auto usb = readyUsb();
        BtMtk bt{&usb};
        bt.mockDevId = 0x7902;
        bt.mockFwVersion = 0;
        bt.mockFwFlavorReg = flavorReg;
        CHECK(bt.setupUsb());
        CHECK(strcmp(bt.m_status, "ok") == 0);
        CHECK(strcmp(bt.m_loadedFirmwareName, FIRMWARE_MT7902) == 0);
        CHECK(bt.lastFwRequested == "BT_RAM_CODE_MT7902_1_1_hdr.bin");
        CHECK(bt.uhwWrites.size() == 1);
        CHECK(bt.uhwWrites[0].first == MTK_EP_RST_OPT && bt.uhwWrites[0].second == MTK_EP_RST_IN_OUT_OPT);
        CHECK(bt.resetDonePolls == 0);
    }

    // 2. MT7902 failure -> ConnAC2 USB subsystemReset + reset-for-reenum
    {
        gLogs.clear();
        auto usb = readyUsb();
        BtMtk bt{&usb};
        bt.mockDevId = 0x7902;
        bt.failFwDownload = true;
        CHECK(!bt.setupUsb());
        CHECK(strcmp(bt.m_status, "reset-for-reenum") == 0);
        CHECK(hasLog("subsystemReset devId=0x7902 path=7902-connac2-usb"));
        CHECK(bt.resetDonePolls == 1);
        // Exact ConnAC2 USB reset write sequence (no 0x7922 0x2020 or post-reset UDMA clear).
        const std::vector<std::pair<u32, u32>> expected = {
            {MTK_EP_RST_OPT, MTK_EP_RST_IN_OUT_OPT},
            {MTK_BT_SUBSYS_RST, 1u},
            {MTK_UDMA_INT_STA_BT, 0x000000FFu},
            {MTK_UDMA_INT_STA_BT1, 0x000000FFu},
            {MTK_BT_SUBSYS_RST, 0u},
        };
        CHECK(bt.uhwWrites == expected);
    }

    // 3. MT7922 parity (healthy + 7922 reset path untouched)
    {
        gLogs.clear();
        auto usb = readyUsb();
        BtMtk bt{&usb};
        bt.mockDevId = 0x7922;
        CHECK(bt.setupUsb());
        CHECK(strcmp(bt.m_loadedFirmwareName, FIRMWARE_MT7922) == 0);
        CHECK(strcmp(bt.m_status, "ok") == 0);

        gLogs.clear();
        auto usb2 = readyUsb();
        BtMtk btFail{&usb2};
        btFail.mockDevId = 0x7922;
        btFail.failFwDownload = true;
        CHECK(!btFail.setupUsb());
        CHECK(strcmp(btFail.m_status, "reset-for-reenum") == 0);
        CHECK(hasLog("subsystemReset devId=0x7922 path=7922"));
        const std::vector<std::pair<u32, u32>> expected7922 = {
            {MTK_BT_SUBSYS_RST, 0x00002020u},
            {MTK_EP_RST_OPT, 0x00010001u},
            {MTK_BT_SUBSYS_RST, BIT(0)},
            {MTK_UDMA_INT_STA_BT, 0x000000FFu},
        };
        CHECK(btFail.uhwWrites == expected7922);
    }

    // 4. MT7961 parity (normal + flavor 1a + usb-else reset path untouched)
    {
        auto usb = readyUsb();
        BtMtk bt{&usb};
        bt.mockDevId = 0x7961;
        bt.mockFwVersion = 1;
        bt.mockFwFlavorReg = 0;
        CHECK(bt.setupUsb());
        CHECK(strcmp(bt.m_loadedFirmwareName, FIRMWARE_MT7961) == 0);

        auto usbFlavor = readyUsb();
        BtMtk btFlavor{&usbFlavor};
        btFlavor.mockDevId = 0x7961;
        btFlavor.mockFwVersion = 1;
        btFlavor.mockFwFlavorReg = 0x80;
        CHECK(btFlavor.setupUsb());
        CHECK(strcmp(btFlavor.m_loadedFirmwareName, FIRMWARE_MT7961_FLAVOR) == 0);

        gLogs.clear();
        auto usbFail = readyUsb();
        BtMtk btFail{&usbFail};
        btFail.mockDevId = 0x7961;
        btFail.mockFwVersion = 1;
        btFail.failFwDownload = true;
        CHECK(!btFail.setupUsb());
        CHECK(hasLog("subsystemReset devId=0x7961 path=usb-else"));
    }

    // 5. Unknown devId still fails cleanly with fail-unsupported
    {
        auto usb = readyUsb();
        BtMtk bt{&usb};
        bt.mockDevId = 0x9999;
        CHECK(!bt.setupUsb());
        CHECK(strcmp(bt.m_status, "fail-unsupported") == 0);
    }

    printf("PASS btmtk_%s\n", "''' + tag + r'''");
    return 0;
}
'''
    funcs = "\n".join(
        extract_function(btmtk_cpp_text, "bool BtMtk::" + fn)
        for fn in [
            "setupUsb", "setup79xxOnce", "buildFirmwareName", "hciWmtSync",
            "enableBluetoothProtocol", "verifyHciController", "resetDone", "subsystemReset",
        ]
    )
    cpp = workdir / f"btmtk_{tag}.cpp"
    exe = workdir / f"btmtk_{tag}"
    cpp.write_text(prelude + funcs + main)
    subprocess.run(
        [os.environ.get("CXX", "clang++"), "-std=c++14", "-g",
         "-fsanitize=address,undefined", "-fno-sanitize-recover=all", str(cpp), "-o", str(exe)],
        check=True,
    )
    return subprocess.run([str(exe)], capture_output=True, text=True)


def check_patcher_wiring(patcher_src: str) -> None:
    if 'gSkipMt7902Srs = checkKernelArgument("-mtkbtno7902srs")' not in patcher_src:
        raise AssertionError("Missing -mtkbtno7902srs boot-arg check in AirportMtkBtPatcher.cpp")
    fn = extract_function(patcher_src, "static bool onUsbInterfacePublished(")
    if fn.count("!gSkipMt7902Srs") != 2:
        raise AssertionError("Expected both shouldRemapBamUsbId() calls in onUsbInterfacePublished to pass !gSkipMt7902Srs")
    # Preserve Tahoe 3b/3c/3d gating unchanged.
    if "getKernelVersion() >= KernelVersion::Tahoe && !gSkipMt7921Srs" not in patcher_src:
        raise AssertionError("Tahoe 3b/3c/3d gating altered")


def run_suite(source: Path, workdir: Path) -> dict:
    plist_path = source / "bluetooth/AirportMtkBtFw/Info.plist"
    hdr_path = source / "bluetooth/AirportMtkBtPatcher/MtkBtIds.hpp"
    patcher_path = source / "bluetooth/AirportMtkBtPatcher/AirportMtkBtPatcher.cpp"
    btmtk_cpp_path = source / "bluetooth/AirportMtkBtFw/BtMtk.cpp"
    btmtk_h_path = source / "bluetooth/AirportMtkBtFw/BtMtk.h"
    hci_h_path = source / "bluetooth/AirportMtkBtFw/Hci.h"
    fw_cpp_path = source / "bluetooth/AirportMtkBtFw/FwBinary.cpp"
    fw_dir = source / "bluetooth/AirportMtkBtFw/fw"

    plist_bytes = plist_path.read_bytes()
    hdr_text = hdr_path.read_text()
    patcher_text = patcher_path.read_text()
    btmtk_cpp_text = btmtk_cpp_path.read_text()
    btmtk_h_text = btmtk_h_path.read_text()
    hci_h_text = hci_h_path.read_text()
    fw_cpp_text = fw_cpp_path.read_text()

    results = {}

    # Positive checks
    results["info_plist"] = check_info_plist(plist_bytes)
    check_patcher_wiring(patcher_text)
    results["patcher_wiring"] = "PASS"

    ids_res = run_ids_harness(hdr_path, plist_bytes, workdir, "positive")
    if ids_res.returncode != 0:
        raise AssertionError(f"MtkBtIds positive check failed:\n{ids_res.stdout}{ids_res.stderr}")
    results["mtk_bt_ids"] = "PASS"

    btmtk_res = run_btmtk_harness(btmtk_cpp_text, btmtk_h_text, hci_h_text, workdir, "positive")
    if btmtk_res.returncode != 0:
        raise AssertionError(f"BtMtk positive check failed:\n{btmtk_res.stdout}{btmtk_res.stderr}")
    results["btmtk_runtime"] = "PASS"

    results["fw_binary"] = check_fw_binary(fw_cpp_text, fw_dir)

    # Negative mutation checks (each must fail / be detected)
    negatives = {}

    # Neg 1: Info.plist missing MT7902 personality
    pl_mut = plistlib.loads(plist_bytes)
    del pl_mut["IOKitPersonalities"]["AirportMtkBtFw_MT7902_13d3_3596"]
    try:
        check_info_plist(plistlib.dumps(pl_mut))
        raise AssertionError("Negative mutation 1 (missing MT7902 plist entry) unexpectedly passed")
    except AssertionError as exc:
        if "unexpectedly passed" in str(exc):
            raise
        negatives["missing_plist_entry"] = "DETECTED"

    # Neg 2: MtkBtIds.hpp with wrong MT7902 PID
    mut_hdr = workdir / "MtkBtIds_mut.hpp"
    assert "{ 0x13D3, 0x3596 }" in hdr_text
    mut_hdr.write_text(hdr_text.replace("{ 0x13D3, 0x3596 }", "{ 0x13D3, 0x3599 }", 1))
    mut_ids_res = run_ids_harness(mut_hdr, plist_bytes, workdir, "neg_ids")
    if mut_ids_res.returncode != 42:
        raise AssertionError(f"Negative mutation 2 expected exit 42, got {mut_ids_res.returncode}")
    negatives["wrong_mt7902_usb_id"] = "DETECTED"

    # Neg 3: BtMtk.cpp missing case 0x7902:
    assert "case 0x7902:" in btmtk_cpp_text
    mut_btmtk = btmtk_cpp_text.replace("case 0x7902:", "// case 0x7902:", 1)
    mut_btmtk_res = run_btmtk_harness(mut_btmtk, btmtk_h_text, hci_h_text, workdir, "neg_btmtk")
    if mut_btmtk_res.returncode != 42:
        raise AssertionError(f"Negative mutation 3 expected exit 42, got {mut_btmtk_res.returncode}")
    negatives["missing_case_0x7902"] = "DETECTED"

    # Neg 4: FwBinary.cpp corrupted MT7902 blob / missing entry
    mut_fw = fw_cpp_text.replace("const int fwNumber = 4;", "const int fwNumber = 3;", 1)
    try:
        check_fw_binary(mut_fw, None)
        raise AssertionError("Negative mutation 4a (fwNumber=3) unexpectedly passed")
    except AssertionError as exc:
        if "unexpectedly passed" in str(exc):
            raise
        negatives["wrong_fw_number"] = "DETECTED"

    # Corrupt one hex byte inside the MT7902 array (flip last byte before `};`)
    m_mt7902_ptr = re.search(
        r"const\s+unsigned\s+char\s+\*BT_RAM_CODE_MT7902_1_1_hdr_bin\s*=\s*(firmware_[0-9a-f]+)\s*;",
        fw_cpp_text,
    )
    assert m_mt7902_ptr
    mt7902_sym = m_mt7902_ptr.group(1)
    idx_decl = fw_cpp_text.index(f"const unsigned char {mt7902_sym}[] = {{")
    idx_first_hex = fw_cpp_text.index("0x", idx_decl)
    orig_byte = fw_cpp_text[idx_first_hex:idx_first_hex + 4]
    corrupt_byte = "0x00" if orig_byte != "0x00" else "0xFF"
    mut_fw_corrupt = fw_cpp_text[:idx_first_hex] + corrupt_byte + fw_cpp_text[idx_first_hex + 4:]
    try:
        check_fw_binary(mut_fw_corrupt, None)
        raise AssertionError("Negative mutation 4b (corrupted MT7902 bytes) unexpectedly passed")
    except (AssertionError, zlib.error):
        negatives["corrupted_mt7902_blob"] = "DETECTED"

    results["negatives"] = negatives
    return results


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT)
    parser.add_argument("--output", type=Path, default=None)
    args = parser.parse_args()

    source = args.source.resolve(strict=True)
    if args.output is not None:
        out_dir = args.output.resolve()
        out_dir.mkdir()
        results = run_suite(source, out_dir)
        (out_dir / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    else:
        with tempfile.TemporaryDirectory(prefix="mt7902-bt-test-") as tmp:
            results = run_suite(source, Path(tmp))

    print(
        f"PASS: MT7902 BT suite verified "
        f"(plist={results['info_plist']['personalities']} personalities, "
        f"fw_blobs={len(results['fw_binary'])}, "
        f"negatives={len(results['negatives'])} DETECTED)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
