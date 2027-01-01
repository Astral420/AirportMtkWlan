// Focused host checks for Increment B1-Fix-2:
// - Fix 2A: WCL deauth/disassoc ic_wcl_leaving guard, no autonomous S_RUN->S_AUTH
//   or S_RUN/S_ASSOC->S_ASSOC race under AIRPORT_WCL, non-WCL SimpleMtkWlan parity,
//   and mwx_newstate_task S_AUTH invalid-BSSID defense-in-depth guard across all chips.
// - Fix 2B: MT7902 chip-gated mwx_scan_check_rx_deaf hardening (ignore directed
//   and short <8ch scans; require 3 wildcard scans, >=24 ch, >=64 mdrdy) with
//   MT7921/MT7922 upstream 2-scan parity preserved.
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define __packed __attribute__((packed))
#ifndef htole16
#define htole16(x) (x)
#endif
#ifndef htole32
#define htole32(x) (x)
#endif
#ifndef le16toh
#define le16toh(x) (x)
#endif
#ifndef le32toh
#define le32toh(x) (x)
#endif

#define MWX_DEV_LOG(sc, ...) ((void)0)
#define DPRINTF(...) ((void)0)
#define XYLog(...) ((void)0)
#define DEVNAME(sc) "mwx0"
#define KASSERT(x) ((void)0)
#define M_DEVBUF 0
#define IFF_UP 0x1
#define IFF_DEBUG 0x4
#define IFF_RUNNING 0x40
#define IEEE80211_M_STA 1
#define IEEE80211_M_HOSTAP 6
#define IEEE80211_M_MONITOR 8
#define IEEE80211_F_ASCAN 0x00000001
#define IEEE80211_F_BGSCAN 0x00000002
#define IEEE80211_F_DISABLE_BG_AUTO_CONNECT 0x00000004
#define IEEE80211_F_PSK 0x00000008
#define IEEE80211_F_DESBSSID 0x00000010
#define IEEE80211_F_STAYAUTH 0x00000004
#define IEEE80211_STA_AUTH 1
#define IEEE80211_STA_ASSOC 2
#define IEEE80211_NODE_HT 0x1
#define IEEE80211_NODE_VHT 0x2
#define IEEE80211_CHAN_2GHZ 0x80
#define IEEE80211_CHAN_5GHZ 0x100
#define IEEE80211_CHAN_MAX 255
#define IEEE80211_NWID_LEN 32
#define IEEE80211_ADDR_LEN 6
#define ETHER_ADDR_LEN 6
#define IEEE80211_FC0_SUBTYPE_DEAUTH 0xc0
#define IEEE80211_FC0_SUBTYPE_DISASSOC 0xa0
#define IEEE80211_REASON_AUTH_LEAVE 3
#define IEEE80211_EVT_STA_DEAUTH 2
#define IEEE80211_EVT_SCAN_ABORTED 9
#define IEEE80211_EVT_STATE_CHANGED 10
#define IEEE80211_IS_MULTICAST(_a) (*(_a) & 0x01)
#define IEEE80211_ADDR_EQ(a, b) (memcmp((a), (b), 6) == 0)
#define IEEE80211_IS_CHAN_2GHZ(c) (((c)->ic_flags & IEEE80211_CHAN_2GHZ) != 0)
#define MWX_FLAG_SCANNING 0x01
#define MWX_FLAG_BGSCAN 0x02
#define MWX_FULLRESET_DEAF_RX 3
#define CMD_CBW_20MHZ 0
#define MCU_EXT_CMD_CHANNEL_SWITCH 0x08
#define LE_READ_2(p) (uint16_t(((const uint8_t *)(p))[0]) | (uint16_t(((const uint8_t *)(p))[1]) << 8))
#define RB_EMPTY(x) (true)

using u_int8_t = uint8_t;
using u_int16_t = uint16_t;
using u_int32_t = uint32_t;
using IOReturn = int;
constexpr IOReturn kIOReturnSuccess = 0;
constexpr IOReturn kIOReturnBadArgument = 1;
constexpr IOReturn kIOReturnNotReady = 2;
constexpr IOReturn kIOReturnBusy = 3;
constexpr IOReturn kIOReturnUnsupported = 4;
constexpr IOReturn kIOReturnError = 5;

enum { MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902 };
enum ieee80211_state { IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH, IEEE80211_S_ASSOC, IEEE80211_S_RUN };

// REG-DEFINITIONS

struct mbuf_obj {
    std::vector<uint8_t> data;
};
using mbuf_t = mbuf_obj *;
#define mbuf mbuf_obj
static size_t mbuf_len(mbuf_t m) { return m ? m->data.size() : 0; }
template <typename T>
static T mtod_impl(mbuf_t m) { return reinterpret_cast<T>(m->data.data()); }
#define mtod(m, t) mtod_impl<t>(m)

struct ieee80211_frame {
    uint8_t i_fc[2];
    uint8_t i_dur[2];
    uint8_t i_addr1[6];
    uint8_t i_addr2[6];
    uint8_t i_addr3[6];
    uint8_t i_seq[2];
};
struct ieee80211_channel { uint16_t ic_freq = 0; uint32_t ic_flags = 0; uint16_t ic_center_freq1 = 0; };
struct ieee80211_node {
    ieee80211_channel *ni_chan = nullptr;
    uint8_t ni_bssid[6] = {0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};
    uint8_t ni_macaddr[6] = {0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};
    int ni_state = 0;
    unsigned ni_flags = 0, ni_chw = 0, ni_vht_chanwidth = 0, ni_vht_chan1 = 0, ni_htcaps = 0, ni_vhtcaps = 0;
};
struct timeout { int d = 0; };
struct task { int d = 0; };
struct taskq { int d = 0; };
struct ifnet { int if_flags = IFF_UP | IFF_RUNNING; char if_xname[16] = "mwx0"; };
struct ieee80211_stats { uint32_t is_rx_deauth = 0; uint32_t is_rx_disassoc = 0; };
struct ieee80211com {
    ifnet ic_if;
    int ic_opmode = IEEE80211_M_STA;
    ieee80211_state ic_state = IEEE80211_S_INIT;
    unsigned ic_flags = 0;
    unsigned ic_userflags = 0;
    uint16_t ic_deauth_reason = 0;
    ieee80211_stats ic_stats;
    ieee80211_node *ic_bss = nullptr;
    ieee80211_channel ic_channels[IEEE80211_CHAN_MAX + 1] = {};
    timeout ic_bgscan_timeout;
    uint8_t ic_des_esslen = 0;
    uint8_t ic_des_essid[32] = {};
    uint8_t ic_des_bssid[6] = {};
    uint8_t ic_psk[32] = {};
    uint8_t ic_sae_password[64] = {};
    uint8_t ic_sae_password_len = 0;
    int ic_tree = 0;
#ifdef AIRPORT_WCL
    bool ic_wcl_mac_reconfig = false;
    bool ic_wcl_enterprise = false;
    bool ic_wcl_join_requested = false;
    bool ic_wcl_scan_requested = false;
    bool ic_wcl_scan_active = false;
    bool ic_wcl_scan_cache_ok = false;
    uint8_t ic_wcl_scan_ssid_length = 0;
    uint8_t ic_wcl_scan_ssid[32] = {};
    bool ic_wcl_scan_restricted = false;
    uint8_t ic_wcl_scan_channels[32] = {};
    uint8_t ic_wcl_scan_target_count = 0;
    uint8_t ic_wcl_scan_target_lengths[10] = {};
    uint8_t ic_wcl_scan_targets[10][32] = {};
    bool ic_wcl_scan_wildcard = false;
    uint16_t ic_wcl_join_chan = 0;
    uint8_t ic_wcl_apple_ie = 0;
    uint8_t ic_wcl_hotspot_flag = 0;
    uint32_t ic_wcl_scan_away_time_ms = 0;
    bool ic_wcl_scan_idle = false;
    bool ic_wcl_leaving = false;
#endif
    void (*ic_event_handler)(ieee80211com *, int, void *) = nullptr;
    int (*ic_newstate)(ieee80211com *, ieee80211_state, int) = nullptr;
};
struct mwx_vif { int d = 0; };
struct mwx_softc {
    int sc_hwtype = MWX_HW_MT7902;
    ieee80211com sc_ic;
    unsigned sc_flags = 0;
    int8_t sc_sta_added = 0;
    uint8_t sc_scan_seq_num = 0;
    uint32_t sc_scan_gen = 0;
    uint32_t sc_scan_start_rx = 0;
    bool sc_scan_was_wildcard = false;
    uint32_t sc_rx_pkt_normal = 0;
    uint32_t sc_rx_pkt_normal_mcu = 0;
    uint32_t sc_rx_deaf_resets = 0;
    uint32_t sc_rx_deaf_scans = 0;
    uint32_t sc_rx_deaf_channels = 0;
    uint32_t sc_rx_deaf_mdrdy = 0;
    uint32_t sc_rx_deaf_baseline = 0;
    int sc_stopping = 0;
    ieee80211_state sc_ns_state = IEEE80211_S_INIT;
    int sc_ns_arg = -1;
    int (*sc_newstate)(ieee80211com *, ieee80211_state, int) = nullptr;
    void *sc_bgscan_arg = nullptr;
    size_t sc_bgscan_arg_size = 0;
    taskq *sc_nswq = nullptr;
    task sc_bgscan_done_task;
    mwx_vif sc_vif;
};

static const uint8_t etheranyaddr[6] = {};
static char nmx_wifi_band = 0;
static std::vector<std::string> trace;
static std::vector<std::pair<ieee80211_state, int>> newstateCalls;
static std::vector<int> eventCalls;
static int fullResetCalls = 0;
static int staAddCalls = 0;
static int lastStaBssidIsBroadcast = 0;
static int nextScanCalls = 0;
static int mwxResetCalls = 0;
static int setChannelCalls = 0;
static bool stubAllowFullReset = true;
static mt76_connac_hw_scan_req lastScanReq = {};
static mbuf_obj gScanMbuf;

static const char *ether_sprintf(const uint8_t *a) {
    static char b[32];
    snprintf(b, sizeof(b), "%02x:%02x:%02x:%02x:%02x:%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
    return b;
}
static int splnet() { return 0; }
static void splx(int) {}
static void timeout_del(timeout *) {}
static void task_del(taskq *, task *) {}
static void free(void *, int, size_t) {}
static void explicit_bzero(void *p, size_t n) { memset(p, 0, n); }
static void mt7921_mcu_hw_scan_cancel(mwx_softc *) { trace.push_back("scan_cancel"); }
static int mwx_mcu_set_deep_sleep(mwx_softc *, int) { return 0; }
static int mt7921_mcu_set_associated_bss(mwx_softc *, int) { return 0; }
static int mt7921_set_channel(mwx_softc *) { setChannelCalls++; trace.push_back("set_channel"); return 0; }
static int mt7921_mac_sta_update(mwx_softc *, ieee80211_node *ni, int add, int) {
    if (add) {
        staAddCalls++;
        if (ni && ni->ni_bssid[0] == 0xff && ni->ni_bssid[5] == 0xff)
            lastStaBssidIsBroadcast = 1;
    }
    trace.push_back(std::string("sta_update(") + std::to_string(add) + ")");
    return 0;
}
static int mwx_scan(mwx_softc *sc) {
#ifdef AIRPORT_WCL
    if (!sc->sc_ic.ic_wcl_scan_requested && !sc->sc_ic.ic_wcl_join_requested &&
        sc->sc_ic.ic_state != IEEE80211_S_INIT) {
        static const uint8_t bcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
        memcpy(sc->sc_ic.ic_bss->ni_bssid, bcast, 6);
        sc->sc_ic.ic_wcl_scan_idle = true;
        sc->sc_ic.ic_state = IEEE80211_S_SCAN;
        trace.push_back("scan_idle");
        return 0;
    }
#endif
    trace.push_back("mwx_scan");
    return 0;
}
static void mwx_node_chan_width(ieee80211_node *, uint8_t *bw, uint8_t *center) { *bw = CMD_CBW_20MHZ; *center = 36; }
static int mt7921_mcu_set_chan_info(mwx_softc *, int) { return 0; }
static void mt7921_mac_set_timing(mwx_softc *) {}
static int mt7921_mcu_set_tx(mwx_softc *, mwx_vif *) { return 0; }
static int mt7921_mcu_set_associated_peer(mwx_softc *) { return 0; }
static int mt7921_mcu_set_rts_thresh(mwx_softc *, int, int) { return 0; }
static void mwx_reset(mwx_softc *) { mwxResetCalls++; trace.push_back("mwx_reset"); }
static int ieee80211_chan2ieee(ieee80211com *, ieee80211_channel *) { return 36; }
static int ieee80211_mhz2ieee(int freq, int) { return freq >= 5000 ? (freq - 5000) / 5 : (freq - 2407) / 5; }
static mbuf_t mwx_mcu_alloc_msg(size_t sz) { gScanMbuf.data.assign(sz, 0); return &gScanMbuf; }
static int mwx_mcu_send_mbuf(mwx_softc *, uint32_t, mbuf_t m, void *) {
    memcpy(&lastScanReq, m->data.data(), sizeof(lastScanReq));
    return 0;
}
static bool mwx_request_fullreset(mwx_softc *, const char *, uint32_t reason) {
    if (reason == MWX_FULLRESET_DEAF_RX)
        fullResetCalls++;
    return stubAllowFullReset;
}
static void ieee80211_new_state(ieee80211com *ic, ieee80211_state nstate, int arg) {
    newstateCalls.push_back({nstate, arg});
    trace.push_back("ieee80211_new_state(" + std::to_string(nstate) + "," + std::to_string(arg) + ")");
}
static int recordScNewstate(ieee80211com *ic, ieee80211_state nstate, int arg) {
    ic->ic_state = nstate;
    newstateCalls.push_back({nstate, arg});
    trace.push_back("sc_newstate(" + std::to_string(nstate) + "," + std::to_string(arg) + ")");
    return 0;
}
static void recordEvent(ieee80211com *, int evt, void *) {
    eventCalls.push_back(evt);
    trace.push_back("event(" + std::to_string(evt) + ")");
}
static void ieee80211_node_leave(ieee80211com *, ieee80211_node *) {}
static void ieee80211_disable_rsn(ieee80211com *) {}
static void ieee80211_disable_wep(ieee80211com *) {}
static void ieee80211_sae_free(ieee80211_node *) {}
static void ieee80211_begin_cache_bgscan(ifnet *) {}
static void ieee80211_next_scan(ifnet *) { nextScanCalls++; trace.push_back("next_scan"); }
static void IEEE80211_SEND_MGMT(ieee80211com *, ieee80211_node *, int, int) { trace.push_back("send_deauth"); }

#ifdef AIRPORT_WCL
struct apple80211ScanRequest {};
namespace AirportWCL {
struct ScanTargets {
    uint8_t count = 0;
    uint8_t lengths[10] = {};
    uint8_t ssids[10][32] = {};
    bool wildcard = true;
};
struct ScanRequest {
    uint8_t channelCount = 0;
    uint8_t channels[32] = {};
    uint8_t type = 0;
    uint8_t ssidLength = 0;
    uint8_t ssid[32] = {};
    ScanTargets targets;
};
static bool decodeScan(apple80211ScanRequest *, unsigned, ScanRequest &) { return true; }
static bool scanUsesProbes(bool, bool active) { return active; }
static bool scanChannelSelected(const uint8_t *, bool, unsigned) { return true; }
}
struct FakeTimer { void cancelTimeout() {} void setTimeoutMS(int) {} };
struct FakeInstance { void setEAPOLTransport(bool) {} };
struct FakeHal { ieee80211com *ic; ieee80211com *get80211Controller() { return ic; } };
struct AirportItlwmSkywalkInterface {
    FakeInstance inst;
    FakeInstance *instance = &inst;
    FakeHal hal;
    FakeHal *fHalService = &hal;
    FakeTimer timer;
    FakeTimer *joinTimer = &timer;
    FakeTimer scanTimer;
    FakeTimer *scanSource = &scanTimer;
    bool portAuthorized = false;
    bool joinPending = false;
    bool joinDeferred = false;
    bool wclFirstBeaconPending = false;
    uint8_t deferredJoin[4] = {};
    uint32_t wclAssociatedBeacons = 0;
    uint32_t wclLqmBeacons = 0;
    uint32_t wclLqmReportedBeacons = 0;
    bool wclBssValid = false;
    bool assocNotified = false;
    bool firstBeaconNotified = false;
    uint8_t wclBeaconInfo[4] = {};
    bool disassocIsVoluntary = false;
    bool scanPending = false;
    bool scanCompleted = false;
    bool scanSkipCompletion = false;
    void updateWCLLinkQuality(bool) {}
    void clearWCLPMKSA() {}
    void replayWCLCachedScan(const AirportWCL::ScanRequest &) {}
    IOReturn leaveWCLNetwork(const char *reason);
    IOReturn beginWCLScan(apple80211ScanRequest *request);
};
#endif

static mbuf_obj makeReasonFrame(uint16_t reason) {
    mbuf_obj m;
    m.data.assign(sizeof(ieee80211_frame) + 2, 0);
    m.data[sizeof(ieee80211_frame)] = reason & 0xff;
    m.data[sizeof(ieee80211_frame) + 1] = (reason >> 8) & 0xff;
    return m;
}
static void resetObs() {
    trace.clear();
    newstateCalls.clear();
    eventCalls.clear();
    fullResetCalls = 0;
    staAddCalls = 0;
    lastStaBssidIsBroadcast = 0;
    nextScanCalls = 0;
    mwxResetCalls = 0;
    setChannelCalls = 0;
    stubAllowFullReset = true;
}

// PRODUCTION BODIES

static int failures = 0;
#define CHECK(cond, text) do { \
    if (cond) printf("PASS %s\n", text); \
    else { printf("FAIL %s\n", text); failures++; } \
} while (0)

int main() {
    ieee80211_channel ch36{5180, IEEE80211_CHAN_5GHZ, 5210};
    const uint8_t validBssid[6] = {0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};
    const uint8_t bcastBssid[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    const uint8_t zeroBssid[6] = {0, 0, 0, 0, 0, 0};
    const uint8_t mcastBssid[6] = {0x01, 0x00, 0x5e, 0x00, 0x00, 0x01};

#ifdef AIRPORT_WCL
    // 1. Voluntary leaveWCLNetwork + late Deauth reason 7 + newstate_task + beginWCLScan unblocked
    {
        resetObs();
        mwx_softc sc;
        ieee80211_node bss;
        bss.ni_chan = &ch36;
        memcpy(bss.ni_bssid, validBssid, 6);
        sc.sc_ic.ic_bss = &bss;
        sc.sc_ic.ic_state = IEEE80211_S_RUN;
        sc.sc_ic.ic_event_handler = recordEvent;
        sc.sc_ic.ic_newstate = recordScNewstate;
        sc.sc_newstate = recordScNewstate;
        sc.sc_ic.ic_wcl_join_requested = true;
        sc.sc_sta_added = 1;

        AirportItlwmSkywalkInterface iface;
        iface.hal.ic = &sc.sc_ic;
        iface.portAuthorized = true;

        CHECK(iface.leaveWCLNetwork("wcl-command") == kIOReturnSuccess, "leaveWCLNetwork returns success");
        CHECK(sc.sc_ic.ic_wcl_leaving == true, "leaveWCLNetwork from S_RUN sets ic_wcl_leaving");
        CHECK(!newstateCalls.empty() && newstateCalls.back().first == IEEE80211_S_SCAN,
              "leaveWCLNetwork queues S_SCAN");

        // Late AP Deauth reason 7 arrives while ic_state is still S_RUN (before sc_nswq runs)
        newstateCalls.clear();
        eventCalls.clear();
        auto f = makeReasonFrame(7);
        ieee80211_recv_deauth(&sc.sc_ic, &f, &bss);
        CHECK(eventCalls.empty(), "late Deauth reason 7 emits no STA_DEAUTH while ic_wcl_leaving");
        CHECK(newstateCalls.empty(), "late Deauth reason 7 triggers no S_AUTH while ic_wcl_leaving");
        CHECK(sc.sc_ic.ic_stats.is_rx_deauth == 1, "late Deauth reason 7 still increments is_rx_deauth");

        // Also late Disassoc while ic_wcl_leaving
        auto fd = makeReasonFrame(8);
        ieee80211_recv_disassoc(&sc.sc_ic, &fd, &bss);
        CHECK(eventCalls.empty() && newstateCalls.empty(), "late Disassoc ignored while ic_wcl_leaving");
        CHECK(sc.sc_ic.ic_stats.is_rx_disassoc == 1, "late Disassoc still increments is_rx_disassoc");

        // Now mwx_newstate_task finishes S_RUN -> S_SCAN: clears ic_wcl_leaving and enters idle SCAN
        sc.sc_ns_state = IEEE80211_S_SCAN;
        sc.sc_ns_arg = -1;
        mwx_newstate_task(&sc);
        CHECK(sc.sc_ic.ic_state == IEEE80211_S_SCAN && sc.sc_ic.ic_wcl_scan_idle == true,
              "mwx_newstate_task reaches idle S_SCAN");
        CHECK(sc.sc_ic.ic_wcl_leaving == false, "mwx_newstate_task clears ic_wcl_leaving at S_SCAN");
        CHECK(staAddCalls == 0 && lastStaBssidIsBroadcast == 0, "no broadcast peer added on voluntary leave");

        // beginWCLScan must succeed immediately (not wedged in S_AUTH)
        apple80211ScanRequest req;
        CHECK(iface.beginWCLScan(&req) == kIOReturnSuccess, "beginWCLScan stays unblocked after voluntary leave");
    }

    // 2. rejoin-preempt + late Deauth reason 7 before sc_nswq runs
    {
        resetObs();
        mwx_softc sc;
        ieee80211_node bss;
        bss.ni_chan = &ch36;
        memcpy(bss.ni_bssid, validBssid, 6);
        sc.sc_ic.ic_bss = &bss;
        sc.sc_ic.ic_state = IEEE80211_S_RUN;
        sc.sc_ic.ic_event_handler = recordEvent;
        sc.sc_newstate = recordScNewstate;

        AirportItlwmSkywalkInterface iface;
        iface.hal.ic = &sc.sc_ic;
        iface.leaveWCLNetwork("rejoin-preempt");
        sc.sc_ic.ic_wcl_join_requested = true; // startWCLJoin sets new join request
        newstateCalls.clear();
        eventCalls.clear();
        auto f = makeReasonFrame(7);
        ieee80211_recv_deauth(&sc.sc_ic, &f, &bss);
        CHECK(eventCalls.empty() && newstateCalls.empty(),
              "rejoin-preempt late Deauth reason 7 does not abort new join");

        sc.sc_ic.ic_wcl_leaving = true;
        sc.sc_ns_state = IEEE80211_S_SCAN;
        mwx_newstate_task(&sc);
        CHECK(sc.sc_ic.ic_wcl_leaving == false, "rejoin-preempt clears ic_wcl_leaving on S_SCAN");
    }

    // 3. Unsolicited AP Deauth reason 3 under AIRPORT_WCL -> STA_DEAUTH + idle S_SCAN (never S_AUTH)
    {
        resetObs();
        mwx_softc sc;
        ieee80211_node bss;
        bss.ni_chan = &ch36;
        sc.sc_ic.ic_bss = &bss;
        sc.sc_ic.ic_state = IEEE80211_S_RUN;
        sc.sc_ic.ic_wcl_join_requested = true;
        sc.sc_ic.ic_event_handler = recordEvent;
        auto f = makeReasonFrame(3);
        ieee80211_recv_deauth(&sc.sc_ic, &f, &bss);
        CHECK(eventCalls.size() == 1 && eventCalls[0] == IEEE80211_EVT_STA_DEAUTH,
              "WCL unsolicited Deauth emits STA_DEAUTH");
        CHECK(sc.sc_ic.ic_wcl_join_requested == false,
              "WCL unsolicited Deauth clears ic_wcl_join_requested");
        CHECK(newstateCalls.size() == 1 && newstateCalls[0].first == IEEE80211_S_SCAN,
              "WCL unsolicited Deauth in S_RUN goes to S_SCAN, never S_AUTH");

        // In S_AUTH -> S_SCAN (never S_INIT / S_AUTH)
        resetObs();
        sc.sc_ic.ic_state = IEEE80211_S_AUTH;
        sc.sc_ic.ic_wcl_join_requested = true;
        ieee80211_recv_deauth(&sc.sc_ic, &f, &bss);
        CHECK(newstateCalls.size() == 1 && newstateCalls[0].first == IEEE80211_S_SCAN,
              "WCL unsolicited Deauth in S_AUTH goes to S_SCAN");

        // In S_SCAN -> does not knock state down to S_INIT
        resetObs();
        sc.sc_ic.ic_state = IEEE80211_S_SCAN;
        ieee80211_recv_deauth(&sc.sc_ic, &f, &bss);
        CHECK(newstateCalls.empty(), "WCL Deauth in S_SCAN does not force S_INIT");

        // Unsolicited Disassoc in S_RUN -> notifies STA_DEAUTH + goes to S_SCAN (never S_ASSOC)
        resetObs();
        sc.sc_ic.ic_state = IEEE80211_S_RUN;
        sc.sc_ic.ic_wcl_join_requested = true;
        auto fd = makeReasonFrame(8);
        ieee80211_recv_disassoc(&sc.sc_ic, &fd, &bss);
        CHECK(eventCalls.size() == 1 && eventCalls[0] == IEEE80211_EVT_STA_DEAUTH,
              "WCL unsolicited Disassoc notifies STA_DEAUTH");
        CHECK(sc.sc_ic.ic_wcl_join_requested == false,
              "WCL unsolicited Disassoc clears ic_wcl_join_requested");
        CHECK(newstateCalls.size() == 1 && newstateCalls[0].first == IEEE80211_S_SCAN,
              "WCL unsolicited Disassoc in S_RUN goes to S_SCAN, never S_ASSOC");
    }
#else
    // Non-WCL SimpleMtkWlan parity: upstream deauth/disassoc transitions remain 100% unchanged
    {
        resetObs();
        mwx_softc sc;
        ieee80211_node bss;
        bss.ni_chan = &ch36;
        sc.sc_ic.ic_bss = &bss;
        sc.sc_ic.ic_state = IEEE80211_S_RUN;
        sc.sc_ic.ic_event_handler = recordEvent;
        auto f = makeReasonFrame(3);
        ieee80211_recv_deauth(&sc.sc_ic, &f, &bss);
        CHECK(eventCalls.size() == 1 && eventCalls[0] == IEEE80211_EVT_STA_DEAUTH,
              "non-WCL Deauth emits STA_DEAUTH");
        CHECK(newstateCalls.size() == 1 && newstateCalls[0].first == IEEE80211_S_AUTH &&
              newstateCalls[0].second == IEEE80211_FC0_SUBTYPE_DEAUTH,
              "non-WCL Deauth in S_RUN keeps upstream S_AUTH transition");

        resetObs();
        sc.sc_ic.ic_state = IEEE80211_S_AUTH;
        ieee80211_recv_deauth(&sc.sc_ic, &f, &bss);
        CHECK(newstateCalls.size() == 1 && newstateCalls[0].first == IEEE80211_S_INIT,
              "non-WCL Deauth in S_AUTH keeps upstream S_INIT transition");

        resetObs();
        sc.sc_ic.ic_state = IEEE80211_S_RUN;
        auto fd = makeReasonFrame(8);
        ieee80211_recv_disassoc(&sc.sc_ic, &fd, &bss);
        CHECK(eventCalls.empty() && newstateCalls.size() == 1 &&
              newstateCalls[0].first == IEEE80211_S_ASSOC &&
              newstateCalls[0].second == IEEE80211_FC0_SUBTYPE_DISASSOC,
              "non-WCL Disassoc in S_RUN keeps upstream S_ASSOC transition");
    }
#endif

    // 4. mwx_newstate_task S_AUTH invalid-BSSID defense-in-depth guard across all chips
    for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902}) {
        std::string chip = hw == MWX_HW_MT7902 ? "MT7902" : (hw == MWX_HW_MT7922 ? "MT7922" : "MT7921");
        const uint8_t *badAddrs[] = {nullptr, bcastBssid, zeroBssid, mcastBssid};
        const char *badNames[] = {"null", "broadcast", "zero", "multicast"};
        for (int i = 0; i < 4; ++i) {
            resetObs();
            mwx_softc sc;
            sc.sc_hwtype = hw;
            sc.sc_ic.ic_state = IEEE80211_S_SCAN;
            sc.sc_ns_state = IEEE80211_S_AUTH;
            sc.sc_newstate = recordScNewstate;
            ieee80211_node bss;
            bss.ni_chan = &ch36;
            if (badAddrs[i]) {
                memcpy(bss.ni_bssid, badAddrs[i], 6);
                sc.sc_ic.ic_bss = &bss;
            } else {
                sc.sc_ic.ic_bss = nullptr;
            }
#ifdef AIRPORT_WCL
            sc.sc_ic.ic_wcl_leaving = true;
#endif
            mwx_newstate_task(&sc);
            CHECK(setChannelCalls == 0 && staAddCalls == 0 && mwxResetCalls == 0 &&
                  !newstateCalls.empty() && newstateCalls.back().first == IEEE80211_S_INIT,
                  (chip + " S_AUTH rejects " + badNames[i] + " BSSID to S_INIT without peer add/reset").c_str());
#ifdef AIRPORT_WCL
            CHECK(sc.sc_ic.ic_wcl_leaving == false, (chip + " S_AUTH guard clears ic_wcl_leaving").c_str());
#endif
        }
        // Valid unicast still enters AUTH normally
        resetObs();
        mwx_softc sc;
        sc.sc_hwtype = hw;
        sc.sc_ic.ic_state = IEEE80211_S_SCAN;
        sc.sc_ns_state = IEEE80211_S_AUTH;
        sc.sc_newstate = recordScNewstate;
        ieee80211_node bss;
        bss.ni_chan = &ch36;
        memcpy(bss.ni_bssid, validBssid, 6);
        sc.sc_ic.ic_bss = &bss;
        mwx_newstate_task(&sc);
        CHECK(setChannelCalls == 1 && staAddCalls == 1 && sc.sc_sta_added == 1 &&
              !newstateCalls.empty() && newstateCalls.back().first == IEEE80211_S_AUTH,
              (chip + " S_AUTH allows valid unicast BSSID").c_str());
    }

    // 5. Fix 2B: mt7921_mcu_hw_scan wildcard tracking + mwx_scan_check_rx_deaf parity
    {
        mwx_softc sc;
        sc.sc_hwtype = MWX_HW_MT7902;
        sc.sc_ic.ic_channels[36].ic_freq = 5180;
        sc.sc_ic.ic_channels[36].ic_flags = IEEE80211_CHAN_5GHZ;
        CHECK(mt7921_mcu_hw_scan(&sc, 0) == 0 && sc.sc_scan_was_wildcard == true,
              "hw_scan marks wildcard scan true when n_ssids == 0");
#ifdef AIRPORT_WCL
        sc.sc_scan_was_wildcard = true;
        sc.sc_ic.ic_wcl_join_requested = true;
        sc.sc_ic.ic_des_esslen = 6;
        memcpy(sc.sc_ic.ic_des_essid, "dd-wrt", 6);
        CHECK(mt7921_mcu_hw_scan(&sc, 0) == 0 && lastScanReq.ssid_type == 0x4 &&
              sc.sc_scan_was_wildcard == false,
              "hw_scan marks directed ssid_type=0x4 scan as non-wildcard");
#endif
    }
    // MT7902 deaf-RX hardening
    {
        resetObs();
        mwx_softc sc;
        sc.sc_hwtype = MWX_HW_MT7902;
        sc.sc_scan_start_rx = 50;
        sc.sc_rx_pkt_normal = 50;
        // Directed scans (even 41 ch, 68 mdrdy) are ignored
        sc.sc_scan_was_wildcard = false;
        CHECK(!mwx_scan_check_rx_deaf(&sc, 41, 0, 0, 68) &&
              !mwx_scan_check_rx_deaf(&sc, 41, 0, 0, 68) &&
              !mwx_scan_check_rx_deaf(&sc, 41, 0, 0, 68) &&
              fullResetCalls == 0 && sc.sc_rx_deaf_scans == 0,
              "MT7902 deaf-RX ignores directed scans");
        // Short wildcard scans (<8 ch) are ignored
        sc.sc_scan_was_wildcard = true;
        CHECK(!mwx_scan_check_rx_deaf(&sc, 7, 0, 0, 100) &&
              !mwx_scan_check_rx_deaf(&sc, 2, 0, 0, 100) &&
              fullResetCalls == 0 && sc.sc_rx_deaf_scans == 0,
              "MT7902 deaf-RX ignores short (<8 ch) wildcard scans");
        // 2 wildcard scans >=8 ch (24 ch total, 80 mdrdy) must NOT trigger; 3rd triggers!
        CHECK(!mwx_scan_check_rx_deaf(&sc, 12, 0, 0, 40), "MT7902 deaf-RX wildcard scan 1 does not reset");
        CHECK(!mwx_scan_check_rx_deaf(&sc, 12, 0, 0, 40) && fullResetCalls == 0,
              "MT7902 deaf-RX wildcard scan 2 does not reset");
        CHECK(mwx_scan_check_rx_deaf(&sc, 12, 0, 0, 40) && fullResetCalls == 1 && sc.sc_rx_deaf_resets == 1,
              "MT7902 deaf-RX wildcard scan 3 triggers full reset");
        // Also require >=24 channels across 3 wildcard scans
        resetObs();
        sc = mwx_softc{};
        sc.sc_hwtype = MWX_HW_MT7902;
        sc.sc_scan_was_wildcard = true;
        sc.sc_rx_deaf_scans = 2;
        sc.sc_rx_deaf_channels = 15;
        sc.sc_rx_deaf_mdrdy = 60;
        CHECK(!mwx_scan_check_rx_deaf(&sc, 8, 0, 0, 20) && fullResetCalls == 0,
              "MT7902 deaf-RX with 23 channels (<24) does not reset");
        CHECK(mwx_scan_check_rx_deaf(&sc, 8, 0, 0, 20) && fullResetCalls == 1,
              "MT7902 deaf-RX reaches >=24 channels and resets");
    }
    // MT7921/MT7922 preserve upstream 2-scan / 16-ch / 64-mdrdy rule
    for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922}) {
        std::string chip = hw == MWX_HW_MT7922 ? "MT7922" : "MT7921";
        resetObs();
        mwx_softc sc;
        sc.sc_hwtype = hw;
        sc.sc_scan_was_wildcard = false;
        CHECK(!mwx_scan_check_rx_deaf(&sc, 10, 0, 0, 40), (chip + " deaf-RX scan 1 below threshold").c_str());
        CHECK(mwx_scan_check_rx_deaf(&sc, 6, 0, 0, 24) && fullResetCalls == 1 && sc.sc_rx_deaf_resets == 1,
              (chip + " deaf-RX preserves upstream 2-scan/16-ch/64-mdrdy trigger").c_str());
    }

    printf("%s (%d failures, %s)\n", failures ? "FAILED" : "PASS wcl-deauth-rxdeaf", failures,
#ifdef AIRPORT_WCL
           "AIRPORT_WCL"
#else
           "STANDALONE"
#endif
    );
    return failures ? 1 : 0;
}
