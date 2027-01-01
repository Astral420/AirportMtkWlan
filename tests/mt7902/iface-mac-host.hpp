#include <array>
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <string>
#include <cstdio>
#include <cstring>
#include <deque>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <vector>
#include <map>
#include <functional>
#include <cstdlib>
#include <atomic>
static void *current_thread() { static thread_local int identity; return &identity; }

/*
 * Focused host model for the interface/MAC reservation boundary.
 *
 * Only the production reservation functions, the stop prepare gated half and
 * the frontend callers are compiled from the driver. Everything below models
 * the macOS/BSD surface they touch and records the order of publication.
 */

using UInt8 = uint8_t;
using UInt16 = uint16_t;
using UInt32 = uint32_t;
using UInt64 = uint64_t;
using SInt32 = int32_t;
using IOReturn = int;
using errno_t = int;

constexpr IOReturn kIOReturnSuccess = 0, kIOReturnNotAttached = 1;
constexpr IOReturn kIOReturnIOError = 2, kIOReturnBadArgument = 3;
constexpr IOReturn kIOReturnNotReady = 4, kIOReturnBusy = 5;
constexpr IOReturn kIOReturnError = 6, kIOReturnTimeout = 10, kIOReturnNoMemory = 11;
constexpr IOReturn kIOReturnInternalError = 12;
enum IO80211LinkState { kIO80211NetworkLinkDown = 1, kIO80211NetworkLinkUp = 2 };
// Link-publication knobs/counters for the MAC reconcile checks.
static IOReturn stdPubResult = 0;
static bool bsdLinkStateResult = true;
static unsigned stdPubAttempts = 0, stdPubSuccess = 0, bsdDownCalls = 0, flushCalls = 0;
static bool hostLinkStatusResult = true;
static std::string linkOrder;   // S=framework setLinkStatus, T=stop, F=flush, U=start, D/L=gated down/up publication
static int failGateDispatch = 0;          // next N Gate::runAction calls fail before entry
static bool failThreadCallAlloc = false;
constexpr uint32_t MWX_FULLRESET_SER = 2;
constexpr UInt32 kIONetworkLinkValid = 0x1;
constexpr UInt32 kIONetworkLinkActive = 0x2, kIONetworkLinkNoNetworkChange = 0x4;
constexpr const char *kIOMACAddress = "IOMACAddress";
constexpr int kWatchDogTimerPeriod = 1000;
constexpr int kWatchDogBusyRetryPeriod = 20;
constexpr int IFF_UP = 0x1, IFF_RUNNING = 0x2;

struct mbuf;
struct HostQueue {
    std::deque<mbuf *> packets;
    uint32_t getCapacity() { return 256; }
    bool lockEnqueue(mbuf *m) { packets.push_back(m); return true; }
};
struct ifqueue {
    HostQueue storage;
    HostQueue *queue = &storage;
    bool oactive = false;
};
struct NetStats { unsigned outputErrors = 0, outputPackets = 0; };
struct _ifnet {
    int if_flags = 0;
    int if_timer = 0;
    unsigned if_oerrors = 0;
    void *if_softc = nullptr;
    ifqueue if_snd;
    NetStats *netStat = nullptr;
    void (*if_start)(_ifnet *) = nullptr;
    void (*if_watchdog)(_ifnet *) = nullptr;
};
#define ifnet _ifnet
struct arpcom {
    struct _ifnet ac_if;
    uint8_t ac_enaddr[6];
};

struct ieee80211_node { void *ni_chan = nullptr; int refs = 0; };
struct mwx_node { uint16_t wcid = 1; };
struct mwx_queue { unsigned mq_prod = 0, mq_regbase = 0; };
struct mwx_vif { mwx_node vif_mn; };
struct ifmedia_entry { int ifm_media = 0; };
struct ifmedia { ifmedia_entry *ifm_cur = nullptr; };
struct ieee80211com {
    struct arpcom ic_ac;
    uint8_t ic_myaddr[6];
    int ic_state = 0;
    int ic_opmode = 0;
    ieee80211_node *ic_bss = nullptr;
    void *ic_ibss_chan = nullptr;
    uint32_t ic_flags = 0;
    bool ic_wcl_scan_requested = false, ic_wcl_scan_active = false, ic_wcl_scan_idle = false, ic_wcl_join_requested = false, ic_wcl_leaving = false;
    int ic_wcl_scan_ssid_length = 0;
    void (*ic_event_handler)(ieee80211com *, int, void *) = nullptr;
    int ic_modecaps = 0, ic_sup_rates[8] = {};
    uint16_t ic_curmode = 0;
    uint8_t ic_scan_count = 0;
    ifmedia ic_media;
    struct { int ic_freq, ic_flags; } ic_channels[256] = {};
    uint32_t ic_xflags = 0;
    ifqueue ic_mgtq;
    bool ic_wcl_mac_reconfig = false;
    uint32_t ic_deauth_reason = 0;
    bool ic_wcl_enterprise = false;
};
#define ic_if ic_ac.ac_if

#define IEEE80211_ADDR_LEN 6
#define IEEE80211_ADDR_EQ(a, b) (memcmp((a), (b), IEEE80211_ADDR_LEN) == 0)
#define IEEE80211_ADDR_COPY(dst, src) memcpy((dst), (src), IEEE80211_ADDR_LEN)
enum { IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH, IEEE80211_S_ASSOC, IEEE80211_S_RUN };
enum { IEEE80211_M_IBSS, IEEE80211_M_STA, IEEE80211_M_HOSTAP, IEEE80211_M_MONITOR };
#define IEEE80211_F_TX_MGMT_ONLY 0x1u
#define IEEE80211_FC0_SUBTYPE_DEAUTH 0xc0
#define IEEE80211_REASON_AUTH_LEAVE 3U
#define MWX_KNOB_AUTORESET 0x04

struct mbuf { ieee80211_node *node = nullptr; mbuf *next = nullptr; }; 
using mbuf_t = mbuf *;
using IOOptionBits = unsigned;
constexpr unsigned MBUF_TYPE_FREE = 0, MBUF_PKTHDR = 1;
static int mbuf_type(mbuf *) { return 1; }
static int mbuf_flags(mbuf *) { return MBUF_PKTHDR; }
static mbuf *mbuf_nextpkt(mbuf *m) { return m->next; }
static void mbuf_setnextpkt(mbuf *m, mbuf *n) { m->next = n; }
constexpr int kIOReturnNoResources = 7, kIOReturnOutputDropped = 8, kIOReturnOutputSuccess = 0;
#define MIN(a,b) ((a)<(b)?(a):(b))
struct OSObject { int objRefs = 0; void retain() { ++objRefs; } void release() { --objRefs; } };
struct IOService : OSObject {
    std::atomic<int> refs{1};
    void retain() { ++refs; }
    void release() { --refs; }
};
struct IOWorkLoop;
struct IOPCIDevice : IOService {
    IOWorkLoop *loop = nullptr;
    std::atomic<bool> open{true}, attached{true};
    std::function<void()> beforeClose;
    IOWorkLoop *getWorkLoop() { return loop; }
    void close() { if (beforeClose) beforeClose(); open = false; }
    void detach() { assert(!open); attached = false; }
};
struct IONetworkInterface {
    void release() {}
    int dequeues = 0;
    mbuf *packet = nullptr;
    int dequeueOutputPackets(unsigned, mbuf **m) { ++dequeues; *m = packet; packet = nullptr; return 0; }
};
struct IO80211SkywalkInterface {};
struct IONetworkMedium {};
struct OSData {};
struct IOEthernetAddress {
    UInt8 bytes[6];
};

static int gateAllocations = 0, failGateAllocationAt = 0;
static int gateAttachments = 0, failGateAttachmentAt = 0;
struct Gate {
    IOWorkLoop *loop = nullptr;
    bool allocated = false;
    static Gate *commandGate(OSObject *owner) { if (++gateAllocations == failGateAllocationAt) return nullptr; auto *g = new Gate; g->owner = owner; g->allocated = true; return g; }
    int enables = 0; std::atomic<int> refs{1};
    OSObject *owner = nullptr;
    void enable() { ++enables; }
    void retain() { ++refs; }
    void release() { if (--refs == 0 && allocated) delete this; }
    using Action = IOReturn (*)(OSObject *, void *, void *, void *, void *);
    int runAction(Action fn, void *a = nullptr, void *b = nullptr);
    int attemptAction(Action fn);
    int commandSleep(void *event, uint64_t deadline, int);
    void commandWakeup(void *event);
};
using IOCommandGate = Gate;
static constexpr int THREAD_UNINT = 0, THREAD_AWAKENED = 0, kMillisecondScale = 1;
static int deadlineMilliseconds = 6000;
static void clock_interval_to_deadline(unsigned interval, int, uint64_t *out) {
    *out = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count() +
        (interval == 6000 ? deadlineMilliseconds : interval);
}
static bool failAllocations = false;
static void *IOMalloc(size_t n) { return failAllocations ? nullptr : calloc(1, n); }
static void IOFree(void *p, size_t) { free(p); }
static Gate defaultGate;
static Gate *_fCommandGate = &defaultGate;

struct WatchdogTimer {
    int enables = 0, cancels = 0, timeouts = 0;
    bool enabled = false;
    std::function<void()> beforeRearm;
    bool isEnabled() const { return enabled; }
    void setTimeoutMS(int ms)
    {
        assert(ms > 0);
        if (beforeRearm) beforeRearm();
        ++timeouts;
    }
    void enable()
    {
        ++enables;
        enabled = true;
    }
    void cancelTimeout() { ++cancels; }
    void disable() { enabled = false; }
    void release() {}
};
using IOTimerEventSource = WatchdogTimer;

static std::function<void()> finalPowerCallback;
static IOReturn outputStopResult = 0;
static unsigned outputStopCalls = 0, outputFlushes = 0;
enum apple80211_wme_ac { APPLE80211_WME_AC_BE = 0 };
struct NetInterface : IONetworkInterface {
    bool outputRunning = false, bsdLinkUp = false;
    void recordOutputPacket(apple80211_wme_ac, int, int) {}
    IOReturn stopOutputThread() { linkOrder += 'T'; ++outputStopCalls; if (outputStopResult == 0) outputRunning = false; return outputStopResult; }   // __PRIVATE_SPI__ drain stop
    void startOutputThread() { linkOrder += 'U'; outputRunning = true; }
    void flushOutputQueue() { linkOrder += 'F'; ++outputFlushes; }
    bool setLinkState(IO80211LinkState s) { if (s == kIO80211NetworkLinkDown) ++bsdDownCalls; if (bsdLinkStateResult) bsdLinkUp = (s == kIO80211NetworkLinkUp); return bsdLinkStateResult; }
    void handleWCLEvent(int, void *) {}
    void postMessage(int, void *, int, bool) { if (finalPowerCallback) finalPowerCallback(); }
    void stopWCL() {}
    arpcom bsd;
    int properties = 0;
    bool failProperty = false;
    int failPropertyAt = 0;
    UInt8 property[6] = {};
    UInt32 propertyLength = 0;
    _ifnet *getIfnet() { return &bsd.ac_if; }
    bool setProperty(const char *key, UInt8 *bytes, UInt32 length)
    {
        assert(strcmp(key, kIOMACAddress) == 0);
        assert(length == IEEE80211_ADDR_LEN);
        ++properties;
        if (failProperty || properties == failPropertyAt) return false;
        memcpy(property, bytes, IEEE80211_ADDR_LEN);
        propertyLength = length;
        return true;
    }
};

struct mwx_softc;
using AirportItlwmSkywalkInterface = NetInterface;
#define OSSafeReleaseNULL(p) do { if (p) { (p)->release(); (p) = nullptr; } } while (0)
static void ether_ifdetach(_ifnet *) {}
static void net80211_ifstats(void *) {}
struct apple80211_power_data { unsigned num_radios, power_state[4]; };
constexpr int APPLE80211_M_POWER_CHANGED = 1, kPowerStateOn = 1;
constexpr int APPLE80211_M_COUNTRY_CODE_CHANGED = 2, IEEE80211_EVT_COUNTRY_CODE_UPDATE = 3;
static void *defaultInterruptHandle();

struct mwx_mac_drain;
struct mwx_softc {
    ieee80211com sc_ic;
    mwx_softc *sc_st = this;
    mwx_softc() { sc_ic.ic_if.if_softc = this; }
    struct mwx_sync_work *sc_sync_work = nullptr;
    void *sc_sync_thread = nullptr;
    unsigned sc_frontend_calls = 0;
    bool sc_frontend_closing = false;
    bool sc_detaching = false;
    bool sc_suspended = false;
    bool sc_syspm_recovery = false;
    bool sc_syspm_waking = false;
    bool sc_sys_suspended = false;
    bool sc_memh = true;
    int sc_resetting = 0, sc_fw_restart = 0;
    uint32_t sc_iface_changing = 0, sc_iface_change_seq = 0;
    bool sc_mac_active = false, sc_mac_replay = false, sc_mac_restoring = false;
    bool sc_mac_transition = false, sc_mac_finish_pending = false, sc_mac_cleanup_repair = false;
    struct mwx_mac_drain *sc_mac_drain_owner = nullptr;
    void (*sc_mac_stopped)(void *) = nullptr;   // pre-owner baseline (3397c90) fields
    void *sc_mac_context = nullptr;
    bool sc_mac_finish_commit = false, sc_mac_finish_repair = false;
    bool sc_mac_repair = false, sc_output_blocked = false;
    uint8_t sc_mac_previous[6] = {}, sc_mac_requested[6] = {};
    uint32_t sc_reset_deferred = 0, sc_reset_deferred_reason = 0;
    int sc_reset_to = 0;
    bool sc_fw_loaded = true, sc_hard_reset = false;
    int sc_hwtype = 7902, sc_tag = 0, sc_dma_stall_logged = 0, sc_coredump_cnt = 0;
    int sc_newstate_task = 0, sc_bgscan_done_task = 0, sc_setkey_task = 0;
    int sc_edca_task = 0, sc_ba_task = 0, sc_scan_task = 0;
    int sc_dma_to = 0, sc_intr_to = 0;
    int sc_txba_start = 0, sc_txba_stop = 0, sc_sta_added = 0, sc_ns_state = 0;
    uint32_t sc_flags = 0, sc_rxfilter = 0, sc_intr_mask = 0xff, sc_intr_admit = 0xff;
    mwx_queue sc_txq, sc_txmcuq, sc_txfwdlq, sc_rxfwdlq, sc_rxmcuq, sc_rxq;
    uint32_t sc_mcu_cmd_irqs = 0, sc_last_mcu_cmd = 0, sc_ser_events = 0;
    bool sc_syspm_wake_fault = false;
    unsigned sc_tx_full_cnt = 0;
    uint64_t sc_last_bgscan_ns = 0;
    void *sc_bgscan_arg = nullptr;
    size_t sc_bgscan_arg_size = 0;
    mwx_vif sc_vif;
    struct { bool has_2ghz = false, has_5ghz = false; uint64_t chip_cap = 0; } sc_capa;
    int sc_stopping = 0;
    uint32_t sc_scan_gen = 0, sc_assoc_gen = 0;
    volatile int8_t sc_dma_resetting = 0;
    uint8_t sc_lladdr[6] = {};
    int (*sc_newstate)(ieee80211com *, int, int) = nullptr;
    uint8_t sc_syspm_request = 0;
    int sc_syspm_result = 0;
    uint32_t sc_intr_pending = 0;
    uint32_t sc_knobs = MWX_KNOB_AUTORESET;
    void *sc_nswq = (void *)1;
    int sc_reset_task = 0, sc_fullreset_task = 0;
    uint32_t sc_full_resets = 0, sc_fullreset_last_reason = 0;
    uint64_t sc_fullreset_last_at_us = 0;
    void *sc_ih = defaultInterruptHandle();
};

enum {
    MWX_SYSPM_REQUEST_IDLE,
    MWX_SYSPM_REQUEST_WAITING,
    MWX_SYSPM_REQUEST_ABANDONED,
    MWX_SYSPM_REQUEST_DONE,
};

#define DEVNAME(sc) "mwx0"
#define MWX_DEV_LOG(...) ((void)0)
#define MWX_LOG(...) ((void)0)
#define DPRINTF(...) ((void)0)
#define XYLog(...) ((void)0)
#define IOLog(...) ((void)0)
static void mtk_dbg_publish() {}
template <class T, class V> static T *host_cast(V *v) { return (T *)v; }
#define OSDynamicCast(type, value) host_cast<type>(value)

static IOReturn mwx_reset_admit_gated(OSObject *, void *, void *, void *, void *);
static IOReturn mwx_stop_prepare_gated(OSObject *, void *, void *, void *, void *);
static int stopError;

template<class T> struct ThreadValue {
    static thread_local std::map<const void *, T> values;
    operator T() const { return values[this]; }
    ThreadValue &operator=(T value) { values[this] = value; return *this; }
    void operator++() { ++values[this]; }
    void operator--() { --values[this]; }
};
template<class T> thread_local std::map<const void *, T> ThreadValue<T>::values;
struct IOWorkLoop {
    using Action = IOReturn (*)(OSObject *, void *, void *, void *, void *);
    int actions = 0, attached = 0, refs = 1;
    ThreadValue<bool> outerGate, eventThread;
    ThreadValue<int> depth;
    std::recursive_mutex gate;
    bool onThread() const { return eventThread; }
    void removeEventSource(Gate *) { --attached; }
    template<typename T> void removeEventSource(T *) {}
    IOReturn addEventSource(Gate *source) { if (++gateAttachments == failGateAttachmentAt) return kIOReturnNoMemory; source->loop = this; ++attached; return 0; }
    void retain() { ++refs; }
    void release() { --refs; assert(refs > 0); }
    bool inGate() const { return outerGate || depth > 0; }
    IOReturn runAction(Action action, OSObject *target, void *arg = nullptr,
        void *arg1 = nullptr, void *arg2 = nullptr)
    {
        std::lock_guard<std::recursive_mutex> lock(gate);
        ++actions;
        if (action == mwx_stop_prepare_gated && stopError != 0)
            return stopError;
        ++depth;
        auto result = action(target, arg, arg1, arg2, nullptr);
        --depth;
        return result;
    }
};
struct pci_intr_handle : OSObject {
    explicit pci_intr_handle(IOWorkLoop *loop = nullptr) : workloop(loop) {}
    IOWorkLoop *workloop;
};
typedef pci_intr_handle *pci_intr_handle_t;
static IOWorkLoop workloop;
static pci_intr_handle interruptHandle{&workloop};
static void *defaultInterruptHandle() { return &interruptHandle; }

static std::condition_variable_any gateEvents;
static std::map<void *, uint64_t> gateEventCounts;
int Gate::runAction(Action fn, void *a, void *b) { if (failGateDispatch > 0) { --failGateDispatch; return kIOReturnNotReady; } return (loop ? loop : &workloop)->runAction(fn, owner, a, b); }
int Gate::attemptAction(Action fn) {
    auto &target = *(loop ? loop : &workloop);
    std::unique_lock<std::recursive_mutex> lock(target.gate, std::try_to_lock);
    return lock.owns_lock() ? runAction(fn) : kIOReturnBusy;
}
void Gate::commandWakeup(void *event) { ++gateEventCounts[event]; gateEvents.notify_all(); }
int Gate::commandSleep(void *event, uint64_t deadline, int) {
    auto &workloop = *(loop ? loop : &::workloop);
    assert(workloop.inGate() && !workloop.onThread());
    int depth = workloop.depth;
    bool outer = workloop.outerGate;
    uint64_t seq = gateEventCounts[event];
    workloop.outerGate = false;
    workloop.depth = 0;
    for (int n = 1; n < depth; ++n) workloop.gate.unlock();
    std::unique_lock<std::recursive_mutex> lock(workloop.gate, std::adopt_lock);
    auto until = std::chrono::steady_clock::time_point(std::chrono::milliseconds(deadline));
    bool awake = gateEvents.wait_until(lock, until, [&] { return gateEventCounts[event] != seq; });
    lock.release();
    for (int n = 1; n < depth; ++n) workloop.gate.lock();
    workloop.depth = depth;
    workloop.outerGate = outer;
    return awake ? THREAD_AWAKENED : 1;
}
static void wakeup(void *event) { defaultGate.commandWakeup(event); }
struct task { void (*fn)(void *) = nullptr; void *arg = nullptr; };
static bool rejectSyncTask = false, holdSyncTask = false;
static int syncSubmissions = 0, rejectSyncAt = 0;
static std::function<void()> queuedSyncTask;
static void task_set(task *t, void (*fn)(void *), void *arg, const char *) { t->fn = fn; t->arg = arg; }
static int task_add(void *, task *t) {
    if (rejectSyncTask || ++syncSubmissions == rejectSyncAt) return 0;
    auto fn = t->fn; auto arg = t->arg;
    if (holdSyncTask) queuedSyncTask = [=] { fn(arg); };
    else std::thread([=] { fn(arg); }).detach();
    return 1;
}
struct IOLock { std::mutex mutex; std::condition_variable cv; };
static IOLock *IOLockAlloc() { return new IOLock; }
static void IOLockFree(IOLock *lock) { delete lock; }
static void IOLockLock(IOLock *lock) { lock->mutex.lock(); }
static void IOLockUnlock(IOLock *lock) { lock->mutex.unlock(); }
static void IOLockWakeup(IOLock *lock, void *, bool) { lock->cv.notify_all(); }
static void IOLockSleep(IOLock *lock, void *, int) {
    std::unique_lock<std::mutex> hold(lock->mutex, std::adopt_lock);
    lock->cv.wait(hold); hold.release();
}
// PRODUCTION_LIFECYCLE
class MtkMwx {
public:
    mwx_softc *com = nullptr;
    std::atomic<int> refs{1};
    ~MtkMwx() { while (refs.load() != 1) std::this_thread::yield(); }
    void retain() { ++refs; }
    void release() { --refs; }
    IOCommandGate *getMainCommandGate() { return &defaultGate; }
    void detach(IOPCIDevice *) {
        assert(!com->sc_frontend_calls && !com->sc_sync_work && !com->sc_iface_changing);
        assert(com->sc_frontend_closing);
        if (beforeDetach) beforeDetach();
        com->sc_detaching = true;
    }
    std::function<void()> beforeDetach;
    void debugPoll() {}
    void publishHealthDiagnostics() {}
    IOReturn beginFrontendCall();
    void endFrontendCall();
    bool onFrontendWorker() const;
    void closeFrontendCalls();
    bool drainFrontendCalls();
    IOReturn runInterfaceWork(uint32_t, bool, bool = false);
    ieee80211com *get80211Controller() { return &com->sc_ic; }
    IOReturn systemPower(bool) { return com->sc_frontend_closing ? kIOReturnNotAttached : kIOReturnSuccess; }
    bool dataOutputAllowed() const;
    IOReturn enableReal(IONetworkInterface *);
    IOReturn disableReal(IONetworkInterface *);
    IOReturn enable(IONetworkInterface *);
    IOReturn disable(IONetworkInterface *);
    IOReturn reserveMacChange(const uint8_t *address, uint32_t addrBytes,
        uint32_t *token, uint8_t *previous = nullptr, bool *wasRunning = nullptr,
#ifdef P2B_BASELINE
        bool *replay = nullptr, void (*stopped)(void *) = nullptr, void *context = nullptr);
#else
        bool *replay = nullptr, const struct mwx_mac_stop_ops *ops = nullptr);
#endif
    IOReturn stopInterfaceOwned(uint32_t token);
    IOReturn startInterfaceOwned(uint32_t token, bool restoring = false);
    IOReturn finishMacChange(uint32_t token, bool commit, bool repair = false);
};

/* Recorded host state. */
static mwx_softc *g_sc;
static int bsdPublishes, acPublishes, ownerAtFirstBsdPublish;
static int stopPreparations, stopFinishes, inits, resetTasks, fullresetTasks;
static int bsdPublishError, initFailures;
static int bsdFailAt, acFailAt, propertyFailAt, warmFailOnce, hardwareFailAt;
static bool acPublishError, failRestoreExecution;
static int hardwareCalls;
static bool rejectTask;
static void (*waitProbe)();
static int halEnables, halDisables, halEnableError, halDisableError;
static int baseEnables, baseDisables, linkStatusCalls;
static UInt32 lastLinkStatus;
static UInt8 lastBsd[6], lastAc[6], lastProperty[6], lastMgmt[6];
static uint32_t nowUs;
static int mgmtSends, amsduPurges;

static void resetRecorded()
{
    syncSubmissions = rejectSyncAt = 0;
    bsdPublishes = acPublishes = ownerAtFirstBsdPublish = 0;
    stopPreparations = stopFinishes = inits = resetTasks = fullresetTasks = 0;
    bsdPublishError = stopError = initFailures = 0;    halEnables = halDisables = halEnableError = halDisableError = 0;
    baseEnables = baseDisables = linkStatusCalls = 0;
    lastLinkStatus = UINT32_MAX;
    memset(lastBsd, 0, sizeof(lastBsd));
    memset(lastAc, 0, sizeof(lastAc));
    memset(lastProperty, 0, sizeof(lastProperty));
    nowUs = 1000000;
    bsdFailAt = acFailAt = propertyFailAt = warmFailOnce = hardwareFailAt = hardwareCalls = 0;
    rejectTask = acPublishError = failRestoreExecution = false;
    waitProbe = nullptr;
    mgmtSends = amsduPurges = 0;
    g_sc = nullptr;
}

static errno_t ifnet_set_lladdr(_ifnet *ifp, const void *address, size_t length)
{
    assert(length == IEEE80211_ADDR_LEN);
    ++bsdPublishes;
    if (bsdPublishes == 1)
        ownerAtFirstBsdPublish = g_sc ? static_cast<int>(g_sc->sc_iface_changing) : 0;
    if (bsdPublishes == 1 && failRestoreExecution) initFailures = 2;
    if (bsdPublishError || bsdPublishes == bsdFailAt) return EIO;
    memcpy(lastBsd, address, IEEE80211_ADDR_LEN);
    memcpy(((struct arpcom *)ifp)->ac_enaddr, address, IEEE80211_ADDR_LEN);
    return 0;
}

static inline int if_setlladdr(_ifnet *ifp, const uint8_t *lladdr)
{
    ++acPublishes;
    if (acPublishError || acPublishes == acFailAt) return EIO;
    memcpy(lastAc, lladdr, IEEE80211_ADDR_LEN);
    memcpy(((struct arpcom *)ifp)->ac_enaddr, lladdr, IEEE80211_ADDR_LEN);
    return 0;
}

static unsigned room = 128, txResult, doorbells;
static unsigned continuations;
static void timeout_add_msec(int *, uint32_t) { ++continuations; }
static void ifq_flush(ifqueue *q) { ++flushCalls; for (auto *m : q->queue->packets) delete m; q->queue->packets.clear(); }
static void mq_purge(ifqueue *q) { ifq_flush(q); }
static void ifq_clr_oactive(ifqueue *q) { q->oactive = false; }
static void ifq_set_oactive(ifqueue *q) { q->oactive = true; }
static bool ifq_is_oactive(ifqueue *q) { return q->oactive; }
static bool mq_empty(ifqueue *q) { return q->queue->packets.empty(); }
static bool ifq_empty(ifqueue *q) { return mq_empty(q); }
static unsigned ifq_len(ifqueue *q) { return q->queue->packets.size(); }
static mbuf *mq_dequeue(ifqueue *q) {
    if (mq_empty(q)) return nullptr;
    auto m = q->queue->packets.front(); q->queue->packets.pop_front(); return m;
}
static mbuf *ifq_dequeue(ifqueue *q) { return mq_dequeue(q); }
static int mwx_tx_has_room(mwx_softc *, unsigned int n) { return room >= n; }
void mwx_start(ifnet *);
static void mwx_amsdu_purge(mwx_softc *) { assert(workloop.inGate()); ++amsduPurges; }
static int sendMgmt(ieee80211com *ic) {
    ++mgmtSends;
    memcpy(lastMgmt, ic->ic_myaddr, 6);
    ++ic->ic_bss->refs;
    auto m = new mbuf; m->node = ic->ic_bss;
    ic->ic_mgtq.queue->packets.push_back(m);
    mwx_start(&ic->ic_if);
    return 0;
}
#define IEEE80211_SEND_MGMT(ic, ni, type, reason) sendMgmt(ic)
static int mwx_init(ifnet *ifp);
static void mwx_stop_finish(mwx_softc *, mwx_stop_ctx *);
static void mwx_stop(ifnet *);

static int task_add(void *queue, int *task)
{
    assert(queue == (void *)1);
    if (task == &g_sc->sc_reset_task)
        ++resetTasks;
    else if (task == &g_sc->sc_fullreset_task) {
        assert(g_sc->sc_resetting && g_sc->sc_fullreset_last_reason != 0);
        ++fullresetTasks;
    }
    return !rejectTask;
}
static uint64_t mwx_now_us(void) { return nowUs; }

static std::function<void()> frontendLookupProbe;
// PRODUCTION_FRONTEND_CALL

/* Host model of the framework output thread. A real outputStart() takes the
 * shared command gate on its own output thread; setLinkStatus() away from an
 * active link calls stopOutputThread(), which blocks the caller until an
 * in-flight outputStart() has finished (IOEthernetInterface semantics). The
 * previous stub returned immediately and never exercised that wait. */
static std::mutex outputThreadMutex;
static std::condition_variable outputThreadCv;
static bool outputStartInFlight = false;
static int outputStartsFinished = 0, outputThreadStops = 0;


using thread_call_param_t = void *;
enum thread_call_priority_t { THREAD_CALL_PRIORITY_HIGH = 0, THREAD_CALL_PRIORITY_KERNEL = 1, THREAD_CALL_PRIORITY_LOW = 3 };
enum { THREAD_CALL_OPTIONS_ONCE = 1 };
// Models XNU thread_call (xnu-7195): with ONCE, a (re-)enqueue while the call executes is held
// (RESCHEDULE) until the callback returns; thread_call_free refuses a queued or reschedule-marked
// call and defers the free of an executing one until its invocation finishes.
struct ThreadCall {
    void (*fn)(void *, void *); void *arg;
    std::atomic<bool> pending{false};
    bool once = false, running = false, reschedule = false, freed = false; uint64_t deadline = 0;
};
using thread_call_t = ThreadCall *;
static std::vector<ThreadCall *> liveThreadCalls;
static bool failThreadCallAllocOnce = false;
static thread_call_t thread_call_allocate_with_options(void (*fn)(void *, void *), void *arg,
                                                       thread_call_priority_t, unsigned options) {
    if (failAllocations || failThreadCallAlloc) return nullptr;
    auto *call = new ThreadCall{fn, arg}; call->once = options & THREAD_CALL_OPTIONS_ONCE;
    liveThreadCalls.push_back(call); return call;
}
static thread_call_t thread_call_allocate(void (*fn)(void *, void *), void *arg) {
    return thread_call_allocate_with_options(fn, arg, THREAD_CALL_PRIORITY_HIGH, 0);
}
static unsigned pumpThreadCalls(unsigned limit = 64);
static bool fireOnEnter = false;   // one-shot: the fire runs, and may free the owner, before enter returns
static bool thread_call_enter_delayed(thread_call_t call, uint64_t deadline) {
    if (call->once && call->running) { bool was = call->reschedule; call->reschedule = true; call->deadline = deadline; return was; }
    bool was = call->pending; call->pending = true; call->deadline = deadline;
    if (fireOnEnter) { fireOnEnter = false; std::thread([] { pumpThreadCalls(1); }).join(); }
    return was;                    // nothing of `call` is read after the fire may have freed it
}
static unsigned overlappingInvocations = 0;   // would be non-zero if a ONCE call ran concurrently
static unsigned pumpThreadCalls(unsigned limit) {
    unsigned fired = 0;
    for (bool any = true; any && fired < limit;) {
        any = false;
        for (auto *call : std::vector<ThreadCall *>(liveThreadCalls))
            if (call->pending) {
                call->pending = false; call->running = true;
                auto fn = call->fn; auto arg = call->arg;
                fn(arg, nullptr); ++fired; any = true;
                call->running = false;                       // memory kept until here even if freed in the callback
                if (call->reschedule) { call->reschedule = false; call->pending = true; }
                if (call->freed) delete call;
                break;
            }
    }
    return fired;
}
static bool anyThreadCallPending() { for (auto *c : liveThreadCalls) if (c->pending) return true; return false; }
static bool thread_call_enter(thread_call_t call) {
    auto fn = call->fn; auto arg = call->arg;
    std::thread([=] { fn(arg, nullptr); }).detach(); return false;
}
static bool thread_call_free(thread_call_t call) {
    if (call->pending || call->reschedule) return false;     // XNU: queued or reschedule-marked
    for (size_t i = 0; i < liveThreadCalls.size(); ++i)
        if (liveThreadCalls[i] == call) { liveThreadCalls.erase(liveThreadCalls.begin() + i); break; }
    if (call->running) call->freed = true; else delete call;  // executing: freed when the invocation finishes
    return true;
}
class HostBase : public OSObject {
public:
    std::atomic<int> refs{1}, resourcesReleased{0};
    IOWorkLoop *_fWorkloop = &workloop;
    IOPCIDevice *pciNub = nullptr;
    IOWorkLoop *fWatchdogWorkLoop = nullptr;
    WatchdogTimer *roleTimer = nullptr;
    MtkMwxLifecycle frontendLifecycle;
    thread_call_t stopThreadCall = nullptr;
    IOService *stopProviderArgument = nullptr;
    IOCommandGate *getCommandGate() { return &defaultGate; }
    void retain() { ++refs; }
    void release() { --refs; }
    HostBase() { assert(frontendLifecycle.init());  }
    virtual ~HostBase() { while (refs.load() != 1) std::this_thread::yield(); if (stopThreadCall) thread_call_free(stopThreadCall); frontendLifecycle.free(); }
    void stop(IOService *) {}
    void detachInterface(NetInterface *, bool) {}
    void freePacket(mbuf *m) { delete m; }
    IOReturn enable(IONetworkInterface *) { ++baseEnables; return kIOReturnSuccess; }
    IOReturn enable(IO80211SkywalkInterface *) { ++baseEnables; return kIOReturnSuccess; }
    IOReturn disable(IONetworkInterface *) { ++baseDisables; return kIOReturnSuccess; }
    IOReturn disable(IO80211SkywalkInterface *) { ++baseDisables; return kIOReturnSuccess; }
    bool setLinkStatus(UInt32 status, const IONetworkMedium * = nullptr,
        UInt64 = 0, OSData * = nullptr)
    {
        if (beforeLinkChange) beforeLinkChange();
        linkOrder += 'S';
        ++linkStatusCalls;
        lastLinkStatus = status;
        if (!(status & kIONetworkLinkActive) &&
            !(status & kIONetworkLinkNoNetworkChange)) {
            // stopOutputThread(): the framework blocks this caller until the
            // output thread finishes an in-flight outputStart(). The wait is
            // a no-op unless a start is actually in flight.
            std::unique_lock<std::mutex> lock(outputThreadMutex);
            ++outputThreadStops;
            outputThreadCv.wait(lock, [] { return !outputStartInFlight; });
            if (afterLinkChange) afterLinkChange();
        }
        return hostLinkStatusResult;
    }
    std::function<void()> beforeLinkChange, afterLinkChange;
};
#define super HostBase

class AirportItlwm : public HostBase {
public:
    // As in production, the frontend command gate is owned by the frontend.
    OSObject *gateOwnerSaved;
    AirportItlwm() : gateOwnerSaved(defaultGate.owner) { defaultGate.owner = this; }
    ~AirportItlwm() { defaultGate.owner = gateOwnerSaved; }
    void stop(IOService *);
    void stopProvider(IOService *);
    void releaseAll() {
        assert(fHalService->com->sc_frontend_closing && !fHalService->com->sc_frontend_calls &&
            !fHalService->com->sc_sync_work && !fHalService->com->sc_iface_changing);
        ++resourcesReleased;
    }

    MtkMwx *fHalService = nullptr;
    NetInterface *fNetIf = nullptr;
    NetInterface *bsdInterface = nullptr;
    WatchdogTimer *watchdogTimer = nullptr;
    UInt32 currentStatus = kIONetworkLinkValid | kIONetworkLinkActive;
    bool eapolTransportActive = false;
    bool setLinkStatus(UInt32 status, const IONetworkMedium *activeMedium = nullptr, UInt64 speed = 0, OSData *data = nullptr);
    static IOReturn macDrain(void *);
    static IOReturn macReconcile(void *, struct mwx_reconcile_state *);
    static IOReturn macLatchGated(OSObject *, void *, void *, void *, void *);
    static IOReturn macPublishGated(OSObject *, void *, void *, void *, void *);
    static IOReturn setEAPOLTransportGated(OSObject *, void *, void *, void *, void *);
    static IOReturn setLinkStateGated(OSObject *, void *arg0, void *, void *, void *)
    { linkOrder += (arg0 == (void *)(uintptr_t)kIO80211NetworkLinkUp ? 'L' : 'D'); ++stdPubAttempts; if (stdPubResult == 0) ++stdPubSuccess; return stdPubResult; }
    unsigned watchdogBusyCount = 0;
    bool countryCodeAnnounceNeeded() const { return false; }
    static IOReturn halDebugPollGated(OSObject *, void *, void *, void *, void *);
    void watchdogAction(WatchdogTimer *);
    uint32_t power_state = 0;
    IOReturn setPOWER(OSObject *, apple80211_power_data *);
    // PRODUCTION_SKYWALK_POWER
    void changePowerStateToPriv(int) {}
    void publishSystemPowerStats(MtkMwx *) {}
    IOReturn enable(IO80211SkywalkInterface *);
    IOReturn disable(IO80211SkywalkInterface *);
    IOReturn enableAdapter(IONetworkInterface *);
    IOReturn disableAdapter(IONetworkInterface *);
    IOReturn setHardwareAddress(const void *, UInt32);
    IOReturn setHardwareAddressForTest() { return setHardwareAddress(nullptr, 6); }
    void stopAdapterWatchdog();
    void releaseAdapterWatchdog();
    UInt32 enqueuePacket(mbuf_t);
    static IOReturn outputStartGated(OSObject *, void *, void *, void *, void *);
    static IOReturn outputPacketGated(OSObject *, void *, void *, void *, void *);
    UInt32 outputPacket(mbuf_t, void *);

};

class SimpleMtkWlan : public HostBase {
public:
    void stop(IOService *);
    void stopProvider(IOService *);
    void releaseAll() {
        assert(fHalService->com->sc_frontend_closing && !fHalService->com->sc_frontend_calls &&
            !fHalService->com->sc_sync_work && !fHalService->com->sc_iface_changing);
        ++resourcesReleased;
    }

    MtkMwx *fHalService = nullptr;
    NetInterface *fNetIf = nullptr;
    NetInterface *bsdInterface = nullptr;
    WatchdogTimer *watchdogTimer = nullptr;
    bool setLinkStatus(UInt32 status, const IONetworkMedium *activeMedium = nullptr, UInt64 speed = 0, OSData *data = nullptr);
    static IOReturn macDrain(void *);
    static IOReturn macReconcile(void *, struct mwx_reconcile_state *);
    IOReturn enable(IONetworkInterface *);
    IOReturn disable(IONetworkInterface *);
    IOReturn setHardwareAddress(const IOEthernetAddress *);
    IOReturn setHardwareAddressForTest() { return setHardwareAddress(nullptr); }
    bool enqueuePacket(mbuf_t);
    static IOReturn outputStartGated(OSObject *, void *, void *, void *, void *);
    static IOReturn outputPacketGated(OSObject *, void *, void *, void *, void *);
    UInt32 outputPacket(mbuf_t, void *);

};
