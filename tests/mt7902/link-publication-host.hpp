// Host fixture for the link-down publication boundary (P2b-0).
// The production AirportItlwmEthernetInterface::setLinkState and
// AirportItlwm::setLinkStateGated are compiled against this fixture. The
// ifnet KPI stub implements the SDK mask semantics:
//   flags = (flags & ~mask) | (new_flags & mask)
// so a recording stub that merely says "BSD down" cannot satisfy the checks.
#include <cstdio>
#include <cstdint>
#include <cstdarg>
#include <cstddef>
#include <initializer_list>

using IOReturn = int;
using errno_t = int;
using u_int32_t = uint32_t;
using UInt = unsigned int;
constexpr IOReturn kIOReturnSuccess = 0;
constexpr IOReturn kIOReturnError = 0x2bc;   // iokit_common_err(0x2bc), as in the SDK
constexpr int IFF_UP = 0x1, IFF_BROADCAST = 0x2, IFF_RUNNING = 0x40,
              IFF_SIMPLEX = 0x800, IFF_MULTICAST = 0x8000;
enum IO80211LinkState { kIO80211NetworkLinkDown = 1, kIO80211NetworkLinkUp = 2 };
constexpr int APPLE80211_M_LINK_CHANGED = 1, APPLE80211_M_BSSID_CHANGED = 2,
              APPLE80211_M_SSID_CHANGED = 3;

struct OSObject { virtual ~OSObject() {} };
#define OSDynamicCast(T, p) dynamic_cast<T *>(p)
#define XYLog(...) ((void)0)

struct _ifnet { uint32_t flags = 0; errno_t setFlagsError = 0; int setFlagsCalls = 0; };
using ifnet_t = _ifnet *;
static errno_t ifnet_set_flags(ifnet_t ifp, u_int32_t newFlags, u_int32_t mask)
{
    ++ifp->setFlagsCalls;
    if (ifp->setFlagsError) return ifp->setFlagsError;   // flags unchanged on error
    ifp->flags = (ifp->flags & ~mask) | (newFlags & mask);
    return 0;
}
static u_int32_t ifnet_flags(ifnet_t ifp) { return ifp->flags; }

struct AirportItlwmEthernetInterface {
    _ifnet ifnet;
    ifnet_t getIfnet() { return &ifnet; }
    bool setLinkState(IO80211LinkState state);          // production definition follows
};

struct IO80211SkywalkInterface {
    bool setLinkStateResult = true;                      // the SDK declares bool
    int setLinkStateCalls = 0, running = -1, posted = 0, linkStatusReports = 0;
    virtual ~IO80211SkywalkInterface() {}
    virtual bool setLinkState(IO80211LinkState, UInt, bool = 30, UInt = 0)
        { ++setLinkStateCalls; return setLinkStateResult; }
    void setRunningState(bool r) { running = r; }
    void postMessage(int, void *, size_t, bool) { ++posted; }
    void reportLinkStatus(int, int) { ++linkStatusReports; }
};
struct AirportItlwmSkywalkInterface : IO80211SkywalkInterface {
    int wclLinkCalls = 0; int wclLastUp = -1;
    void handleWCLLink(bool up) { ++wclLinkCalls; wclLastUp = up; }
};

struct AirportItlwm : OSObject {
    IO80211SkywalkInterface *fNetIf = nullptr;
    AirportItlwmEthernetInterface *bsdInterface = nullptr;
    static IOReturn setLinkStateGated(OSObject *target, void *arg0, void *arg1, void *arg2, void *arg3);
};

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)
