// Focused checks for the real mwx_newstate_task AUTH/RUN paths.  The Python
// driver extracts the production bodies of mwx_newstate_task,
// mt7921_set_channel and mt7921_mcu_set_chan_info; everything else is a
// recording stub.  Channel commands are observed as decoded wire bytes.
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
#define MWX_DEV_LOG(sc, ...) do { if (0) printf(__VA_ARGS__); } while (0)
#define DPRINTF(...) ((void)0)
#define DEVNAME(sc) "mwx0"
#define KASSERT(x) ((void)0)
#define M_DEVBUF 0
#define IFF_UP 0x1
#define IFF_RUNNING 0x40
#define IEEE80211_M_STA 1
#define IEEE80211_M_MONITOR 8
#define IEEE80211_F_ASCAN 0x00000001
#define IEEE80211_F_BGSCAN 0x00000002
#define IEEE80211_F_DISABLE_BG_AUTO_CONNECT 0x00000004
#define IEEE80211_NODE_HT 0x1
#define IEEE80211_NODE_VHT 0x2
#define IEEE80211_CHAN_2GHZ 0x80
#define IEEE80211_CHAN_5GHZ 0x100
#define IEEE80211_IS_MULTICAST(_a) (*(_a) & 0x01)
#define IEEE80211_ADDR_EQ(a, b) (memcmp((a), (b), 6) == 0)
#define MWX_FLAG_SCANNING 0x01
#define MWX_FLAG_BGSCAN 0x02
enum { MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902 };
// REG-DEFINITIONS
enum ieee80211_state { IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH, IEEE80211_S_ASSOC, IEEE80211_S_RUN };
struct ieee80211_channel { uint16_t ic_freq; uint32_t ic_flags; uint16_t ic_center_freq1; };
#define IEEE80211_CHAN_ANYC ((ieee80211_channel *)-1)
struct ieee80211_node {
    ieee80211_channel *ni_chan = nullptr;
    uint8_t ni_bssid[6] = {0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};
    unsigned ni_flags = 0, ni_chw = 0, ni_vht_chanwidth = 0, ni_vht_chan1 = 0, ni_htcaps = 0, ni_vhtcaps = 0;
};
struct timeout { int d; };
struct task { int d; };
struct taskq { int d; };
struct ifnet { int if_flags = IFF_UP | IFF_RUNNING; };
struct ieee80211com {
    ifnet ic_if;
    int ic_opmode = IEEE80211_M_STA;
    ieee80211_state ic_state = IEEE80211_S_INIT;
    unsigned ic_flags = 0;
    ieee80211_node *ic_bss = nullptr;
    ieee80211_channel *ic_ibss_chan = nullptr;
    ieee80211_channel ic_channels[16] = {};
    timeout ic_bgscan_timeout;
};
struct mwx_vif { int d; };
struct mwx_softc;
struct mwx_softc {
    int sc_hwtype = 0;
    ieee80211com sc_ic;
    unsigned sc_flags = 0;
    int8_t sc_sta_added = 0;
    uint32_t sc_scan_gen = 0;
    int sc_stopping = 0;
    ieee80211_state sc_ns_state = IEEE80211_S_INIT;
    int sc_ns_arg = -1;
    int (*sc_newstate)(ieee80211com *, ieee80211_state, int) = nullptr;
    void *sc_bgscan_arg = nullptr;
    size_t sc_bgscan_arg_size = 0;
    taskq *sc_nswq = nullptr;
    task sc_bgscan_done_task;
    mwx_vif sc_vif;
    struct { uint8_t num_streams = 2; uint8_t antenna_mask = 3; } sc_capa;
};

// ---- recording stubs -------------------------------------------------------
static std::vector<std::string> trace;
static const uint8_t etheranyaddr[6] = {};
static const char *ether_sprintf(const uint8_t *a) {
    static char b[32];
    snprintf(b, sizeof(b), "%02x:%02x:%02x:%02x:%02x:%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
    return b;
}
static std::string failName;
static int failCode = EIO;
static int splnet() { return 0; }
static void splx(int) {}
static void timeout_del(timeout *) {}
static void task_del(taskq *, task *) {}
static void free(void *, int, size_t) {}
static int step(const std::string &name)
{
    trace.push_back(name);
    return failName == name ? failCode : 0;
}
static char buf[64];
static const char *fmt(const char *name, long a) { snprintf(buf, sizeof(buf), "%s(%ld)", name, a); return buf; }
static void mt7921_mcu_hw_scan_cancel(mwx_softc *) { step("scan_cancel"); }
static int mwx_mcu_set_deep_sleep(mwx_softc *, int v) { return step(fmt("deep_sleep", v)); }
static int mt7921_mcu_set_associated_bss(mwx_softc *, int v) { return step(fmt("assoc_bss", v)); }
static int mt7921_mac_sta_update(mwx_softc *, ieee80211_node *, int a, int b) { return step(std::string("sta_update(") + std::to_string(a) + "," + std::to_string(b) + ")"); }
static int mwx_scan(mwx_softc *) { return step("scan"); }
static void mt7921_mac_set_timing(mwx_softc *) { step("set_timing"); }
static void mt7921_mac_reset_counters(mwx_softc *) { step("reset_counters"); }
static int mt7921_mcu_set_tx(mwx_softc *, mwx_vif *) { return step("set_tx"); }
static int mt7921_mcu_set_associated_peer(mwx_softc *) { return step("assoc_peer"); }
static int mt7921_mcu_set_rts_thresh(mwx_softc *, int, int) { return step("rts_thresh"); }
static void mwx_reset(mwx_softc *) { step("reset"); }
static uint8_t nodeBw = 2, nodeCenter = 42;
static void mwx_node_chan_width(ieee80211_node *, uint8_t *bw, uint8_t *center) { *bw = nodeBw; *center = nodeCenter; }
static int ieee80211_mhz2ieee(int freq, int) { return freq >= 5000 ? (freq - 5000) / 5 : (freq - 2407) / 5; }
static int mwx_mcu_send_wait(mwx_softc *, uint32_t cmd, void *data, size_t len)
{
    const uint8_t *b = (const uint8_t *)data;
    if (cmd == MCU_EXT_CMD_CHANNEL_SWITCH)
        return step("chan_switch(" + std::to_string(b[0]) + "," + std::to_string(b[1]) + "," + std::to_string(b[2]) + ")");
    return step("mcu_cmd");
}
static int stateCallbacks;
static int fakeNewstate(ieee80211com *, ieee80211_state, int) { trace.push_back("net80211_newstate"); stateCallbacks++; return 0; }

int mt7921_mcu_set_chan_info(struct mwx_softc *, int, bool = false, uint8_t = 0, uint8_t = 0, uint8_t = 0);

// PRODUCTION BODIES

// ---- fixture ---------------------------------------------------------------
struct fixture {
    mwx_softc sc;
    ieee80211_node bss;
    ieee80211_channel ch1{2412, IEEE80211_CHAN_2GHZ, 0};
    ieee80211_channel ch36{5180, IEEE80211_CHAN_5GHZ, 5210};
    fixture(int hw, ieee80211_state ostate, ieee80211_state nstate)
    {
        sc.sc_hwtype = hw;
        sc.sc_ic.ic_state = ostate;
        sc.sc_ns_state = nstate;
        sc.sc_newstate = fakeNewstate;
        sc.sc_ic.ic_bss = &bss;
        sc.sc_ic.ic_ibss_chan = &ch1;          // PHY default: never the selected AP
        bss.ni_chan = &ch36;                   // selected AP on channel 36
    }
};
static std::vector<std::string> run(fixture &f, const char *fail = "")
{
    trace.clear();
    failName = fail;
    stateCallbacks = 0;
    mwx_newstate_task(&f.sc);
    failName.clear();
    return trace;
}
static bool has(const std::vector<std::string> &t, const std::string &s)
{
    for (auto &x : t) if (x == s) return true;
    return false;
}
static bool before(const std::vector<std::string> &t, const std::string &a, const std::string &b)
{
    size_t ia = t.size(), ib = t.size();
    for (size_t i = 0; i < t.size(); i++) { if (t[i] == a && ia == t.size()) ia = i; if (t[i] == b && ib == t.size()) ib = i; }
    return ia < t.size() && ib < t.size() && ia < ib;
}
static bool equal(const std::vector<std::string> &got, const std::vector<std::string> &want)
{
    if (got == want) return true;
    puts("  got:");  for (auto &s : got) printf("    %s\n", s.c_str());
    puts("  want:"); for (auto &s : want) printf("    %s\n", s.c_str());
    return false;
}
static int failures;
#define CHECK(cond, text) do { if (cond) printf("PASS %s\n", text); else { printf("FAIL %s\n", text); failures++; } } while (0)

int main()
{
    const int chips[] = {MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902};
    const char *names[] = {"MT7921", "MT7922", "MT7902"};
    for (int i = 0; i < 3; i++) {
        const int hw = chips[i];
        std::string n = names[i];
        // AUTH from SCAN: the selected AP's channel (control 36, 80 MHz centre 42) is tuned, then the peer is added.
        {
            fixture f(hw, IEEE80211_S_SCAN, IEEE80211_S_AUTH);
            auto t = run(f);
            CHECK(equal(t, {"chan_switch(36,42,2)", "set_timing", "reset_counters", "deep_sleep(0)", "sta_update(1,1)", "net80211_newstate"}) && f.sc.sc_sta_added == 1,
                  (n + " SCAN->AUTH tunes the selected AP's channel, then adds the peer").c_str());
        }
        // AUTH from INIT (an invalid net80211 transition that the task still executes): still the selected AP.
        {
            fixture f(hw, IEEE80211_S_INIT, IEEE80211_S_AUTH);
            auto t = run(f);
            CHECK(!t.empty() && t[0] == "chan_switch(36,42,2)", (n + " INIT->AUTH still tunes the selected AP, not the PHY default").c_str());
        }
        // AUTH is independent of the optional initial tune: PHY default channel differs and is ignored.
        {
            fixture f(hw, IEEE80211_S_RUN, IEEE80211_S_AUTH);
            auto t = run(f);
            CHECK(equal(t, {"assoc_bss(0)", "sta_update(0,0)", "chan_switch(36,42,2)", "set_timing", "reset_counters", "deep_sleep(0)", "sta_update(1,1)", "net80211_newstate"}),
                  (n + " RUN->AUTH (roam) leaves the old BSS, then tunes the new selected AP").c_str());
        }
        // AUTH tune failure: no peer add, reset requested, state callback not reported as success.
        {
            fixture f(hw, IEEE80211_S_SCAN, IEEE80211_S_AUTH);
            auto t = run(f, "chan_switch(36,42,2)");
            CHECK(!has(t, "sta_update(1,1)") && !has(t, "net80211_newstate") && has(t, "reset") && f.sc.sc_sta_added == 0,
                  (n + " AUTH channel failure: no peer add, no success callback, reset requested").c_str());
        }
        // RUN with an 80 MHz peer: width switch, then the normal association sequence.
        {
            fixture f(hw, IEEE80211_S_ASSOC, IEEE80211_S_RUN);
            auto t = run(f);
            CHECK(equal(t, {"scan_cancel", "deep_sleep(0)", "chan_switch(36,42,2)", "set_timing", "set_tx", "assoc_bss(1)", "assoc_peer", "rts_thresh", "net80211_newstate"}),
                  (n + " RUN 80 MHz: width switch then association").c_str());
        }
        // RUN with a 20 MHz peer: no width switch.
        {
            fixture f(hw, IEEE80211_S_ASSOC, IEEE80211_S_RUN);
            nodeBw = 0; nodeCenter = 36;
            auto t = run(f);
            nodeBw = 2; nodeCenter = 42;
            CHECK(!has(t, "chan_switch(36,42,2)") && !has(t, "chan_switch(36,36,0)") && has(t, "assoc_bss(1)") && has(t, "net80211_newstate"),
                  (n + " RUN 20 MHz: no width switch").c_str());
        }
        // RUN width failure.  MT7902 must not report success; MT7921/22 keep the upstream behaviour (log and continue).
        {
            fixture f(hw, IEEE80211_S_ASSOC, IEEE80211_S_RUN);
            auto t = run(f, "chan_switch(36,42,2)");
            if (hw == MWX_HW_MT7902) {
                CHECK(has(t, "reset") && !has(t, "net80211_newstate") && !has(t, "assoc_bss(1)") && !has(t, "set_tx") && !has(t, "set_timing"),
                      "MT7902 RUN width failure: stops before association, requests reset, no success callback");
            } else {
                CHECK(!has(t, "reset") && has(t, "net80211_newstate") && has(t, "assoc_bss(1)"),
                      (n + " RUN width failure keeps the upstream behaviour (continues)").c_str());
            }
        }
        // Monitor mode in RUN does nothing; interface down is skipped.
        {
            fixture f(hw, IEEE80211_S_SCAN, IEEE80211_S_RUN);
            f.sc.sc_ic.ic_opmode = IEEE80211_M_MONITOR;
            auto t = run(f);
            CHECK(equal(t, {"net80211_newstate"}), (n + " monitor RUN is unchanged").c_str());
            fixture g(hw, IEEE80211_S_SCAN, IEEE80211_S_AUTH);
            g.sc.sc_ic.ic_if.if_flags = IFF_UP;
            t = run(g);
            CHECK(t.empty() && stateCallbacks == 0, (n + " newstate task is skipped while the interface is down").c_str());
        }
    }
    printf("%s (%d failures)\n", failures ? "FAILED" : "PASS newstate", failures);
    return failures ? 1 : 0;
}
