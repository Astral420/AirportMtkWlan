#include "functional-host.hpp"
// Init's unrelated device operations remain firmware-boundary stubs. Activation,
// channel construction, ordinary wait, and disabled diagnostic gates are real.
enum { MAC_ENABLE = 10, CHANNEL_DOMAIN, POWER, COUNTERS, WTBL, TX, SNIFFER, RXFILTER, REG_WRITE, BEGIN_SCAN };
static int boundary(unsigned operation) { record(operation); return operation == failing_cmd ? send_error : 0; }
static int mwx_preinit(mwx_softc *) { return 0; }
static int mt7921_mcu_set_mac_enable(mwx_softc *, int, int) { return boundary(MAC_ENABLE); }
static int mt7921_mcu_set_channel_domain(mwx_softc *) { return boundary(CHANNEL_DOMAIN); }
static int mt7921_mcu_set_rate_txpower(mwx_softc *) { return boundary(POWER); }
static void mt7921_mac_reset_counters(mwx_softc *) { boundary(COUNTERS); }
static int mwx_mac_wtbl_update(mwx_softc *, int wcid) { CHECK(wcid == 19); return boundary(WTBL); }
static int mt7921_mcu_set_tx(mwx_softc *, mwx_vif *) { return boundary(TX); }
static int mt7921_mcu_set_sniffer(mwx_softc *, int) { return boundary(SNIFFER); }
static int mt7921_mcu_set_beacon_filter(mwx_softc *, int) { return 0; }
static int mt7921_mcu_set_rx_filter(mwx_softc *, uint32_t fif, uint32_t mask, uint32_t value) {
    CHECK(fif == (1U << 31) && mask == 0 && value == 0); return boundary(RXFILTER);
}
static void mwx_set(mwx_softc *, unsigned, unsigned) {}
static void mwx_clear(mwx_softc *, unsigned, unsigned) {}
static void mwx_write(mwx_softc *, unsigned, unsigned) { boundary(REG_WRITE); }
static void ifq_clr_oactive(int *) {}
static void ieee80211_new_state(ieee80211com *ic, ieee80211_state state, int) { ic->ic_state = state; }
static void ieee80211_begin_scan(ifnet *) { boundary(BEGIN_SCAN); ++queued; }
[[noreturn]] static void panic(const char *, ...) { throw std::runtime_error("unexpected opmode"); }

#define printf(...) ((void)0)
// PRODUCTION_FUNCTIONS
#undef printf

static mwx_softc device(int chip = 7902) {
    mwx_softc sc; sc.sc_hwtype = chip;
    sc.sc_ic.ic_channels[1] = {2412, IEEE80211_CHAN_2GHZ, 0};
    sc.sc_ic.ic_channels[36] = {5180, IEEE80211_CHAN_5GHZ, 5210};
    return sc;
}
static void channel_initial() {
    for (int chip : {7902, 7921, 7922}) {
        clear(); auto sc = device(chip);
        ieee80211_node peer; peer.ni_chan = &sc.sc_ic.ic_channels[36];
        sc.sc_ic.ic_bss = &peer; sc.sc_ic.ic_ibss_chan = &sc.sc_ic.ic_channels[1];
        CHECK(mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH) == 0);
        CHECK(packets.size() == 1 && packets[0].bytes.size() == 76);
        const auto &p = packets[0].bytes;
        // All inputs are valid on the baseline too: it chooses the stale BSS
        // instead of the configured PHY default, so this fails without a crash.
        CHECK(p[0] == (chip == 7902 ? 1 : 36));
        CHECK(p[1] == (chip == 7902 ? 1 : 42));
        CHECK(p[2] == (chip == 7902 ? 0 : 2));
        CHECK(width_calls == (chip == 7902 ? 0 : 1));
        CHECK(p[3] == 2 && p[4] == 2 && p[10] == (chip == 7902 ? 0 : 1));
        CHECK(p[17] == p[2] && p[18] == p[1]);
    }
}
static void channel_validation() {
    auto sc = device(); ieee80211_node peer;
    sc.sc_ic.ic_bss = &peer; sc.sc_ic.ic_ibss_chan = &sc.sc_ic.ic_channels[1];
    CHECK(mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_SET_RX_PATH) == 0);
    CHECK(packets.back().bytes[0] == 1 && packets.back().bytes[4] == 3 && width_calls == 0);
    for (unsigned flags : {0U, 1U, unsigned(IEEE80211_CHAN_2GHZ)}) {
        clear(); ieee80211_channel invalid{flags == IEEE80211_CHAN_2GHZ ? 0U : 2412U, flags, 0};
        sc.sc_ic.ic_ibss_chan = &invalid;
        CHECK(mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH) == EINVAL);
        CHECK(packets.empty());
    }
    sc.sc_ic.ic_ibss_chan = nullptr;
    CHECK(mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH) == EINVAL);
    CHECK(packets.empty());
    // Valid RUN uses the negotiated peer width on all supported devices.
    for (int chip : {7902, 7921, 7922}) {
        clear(); sc.sc_hwtype = chip; sc.sc_ic.ic_state = IEEE80211_S_RUN;
        peer.ni_chan = &sc.sc_ic.ic_channels[36];
        CHECK(mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH) == 0);
        CHECK(packets[0].bytes[0] == 36 && packets[0].bytes[1] == 42 && packets[0].bytes[2] == 2);
        CHECK(width_calls == 1);
    }
    clear(); sc.sc_hwtype = 7902; peer.ni_chan = nullptr;
    CHECK(mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH) == EINVAL);
    CHECK(packets.empty());
    // A positive transport error survives the channel builder unchanged.
    peer.ni_chan = &sc.sc_ic.ic_channels[36]; failing_cmd = MCU_EXT_CMD_CHANNEL_SWITCH; wait_error = 35;
    CHECK(mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH) == 35);
}
static void activation() {
    for (int chip : {7902, 7921, 7922}) for (int mode : {IEEE80211_M_STA, IEEE80211_M_MONITOR})
    for (int enable : {0, 1}) for (bool private_mac : {false, true}) {
        clear(); auto sc = device(chip); sc.sc_ic.ic_opmode = mode;
        if (private_mac) sc.sc_ic.ic_myaddr[0] = 0xaa;
        CHECK(mt7921_mcu_uni_add_dev(&sc, &sc.sc_vif, &sc.sc_vif.vif_mn, enable) == 0);
        CHECK(packets.size() == 2);
        CHECK(packets[0].cmd == (enable ? MCU_UNI_CMD_DEV_INFO_UPDATE : MCU_UNI_CMD_BSS_INFO_UPDATE));
        CHECK(packets[1].cmd == (enable ? MCU_UNI_CMD_BSS_INFO_UPDATE : MCU_UNI_CMD_DEV_INFO_UPDATE));
        const auto &dev = packets[enable ? 0 : 1].bytes;
        const auto &bss = packets[enable ? 1 : 0].bytes;
        CHECK(dev.size() == 16 && bss.size() == 36);
        CHECK(dev[0] == 2 && dev[1] == 0 && dev[8] == enable);
        CHECK(memcmp(dev.data() + 10, private_mac ? sc.sc_ic.ic_myaddr : sc.sc_lladdr, 6) == 0);
        mt76_connac_bss_basic_tlv basic; memcpy(&basic, bss.data() + 4, sizeof(basic));
        CHECK(basic.active == enable && basic.conn_state == 1);
        CHECK(basic.conn_type == ((mode == IEEE80211_M_STA ? STA_TYPE_STA : STA_TYPE_AP) | NETWORK_INFRA));
        unsigned expected_wcid = chip == 7902 && mode == IEEE80211_M_STA && enable ? 0 : 19;
        CHECK(basic.bmc_tx_wlan_idx == expected_wcid && basic.sta_idx == expected_wcid);
        CHECK(sc.sc_vif.vif_mn.wcid == 19 && forbidden_diagnostic_calls == 0);
    }
}
static void darwin_errors() {
    // Exercise actual builder -> ordinary send/wait -> simulated firmware,
    // both directions, first/second command, enqueue and positive Darwin waits.
    for (int enable : {0, 1}) for (unsigned failed : {MCU_UNI_CMD_DEV_INFO_UPDATE, MCU_UNI_CMD_BSS_INFO_UPDATE})
    for (int stage : {0, 1}) for (int error : {5, 12, 35, 60}) {
        clear(); auto sc = device(); failing_cmd = failed;
        if (stage) wait_error = error; else send_error = error;
        CHECK(mt7921_mcu_uni_add_dev(&sc, &sc.sc_vif, &sc.sc_vif.vif_mn, enable) == error);
        bool first = failed == (enable ? MCU_UNI_CMD_DEV_INFO_UPDATE : MCU_UNI_CMD_BSS_INFO_UPDATE);
        CHECK(packets.size() == (first ? 1U : 2U));
        CHECK(forbidden_diagnostic_calls == 0);
    }
    // Unaffected chips retain their existing first-command positive-error
    // behavior; negative errors must still stop activation on every chip.
    for (int chip : {7921, 7922}) {
        clear(); auto sc = device(chip); failing_cmd = MCU_UNI_CMD_DEV_INFO_UPDATE; wait_error = 35;
        CHECK(mt7921_mcu_uni_add_dev(&sc, &sc.sc_vif, &sc.sc_vif.vif_mn, 1) == 0);
        CHECK(packets.size() == 2);
    }
    for (int chip : {7902, 7921, 7922}) {
        clear(); auto sc = device(chip); failing_cmd = MCU_UNI_CMD_DEV_INFO_UPDATE; wait_error = -EIO;
        CHECK(mt7921_mcu_uni_add_dev(&sc, &sc.sc_vif, &sc.sc_vif.vif_mn, 1) == -EIO);
        CHECK(packets.size() == 1);
    }
}
static void init_defaults() {
    for (int chip : {7902, 7921, 7922}) {
        clear(); auto sc = device(chip); sc.sc_ic.ic_if.if_softc = &sc;
        sc.sc_ic.ic_ibss_chan = &sc.sc_ic.ic_channels[1];
        CHECK(mwx_init_hw(&sc.sc_ic.ic_if) == 0);
        const std::vector<unsigned> expected = chip == 7902 ? std::vector<unsigned>{
            MAC_ENABLE, CHANNEL_DOMAIN, POWER, COUNTERS, MCU_UNI_CMD_DEV_INFO_UPDATE,
            MCU_UNI_CMD_BSS_INFO_UPDATE, WTBL, TX, RXFILTER, BEGIN_SCAN} : std::vector<unsigned>{
            MAC_ENABLE, CHANNEL_DOMAIN, POWER, COUNTERS, WTBL, MCU_UNI_CMD_DEV_INFO_UPDATE,
            MCU_UNI_CMD_BSS_INFO_UPDATE, TX, SNIFFER, REG_WRITE, BEGIN_SCAN};
        CHECK(operations == expected);
        CHECK(sc.sc_ic.ic_if.if_flags & IFF_RUNNING);
        CHECK(queued == 1 && forbidden_diagnostic_calls == 0 && sc.sc_mcu_diag == 0);
        CHECK(std::find(operations.begin(), operations.end(), MCU_EXT_CMD_SET_RX_PATH) == operations.end());
        CHECK(std::find(operations.begin(), operations.end(), MCU_EXT_CMD_CHANNEL_SWITCH) == operations.end());
    }
}
static void init_errors() {
    for (unsigned failed : std::vector<unsigned>{MAC_ENABLE, CHANNEL_DOMAIN, POWER, MCU_UNI_CMD_DEV_INFO_UPDATE,
                           MCU_UNI_CMD_BSS_INFO_UPDATE, TX, RXFILTER}) {
        clear(); auto sc = device(); sc.sc_ic.ic_if.if_softc = &sc;
        sc.sc_ic.ic_ibss_chan = &sc.sc_ic.ic_channels[1]; failing_cmd = failed; send_error = 35;
        CHECK(mwx_init_hw(&sc.sc_ic.ic_if) == 35);
        CHECK(operations.back() == failed && !(sc.sc_ic.ic_if.if_flags & IFF_RUNNING) && queued == 0);
        if (failed == MCU_UNI_CMD_DEV_INFO_UPDATE || failed == MCU_UNI_CMD_BSS_INFO_UPDATE)
            CHECK(std::find(operations.begin(), operations.end(), WTBL) == operations.end());
    }
}
int main(int argc, char **argv) {
    return run_cases(argc, argv, {{"channel-initial", channel_initial}, {"channel-validation", channel_validation},
        {"activation", activation}, {"darwin-errors", darwin_errors}, {"init-defaults", init_defaults}, {"init-errors", init_errors}});
}
