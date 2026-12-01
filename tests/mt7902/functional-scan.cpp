#include "functional-host.hpp"
static int mt7921_mcu_set_chan_info(mwx_softc *, int) { return 0; }
// PRODUCTION_FUNCTIONS

static mwx_softc device(int chip = 7902) {
    mwx_softc sc; sc.sc_hwtype = chip;
    sc.sc_ic.ic_if.if_flags = IFF_RUNNING;
    sc.sc_ic.ic_channels[1] = {2412, IEEE80211_CHAN_2GHZ, 0};
    sc.sc_ic.ic_channels[6] = {2437, IEEE80211_CHAN_2GHZ, 0};
    sc.sc_ic.ic_channels[36] = {5180, IEEE80211_CHAN_5GHZ, 0};
    sc.sc_newstate = stack_state;
    return sc;
}
static void dispatch(mwx_softc &sc) {
    sc.sc_ic.ic_softc = &sc;
    CHECK(mwx_newstate(&sc.sc_ic, IEEE80211_S_SCAN, -1) == 0);
    mwx_newstate_task(&sc);
    CHECK(lock_depth == 0);
}
static mt76_connac_hw_scan_req request() {
    CHECK(packets.size() == 1 && packets[0].cmd == MCU_CE_CMD_START_HW_SCAN);
    CHECK(packets[0].bytes.size() == sizeof(mt76_connac_hw_scan_req));
    mt76_connac_hw_scan_req req; memcpy(&req, packets[0].bytes.data(), sizeof(req));
    return req;
}
static void initial() {
    auto sc = device(); dispatch(sc);
#ifdef AIRPORT_WCL
    CHECK(packets.empty());
    CHECK(callbacks == 0 && sc.sc_ic.ic_state == IEEE80211_S_INIT && sc.sc_flags == 0);
    sc.sc_ic.ic_wcl_mac_reconfig = true; dispatch(sc);
    CHECK(packets.empty() && callbacks == 0 && queued == 2);
    CHECK(sc.sc_scan_seq_num == 0 && forbidden_diagnostic_calls == 0);
#else
    auto req = request();
    CHECK(req.channels_num == 3 && callbacks == 1 && sc.sc_flags == MWX_FLAG_SCANNING);
    CHECK(sc.sc_ic.ic_state == IEEE80211_S_SCAN && req.timeout_value == 0);
#endif
}
static void requested() {
    for (bool join : {false, true}) {
        clear(); auto sc = device(); sc.sc_scan_seq_num = 127;
        sc.sc_ic.ic_wcl_scan_requested = !join; sc.sc_ic.ic_wcl_join_requested = join;
        dispatch(sc); auto req = request();
        CHECK(callbacks == 1 && sc.sc_ic.ic_state == IEEE80211_S_SCAN);
        CHECK(sc.sc_flags == MWX_FLAG_SCANNING && host_probes == 0);
        CHECK(sc.sc_ic.ic_flags & IEEE80211_F_ASCAN);
        CHECK(req.seq_num == 0 && req.scan_type == 0 && req.probe_req_num == 0);
        CHECK(req.timeout_value == 0 && req.channel_dwell_time == 0 && req.channel_min_dwell_time == 0);
        CHECK(req.channels_num == 3 && req.channels[0].channel_num == 36 && req.channels[0].band == 2);
        CHECK(req.channels[1].channel_num == 1 && req.channels[2].channel_num == 6);
        CHECK(req.scan_func == SCAN_FUNC_SPLIT_SCAN && req.ssids_num == 0 && req.ies_len == 0);
        CHECK(forbidden_diagnostic_calls == 0);
        CHECK(cleanup_calls == 1 && link_down_calls == 1);
        dispatch(sc); CHECK(packets.size() == 1 && callbacks == 1 && queued == 2);
    }
}
static void active_ssid() {
#ifdef AIRPORT_WCL
    auto sc = device(); sc.sc_ic.ic_wcl_scan_requested = true; sc.sc_ic.ic_wcl_scan_active = true;
    sc.sc_ic.ic_wcl_scan_ssid_length = 6; memcpy(sc.sc_ic.ic_wcl_scan_ssid, "hidden", 6);
    sc.sc_ic.ic_wcl_scan_restricted = true;
    sc.sc_ic.ic_wcl_scan_channels[6 / 8] = 1U << (6 % 8);
    dispatch(sc); auto req = request();
    CHECK(req.scan_type == 1 && req.probe_req_num == 2 && req.ssids_num == 1);
    CHECK(req.ssids[0].ssid_len == 6 && memcmp(req.ssids[0].ssid, "hidden", 6) == 0);
    CHECK(req.channels_num == 1 && req.channels[0].channel_num == 6);
    CHECK(host_probes == 0 && forbidden_diagnostic_calls == 0);
#endif
}
static void other_devices() {
    for (int chip : {7921, 7922}) {
        clear(); auto sc = device(chip); dispatch(sc); auto req = request();
        CHECK(req.channels_num == 3 && callbacks == 1 && sc.sc_ic.ic_state == IEEE80211_S_SCAN);
        CHECK(req.timeout_value == 360 && req.channel_dwell_time == 120 && req.channel_min_dwell_time == 120);
        CHECK(host_probes == 1 && forbidden_diagnostic_calls == 0);
    }
}
static void failures() {
    for (int failure : {0, 1}) {
        clear(); auto sc = device(); sc.sc_ic.ic_wcl_scan_requested = true;
        if (failure) { failing_cmd = MCU_CE_CMD_START_HW_SCAN; send_error = 35; }
        else fail_allocation = 1;
        dispatch(sc);
        CHECK(resets == 1 && callbacks == 0 && sc.sc_ic.ic_state == IEEE80211_S_INIT);
        CHECK(sc.sc_flags == 0 && packets.size() == (failure ? 1U : 0U));
    }
    clear(); auto sc = device(); sc.sc_ic.ic_if.if_flags = 0;
    CHECK(mwx_scan(&sc) == 0 && packets.empty() && sc.sc_flags == 0 && sc.sc_ic.ic_state == IEEE80211_S_INIT);
}
int main(int argc, char **argv) {
    return run_cases(argc, argv, {{"initial", initial}, {"requested", requested}, {"active-ssid", active_ssid},
        {"other-devices", other_devices}, {"failures", failures}});
}
