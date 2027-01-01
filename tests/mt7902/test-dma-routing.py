"""Compile the DMA allocation, reset, interrupt, watchdog and RX dispatch bodies."""

import argparse
from pathlib import Path
import re
import subprocess
import sys


def extract(pattern, source):
    match = re.search(pattern, source, re.M | re.S)
    if not match:
        raise ValueError(f"Production definition missing: {pattern}")
    return match[0]


def fixture(source):
    hal = (source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    prefixes = (
        "PCI_PRODUCT_MEDIATEK_", "HOST_RX_DONE_INT_ENA", "HOST_TX_DONE_INT_ENA",
        "MT_INT_", "MT_WFDMA", "MT_MCU_CMD", "MT_MCU2HOST", "MCU2HOST_SW_INT_ENA", "MT_PCIE_MAC_INT",
        "MT_DMA_DMA_IDX", "MT7925_TX_MCU_RING_BASE", "MT7925_INT_TX_DONE_MCU_WM",
        "MT7902_TX_MCU_RING_BASE",
        "MT_TX_", "MT_RX_", "MT_RXD0_PKT_", "PKT_TYPE_", "MWX_FULLRESET_",
        "MWX_TX_RING_COUNT", "MWX_RX_RING_COUNT", "MCU_", "MT7921_MCU_RXD_SIZE",
        "MT_CONN_ON_MISC", "MT_TOP_MISC2_FW_N9_RDY",
    )
    definitions = "\n".join(
        line for line in (regs + "\n" + hal).replace("\\\n", " ").splitlines()
        if re.match(r"^#define\s+(?:" + "|".join(prefixes) + ")", line)
    )
    functions = (
        ("static void", "mwx_intr_arm"), ("static uint32_t", "mwx_intr_firmware_mask"),
        ("static IOReturn", "mwx_intr_arm_gated"), ("static void", "mwx_intr_publish"),
        ("void", "mwx_dma_enable"), ("int", "mwx_dma_alloc"),
        ("static bool", "mwx_dma_rings_allocated"),
        ("static IOReturn", "mwx_dma_rebuild_gated"),
        ("int", "mwx_dma_reset"), ("void", "mwx_dma_free"),
        ("static bool", "mwx_mcu_is_uni_status_cmd"),
        ("void", "mwx_mcu_rx_event"),
        ("static uint32_t", "mwx_intr_pending"), ("int", "mwx_intr"),
        ("static bool", "mwx_dma_rx_pending"),
        ("void", "mwx_dma_timeo"), ("void", "mwx_dma_rx_process"),
        ("static void", "mwx_syspm_park"),
        ("static IOReturn", "mwx_dma_reinit_gated"),
        ("static int", "mwx_syspm_pending"), ("static int", "mwx_syspm_verify_wake"),
    )
    done = extract(r"^bool\nmwx_dma_rx_done\(.*?^\}", hal)
    for line in ("const struct mwx_queue *prev_ring = sc->sc_rx_ring;", "sc->sc_rx_ring = q;",
                 "mwx_dma_rx_process(sc, &ml);", "sc->sc_rx_ring = prev_ring;"):
        if done.count(line) != 1:
            raise ValueError("mwx_dma_rx_done no longer matches the harness stub: " + line)
    if not (done.index("sc->sc_rx_ring = q;") < done.index("mwx_dma_rx_process(sc, &ml);") < done.index("sc->sc_rx_ring = prev_ring;")):
        raise ValueError("mwx_dma_rx_done ring bookkeeping out of order")
    mask = extract(r"^\tsc->sc_intr_mask = MT_INT_RX_DONE_ALL.*?(?=^\tMWX_DEV_LOG\(sc, \"attach hardware)", hal)
    return "\n".join((
        definitions,
        extract(r"^enum mwx_hw_type \{.*?^\};", hal),
        PRELUDE,
        *(extract(rf"^struct {name} \{{.*?^\}} __packed;", regs)
          for name in ("mwx_mcu_rxd", "mt7921_mcu_uni_event", "mt7921_mcu_reg_event")),
        extract(r"^struct mwx_rx_path_result \{.*?^\} __packed;", hal),
        "static void configure(mwx_softc *sc, uint16_t product)\n{\n"
        "\tconst struct { uint32_t pa_id; } args{uint32_t(product) << 16};\n"
        "\tconst auto *pa = &args;\n#define PCI_PRODUCT(id) ((id) >> 16)\n" + mask + "}",
        *(extract(rf"^{kind}\n{name}\(.*?^\}}", hal) for kind, name in functions),
        CHECKS,
    ))


PRELUDE = r"""
#define TEST_HARNESS 1
#include <cassert>
#include <cerrno>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>
#ifndef __packed
#define __packed __attribute__((packed))
#endif
#define MWX_DEV_LOG(...) ((void)0)
#define DPRINTF(...) ((void)0)
#define DEVNAME(sc) "mwx0"
#define IFF_RUNNING 1
#define IFF_UP 2
#define le16toh(value) (value)
#define le32toh(value) (value)
#define nitems(array) (sizeof(array) / sizeof(*(array)))
#define mtod(m, type) reinterpret_cast<type>((m)->data)
#define MBUF_LIST_INITIALIZER() {}

struct mbuf {
    size_t length;
    alignas(4) uint8_t data[64];
    mbuf *next;
};
struct mbuf_list { std::vector<mbuf *> packets; };
struct mwx_queue {
    uint32_t mq_regbase, mq_count, mq_cons;
    void *mq_desc, *mq_data, *mq_map;
};
struct ifnet { int if_flags = IFF_RUNNING; };
struct OSObject {};
using IOReturn = int;
constexpr IOReturn kIOReturnSuccess = 0, kIOReturnIOError = 1;
constexpr IOReturn kIOReturnNotReady = 2, kIOReturnBusy = 3;
static std::mutex scheduleLock;
static std::condition_variable scheduleChanged;
static bool pauseRestore, irqPaused, closeRequested;

struct IOWorkLoop {
    using Action = IOReturn (*)(OSObject *, void *, void *, void *, void *);
    std::recursive_mutex gate;
    IOReturn runAction(Action action, OSObject *target, void *arg,
        void *arg1 = nullptr, void *arg2 = nullptr)
    {
        {
            std::lock_guard<std::mutex> lock(scheduleLock);
            if (irqPaused && arg1 != nullptr) {
                closeRequested = true;
                scheduleChanged.notify_one();
            }
        }
        std::lock_guard<std::recursive_mutex> lock(gate);
        return action(target, arg, arg1, arg2, nullptr);
    }
};
struct InterruptHandle : OSObject { IOWorkLoop *workloop; };
using pci_intr_handle_t = InterruptHandle *;
struct IOLock {};
static void IOLockLock(IOLock *) {}
static void IOLockUnlock(IOLock *) {}
static void OSSynchronizeIO() {}
struct mwx_softc {
    mwx_hw_type sc_hwtype;
    bool sc_is_mt7920 = false;
    bool sc_rx_path_strict = false;
    const mwx_queue *sc_rx_ring = nullptr;
    mwx_queue sc_txq, sc_txmcuq, sc_txfwdlq, sc_rxq, sc_rxmcuq, sc_rxfwdlq;
    uint32_t sc_intr_mask, sc_intr_admit, sc_intr_pending, sc_mcu_cmd_irqs, sc_last_mcu_cmd, sc_ser_events;
    uint32_t sc_dma_rebuilding;
    void *sc_intr_to, *sc_dma_to;
    pci_intr_handle_t sc_ih;
    bool sc_suspended, sc_sys_suspended, sc_detaching, sc_resetting, sc_dma_stall_logged;
    bool sc_fw_loaded, sc_syspm_waking, sc_syspm_recovery, sc_syspm_wake_fault;
    bool sc_memh = true;
    bool sc_hard_reset;
    int8_t sc_sta_added = 0;
    volatile int8_t sc_dma_resetting = 0;
    uint32_t sc_dma_reset_gen = 0;
    IOLock *sc_mcu_lock = nullptr;
    struct { mbuf *mcu_m; uint32_t mcu_cmd, mcu_int; int mcu_error; int mcu_done; uint8_t mcu_state; } sc_mcu_wait[16];
    uint32_t sc_dma_stalls, sc_rx_irq_rescues;
    struct { ifnet ic_if; } sc_ic;
    struct { uint32_t shortFrame; } sc_rx_drops;
    uint32_t sc_rx_pkt_event, sc_rx_pkt_txrx_notify, sc_rx_pkt_normal_mcu;
    uint32_t sc_rx_pkt_normal, sc_rx_pkt_unknown, sc_rx_process_events;
};

static uint32_t mwx_intr_calls;
static int operation, failAt, txDone, resetCalls, watchdogArms, freedMbufs;
static std::vector<mwx_queue *> filled, drained, released, txCleaned;
static std::vector<std::pair<uint32_t, uint32_t>> writes;
static std::map<uint32_t, uint32_t> registers;
static bool barLive;
static mwx_queue *replyRing;
static mbuf *replyPacket;
static std::vector<mbuf *> mixedRecords;
static unsigned replyWakes;
static unsigned ordinaryRecords, ordinaryEpilogues, faultEvents, serRequests;
static unsigned moreRxCalls;
static bool inaccessibleAfterDrain, serAfterDrain;
static int queueResult() { return ++operation == failAt ? ENOMEM : 0; }
static void mwx_write(mwx_softc *, uint32_t reg, uint32_t value)
{
    assert(barLive);
    if (reg == MT_WFDMA0_HOST_INT_ENA && value) {
        std::unique_lock<std::mutex> lock(scheduleLock);
        if (pauseRestore) {
            pauseRestore = false;
            irqPaused = true;
            scheduleChanged.notify_all();
            scheduleChanged.wait(lock, [] { return closeRequested; });
        }
    }
    writes.emplace_back(reg, value);
    if (reg == MT_WFDMA0_HOST_INT_STA || reg == MT_MCU_CMD)
        registers[reg] &= ~value;
    else
        registers[reg] = value;
}
static uint32_t mwx_read(mwx_softc *, uint32_t reg) { assert(barLive); return registers[reg]; }
static void mwx_set(mwx_softc *sc, uint32_t reg, uint32_t bits)
{
    mwx_write(sc, reg, mwx_read(sc, reg) | bits);
}
static void mwx_clear(mwx_softc *sc, uint32_t reg, uint32_t bits)
{
    mwx_write(sc, reg, mwx_read(sc, reg) & ~bits);
}
static void mwx_barrier(mwx_softc *) {}
static int mwx_queue_alloc(mwx_softc *, mwx_queue *q, uint32_t count, uint32_t base)
{
    if (int rv = queueResult())
        return rv;
    assert(!q->mq_desc);
    *q = {base, count, 0, q, q, q};
    return 0;
}
static int mwx_queue_fill(mwx_softc *, mwx_queue *q)
{
    assert(q->mq_desc == q);
    filled.push_back(q);
    return queueResult();
}
static void mwx_queue_reset(mwx_softc *, mwx_queue *q) { assert(q->mq_desc == q); q->mq_cons = 0; }
static void mwx_queue_free(mwx_softc *, mwx_queue *q)
{
    if (q->mq_desc)
        released.push_back(q);
    *q = {};
}
static void mwx_txwi_reclaim_all(mwx_softc *) {}
static void mwx_mcu_retire_all(mwx_softc *) {}
static int mwx_dma_disable(mwx_softc *, int)
{
    const int result = queueResult();
    if (!result)
        registers[MT_WFDMA0_GLO_CFG] &= ~(MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN);
    return result;
}
static int mwx_wfsys_reset(mwx_softc *) { ++resetCalls; return queueResult(); }
static void mwx_dma_tx_done(mwx_softc *) { ++txDone; }
static void mwx_dma_tx_cleanup(mwx_softc *, mwx_queue *q) { txCleaned.push_back(q); }
void mwx_dma_rx_process(mwx_softc *, mbuf_list *);
static bool mwx_dma_rx_done(mwx_softc *sc, mwx_queue *q)
{
    drained.push_back(q);
    if (q == replyRing && replyPacket) {
        mbuf_list packets{{replyPacket}};
        packets.packets.insert(packets.packets.end(), mixedRecords.begin(), mixedRecords.end());
        mixedRecords.clear();
        replyPacket = nullptr;
        q->mq_cons = registers[q->mq_regbase + MT_DMA_DMA_IDX];
        const mwx_queue *previous = sc->sc_rx_ring;     // mirrors the production mwx_dma_rx_done
        sc->sc_rx_ring = q;
        mwx_dma_rx_process(sc, &packets);
        sc->sc_rx_ring = previous;
    }
    if (inaccessibleAfterDrain)
        registers[MT_WFDMA0_HOST_INT_STA] = UINT32_MAX;
    if (serAfterDrain) {
        serAfterDrain = false;
        registers[MT_WFDMA0_HOST_INT_STA] |= MT_INT_MCU_CMD;
        registers[MT_MCU_CMD] = MT_MCU_CMD_STOP_DMA_FW_RELOAD;
    }
    if (moreRxCalls) {
        --moreRxCalls;
        return true;
    }
    return false;
}
static bool mwx_request_fullreset(mwx_softc *sc, const char *, uint32_t reason)
{
    assert(reason == MWX_FULLRESET_SER && sc->sc_syspm_wake_fault);
    ++serRequests;
    return false;
}
static void mwx_dump_dma_state(mwx_softc *, const char *) { assert(false); }
static void timeout_add_msec(void **, int) { assert(false); }
static void timeout_add_sec(void **, int) { ++watchdogArms; }

static mbuf *ml_dequeue(mbuf_list *ml)
{
    if (ml->packets.empty())
        return nullptr;
    auto *m = ml->packets.front();
    ml->packets.erase(ml->packets.begin());
    return m;
}
static size_t mbuf_len(mbuf *m) { return m->length; }
static size_t mbuf_pkthdr_len(mbuf *m) { return m->length; }
static int mbuf_copydata(mbuf *m, size_t offset, size_t size, void *out)
{
    assert(offset == 0);
    auto *destination = static_cast<uint8_t *>(out);
    for (; m && size; m = m->next) {
        size_t count = m->length < size ? m->length : size;
        memcpy(destination, m->data, count);
        destination += count;
        size -= count;
    }
    return size ? EINVAL : 0;
}
static void m_freem(mbuf *m)
{
    while (m) {
        auto *next = m->next;
        delete m;
        ++freedMbufs;
        m = next;
    }
}
static mbuf *m_pullup(mbuf *m, size_t len)
{
    if (m->length >= len)
        return m;
    m_freem(m);
    return nullptr;
}
static void m_adj(mbuf *m, int len)
{
    assert(size_t(len < 0 ? -len : len) <= m->length);
    if (len < 0) {
        m->length -= -len;
    } else {
        m->length -= len;
        memmove(m->data, m->data + len, m->length);
    }
}
static void wakeup(void *) { ++replyWakes; }
static void mwx_reset(mwx_softc *sc) { assert(sc->sc_syspm_wake_fault); ++faultEvents; }
static void mt7921_mcu_scan_event(mwx_softc *, mbuf *) { assert(false); }
static void mt7921_mcu_low_power_event(mwx_softc *, mbuf *) { assert(false); }
static void mt7921_mcu_tx_done_event(mwx_softc *, mbuf *) { assert(false); }
static void mwx_mac_tx_free(mwx_softc *, mbuf *m) { ++ordinaryRecords; m_freem(m); }
static void mwx_rx(mwx_softc *, mbuf *m, mbuf_list *) { ++ordinaryRecords; m_freem(m); }
static void mwx_amsdu_schedule(mwx_softc *, mbuf_list *) { ++ordinaryEpilogues; }
static void if_input(ifnet *, mbuf_list *) { ++ordinaryEpilogues; }
"""

CHECKS = r"""
static void assertPrefetch(bool mt7902)
{
    const std::vector<uint32_t> rx = mt7902 ?
        std::vector<uint32_t>{0xd4680, 0xd4684, 0xd4688, 0xd468c} :
        std::vector<uint32_t>{0xd4680, 0xd4688, 0xd468c, 0xd4690, 0xd4694};
    const std::vector<uint32_t> tx = mt7902 ?
        std::vector<uint32_t>{0xd4600, 0xd4604, 0xd4608, 0xd460c, 0xd4610, 0xd4614,
                              0xd4618, 0xd463c, 0xd4640} :
        std::vector<uint32_t>{0xd4600, 0xd4604, 0xd4608, 0xd460c, 0xd4610, 0xd4614,
                              0xd4618, 0xd4640, 0xd4644};
    size_t i = 0;
    for (auto reg : rx) {
        assert(writes.at(i) == std::make_pair(reg, uint32_t(i * 0x400000 + 4)));
        ++i;
    }
    for (auto reg : tx) {
        size_t slot = !mt7902 && i >= 12 ? i + 1 : i;
        assert(writes.at(i) == std::make_pair(reg, uint32_t(slot * 0x400000 + 4)));
        ++i;
    }
    assert(writes.at(i).first == 0xd420c);
}

static void assertIngress(mwx_softc *sc)
{
    uint32_t header = PKT_TYPE_RX_EVENT << MT_RXD0_PKT_TYPE_SHIFT;
    auto *one = new mbuf{1, {}, nullptr};
    auto *three = new mbuf{3, {}, nullptr};
    memcpy(one->data, &header, 1);
    memcpy(three->data, reinterpret_cast<uint8_t *>(&header) + 1, 3);
    one->next = three;
    mbuf_list packets{{new mbuf{0, {}, nullptr}, new mbuf{1, {}, nullptr},
                       new mbuf{2, {}, nullptr}, new mbuf{3, {}, nullptr}, one}};
    freedMbufs = 0;
    mwx_dma_rx_process(sc, &packets);
    assert(freedMbufs == 6 && sc->sc_rx_drops.shortFrame == 4 && sc->sc_rx_pkt_event == 1);
}

static void queueFirmwareReply(mwx_softc *sc, mwx_queue *ring)
{
    constexpr uint32_t command = MCU_UNI_CMD_HIF_CTRL;
    constexpr uint32_t header = PKT_TYPE_RX_EVENT << MT_RXD0_PKT_TYPE_SHIFT;
    constexpr size_t length = sizeof(mwx_mcu_rxd) + sizeof(mt7921_mcu_uni_event);
    static_assert(MT7921_MCU_RXD_SIZE + length <= sizeof(mbuf::data), "reply fits");
    assert(!replyPacket);
    replyRing = ring;
    replyPacket = new mbuf{MT7921_MCU_RXD_SIZE + length, {}, nullptr};
    memcpy(replyPacket->data, &header, sizeof(header));
    auto *desc = reinterpret_cast<mwx_mcu_rxd *>(replyPacket->data + MT7921_MCU_RXD_SIZE);
    desc->len = length;
    desc->eid = MCU_UNI_EVENT_RESULT;
    desc->seq = 1;
    auto *event = reinterpret_cast<mt7921_mcu_uni_event *>(desc + 1);
    event->cid = command & MCU_CMD_FIELD_ID_MASK;
    event->status = 7;
    sc->sc_mcu_wait[1].mcu_cmd = command;
    sc->sc_mcu_wait[1].mcu_state = 1;
    replyWakes = 0;
}

static void assertFirmwareReply(mwx_softc *sc)
{
    auto &slot = sc->sc_mcu_wait[1];
    assert(!sc->sc_fw_loaded && !replyPacket && slot.mcu_m);
    assert(replyWakes == 1 && slot.mcu_done == 1 && slot.mcu_int == 7);
    m_freem(slot.mcu_m);
    slot = {};
    replyRing = nullptr;
}

static void queueRxPathReply(mwx_softc *sc, mwx_queue *ring)
{
    constexpr uint32_t header = PKT_TYPE_RX_EVENT << MT_RXD0_PKT_TYPE_SHIFT;
    constexpr size_t length = sizeof(mwx_mcu_rxd) + sizeof(mwx_rx_path_result);
    static_assert(MT7921_MCU_RXD_SIZE + length <= sizeof(mbuf::data), "reply fits");
    assert(!replyPacket);
    replyRing = ring;
    replyPacket = new mbuf{MT7921_MCU_RXD_SIZE + length, {}, nullptr};
    memcpy(replyPacket->data, &header, sizeof(header));
    auto *desc = reinterpret_cast<mwx_mcu_rxd *>(replyPacket->data + MT7921_MCU_RXD_SIZE);
    desc->len = length;
    desc->eid = MCU_EVENT_EXT;
    desc->ext_eid = 0;
    desc->seq = 1;
    auto *event = reinterpret_cast<mwx_rx_path_result *>(desc + 1);
    event->ext_cid = MCU_GET_EXT_CMD(MCU_EXT_CMD_SET_RX_PATH);
    event->status = 0;
    sc->sc_mcu_wait[1] = {};
    sc->sc_mcu_wait[1].mcu_cmd = MCU_EXT_CMD_SET_RX_PATH;
    sc->sc_mcu_wait[1].mcu_state = 1;
    sc->sc_rx_path_strict = true;
    replyWakes = 0;
}

// The guarded MT7902 SET_RX_PATH completes only from a reply drained from RX0.
static void assertRxPathRing(mwx_softc *sc)
{
    auto &slot = sc->sc_mcu_wait[1];
    for (mwx_queue *ring : {&sc->sc_rxmcuq, &sc->sc_rxq}) {
        queueRxPathReply(sc, ring);
        (void)mwx_dma_rx_done(sc, ring);
        assert(!replyPacket && !slot.mcu_done && !slot.mcu_m && replyWakes == 0 && sc->sc_rx_ring == nullptr);
    }
    queueRxPathReply(sc, &sc->sc_rxfwdlq);
    (void)mwx_dma_rx_done(sc, &sc->sc_rxfwdlq);
    assert(!replyPacket && slot.mcu_done == 1 && slot.mcu_m && slot.mcu_int == 0 && replyWakes == 1 && sc->sc_rx_ring == nullptr);
    m_freem(slot.mcu_m);
    slot = {};
    sc->sc_rx_path_strict = false;
    replyRing = nullptr;
    puts("PASS MT7902 SET_RX_PATH reply completes from RX0 only; WM2 and data-ring copies are dropped");
}

static void queueMixedFirmwareRecords()
{
    ordinaryRecords = ordinaryEpilogues = faultEvents = 0;
    for (uint32_t type : {PKT_TYPE_TXRX_NOTIFY, PKT_TYPE_TXS, PKT_TYPE_NORMAL, PKT_TYPE_RX_EVENT}) {
        auto *m = new mbuf{sizeof(uint32_t), {}, nullptr};
        const uint32_t header = (type << MT_RXD0_PKT_TYPE_SHIFT) |
            (type == PKT_TYPE_RX_EVENT ? (1U << MT_RXD0_PKT_FLAG_SHIFT) : 0U);
        memcpy(m->data, &header, sizeof(header));
        mixedRecords.push_back(m);
    }
    for (uint8_t eid : {MCU_EVENT_SCAN_DONE, MCU_EVENT_TX_DONE, MCU_EVENT_COREDUMP}) {
        auto *m = new mbuf{MT7921_MCU_RXD_SIZE + sizeof(mwx_mcu_rxd), {}, nullptr};
        const uint32_t header = PKT_TYPE_RX_EVENT << MT_RXD0_PKT_TYPE_SHIFT;
        memcpy(m->data, &header, sizeof(header));
        auto *event = reinterpret_cast<mwx_mcu_rxd *>(m->data + MT7921_MCU_RXD_SIZE);
        event->len = sizeof(*event);
        event->eid = eid;
        mixedRecords.push_back(m);
    }
}

static void assertMixedFirmwareRecords(mwx_softc *sc, mwx_queue *ring)
{
    queueFirmwareReply(sc, ring);
    queueMixedFirmwareRecords();
    sc->sc_syspm_waking = true;
    assert(mwx_intr(sc) == 1 && txDone == 0);
    assertFirmwareReply(sc);
    assert(!ordinaryRecords && !ordinaryEpilogues && faultEvents == 1);
    assert(sc->sc_syspm_wake_fault && sc->sc_hard_reset);
    sc->sc_syspm_waking = sc->sc_syspm_wake_fault = false;
}

static void assertRecoveryRouting(mwx_softc *sc)
{
    sc->sc_fw_loaded = false;
    sc->sc_syspm_recovery = true;
    registers[MT_WFDMA_DUMMY_CR] = 0;
    operation = 0;
    failAt = 3; // DMA disable, data refill, then MCU refill failure.
    filled.clear();
    bool rebuild = false;
    sc->sc_ic.ic_if.if_flags = 0;
    assert(mwx_dma_reinit_gated(nullptr, sc, &rebuild, nullptr, nullptr) == kIOReturnSuccess && rebuild);
    assert(mwx_dma_reset(sc, 0) == ENOMEM);
    assert((filled == std::vector<mwx_queue *>{&sc->sc_rxq, &sc->sc_rxmcuq}));
    mwx_syspm_park(sc);
    const uint32_t ringEvents = MT_INT_RX_DONE_WM | MT_INT_RX_DONE_DATA |
        MT7925_INT_TX_DONE_MCU_WM;
    drained.clear();
    txDone = 0;
    for (uint32_t status : {0U, UINT32_MAX, MT_INT_MCU_CMD | ringEvents}) {
        sc->sc_intr_pending = ringEvents;
        registers[MT_WFDMA0_HOST_INT_STA] = status;
        registers[MT_MCU_CMD] = MT_MCU_CMD_WAKE_RX_PCIE;
        (void)mwx_intr(sc);
        assert(registers[MT_WFDMA0_HOST_INT_ENA] == 0 && sc->sc_intr_pending == 0);
        assert(drained.empty() && txDone == 0);
    }

    failAt = 0;
    filled.clear();
    assert(mwx_dma_reset(sc, 0) == 0);
    assert((filled == std::vector<mwx_queue *>{&sc->sc_rxq, &sc->sc_rxmcuq, &sc->sc_rxfwdlq}));
    assert((sc->sc_intr_admit & MT_INT_RX_DONE_WM) != 0 &&
        (sc->sc_intr_admit & MT_INT_RX_DONE_DATA) == 0);
    registers[MT_WFDMA0_HOST_INT_STA] = MT_INT_MCU_CMD | ringEvents;
    registers[MT_MCU_CMD] = MT_MCU_CMD_WAKE_RX_PCIE;
    txCleaned.clear();
    assertMixedFirmwareRecords(sc, &sc->sc_rxfwdlq);
    assert(drained == std::vector<mwx_queue *>{&sc->sc_rxfwdlq});
    assert((txCleaned == std::vector<mwx_queue *>{&sc->sc_txmcuq, &sc->sc_txfwdlq}));
    assert(registers[MT_WFDMA0_HOST_INT_ENA] == sc->sc_intr_admit);
    puts("PASS MT7902 RX0 delivers a reply and coredump from a mixed firmware batch while dropping ordinary work");
    assertRxPathRing(sc);
}

static void assertRecoveryMaskSerialization(mwx_softc *sc)
{
    const auto previousHandle = sc->sc_ih;
    IOWorkLoop loop;
    InterruptHandle handle;
    handle.workloop = &loop;
    sc->sc_ih = &handle;
    sc->sc_syspm_recovery = false;
    mwx_intr_publish(sc, sc->sc_intr_mask);
    registers[MT_WFDMA0_HOST_INT_STA] = 0;
    sc->sc_intr_pending = 0;
    pauseRestore = true;
    irqPaused = closeRequested = false;

    std::thread irq([&] {
        loop.runAction([](OSObject *, void *arg, void *, void *, void *) {
            return mwx_intr(arg);
        }, &handle, sc);
    });
    std::thread worker([&] {
        {
            std::unique_lock<std::mutex> lock(scheduleLock);
            scheduleChanged.wait(lock, [] { return irqPaused; });
        }
        mwx_intr_publish(sc, 0);
        // Also release the test when publication bypasses runAction.
        std::lock_guard<std::mutex> lock(scheduleLock);
        closeRequested = true;
        scheduleChanged.notify_one();
    });
    irq.join();
    worker.join();
    assert(sc->sc_intr_admit == 0 && registers[MT_WFDMA0_HOST_INT_ENA] == 0);
    irqPaused = closeRequested = false;
    sc->sc_ih = previousHandle;
    puts("PASS in-flight IRQ drains before worker closes ring admission");
}

static void assertSerFaultLatches(mwx_softc *sc)
{
    mwx_intr_publish(sc, mwx_intr_firmware_mask(sc));
    sc->sc_syspm_waking = true;
    serRequests = 0;
    for (bool deferred : {false, true}) {
        sc->sc_syspm_wake_fault = false;
        serAfterDrain = deferred;
        registers[MT_WFDMA0_HOST_INT_STA] = deferred ? MT_INT_RX_DONE_WM : MT_INT_MCU_CMD;
        registers[MT_MCU_CMD] = deferred ? 0 : MT_MCU_CMD_STOP_DMA;
        assert(mwx_intr(sc) == 1 && sc->sc_syspm_wake_fault);
    }
    assert(serRequests == 2);
    sc->sc_syspm_waking = sc->sc_syspm_wake_fault = false;
    puts("PASS both IRQ passes latch firmware SER during wake before requesting reset");
}

static void assertPendingWakeValidation(mwx_softc *sc, mwx_queue *ring)
{
    sc->sc_ic.ic_if.if_flags = 0;
    sc->sc_syspm_waking = true;
    sc->sc_syspm_wake_fault = sc->sc_hard_reset = false;
    sc->sc_fw_loaded = true;
    mwx_dma_enable(sc);
    registers[MT_CONN_ON_MISC] = MT_TOP_MISC2_FW_N9_RDY;
    registers[MT_WFDMA0_HOST_INT_STA] = 0;
    registers[MT_MCU_CMD] = 0;
    sc->sc_intr_pending = 0;
    for (auto *q : {&sc->sc_rxfwdlq, &sc->sc_rxmcuq})
        registers[q->mq_regbase + MT_DMA_DMA_IDX] = q->mq_cons = 0;
    auto &index = registers[ring->mq_regbase + MT_DMA_DMA_IDX];
    auto verify = [&] {
        return sc->sc_ih->workloop->runAction([](OSObject *, void *arg, void *, void *, void *) {
            return mwx_syspm_verify_wake(static_cast<mwx_softc *>(arg));
        }, sc->sc_ih, sc);
    };
    index = 1;
    queueFirmwareReply(sc, ring);
    assert(verify() == 0 && replyWakes == 1 && ring->mq_cons == 1);
    m_freem(sc->sc_mcu_wait[1].mcu_m);
    sc->sc_mcu_wait[1] = {};
    index = 2;
    assert(verify() == EAGAIN); // The bounded drain found work and could not consume it.
    index = UINT32_MAX;
    assert(verify() == EAGAIN);
    index = ring->mq_cons;
    for (uint32_t reg : {MT_WFDMA0_HOST_INT_STA, MT_MCU_CMD}) {
        registers[reg] = UINT32_MAX;
        assert(verify() == EAGAIN);
        registers[reg] = 0;
    }

    registers[MT_MCU_CMD] = MT_MCU_CMD_STOP_DMA;
    assert(verify() == EAGAIN && sc->sc_syspm_wake_fault);
    assert(registers[MT_MCU_CMD] == 0 && registers[MT_WFDMA0_HOST_INT_ENA] == sc->sc_intr_admit);
    sc->sc_syspm_wake_fault = false;

    index = 2;
    queueFirmwareReply(sc, ring);
    queueMixedFirmwareRecords();
    assert(verify() == EAGAIN && sc->sc_syspm_wake_fault && faultEvents == 1);
    assertFirmwareReply(sc);
    assert(!ordinaryRecords && !ordinaryEpilogues && sc->sc_intr_admit == mwx_intr_firmware_mask(sc));
    sc->sc_syspm_waking = sc->sc_syspm_wake_fault = false;
    puts("PASS wake validation drains pending MCU work, rejects faults, invalid samples and undrained work");
}

static void assertDeferredFirmwareIrq(mwx_softc *sc)
{
    mwx_intr_publish(sc, mwx_intr_firmware_mask(sc));
    const uint32_t expectedMask = sc->sc_intr_admit;
    registers[MT_WFDMA0_HOST_INT_STA] = MT_INT_RX_DONE_WM;
    moreRxCalls = 4;
    drained.clear();
    assert(mwx_intr(sc) == 1 && moreRxCalls == 0 && drained.size() == 4);
    assert(sc->sc_intr_pending == MT_INT_RX_DONE_WM &&
        registers[MT_WFDMA0_HOST_INT_ENA] == expectedMask);
    mwx_intr_publish(sc, 0);
    assert(sc->sc_intr_pending == 0 && mwx_intr(sc) == 0 && drained.size() == 4);

    mwx_intr_publish(sc, expectedMask);
    registers[MT_WFDMA0_HOST_INT_STA] = MT_INT_RX_DONE_WM;
    inaccessibleAfterDrain = true;
    drained.clear();
    assert(mwx_intr(sc) == 1 &&
        drained == std::vector<mwx_queue *>{&sc->sc_rxfwdlq});
    assert(sc->sc_intr_pending == 0 && registers[MT_WFDMA0_HOST_INT_ENA] == expectedMask);
    inaccessibleAfterDrain = false;
    registers[MT_WFDMA0_HOST_INT_STA] = 0;
    puts("PASS interrupt budget defers RX work, closure discards it, and all-ones recheck drains nothing");
}

static void assertLegacyFirmwareRouting(mwx_softc *sc)
{
    sc->sc_fw_loaded = false;
    mwx_dma_enable(sc);
    const uint32_t expected = MT_INT_RX_DONE_WM | MT_INT_RX_DONE_WM2 |
        MT_INT_TX_DONE_FWDL | MT_INT_TX_DONE_MCU_WM | MT_INT_MCU_CMD;
    assert(sc->sc_intr_admit == expected);
    registers[MT_WFDMA0_HOST_INT_STA] = expected & ~MT_INT_MCU_CMD;
    registers[MT_WFDMA0_HOST_INT_STA] |= MT_INT_RX_DONE_DATA | HOST_TX_DONE_INT_ENA1;
    txCleaned.clear();
    drained.clear();
    txDone = 0;
    assertMixedFirmwareRecords(sc, &sc->sc_rxmcuq);
    assert((drained == std::vector<mwx_queue *>{&sc->sc_rxfwdlq, &sc->sc_rxmcuq}));
    assert((txCleaned == std::vector<mwx_queue *>{&sc->sc_txmcuq, &sc->sc_txfwdlq}));
    puts("PASS legacy WM2 RX4 delivers a reply and coredump from a mixed firmware batch while dropping ordinary work");
}

int main()
{
    for (uint16_t id : {0x7902, 0x7961, 0x7922}) {
        const bool mt7902 = id == 0x7902;
        mwx_softc sc{};
        IOWorkLoop loop;
        InterruptHandle handle;
        handle.workloop = &loop;
        sc.sc_ih = &handle;
        configure(&sc, id);
        assert(sc.sc_intr_mask == uint32_t(mt7902 ? 0x2607fff5 : 0x2c47fff5));
        barLive = true;
        sc.sc_fw_loaded = true;
        writes.clear();
        registers.clear();
        operation = failAt = 0;
        assert(mwx_dma_alloc(&sc) == 0 && operation == 9);
        if (sc.sc_txmcuq.mq_regbase != uint32_t(mt7902 ? 0xd43f0 : 0xd4410)) {
            puts("CONTRACT VIOLATION MCU TX ring selection");
            return 42;
        }
        assert(sc.sc_txfwdlq.mq_regbase == 0xd4400);
        assert(sc.sc_rxfwdlq.mq_regbase == 0xd4500 && sc.sc_rxfwdlq.mq_count == (mt7902 ? 512 : 16));
        assert(sc.sc_rxmcuq.mq_regbase == 0xd4540 && sc.sc_rxmcuq.mq_desc != sc.sc_rxfwdlq.mq_desc);
        assert(sc.sc_rxq.mq_regbase == 0xd4520);
        assertPrefetch(mt7902);
        assert(registers[MT_WFDMA0_HOST_INT_ENA] == sc.sc_intr_mask);
        const auto trace = writes;
        std::vector<std::pair<uint32_t, uint32_t>> resetTrace = {
            {MT_WFDMA0_HOST_INT_ENA, 0},
        };
        resetTrace.insert(resetTrace.end(), trace.begin(), trace.end());
        const std::vector<std::pair<uint32_t, uint32_t>> quiesceOnly = {
            {MT_WFDMA0_HOST_INT_ENA, 0},
        };
        for (int full : {0, 1}) {
            operation = resetCalls = 0;
            writes.clear();
            filled.clear();
            registers.clear();
            assert(mwx_dma_reset(&sc, full) == 0 && resetCalls == full);
            assert((filled == std::vector<mwx_queue *>{&sc.sc_rxq, &sc.sc_rxmcuq, &sc.sc_rxfwdlq}));
            assert(writes == resetTrace);
            for (int fault = 1; fault <= 4 + full; ++fault) {
                operation = 0;
                failAt = fault;
                writes.clear();
                assert(mwx_dma_reset(&sc, full) == ENOMEM && writes == quiesceOnly);
            }
            failAt = 0;
        }
        assert(mwx_dma_reset(&sc, 0) == 0);
        registers[MT_WFDMA0_HOST_INT_STA] = MT_INT_RX_DONE_WM | MT_INT_RX_DONE_WM2 |
            MT_INT_RX_DONE_DATA | (mt7902 ? HOST_TX_DONE_INT_ENA15 : HOST_TX_DONE_INT_ENA17);
        auto expected = std::vector<mwx_queue *>{&sc.sc_rxfwdlq};
        if (!mt7902)
            expected.push_back(&sc.sc_rxmcuq);
        expected.push_back(&sc.sc_rxq);
        drained.clear();
        txDone = 0;
        assert(mwx_intr(&sc) == 1 && txDone == 1 && drained == expected);
        assert(registers[MT_WFDMA0_HOST_INT_STA] == uint32_t(mt7902 ? MT_INT_RX_DONE_WM2 : 0));

        registers[sc.sc_rxmcuq.mq_regbase + MT_DMA_DMA_IDX] = 1;
        registers[sc.sc_rxfwdlq.mq_regbase + MT_DMA_DMA_IDX] = 1;
        if (mt7902)
            expected = {&sc.sc_rxfwdlq};
        else
            expected = {&sc.sc_rxmcuq, &sc.sc_rxfwdlq};
        drained.clear();
        watchdogArms = 0;
        mwx_dma_timeo(&sc);
        assert(drained == expected && watchdogArms == 1);
        assertIngress(&sc);
        if (mt7902) {
            assertRecoveryRouting(&sc);
            assertSerFaultLatches(&sc);
            assertDeferredFirmwareIrq(&sc);
            assertRecoveryMaskSerialization(&sc);
        } else {
            assertLegacyFirmwareRouting(&sc);
        }
        assertPendingWakeValidation(&sc, mt7902 ? &sc.sc_rxfwdlq : &sc.sc_rxmcuq);
        barLive = false;
        sc.sc_suspended = true;
        assert(mwx_intr(&sc) == 0);
        mwx_dma_timeo(&sc);
        released.clear();
        mwx_dma_free(&sc);
        assert(released.size() == 6);
        mwx_dma_free(&sc);
        assert(released.size() == 6);
        for (int fault = 1; fault <= 9; ++fault) {
            operation = 0;
            failAt = fault;
            assert(mwx_dma_alloc(&sc) == ENOMEM);
            mwx_dma_free(&sc);
        }
    }
    puts("PASS DMA routing, reset, interrupt, watchdog and RX ingress");
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    out = args.output.absolute()
    out.mkdir()
    code = fixture(args.source)
    anchor = "is_mt7902 ? MT7902_TX_MCU_RING_BASE : MT_TX_MCU_RING_BASE"
    if code.count(anchor) != 1:
        raise ValueError("MCU TX ring mutation anchor changed")
    for name, source, exit_code, marker in (
        ("dma-routing", code, 0, "PASS DMA routing"),
        ("wrong-ring", code.replace(anchor, "MT_TX_MCU_RING_BASE"), 42, "CONTRACT VIOLATION MCU TX ring selection"),
    ):
        cpp = out / f"{name}.cpp"
        exe = out / name
        cpp.write_text(source)
        compiler = ["clang++", "-std=c++14", "-save-temps=obj", "-g",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", str(cpp), "-o", str(exe)]
        with (out / f"{name}-compile.log").open("x") as log:
            log.write(repr(compiler) + "\n")
            log.flush()
            subprocess.run(compiler, stdout=log, stderr=subprocess.STDOUT, check=True)
        result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
        (out / f"{name}-run.log").write_text(result.stdout + result.stderr)
        if result.returncode != exit_code or marker not in result.stdout:
            print(f"ERROR {name}, exit {result.returncode}; see {out}", file=sys.stderr)
            return 1
        print(result.stdout, end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
