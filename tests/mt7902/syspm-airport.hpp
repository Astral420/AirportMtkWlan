#define XYLog(...) ((void)0)
#define IOLog(...) ((void)0)
#define OSDynamicCast(type, value) (value)

struct apple80211_power_data { unsigned num_radios, power_state[4]; };
constexpr int kPowerStateOff = 0, kPowerStateOn = 1, kPowerStateCount = 2, IOPMAckImplied = 0;
constexpr int APPLE80211_M_POWER_CHANGED = 1;
constexpr int kWatchDogTimerPeriod = 1000;
struct WatchdogTimer {
    void setTimeoutMS(int) {}
    void enable() { enabled = true; }
    void cancelTimeout() { ++cancels; }
    void disable() { enabled = false; }
    bool enabled = true;
    int cancels = 0;
};
struct IOPMPowerState {};
using UInt32 = uint32_t;
constexpr IOReturn kIOReturnBadArgument = -7;
struct IOService {
    IOReturn registerResult = kIOReturnSuccess;
    int registrations = 0;
    IOReturn registerPowerDriver(void *, void *, unsigned) { ++registrations; return registerResult; }
    int acks = 0;
    void acknowledgeSetPowerState() { ++acks; }
};
using PolicyMaker = IOService;
static IOPMPowerState powerStateArray[kPowerStateCount];

struct HostPmLifecycle {
    std::mutex lock;
    std::condition_variable changed;
    bool closing = false;
    unsigned calls = 0;

    bool heldGate() { return workloop.inGate(); }
    void closeAndDrain() {
        std::unique_lock<std::mutex> guard(lock);
        closing = true;
        changed.notify_all();
        changed.wait(guard, [&] { return calls == 0; });
    }
};

struct NetInterface : IONetworkInterface {
    int messages = 0;
    void postMessage(int type, void *, int, bool)
    {
        assert(type == APPLE80211_M_POWER_CHANGED);
        ++messages;
    }
};

struct AirportMtkWlanHal : MtkMwx {
    explicit AirportMtkWlanHal(mwx_softc &sc) : MtkMwx{&sc} {}
    auto *get80211Controller() { return &com->sc_ic; }
};

static void net80211_ifstats(void *) {}
class AirportItlwm {
public:
    AirportMtkWlanHal *fHalService;
    PolicyMaker *pmPolicyMaker;
    NetInterface *fNetIf;
    NetInterface *bsdInterface;
    WatchdogTimer *watchdogTimer = nullptr;
    HostPmLifecycle frontendLifecycle;
    IOReturn registerWithPolicyMaker(IOService *);
    unsigned long pmPowerState = kPowerStateCount;
    int powerRequests = 0, stats = 0;
    uint64_t pmRequested = UINT64_MAX, pmAchieved = UINT64_MAX;
    IOReturn pmStatus = kIOReturnNotReady;
    uint32_t power_state = 0;
    uint64_t wakeStatus = UINT64_MAX, sleepStatus = UINT64_MAX;

    IOReturn setPowerStateOn();
    IOReturn setPowerStateOff();
    IOReturn setPowerState(unsigned long, IOService *);
    IOReturn setPOWER(OSObject *, apple80211_power_data *);
    IOReturn enableAdapter(IONetworkInterface *);
    IOReturn disableAdapter(IONetworkInterface *);
    void stopAdapterWatchdog();
    void changePowerStateToPriv(int state) { assert(state == kPowerStateOn); ++powerRequests; }
    void publishSystemPowerStats(AirportMtkWlanHal *) { ++stats; }
    void setProperty(const char *name, uint64_t value, int bits)
    {
        assert(bits == 32);
        if (strcmp(name, "MTKPMRequested") == 0) pmRequested = value;
        else if (strcmp(name, "MTKPMAchieved") == 0) pmAchieved = value;
        else if (strcmp(name, "MTKPMStatus") == 0) pmStatus = static_cast<IOReturn>(value);
        else if (name[3] == 'W')
            wakeStatus = value;
        else
            sleepStatus = value;
    }
};

class SimpleMtkWlan : public AirportItlwm {
public:
    SimpleMtkWlan(AirportMtkWlanHal *hal, PolicyMaker *policy, NetInterface *net) {
        fHalService = hal; pmPolicyMaker = policy; fNetIf = bsdInterface = net;
    }
    IOReturn setPowerStateOff();
    IOReturn setPowerStateOn();
    IOReturn registerWithPolicyMaker(IOService *);
    IOReturn setPowerState(unsigned long, IOService *);
};

// Controller admission is exercised with the actual lifecycle and RAII in
// test-iface-mac.py. This fixture focuses on real PM wrapper/HAL execution.
struct MtkMwxFrontendCall {
    IOReturn status = kIOReturnNotAttached;
    HostPmLifecycle *held = nullptr;

    template<class T> explicit MtkMwxFrontendCall(T *app) {
        auto &life = app->frontendLifecycle;
        std::lock_guard<std::mutex> guard(life.lock);
        if (life.closing) return;
        ++life.calls;
        held = &life;
        status = kIOReturnSuccess;
    }
    ~MtkMwxFrontendCall() {
        if (!held) return;
        std::lock_guard<std::mutex> guard(held->lock);
        --held->calls;
        held->changed.notify_all();
    }
};
