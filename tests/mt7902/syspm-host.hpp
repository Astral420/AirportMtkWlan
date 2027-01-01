#include <array>
#include <cassert>
#include <cerrno>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <chrono>
#include <cstdlib>
#include <map>
#include <atomic>
#include <functional>
#include <cstring>
static void *current_thread() { static thread_local int identity; return &identity; }

#define AIRPORT_WCL 1
struct mwx_softc;
struct ifqueue {};
struct ifnet {
    int if_flags = 0;
    void *if_softc = nullptr;
    int if_timer = 0;
    unsigned if_oerrors = 0;
    ifqueue if_snd;
};
enum { IEEE80211_EVT_DRIVER_RESET_BEGIN, IEEE80211_EVT_DRIVER_READY, IEEE80211_EVT_DRIVER_STOPPED };
struct ieee80211com {
    struct { ifnet ac_if; } ic_ac;
    bool ic_wcl_mac_reconfig = false;
    void (*ic_event_handler)(ieee80211com *, int, void *) = nullptr;
    int ic_state = 0;
    int ic_opmode = 0;
    void *ic_bss = nullptr;
    uint32_t ic_xflags = 0;
    int ic_mgtq = 0;
};
#define ic_if ic_ac.ac_if
enum { IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH, IEEE80211_S_ASSOC, IEEE80211_S_RUN };
enum { IEEE80211_M_IBSS, IEEE80211_M_STA, IEEE80211_M_HOSTAP, IEEE80211_M_MONITOR };
#define IEEE80211_F_TX_MGMT_ONLY 0x1u
#define IEEE80211_FC0_SUBTYPE_DEAUTH 0xc0
#define IEEE80211_REASON_AUTH_LEAVE 3
struct mbuf {};
struct IOLock {};
static void IOLockLock(IOLock *) {}
static void IOLockUnlock(IOLock *) {}
struct Wait { int mcu_done = 0; mbuf *mcu_m = nullptr; uint32_t mcu_int = 0, mcu_cmd = 0; int mcu_error = 0; uint8_t mcu_state = 0; };
struct mwx_queue {
    void *mq_map = (void *)1;
    uint32_t mq_regbase = 24, mq_count = 8, mq_cons = 0;
};
using Queue = mwx_queue;
static void *defaultInterruptHandle();

struct mwx_softc {
    ieee80211com sc_ic;
    mwx_softc *sc_st = this;
    mwx_softc() { sc_ic.ic_if.if_softc = this; }
    bool sc_fw_loaded = true, sc_memh = true;
    bool sc_sys_suspended = false, sc_suspended = false;
    bool sc_syspm_recovery = false, sc_syspm_waking = false;
    bool sc_hard_reset = false, sc_detaching = false, sc_syspm_want = false;
    bool sc_syspm_legacy = false, sc_syspm_wake_fault = false;
    int sc_resetting = 0, sc_fw_restart = 0, sc_fullreset_last_reason = 0;
    int sc_full_resets = 0, sc_fullreset_task = 0;
    int sc_stopping = 0;
    int8_t sc_sta_added = 0;
    volatile int8_t sc_dma_resetting = 0;
    uint32_t sc_dma_reset_gen = 0, sc_scan_gen = 0, sc_assoc_gen = 0;
    IOLock *sc_mcu_lock = nullptr;
    uint32_t sc_iface_changing = 0, sc_iface_change_seq = 0, sc_dma_rebuilding = 0;
    int sc_hwtype = 7902, sc_tag = 1, sc_syspm_last_step = 0, sc_mcu_timeouts = 0;
    int sc_syspm_dma_reinit = 0, sc_syspm_fw_reloads = 0, sc_reset_task = 0;
    int sc_reset_to = 0, sc_nswq = 1;
    uint8_t sc_syspm_request = 0;
    int sc_syspm_suspends = 0, sc_syspm_resumes = 0, sc_syspm_result = 0;
    int sc_syspm_failures = 0, sc_syspm_last_error = 0, sc_syspm_task = 0;
    uint32_t sc_syspm_dma_busy = 0, sc_intr_mask = 0x5f, sc_intr_admit = 0;
    uint32_t sc_intr_pending = 0;
    bool sc_mac_repair = false, sc_output_blocked = false;
    bool sc_mac_active = false, sc_mac_transition = false;
    bool sc_frontend_closing = false;
    void *sc_ih = defaultInterruptHandle();
    Queue sc_txq, sc_txmcuq, sc_txfwdlq, sc_rxq, sc_rxmcuq, sc_rxfwdlq;
    Wait sc_mcu_wait[16];
};

#define KASSERT assert
#define DEVNAME(sc) "mwx0"
#define MSEC_TO_NSEC(ms) ((ms) * 1000000)
#define nitems(a) (sizeof(a) / sizeof((a)[0]))
#define __packed __attribute__((packed))
#define MWX_DEV_LOG(...) ((void)0)
#define MWX_LOG(...) ((void)0)
#define DPRINTF(...) ((void)0)
#define OSSynchronizeIO() ((void)0)
using SInt32 = int32_t;
using IOReturn = int;
constexpr IOReturn kIOReturnSuccess = 0, kIOReturnNotAttached = -1;
constexpr IOReturn kIOReturnIOError = -2, kIOReturnTimeout = -3;
constexpr IOReturn kIOReturnError = -4, kIOReturnNotReady = -5;
constexpr IOReturn kIOReturnBusy = -6;
constexpr int MT_WFDMA_DUMMY_CR = 1, MT_CONN_ON_MISC = 2;
constexpr int MT_CONN_ON_LPCTL = 3, MT_WFDMA0_HOST_INT_ENA = 4;
constexpr int MT_MCU2HOST_SW_INT_ENA = 5, MT_PCIE_MAC_INT_ENABLE = 6;
constexpr int MT_WFDMA0_GLO_CFG = 7;
constexpr int MT_WFDMA0_HOST_INT_STA = 8, MT_MCU_CMD = 9, MT_DMA_DMA_IDX = 0;
constexpr uint32_t MT_WFDMA_NEED_REINIT = 0x4, MT_TOP_MISC2_FW_N9_RDY = 0x8;
constexpr uint32_t MT_WFDMA0_GLO_CFG_TX_DMA_EN = 0x10;
constexpr uint32_t MT_WFDMA0_GLO_CFG_RX_DMA_EN = 0x20;
constexpr uint32_t MT_WFDMA0_GLO_CFG_TX_DMA_BUSY = 0x40;
constexpr uint32_t MT_WFDMA0_GLO_CFG_RX_DMA_BUSY = 0x80;
constexpr uint32_t MT_MCU_CMD_WAKE_RX_PCIE = 1, MT_MCU_CMD_STOP_DMA = 2;
constexpr uint32_t MT_MCU_CMD_STOP_DMA_FW_RELOAD = 4;
constexpr uint32_t MT_MCU_EVENT_MASK = MT_MCU_CMD_WAKE_RX_PCIE |
    MT_MCU_CMD_STOP_DMA | MT_MCU_CMD_STOP_DMA_FW_RELOAD;
constexpr uint32_t MT_INT_RX_DONE_WM = 0x1, MT_INT_RX_DONE_WM2 = 0x2;
constexpr uint32_t MT_INT_TX_DONE_FWDL = 0x4, HOST_TX_DONE_INT_ENA15 = 0x8;
constexpr uint32_t MT_INT_MCU_CMD = 0x10, MT_INT_TX_DONE_MCU_WM = 0x20;
constexpr int MWX_HW_MT7921 = 7921, MWX_HW_MT7922 = 7922, MWX_HW_MT7902 = 7902;
constexpr int IFF_RUNNING = 1, IFF_UP = 2;

struct OSObject {};
struct IONetworkInterface {};
static IOReturn mwx_syspm_quiesce_gated(OSObject *, void *, void *, void *, void *);
static IOReturn mwx_syspm_unquiesce_gated(OSObject *, void *, void *, void *, void *);
static IOReturn mwx_dma_reinit_gated(OSObject *, void *, void *, void *, void *);
static IOReturn mwx_dma_rebuild_gated(OSObject *, void *, void *, void *, void *);
static IOReturn mwx_syspm_complete_gated(OSObject *, void *, void *, void *, void *);
static uint32_t mwx_intr_firmware_mask(mwx_softc *);
static void mwx_intr_publish(mwx_softc *, uint32_t);
static IOReturn mwx_stop_prepare_gated(OSObject *, void *, void *, void *, void *);
static IOReturn mwx_stop_begin(mwx_softc *, struct mwx_stop_ctx *, uint32_t);
int mwx_dma_disable(struct mwx_softc *, int);

static int sendError, ownError, quiesceError, unquiesceError, dmaReinitError, fwOwnError;
static int enableError, inits;
static int flrCalls, flrError, drvOwnRetryCalls, drvOwnRetryError, initHwCalls, gloWrites;
static bool timeout, ready, reloadReady, dmaBusy, reloadRegisterInaccessible;
static bool dummyFailsInGated, gloInaccessible;
static bool flrClearsMisc, initHwFailFirst, initHwFailLeavesMisc;
static uint32_t status, dummyCr;
static int sends, sleeps, freed, resets, deepSleep, fwOwn, disabledAspm, stopped;
static int taskRemoved, timeoutRemoved, fullreset, writes, reads, gated;
static int quiesce, unquiesce, reinitRuns, dmaResets, polls, refills;
static uint32_t glo, hostIntEna, pcieIntEna, mcuIntEna, postedHost, postedMcu, dmaIndex;
static mwx_softc *queuedPower;
static void (*wakeOverlapProbe)(mwx_softc *);
static void (*beforeWorker)(mwx_softc *);
static void (*afterWorker)(mwx_softc *);
static void (*beforePublication)(mwx_softc *);
static void (*beforeRebuild)();
static void (*interfaceInitProbe)();
static void (*interfaceStopProbe)();
static void (*powerSleepProbe)();
static void (*dmaPollProbe)();
static void (*taskAddProbe)(mwx_softc *);
static thread_local bool onEventThread;
static bool rejectTask, deferWorker, powerQueued, legacyMode, threadedPower;
static bool syspmPolicyExplicit, syspmArgPresent;
static int syspmArgValue;
static bool nullMainGate;
static unsigned hostSleepDeadlineMs;
static int commandSleeps;
static int stopPrepareError;
static int powerSleeps;
static int mgmtSends, mgmtOnlySends, txStarts, mgmtOnlyStarts, dataStarts;
static int amsduPurges, prepareRuns, outsideGateDelays;
static thread_local int gatedDepth;
static bool txHasRoom = true, lastStopDeauth, lastStopTxFull;
static std::array<uint8_t, 16> req;
static mbuf response;

struct IOWorkLoop {
    bool inGate() const { return gatedDepth != 0; }
    using Action = IOReturn (*)(OSObject *, void *, void *, void *, void *);
    std::recursive_mutex gate;
    bool onThread() const { return onEventThread; }
    IOReturn runAction(Action action, OSObject *target, void *arg,
        void *arg1 = nullptr, void *arg2 = nullptr)
    {
        if (action == mwx_stop_prepare_gated && stopPrepareError) return stopPrepareError;
        if (action == mwx_syspm_complete_gated && beforePublication)
            beforePublication(static_cast<mwx_softc *>(arg));
        if (action == mwx_dma_rebuild_gated && beforeRebuild)
            beforeRebuild();
        std::lock_guard<std::recursive_mutex> lock(gate);
        if (action == mwx_syspm_quiesce_gated) ++quiesce;
        else if (action == mwx_syspm_unquiesce_gated) ++unquiesce;
        else if (action == mwx_dma_reinit_gated) ++reinitRuns;
        else if (action == mwx_stop_prepare_gated) ++prepareRuns;
        ++gated;
        if ((action == mwx_syspm_quiesce_gated && quiesceError) ||
            (action == mwx_syspm_unquiesce_gated && unquiesceError))
            return kIOReturnIOError;
        ++gatedDepth;
        IOReturn status = action(target, arg, arg1, arg2, nullptr);
        --gatedDepth;
        return status;
    }
};
/* Production's compat layer makes the interrupt handle an OSObject. */
struct pci_intr_handle : OSObject {
    explicit pci_intr_handle(IOWorkLoop *loop = nullptr) : workloop(loop) {}
    IOWorkLoop *workloop;
};
typedef pci_intr_handle *pci_intr_handle_t;
static IOWorkLoop workloop;
static pci_intr_handle interruptHandle{&workloop};
static void *defaultInterruptHandle() { return &interruptHandle; }

using IOCommandGateAction = IOReturn (*)(OSObject *, void *, void *, void *, void *);
static std::condition_variable_any pmEvents;
static std::map<void *, unsigned> pmWakes;
static constexpr int THREAD_UNINT = 0, THREAD_AWAKENED = 0, kMillisecondScale = 1;
static void clock_interval_to_deadline(unsigned ms, int, uint64_t *out) {
    unsigned effective = hostSleepDeadlineMs ? hostSleepDeadlineMs : ms;
    *out = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() + effective;
}
struct IOCommandGate {
    IOReturn runAction(IOCommandGateAction fn, void *a = nullptr, void *b = nullptr) { return workloop.runAction(fn, nullptr, a, b); }
    void commandWakeup(void *event) { ++pmWakes[event]; pmEvents.notify_all(); }
    int commandSleep(void *event, uint64_t deadline, int) {
        assert(gatedDepth && !workloop.onThread());
        ++commandSleeps;
        auto seq = pmWakes[event]; int saved = gatedDepth; gatedDepth = 0;
        for (int i = 1; i < saved; ++i) workloop.gate.unlock();
        std::unique_lock<std::recursive_mutex> lock(workloop.gate, std::adopt_lock);
        bool awake = pmEvents.wait_until(lock, std::chrono::steady_clock::time_point(std::chrono::milliseconds(deadline)), [&] { return pmWakes[event] != seq; });
        lock.release(); for (int i = 1; i < saved; ++i) workloop.gate.lock();
        gatedDepth = saved; return awake ? 0 : 1;
    }
};
static IOCommandGate pmGate;
static void wakeup(void *event) { pmGate.commandWakeup(event); }
static bool rejectAllocations = false;
static void *IOMalloc(size_t n) { return rejectAllocations ? nullptr : calloc(1,n); }
static void IOFree(void *p, size_t) { free(p); }
class MtkMwx {
public:
    mwx_softc *com;
    IOCommandGate *getMainCommandGate() { return nullMainGate ? nullptr : &pmGate; }
    IOWorkLoop *getMainWorkLoop() { return &workloop; }
    IOReturn legacyPower(bool);
    IOReturn runInterfaceWork(uint32_t, bool, bool = false);
    IOReturn systemPower(bool);
    IOReturn enable(IONetworkInterface *);
    IOReturn disable(IONetworkInterface *);
    void suspend();
    void resume();
};

// glibc's <endian.h> defines htole16 as a macro; drop it so this host
// definition is used identically on both host libc flavors.
#undef htole16
static uint16_t htole16(uint16_t value) { return value; }
static void m_freem(mbuf *m) { assert(m == &response); ++freed; }
static void tsleep_nsec(Wait *, int, const char *, int ns)
{
    assert(ns == MSEC_TO_NSEC(10));
    ++sleeps;
}
static void mwx_reset(mwx_softc *) { ++resets; }
static int mwx_mcu_send_msg(mwx_softc *sc, uint32_t cmd, void *data, size_t len, int *seq)
{
    assert(cmd == MCU_UNI_CMD_HIF_CTRL);
    assert(len == req.size());
    assert(seq != nullptr);
    auto bytes = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < len; ++i)
        req[i] = bytes[i];
    ++sends;
    if (!req[8] && wakeOverlapProbe)
        wakeOverlapProbe(sc);
    if (sendError != 0)
        return sendError;
    *seq = 9;
    sc->sc_mcu_wait[*seq] = timeout ? Wait{} : Wait{1, &response, status};
    return 0;
}
int mwx_mcu_wait_resp_int(mwx_softc *, uint32_t, int, uint32_t *, bool = true, unsigned = 0);
static void delay(int);
static void mwx_start(ifnet *ifp)
{
    mwx_softc *sc = static_cast<mwx_softc *>(ifp->if_softc);
    ++txStarts;
    if (sc->sc_ic.ic_xflags & IEEE80211_F_TX_MGMT_ONLY) {
        ++mgmtOnlyStarts;
        assert(gatedDepth > 0);
    } else {
        ++dataStarts;
    }
}
static inline int mwx_tx_has_room(mwx_softc *, unsigned int)
{
    return txHasRoom ? 1 : 0;
}
static bool mq_empty(void *) { return true; }
static IOReturn mwx_reset_admit_gated(OSObject *, void *, void *, void *, void *) { return kIOReturnNotReady; }
static IOReturn mwx_iface_release_gated(OSObject *, void *arg, void *, void *, void *) { static_cast<mwx_softc *>(arg)->sc_iface_changing = 0; return kIOReturnSuccess; }
static void mwx_stop_finish(mwx_softc *sc, mwx_stop_ctx *ctx) {
    assert(gatedDepth == 0);
    if (interfaceStopProbe) interfaceStopProbe();
    lastStopDeauth = ctx->deauth_attempted; lastStopTxFull = ctx->tx_full;
    if (ctx->deauth_attempted) { delay(30000); ++outsideGateDelays; }
    ++stopped; sc->sc_ic.ic_if.if_flags &= ~IFF_RUNNING;
}
static void ifq_clr_oactive(ifqueue *) { assert(gatedDepth > 0); }
static void mwx_amsdu_purge(mwx_softc *)
{
    assert(gatedDepth > 0);
    ++amsduPurges;
}
#define IEEE80211_SEND_MGMT(ic, ni, type, reason) \
    (++mgmtSends, mgmtOnlySends += (((ic)->ic_xflags & IEEE80211_F_TX_MGMT_ONLY) != 0), \
     (void)(ni), (void)(type), (void)(reason), 0)
static void mwx_stop(ifnet *ifp)
{
    if (interfaceStopProbe)
        interfaceStopProbe();
    mwx_softc *sc = static_cast<mwx_softc *>(ifp->if_softc);
    struct mwx_stop_ctx ctx = {};
    if (mwx_stop_begin(sc, &ctx, 0) == kIOReturnSuccess) {
        lastStopDeauth = ctx.deauth_attempted;
        lastStopTxFull = ctx.tx_full;
        if (ctx.deauth_attempted) {
            /* The production worker keeps the wire delay outside the gate. */
            delay(30 * 1000);
            ++outsideGateDelays;
        }
        ifp->if_flags &= ~IFF_RUNNING;
    }
    ++stopped;
}
static int mwx_ensure_drv_own(mwx_softc *, const char *ctx)
{
    if (ctx && strcmp(ctx, "fullreset-retry") == 0) {
        ++drvOwnRetryCalls;
        return drvOwnRetryError ? drvOwnRetryError : ownError;
    }
    return ownError;
}
static int mwx_pci_flr(mwx_softc *, int)
{
    assert(gatedDepth == 0);
    assert((glo & (MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN)) == 0);
    ++flrCalls;
    if (flrClearsMisc)
        ready = false;
    return flrError;
}
static void mwx_mcu_set_deep_sleep(mwx_softc *, int enabled)
{
    if (enabled)
        ++deepSleep;
}
static int mwx_mcu_fw_pmctrl(mwx_softc *) { ++fwOwn; return fwOwnError; }
static int mwx_mcu_drv_pmctrl(mwx_softc *) { return ownError; }
static void mwx_pci_disable_aspm(mwx_softc *, int) { ++disabledAspm; }
static void mwx_barrier(mwx_softc *) {}
static int splnet() { return 0; }
static void splx(int) {}
static void mwx_scan_reset_rx_deaf(mwx_softc *) {}
static void mwx_txwi_reclaim_all(mwx_softc *) {}
static void mwx_mcu_retire_all(mwx_softc *) {}
static uint64_t mwx_now_us() { return 0; }
static uint32_t mwx_read(mwx_softc *, uint32_t reg)
{
    ++reads;
    switch (reg) {
    case MT_CONN_ON_MISC:
        if (fullreset && reloadRegisterInaccessible)
            return UINT32_MAX;
        return ready ? MT_TOP_MISC2_FW_N9_RDY : 0;
    case MT_WFDMA_DUMMY_CR:
        if (dummyFailsInGated && reinitRuns > 0)
            return UINT32_MAX;
        return dummyCr;
    case MT_WFDMA0_GLO_CFG:
        if (gloInaccessible)
            return UINT32_MAX;
        return dmaBusy ? (glo | MT_WFDMA0_GLO_CFG_TX_DMA_BUSY |
            MT_WFDMA0_GLO_CFG_RX_DMA_BUSY) : glo;
    case MT_CONN_ON_LPCTL:
        return 0;
    case MT_WFDMA0_HOST_INT_ENA:
        return hostIntEna;
    case MT_WFDMA0_HOST_INT_STA:
        return postedHost;
    case MT_MCU_CMD:
        return postedMcu;
    case 24 + MT_DMA_DMA_IDX:
        return dmaIndex;
    case MT_MCU2HOST_SW_INT_ENA:
        return mcuIntEna;
    case MT_WFDMA0_GLO_CFG_EXT0:
    case MT_DMASHDL_SW_CONTROL:
    case MT_WFDMA0_RST:
        return 0;
    case MT_PCIE_MAC_INT_ENABLE:
        return pcieIntEna;
    default:
        assert(false);
        return 0;
    }
}
static int mwx_intr(mwx_softc *sc)
{
    /* The DMA fixture drives these same pending sources through the real ISR. */
    assert(sc->sc_intr_admit == mwx_intr_firmware_mask(sc));
    if (postedMcu & (MT_MCU_CMD_STOP_DMA | MT_MCU_CMD_STOP_DMA_FW_RELOAD))
        sc->sc_syspm_wake_fault = true;
    if (dmaIndex != sc->sc_rxfwdlq.mq_cons) {
        sc->sc_syspm_wake_fault = true;
        sc->sc_rxfwdlq.mq_cons = sc->sc_rxmcuq.mq_cons = dmaIndex;
    }
    postedHost = postedMcu = sc->sc_intr_pending = 0;
    return 1;
}
static void mwx_write(mwx_softc *, uint32_t reg, uint32_t value)
{
    ++writes;
    switch (reg) {
    case MT_WFDMA0_GLO_CFG:
        ++gloWrites;
        glo = value & ~(MT_WFDMA0_GLO_CFG_TX_DMA_BUSY | MT_WFDMA0_GLO_CFG_RX_DMA_BUSY);
        break;
    case MT_WFDMA0_HOST_INT_ENA: hostIntEna = value; break;
    case MT_PCIE_MAC_INT_ENABLE: pcieIntEna = value; break;
    case MT_MCU2HOST_SW_INT_ENA: mcuIntEna = value; break;
    default: break;
    }
}
static void mwx_set(mwx_softc *sc, uint32_t reg, uint32_t bits)
{
    mwx_write(sc, reg, mwx_read(sc, reg) | bits);
}
static void mwx_clear(mwx_softc *sc, uint32_t reg, uint32_t bits)
{
    mwx_write(sc, reg, mwx_read(sc, reg) & ~bits);
}
static uint32_t mwx_reg_addr(mwx_softc *, uint32_t reg)
{
    ++polls;
    return reg;
}
static uint32_t bus_space_read_4(mwx_softc *sc, bool bar, uint32_t reg)
{
    assert(bar);
    return mwx_read(sc, reg);
}
static void delay(int)
{
    assert(gatedDepth == 0);
    if (dmaPollProbe)
        dmaPollProbe();
}
static void mwx_dma_enable(mwx_softc *sc)
{
    glo |= MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN;
    dummyCr |= MT_WFDMA_NEED_REINIT;
    mwx_intr_publish(sc, mwx_intr_firmware_mask(sc));
    mcuIntEna |= MT_MCU_EVENT_MASK;
    pcieIntEna = 0xff;
}
static void mwx_queue_reset(mwx_softc *sc, Queue *q)
{
    if (q == &sc->sc_txq)
        ++dmaResets;
}
static int mwx_queue_fill(mwx_softc *sc, Queue *q)
{
    ++refills;
    return q == &sc->sc_rxmcuq ? dmaReinitError : 0;
}
static int mwx_wfsys_reset(mwx_softc *) { assert(false); return EIO; }
static void task_del(int, int *) { ++taskRemoved; }
void mwx_syspm_task(void *);
static int task_add(int queue, int *task)
{
    assert(queuedPower && queue == queuedPower->sc_nswq && task == &queuedPower->sc_syspm_task);
    if (rejectTask)
        return 0;
    assert(!powerQueued);
    powerQueued = true;
    if (taskAddProbe)
        taskAddProbe(queuedPower);
    return 1;
}
static void runPowerWorker(mwx_softc *sc)
{
    powerQueued = false;
    if (beforeWorker)
        beforeWorker(sc);
    mwx_syspm_task(sc);
    if (afterWorker)
        afterWorker(sc);
}
static void timeout_del(int *) { ++timeoutRemoved; }
static bool PE_parse_boot_argn(const char *name, void *value, size_t len)
{
    assert(strcmp(name, "amtk_syspm") == 0 && len == sizeof(int));
    if (!syspmPolicyExplicit) {
        *static_cast<int *>(value) = legacyMode ? 0 : 1;
        return true;
    }
    if (syspmArgPresent) {
        *static_cast<int *>(value) = syspmArgValue;
        return true;
    }
    return false;
}
static void mwxSleepNsec(mwx_softc *sc, int, const char *, int)
{
    ++powerSleeps;
    if (!deferWorker && powerQueued) {
        if (threadedPower) { std::thread worker([=] { runPowerWorker(sc); }); worker.join(); }
        else runPowerWorker(sc);
    }
    if (powerSleepProbe)
        powerSleepProbe();
}
static void mwx_dump_dma_state(mwx_softc *sc, const char *)
{
    assert(!sc->sc_suspended && sc->sc_intr_admit == 0);
    ++fullreset;
    if (wakeOverlapProbe)
        wakeOverlapProbe(sc);
}
static int mwx_init_hardware(mwx_softc *sc)
{
    assert(sc->sc_hard_reset && !sc->sc_fw_loaded);
    ++initHwCalls;
    if (initHwFailFirst && initHwCalls == 1) {
        ready = initHwFailLeavesMisc;
        mwx_dma_enable(sc);
        return EAGAIN;
    }
    ready = reloadReady;
    mwx_dma_enable(sc);
    return reloadReady ? 0 : EIO;
}
static int mwx_init_hw(ifnet *ifp)
{
    ++inits;
    if (interfaceInitProbe)
        interfaceInitProbe();
    if (enableError != 0)
        return enableError;
    ifp->if_flags |= IFF_RUNNING;
    return 0;
}
enum { MWX_FF_PHASE_INIT_HW = 3 };
static void mwx_ff_record_phase(mwx_softc *, uint32_t, int32_t, uint32_t, uint32_t) {}

static IOReturn mwx_stop_begin(mwx_softc *, mwx_stop_ctx *, uint32_t);
static int mwx_init(ifnet *);
IOReturn MtkMwx::runInterfaceWork(uint32_t token, bool start, bool) {
    if (!workloop.inGate()) {
        if (start) return mwx_init(&com->sc_ic.ic_if) == 0 ? kIOReturnSuccess : kIOReturnError;
        mwx_stop_ctx ctx = {}; auto status = mwx_stop_begin(com, &ctx, token);
        if (status == kIOReturnSuccess && ctx.was_running) mwx_stop_finish(com, &ctx);
        return status;
    }
    bool done = false;
    IOReturn result = kIOReturnError;
    std::thread worker([&] {
        assert(!workloop.inGate());
        IOReturn r = kIOReturnError;
        if (start) {
            r = mwx_init(&com->sc_ic.ic_if) == 0 ? kIOReturnSuccess : kIOReturnError;
        } else {
            mwx_stop_ctx ctx = {};
            r = mwx_stop_begin(com, &ctx, token);
            if (r == kIOReturnSuccess && ctx.was_running) mwx_stop_finish(com, &ctx);
        }
        workloop.runAction([](OSObject *, void *a, void *b, void *c, void *) -> IOReturn {
            *static_cast<IOReturn *>(a) = *static_cast<IOReturn *>(b);
            *static_cast<bool *>(c) = true;
            pmGate.commandWakeup(c);
            return kIOReturnSuccess;
        }, nullptr, &result, &r, &done);
    });
    uint64_t deadline;
    clock_interval_to_deadline(6000, kMillisecondScale, &deadline);
    while (!done)
        pmGate.commandSleep(&done, deadline, THREAD_UNINT);
    worker.join();
    return result;
}
