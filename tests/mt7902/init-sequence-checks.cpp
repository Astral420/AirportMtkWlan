// Host checks for the real mwx_init_hw body.  The Python driver extracts the
// production function and substitutes it at the marker below.  Every MCU/MMIO
// helper is a recording stub, so the checks observe command order, injected
// failures and chip selection without any hardware.
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define IFF_UP 0x1
#define IFF_RUNNING 0x40
#define IEEE80211_M_STA 1
#define IEEE80211_M_MONITOR 8
#define IEEE80211_ADDR_EQ(a, b) (memcmp((a), (b), 6) == 0)
#define IEEE80211_ADDR_COPY(d, s) memcpy((d), (s), 6)
#define ether_sprintf(a) "00:11:22:33:44:55"
#define MWX_DEV_LOG(sc, ...) do { if (0) printf(__VA_ARGS__); } while (0)
#define DEVNAME(sc) "mwx0"
#define MT_DMA_DCR0(x) 0x2000
#define MT_DMA_DCR0_RXD_G5_EN 0x1
#define MT_WF_RFCR(x) 0x1000
#define MT_WF_RFCR_DROP_OTHER_UC 0x20
#define MCU_EXT_CMD_SET_RX_PATH 0x4eed
#define MCU_EXT_CMD_CHANNEL_SWITCH 0x08
#define MT7921_FILTER_ENABLE (1U << 31)

enum ieee80211_state {
    IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH, IEEE80211_S_ASSOC, IEEE80211_S_RUN
};
struct ieee80211_node { void *ni_chan; };
struct ifq_t { int d; };
struct ifnet { void *if_softc; int if_flags; ifq_t if_snd; };
struct arpcom { ifnet ac_if; uint8_t ac_enaddr[6]; };
struct ieee80211com {
    arpcom ic_ac;
    int ic_opmode;
    ieee80211_state ic_state;
    ieee80211_node *ic_bss;
    void *ic_ibss_chan;
    uint8_t ic_myaddr[6];
    bool ic_wcl_mac_reconfig = false;
};
#define ic_if ic_ac.ac_if
struct mwx_node { uint16_t wcid; };
struct mwx_vif { mwx_node vif_mn; };
enum { MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902 };
struct mwx_softc {
    struct { uint64_t chip_cap = 0; } sc_capa;
    ieee80211com sc_ic;
    mwx_vif sc_vif;
    int sc_hwtype;
    int sc_fw_loaded;
    int sc_hard_reset;
    int sc_resetting;
    int sc_dma_stall_logged;
    uint32_t sc_iface_changing;
    bool sc_output_blocked, sc_mac_active, sc_mac_restoring, sc_mac_repair;
    uint8_t sc_mac_previous[6], sc_mac_requested[6];
    uint32_t sc_rxfilter;
    unsigned sc_flags;
    void *sc_dma_to;
};
static const uint8_t etheranyaddr[6] = {0};

// ---- recording stubs -------------------------------------------------------
static std::vector<std::string> trace;
static std::string failName;     // stub step that fails (empty: none)
static int failOccurrence;       // 1-based occurrence of that step; 0 = every occurrence
static int failCode = EIO;
static int seen;

static std::string fmt(const char *name, long a = -1, long b = -1)
{
    char text[96];
    if (a == -1 && b == -1)
        snprintf(text, sizeof(text), "%s", name);
    else if (b == -1)
        snprintf(text, sizeof(text), "%s(%ld)", name, a);
    else
        snprintf(text, sizeof(text), "%s(%ld,%ld)", name, a, b);
    return text;
}
static int step(const char *name, long a = -1, long b = -1)
{
    trace.push_back(fmt(name, a, b));
    if (!failName.empty() && failName == name &&
        (failOccurrence == 0 || ++seen == failOccurrence))
        return failCode;
    return 0;
}

static int mwx_preinit(mwx_softc *sc) { int rv = step("preinit"); if (!rv) sc->sc_fw_loaded = 1; return rv; }
static int mwx_mcu_set_deep_sleep(mwx_softc *, int v) { return step("deep_sleep", v); }
static int mt7921_mcu_set_mac_enable(mwx_softc *, int a, int b) { return step("mac_enable", a, b); }
static int mt7921_mcu_set_channel_domain(mwx_softc *) { return step("channel_domain"); }
static int mt7921_mcu_set_rate_txpower(mwx_softc *) { return step("rate_txpower"); }
static void mt7921_mac_reset_counters(mwx_softc *) { step("reset_counters"); }
static void mwx_mac_wtbl_update(mwx_softc *, int wcid) { step("wtbl_update", wcid); }
static int mt7921_mcu_uni_add_dev(mwx_softc *, mwx_vif *, mwx_node *, int enable) { return step("add_dev", enable); }
static int mt7921_mcu_set_tx(mwx_softc *, mwx_vif *) { return step("set_tx"); }
static int mt7921_mcu_set_chan_info(mwx_softc *, int cmd) { return step(cmd == MCU_EXT_CMD_SET_RX_PATH ? "chan_info_rx_path" : "chan_info_switch"); }
static int mt7921_set_channel(mwx_softc *) { return step("set_channel"); }
static int mt7921_mcu_set_sniffer(mwx_softc *, int enable) { return step("sniffer", enable); }
static int mt7921_mcu_set_beacon_filter(mwx_softc *, int v) { return step("beacon_filter", v); }
static void mwx_scan_reset_rx_deaf(mwx_softc *) {}
static void timeout_add_sec(void *, int) {}
static void ifq_clr_oactive(ifq_t *) {}
static void mwx_set(mwx_softc *, uint32_t reg, uint32_t v) { step("set", reg, v); }
static void mwx_clear(mwx_softc *, uint32_t reg, uint32_t v) { step("clear", reg, v); }
static void mwx_write(mwx_softc *, uint32_t reg, uint32_t v) { step("write", reg, v); }
static void ieee80211_new_state(ieee80211com *, ieee80211_state s, int) { step("new_state", s); }
static void ieee80211_begin_scan(ifnet *) { step("begin_scan"); }
// MT7902 additions, recorded only when the production body calls them.
static int mt7921_mcu_set_rx_filter(mwx_softc *, uint32_t fif, uint8_t, uint32_t map) { return step("rx_filter", (long)fif, (long)map); }
static int mwx_mt7902_start_rx_path(mwx_softc *) { return step("start_rx_path"); }
static int mwx_mcu_wf_rf_pin_ctrl(mwx_softc *, uint8_t action) { return step("wf_rf_pin_ctrl", action); }
// STUBS-MT7902

// PRODUCTION BODIES

// ---- fixture ---------------------------------------------------------------
struct fixture {
    mwx_softc sc{};
    ieee80211_node bss{};
    int chan = 0;
    fixture(int hw, int opmode, bool fwLoaded = true)
    {
        sc.sc_hwtype = hw;
        sc.sc_ic.ic_opmode = opmode;
        sc.sc_ic.ic_bss = &bss;
        sc.sc_ic.ic_ibss_chan = &chan;
        sc.sc_vif.vif_mn.wcid = 5;
        sc.sc_fw_loaded = fwLoaded;
        sc.sc_ic.ic_ac.ac_if.if_softc = &sc;
        memset(sc.sc_ic.ic_ac.ac_enaddr, 0, 6);
    }
    ifnet *ifp() { return &sc.sc_ic.ic_ac.ac_if; }
};

static std::vector<std::string> run(int hw, int opmode, const char *fail = "", int occurrence = 1,
    bool fwLoaded = true, int *result = nullptr)
{
    trace.clear();
    failName = fail;
    failOccurrence = occurrence;
    seen = 0;
    fixture f(hw, opmode, fwLoaded);
    int rv = mwx_init_hw(f.ifp());
    if (result)
        *result = rv;
    failName.clear();
    return trace;
}

static bool equal(const std::vector<std::string> &got, const std::vector<std::string> &want)
{
    if (got == want)
        return true;
    puts("  got:");
    for (auto &s : got) printf("    %s\n", s.c_str());
    puts("  want:");
    for (auto &s : want) printf("    %s\n", s.c_str());
    return false;
}

static int failures;
#define CHECK(cond, text) do { if (cond) printf("PASS %s\n", text); else { printf("FAIL %s\n", text); failures++; } } while (0)

// Golden sequences.  The MT7921/MT7922 sequences must never change in Phase 3.
static const std::vector<std::string> kGeneric792xSta = {
    "deep_sleep(0)", "mac_enable(0,1)", "channel_domain", "rate_txpower", "reset_counters",
    "wtbl_update(5)", "add_dev(1)", "set_tx", "sniffer(0)", "clear(8192,1)",
    "write(4096,32)", "begin_scan",
};
static const std::vector<std::string> kGeneric792xMonitor = {
    "deep_sleep(0)", "mac_enable(0,1)", "channel_domain", "rate_txpower", "reset_counters",
    "wtbl_update(5)", "add_dev(1)", "set_tx", "chan_info_rx_path", "set_channel",
    "sniffer(1)", "beacon_filter(0)", "set(8192,1)", "write(4096,0)", "new_state(4)",
};
// MT7902 STA sequence.  Phase 3 steps S1-S6 edit this one table.
static const std::vector<std::string> kMt7902Sta = {
    "deep_sleep(0)", "mac_enable(0,1)", "channel_domain", "start_rx_path", "rate_txpower", "reset_counters",
    "add_dev(1)", "wtbl_update(5)", "set_tx", "clear(8192,1)", "rx_filter(2147483648,0)", "begin_scan",
};

int main()
{
    // --- MT7921/MT7922 parity (fixed for all of Phase 3) ---
    for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922}) {
        CHECK(equal(run(hw, IEEE80211_M_STA), kGeneric792xSta), hw == MWX_HW_MT7921 ? "MT7921 STA init sequence is the upstream golden" : "MT7922 STA init sequence is the upstream golden");
        CHECK(equal(run(hw, IEEE80211_M_MONITOR), kGeneric792xMonitor), hw == MWX_HW_MT7921 ? "MT7921 monitor init sequence is the upstream golden" : "MT7922 monitor init sequence is the upstream golden");
    }
    // Preinit runs first when firmware is not loaded.
    {
        auto t = run(MWX_HW_MT7921, IEEE80211_M_STA, "", 1, false);
        CHECK(!t.empty() && t[0] == "preinit", "firmware not loaded: preinit is the first step");
    }
    // --- failure injection: cold init (fwLoaded=false, reloaded=true) aborts immediately at every failing step ---
    // (On warm init, upstream b3f1a1d's warm_fail: reloads firmware once and retries.)
    struct { const char *name; int hw; int opmode; } aborting[] = {
        {"channel_domain", MWX_HW_MT7921, IEEE80211_M_STA},
        {"rate_txpower", MWX_HW_MT7921, IEEE80211_M_STA},
        {"add_dev", MWX_HW_MT7921, IEEE80211_M_STA},
        {"set_tx", MWX_HW_MT7921, IEEE80211_M_STA},
        {"chan_info_rx_path", MWX_HW_MT7921, IEEE80211_M_MONITOR},
        {"set_channel", MWX_HW_MT7921, IEEE80211_M_MONITOR},
        {"channel_domain", MWX_HW_MT7902, IEEE80211_M_STA},
        {"rate_txpower", MWX_HW_MT7902, IEEE80211_M_STA},
        {"add_dev", MWX_HW_MT7902, IEEE80211_M_STA},
        {"set_tx", MWX_HW_MT7902, IEEE80211_M_STA},
        {"rx_filter", MWX_HW_MT7902, IEEE80211_M_STA},
        {"start_rx_path", MWX_HW_MT7902, IEEE80211_M_STA},
    };
    bool abortOk = true;
    for (auto &a : aborting) {
        int rv = 0;
        auto good = run(a.hw, a.opmode, "", 1, false);
        auto bad = run(a.hw, a.opmode, a.name, 1, false, &rv);
        size_t at = 0;
        while (at < good.size() && good[at].rfind(a.name, 0) != 0) at++;
        bool ok = rv == EIO && bad.size() == at + 1 && bad.back().rfind(a.name, 0) == 0;
        if (!ok) { printf("  abort check failed for %s hw=%d\n", a.name, a.hw); equal(bad, good); }
        abortOk &= ok;
    }
    CHECK(abortOk, "an injected failure at each aborting step returns the error and sends nothing afterwards");
    // MAC enable: one warm failure reloads firmware and retries; a persistent failure is returned.
    for (int hw : {MWX_HW_MT7921, MWX_HW_MT7902}) {
        int rv = -1;
        auto t = run(hw, IEEE80211_M_STA, "mac_enable", 1, true, &rv);
        CHECK(rv == 0 && t.size() > 4 && t[1] == "mac_enable(0,1)" && t[2] == "preinit" && t[4] == "mac_enable(0,1)", "a single warm MAC enable failure reloads firmware and retries");
        t = run(hw, IEEE80211_M_STA, "mac_enable", 0, true, &rv);
        CHECK(rv == EIO && t.back().rfind("mac_enable", 0) == 0, "a persistent MAC enable failure is returned and nothing follows it");
    }
    // Non-aborting steps keep going and init succeeds.
    {
        int rv = -1;
        auto t = run(MWX_HW_MT7921, IEEE80211_M_STA, "deep_sleep", 1, true, &rv);
        CHECK(rv == 0 && t.back() == "begin_scan", "deep sleep disable failure is logged and init continues");
        t = run(MWX_HW_MT7921, IEEE80211_M_STA, "sniffer", 1, true, &rv);
        CHECK(rv == 0 && t.back() == "begin_scan", "MT7921 sniffer disable failure is logged and init continues (upstream policy)");
    }
    // --- MT7902 ---
    CHECK(equal(run(MWX_HW_MT7902, IEEE80211_M_STA), kMt7902Sta), "MT7902 STA init sequence");
    CHECK(equal(run(MWX_HW_MT7902, IEEE80211_M_MONITOR), kGeneric792xMonitor), "MT7902 monitor init sequence is unchanged by Phase 3");
    // S1: no sniffer command on MT7902 STA init, even when other steps fail.
    {
        auto t = run(MWX_HW_MT7902, IEEE80211_M_STA);
        bool none = true;
        for (auto &s : t) none &= s.rfind("sniffer", 0) != 0;
        CHECK(none, "MT7902 STA init sends no sniffer command");
    }
    // S2: the firmware owns the filter on MT7902 STA; the host never writes RFCR there.
    {
        auto t = run(MWX_HW_MT7902, IEEE80211_M_STA);
        bool noRfcr = true;
        for (auto &s : t) noRfcr &= s.rfind("write(4096", 0) != 0;
        CHECK(noRfcr, "MT7902 STA init does not write MT_WF_RFCR directly");
        int rv = 0;
        t = run(MWX_HW_MT7902, IEEE80211_M_STA, "rx_filter", 1, true, &rv);
        CHECK(rv == EIO && t.back().rfind("rx_filter", 0) == 0, "MT7902 MCU RX filter failure is returned and init stops");
        t = run(MWX_HW_MT7921, IEEE80211_M_STA);
        bool none = true;
        for (auto &s : t) none &= s.rfind("rx_filter", 0) != 0;
        CHECK(none, "MT7921 never sends the MCU RX filter");
    }
    // S3: on MT7902 the WTBL entry is created only after DEV+BSS succeed.
    {
        int rv = 0;
        auto t = run(MWX_HW_MT7902, IEEE80211_M_STA, "add_dev", 0, true, &rv);
        bool noWtbl = true;
        for (auto &s : t) noWtbl &= s.rfind("wtbl_update", 0) != 0;
        CHECK(rv == EIO && noWtbl, "MT7902 add failure returns before any WTBL update");
    }
    // S6: RX_PATH is attempted only for MT7902 STA, after the channel domain and before rate power.
    {
        int rv = 0;
        auto t = run(MWX_HW_MT7902, IEEE80211_M_STA, "start_rx_path", 1, true, &rv);
        bool noRate = true;
        for (auto &s : t) noRate &= s != "rate_txpower";
        CHECK(rv == EIO && noRate && t.back() == "start_rx_path", "MT7902 RX_PATH failure is returned before rate power and init stops");
        for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922}) {
            t = run(hw, IEEE80211_M_STA);
            bool none = true;
            for (auto &s : t) none &= s != "start_rx_path";
            CHECK(none, "MT7921/22 never attempt RX_PATH");
        }
        t = run(MWX_HW_MT7902, IEEE80211_M_MONITOR);
        bool none = true;
        for (auto &s : t) none &= s != "start_rx_path";
        CHECK(none, "MT7902 monitor does not use the guarded STA RX_PATH");
    }
    // CHECKS-7902
    printf("%s (%d failures)\n", failures ? "FAILED" : "PASS init sequence", failures);
    return failures ? 1 : 0;
}
