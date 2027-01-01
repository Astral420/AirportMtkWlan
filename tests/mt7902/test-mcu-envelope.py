"""Check declared MCU RX frame lengths and the supported unified result format."""

import argparse
from pathlib import Path
import re
import subprocess


def extract(pattern, source):
    match = re.search(pattern, source, re.M | re.S)
    if not match:
        raise ValueError(f"Missing production definition: {pattern}")
    return match[0]


PRELUDE = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

#ifndef __packed
#define __packed __attribute__((packed))
#endif
#define le16toh(value) (value)
#define le32toh(value) (value)
#define MWX_DEV_LOG(...) ((void)0)
#define DEVNAME(sc) "mwx0"
#define nitems(array) (sizeof(array) / sizeof(*(array)))

struct mbuf {
    alignas(4) uint8_t bytes[64];
    size_t offset, length, head;
};
#define mtod(m, type) reinterpret_cast<type>((m)->bytes + (m)->offset)

static int buffers, wakes, pulls, failPull, scans;
static size_t scanLength;
static mbuf *allocate()
{
    ++buffers;
    return new mbuf{};
}
static void m_freem(mbuf *m) { --buffers; delete m; }
static size_t mbuf_len(mbuf *m) { return m->head; }
static size_t mbuf_pkthdr_len(mbuf *m) { return m->length; }
static void m_adj(mbuf *m, int count)
{
    if (count < 0) {
        assert(m->length >= size_t(-count));
        m->length -= size_t(-count);
        if (m->head > m->length)
            m->head = m->length;
        return;
    }
    assert(m->head >= size_t(count));
    m->offset += size_t(count);
    m->length -= size_t(count);
    m->head -= size_t(count);
}
static mbuf *m_pullup(mbuf *m, size_t size)
{
    if (size > m->length || ++pulls == failPull) {
        m_freem(m);
        return nullptr;
    }
    if (m->head >= size)
        return m;
    auto *coalesced = allocate();
    *coalesced = *m;
    coalesced->head = size;
    m_freem(m);
    return coalesced;
}
struct IOLock {};
static void IOLockLock(IOLock *) {}
static void IOLockUnlock(IOLock *) {}
enum { MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902 };
struct mwx_queue { int d = 0; };
struct mwx_softc {
    IOLock *sc_mcu_lock = nullptr;
    struct { mbuf *mcu_m; uint32_t mcu_cmd, mcu_int; int mcu_error; volatile int mcu_done; uint8_t mcu_state; } sc_mcu_wait[16];
    int sc_resetting, sc_hard_reset, sc_fw_loaded;
    int sc_hwtype = 0;
    bool sc_rx_path_strict = false;
    mwx_queue sc_rxq, sc_rxmcuq, sc_rxfwdlq;
    const mwx_queue *sc_rx_ring = nullptr;
    unsigned sc_intr_admit = 1, sc_intr_mask = 1;
    bool sc_syspm_waking = false, sc_syspm_wake_fault = false;
};
static void mwx_reset(mwx_softc *) { assert(false); }
static void mt7921_mcu_scan_event(mwx_softc *, mbuf *m) { ++scans; scanLength = m->length; }
static void mt7921_mcu_low_power_event(mwx_softc *, mbuf *) { assert(false); }
static void mt7921_mcu_tx_done_event(mwx_softc *, mbuf *) { assert(false); }
static void wakeup(void *) { ++wakes; }
"""

CHECKS = r"""
static mbuf *packet(uint8_t eid, uint8_t cid, uint32_t status, size_t declared,
    size_t physical, size_t first, uint8_t option = 0)
{
    auto *m = allocate();
    auto *rxd = reinterpret_cast<mwx_mcu_rxd *>(m->bytes + MT7921_MCU_RXD_SIZE);
    rxd->len = declared;
    rxd->eid = eid;
    rxd->seq = 1;
    rxd->option = option;
    auto *result = reinterpret_cast<mt7921_mcu_uni_event *>(rxd + 1);
    result->cid = cid;
    result->status = status;
    m->length = MT7921_MCU_RXD_SIZE + physical;
    m->head = first;
    return m;
}

int main()
{
    constexpr size_t header = sizeof(mwx_mcu_rxd);
    constexpr size_t body = sizeof(mt7921_mcu_uni_event);
    constexpr size_t full = header + body;
    constexpr size_t physical = full + 4;
    constexpr size_t contiguous = MT7921_MCU_RXD_SIZE + physical;
    mwx_softc sc{};
    auto &slot = sc.sc_mcu_wait[1];
    const uint32_t statusCommands[] = {
        MCU_UNI_CMD_DEV_INFO_UPDATE, MCU_UNI_CMD_BSS_INFO_UPDATE, MCU_UNI_CMD_STA_REC_UPDATE,
        MCU_UNI_CMD_HIF_CTRL, MCU_UNI_CMD_OFFLOAD, MCU_UNI_CMD_SUSPEND,
    };
    for (auto command : statusCommands) {
        const uint8_t cid = command & MCU_CMD_FIELD_ID_MASK;
        slot.mcu_cmd = command;
        slot.mcu_state = 1;
        mwx_mcu_rx_event(&sc, packet(MCU_UNI_EVENT_RESULT, cid, 7, full, physical, 2));
        assert(slot.mcu_done && slot.mcu_int == 7 && slot.mcu_m && wakes == 1);
        assert(slot.mcu_m->length == body);
        m_freem(slot.mcu_m);
        slot = {};
        wakes = 0;
    }

    slot.mcu_cmd = MCU_UNI_CMD_DEV_INFO_UPDATE;
    slot.mcu_state = 1;
    const uint8_t cid = slot.mcu_cmd & MCU_CMD_FIELD_ID_MASK;
    auto rejects = [&](mbuf *m) {
        mwx_mcu_rx_event(&sc, m);
        assert(!slot.mcu_done && !slot.mcu_m && wakes == 0 && buffers == 0);
    };
    rejects(packet(MCU_UNI_EVENT_RESULT, cid + 1, 0, full, physical, contiguous));
    rejects(packet(MCU_EVENT_EXT, cid, 0, full, physical, contiguous));
    rejects(packet(MCU_UNI_EVENT_RESULT, cid, 0, header - 1, physical, contiguous));
    rejects(packet(MCU_UNI_EVENT_RESULT, cid, 0, full - 1, physical, contiguous));
    rejects(packet(MCU_UNI_EVENT_RESULT, cid, 0, physical + 1, physical, contiguous));
    rejects(packet(MCU_UNI_EVENT_RESULT, cid, 0, full, header - 1, 2));
    rejects(packet(MCU_UNI_EVENT_RESULT, cid, 0, full, physical, contiguous,
        MCU_UNI_CMD_UNSOLICITED_EVENT));
    pulls = 0;
    failPull = 2;
    rejects(packet(MCU_UNI_EVENT_RESULT, cid, 0, full, physical, 2));
    failPull = 0;

    auto *scan = packet(MCU_EVENT_SCAN_DONE, 0, 0, full, physical, contiguous);
    mwx_mcu_rx_event(&sc, scan);
    assert(scans == 1 && scanLength == body && wakes == 0 && buffers == 0);

    slot.mcu_cmd = MCU_CMD_PATCH_SEM_CONTROL;
    slot.mcu_state = 1;
    auto *patch = packet(0x04, 0, 0, header, header, 2);
    reinterpret_cast<mwx_mcu_rxd *>(patch->bytes + MT7921_MCU_RXD_SIZE)->ext_eid = 2;
    mwx_mcu_rx_event(&sc, patch);
    assert(slot.mcu_done && slot.mcu_int == 2 && slot.mcu_m->length == 0);
    m_freem(slot.mcu_m);
    slot = {};
    slot.mcu_cmd = MCU_CE_CMD_GET_NIC_CAPAB;
    slot.mcu_state = 1;
    mwx_mcu_rx_event(&sc, packet(0xec, 0, 0, full, physical, contiguous));
    assert(slot.mcu_done && slot.mcu_m->length == body);
    m_freem(slot.mcu_m);
    assert(buffers == 0);
    puts("PASS declared envelope, unified CID/EID, unsolicited and legacy replies");

    // Guarded MT7902 SET_RX_PATH: strict completion matrix.
    {
        constexpr size_t rpBody = sizeof(mwx_rx_path_result);
        constexpr size_t rpFull = header + rpBody;
        constexpr size_t rpPhysical = rpFull + 4;
        constexpr size_t rpContiguous = MT7921_MCU_RXD_SIZE + rpPhysical;
        const uint8_t extCid = MCU_GET_EXT_CMD(MCU_EXT_CMD_SET_RX_PATH);
        auto rxPath = [&](uint8_t eid, uint8_t extEid, uint8_t cidValue, uint32_t status, size_t declared,
                          size_t physical, uint8_t option = 0, uint8_t seq = 1) {
            auto *m = allocate();
            auto *rxd = reinterpret_cast<mwx_mcu_rxd *>(m->bytes + MT7921_MCU_RXD_SIZE);
            rxd->len = declared;
            rxd->eid = eid;
            rxd->ext_eid = extEid;
            rxd->seq = seq;
            rxd->option = option;
            auto *event = reinterpret_cast<mwx_rx_path_result *>(rxd + 1);
            event->ext_cid = cidValue;
            event->status = status;
            m->length = MT7921_MCU_RXD_SIZE + physical;
            m->head = rpContiguous;
            return m;
        };
        auto fresh = [&]() {
            slot = {};
            slot.mcu_cmd = MCU_EXT_CMD_SET_RX_PATH;
            slot.mcu_state = 1;
            sc.sc_hwtype = MWX_HW_MT7902;
            sc.sc_rx_path_strict = true;
            sc.sc_rx_ring = &sc.sc_rxfwdlq;     // the shared event ring (RX0)
            wakes = 0;
        };
        auto dropped = [&](mbuf *m) {
            mwx_mcu_rx_event(&sc, m);
            assert(!slot.mcu_done && !slot.mcu_m && wakes == 0 && buffers == 0);
        };
        fresh();
        dropped(rxPath(MCU_UNI_EVENT_RESULT, 0, extCid, 0, rpFull, rpPhysical));      // wrong event class
        dropped(rxPath(MCU_EVENT_EXT, 1, extCid, 0, rpFull, rpPhysical));             // wrong ext event
        dropped(rxPath(MCU_EVENT_EXT, 0, uint8_t(extCid + 1), 0, rpFull, rpPhysical)); // wrong CID
        dropped(rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull - 1, rpPhysical));         // declared too short
        dropped(rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpPhysical + 1, rpPhysical));     // declared beyond frame
        dropped(rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull, header - 1));             // physical too short
        dropped(rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull, rpPhysical, MCU_UNI_CMD_UNSOLICITED_EVENT));
        dropped(rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull, rpPhysical, 0, 0));       // sequence 0
        dropped(rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull, rpPhysical, 0, 16));      // sequence out of range
        sc.sc_hwtype = MWX_HW_MT7921;
        dropped(rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull, rpPhysical));             // not MT7902
        sc.sc_hwtype = MWX_HW_MT7902;
        // wrong ring: a well-formed reply that did not arrive on RX0 never completes the command
        sc.sc_rx_ring = &sc.sc_rxmcuq;
        dropped(rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull, rpPhysical));             // WM2 ring
        sc.sc_rx_ring = &sc.sc_rxq;
        dropped(rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull, rpPhysical));             // data ring
        sc.sc_rx_ring = nullptr;
        dropped(rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull, rpPhysical));             // outside any ring drain
        sc.sc_rx_ring = &sc.sc_rxfwdlq;
        // a well-formed reply completes with the firmware status
        mwx_mcu_rx_event(&sc, rxPath(MCU_EVENT_EXT, 0, extCid, 0x80000001u, rpFull, rpPhysical));
        assert(slot.mcu_done && slot.mcu_int == 0x80000001u && slot.mcu_m && slot.mcu_m->length == rpBody && wakes == 1);
        // a duplicate after completion is dropped without touching the slot
        auto *kept = slot.mcu_m;
        mwx_mcu_rx_event(&sc, rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull, rpPhysical));
        assert(slot.mcu_done && slot.mcu_int == 0x80000001u && slot.mcu_m == kept && wakes == 1 && buffers == 1);
        m_freem(slot.mcu_m);
        // zero status
        fresh();
        mwx_mcu_rx_event(&sc, rxPath(MCU_EVENT_EXT, 0, extCid, 0, rpFull, rpPhysical));
        assert(slot.mcu_done && slot.mcu_int == 0 && wakes == 1);
        m_freem(slot.mcu_m);
        // without the guarded sender the legacy completion is unchanged on any ring (monitor path)
        fresh();
        sc.sc_rx_path_strict = false;
        sc.sc_rx_ring = &sc.sc_rxq;
        mwx_mcu_rx_event(&sc, rxPath(MCU_UNI_EVENT_RESULT, 0, 0, 0, rpFull, rpPhysical));
        assert(slot.mcu_done && slot.mcu_int == 0 && slot.mcu_m && wakes == 1);
        m_freem(slot.mcu_m);
        // a reused slot for another command is not subject to the strict rule
        fresh();
        slot.mcu_cmd = MCU_UNI_CMD_DEV_INFO_UPDATE;
        mwx_mcu_rx_event(&sc, packet(MCU_UNI_EVENT_RESULT, MCU_UNI_CMD_DEV_INFO_UPDATE & MCU_CMD_FIELD_ID_MASK, 5, full, physical, 2));
        assert(slot.mcu_done && slot.mcu_int == 5);
        m_freem(slot.mcu_m);
        sc.sc_rx_path_strict = false;
        slot = {};
        assert(buffers == 0);
        puts("PASS SET_RX_PATH strict completion: class, CID, length, unsolicited, sequence, chip, ring, duplicate and reuse");
    }
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    hal = (args.source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (args.source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    macros = "\n".join(line for line in regs.replace("\\\n", " ").splitlines()
                       if re.match(r"^#define\s+(MCU_|MT7921_MCU_RXD_SIZE)", line))
    structures = ("mwx_mcu_rxd", "mt7921_mcu_uni_event", "mt7921_mcu_reg_event")
    path_result = extract(r"^struct mwx_rx_path_result \{.*?^\} __packed;", hal)
    code = "\n".join((
        PRELUDE,
        macros,
        *(extract(rf"^struct {name} \{{.*?^\}} __packed;", regs) for name in structures),
        path_result,
        extract(r"^static bool\nmwx_mcu_is_uni_status_cmd\(.*?^\}", hal),
        extract(r"^void\nmwx_mcu_rx_event\(.*?^\}", hal),
        CHECKS,
    ))
    output = args.output.absolute()
    output.mkdir()
    fixture = output / "mcu-envelope.cpp"
    fixture.write_text(code)
    executable = output / "mcu-envelope"
    command = ["clang++", "-std=c++14", "-save-temps=obj", "-g", "-fsanitize=address,undefined",
               "-fno-sanitize-recover=all", str(fixture), "-o", str(executable)]
    with (output / "compile.log").open("x") as log:
        log.write(repr(command) + "\n")
        log.flush()
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)
    with (output / "run.log").open("x") as log:
        subprocess.run([str(executable)], stdout=log, stderr=subprocess.STDOUT, check=True)
    print((output / "run.log").read_text(), end="")


if __name__ == "__main__":
    main()
