// Minimal host boundary shared by the extracted functional driver tests.
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>
using u_int = unsigned int;
#define __packed __attribute__((packed))
#define htole16(x) (x)
#define htole32(x) (x)
#define le16toh(x) (x)
#define le32toh(x) (x)
#define IEEE80211_STA_ONLY 1
#define IEEE80211_ADDR_LEN 6
#define ETHER_ADDR_LEN 6
#define IEEE80211_NWID_LEN 32
#define IEEE80211_CHAN_MAX 255
#define IEEE80211_M_STA 1
#define IEEE80211_M_MONITOR 2
#define IEEE80211_CHAN_2GHZ 0x80
#define IEEE80211_CHAN_5GHZ 0x100
#define IEEE80211_IS_CHAN_2GHZ(c) (((c)->ic_flags & IEEE80211_CHAN_2GHZ) != 0)
#define IEEE80211_NODE_HT 1
#define IEEE80211_NODE_VHT 2
#define IEEE80211_F_ASCAN 1
#define CMD_CBW_20MHZ 0
#define CMD_CBW_80MHZ 2
#define CMD_CBW_160MHZ 3
#define CH_SWITCH_NORMAL 0
#define MWX_HW_MT7902 7902
#define MWX_FLAG_SCANNING 1
#define MWX_FLAG_BGSCAN 2
#define IFF_RUNNING 0x40
#define IFF_DEBUG 4
#define IFM_MODE(x) (x)
#define IFM_AUTO 0
#define IEEE80211_MODE_AUTO 0
#define LINK_STATE_DOWN 0
#define DEVNAME(sc) "host-test"
#define IOLog(...) ((void)0)
#define MWX_DEV_LOG(...) ((void)0)
#define DPRINTF(...) ((void)0)
#define IEEE80211_ADDR_EQ(a,b) (memcmp(a,b,6) == 0)
#define IEEE80211_ADDR_COPY(a,b) memcpy(a,b,6)
#define DEV_INFO_ACTIVE 0
#define UNI_BSS_INFO_BASIC 0
#define EXT_BSSID_START 0x10
#define HW_BSSID_0 0
#define STA_TYPE_STA 1
#define STA_TYPE_AP 2
#define NETWORK_INFRA 0x10000
#define MCU_UNI_CMD_DEV_INFO_UPDATE 0x20001
#define MCU_UNI_CMD_BSS_INFO_UPDATE 0x20002
#define MCU_CE_CMD_GET_NIC_CAPAB 0x4008a
#define MCU_CE_QUERY_REG_READ 0x500c0
#define MCU_EXT_CMD_SET_RX_PATH 0x8004e
#define MCU_EXT_CMD_CHANNEL_SWITCH 0x80008
#define MCU_CE_CMD_START_HW_SCAN 0x40003
#define MCU_CE_CMD_SET_RATE_TX_POWER 0x4005d
#define MT_HW_CHIPID 0x70010200
#define MT_DMA_CPU_IDX 8
#define MT_DMA_DMA_IDX 12
#define MT_DMA_DCR0(x) 0x100
#define MT_DMA_DCR0_RXD_G5_EN 1
#define MT_WF_RFCR(x) 0x200
#define MT_WF_RFCR_DROP_OTHER_UC 2
#define MT76_HW_SCAN_IE_LEN 600
#define SCAN_FUNC_SPLIT_SCAN 0x20
#define SCAN_FUNC_RANDOM_MAC 1
#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::string(__func__) + ": " #x); } while (0)

enum ieee80211_state { IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH,
    IEEE80211_S_ASSOC, IEEE80211_S_RUN };
enum { MWX_DIAG17_SCAN_DEFERRED, MWX_DIAG17_BSS_RESULT, MWX_DIAG17_SETUP_END };
struct ieee80211_channel { unsigned ic_freq = 0, ic_flags = 0, ic_center_freq1 = 0; };
struct ieee80211_node {
    ieee80211_channel *ni_chan = nullptr;
    int ni_flags = 0, ni_chw = 0, ni_vht_chanwidth = 0, ni_vht_chan1 = 0;
    int ni_htcaps = 0, ni_vhtcaps = 0;
};
struct ifnet { void *if_softc = nullptr; unsigned if_flags = 0; int if_snd = 0; char if_xname[16] = {}; };
struct arpcom : ifnet { uint8_t ac_enaddr[6] = {}; };
struct media_entry { int ifm_media = 0; };
static media_entry media;
struct ieee80211com {
    arpcom ic_if;
    void *ic_softc = nullptr;
    ieee80211_state ic_state = IEEE80211_S_INIT;
    int ic_opmode = IEEE80211_M_STA, ic_flags = IEEE80211_F_ASCAN;
    ieee80211_node *ic_bss = nullptr;
    ieee80211_channel *ic_ibss_chan = nullptr;
    ieee80211_channel ic_channels[256];
    uint8_t ic_myaddr[6] = {};
    struct { media_entry *ifm_cur = &media; } ic_media;
    bool ic_wcl_scan_requested = false, ic_wcl_join_requested = false, ic_wcl_mac_reconfig = false;
    bool ic_wcl_scan_active = false, ic_wcl_scan_restricted = false;
    unsigned ic_wcl_scan_ssid_length = 0;
    uint8_t ic_wcl_scan_ssid[32] = {}, ic_wcl_scan_channels[256] = {};
};
struct mwx_node { uint16_t wcid = 19; };
struct mwx_vif { uint8_t idx = 3, omac_idx = 2, band_idx = 0, wmm_idx = 1; mwx_node vif_mn; };
struct mwx_queue { unsigned mq_prod = 0, mq_regbase = 0, mq_cons = 0; };
struct mwx_diag24_channel { uint8_t control, center, bw, band; };
struct mwx_diag21_request { uint32_t setup, firmware; uint64_t ticket; };
struct mwx_mcu_diag_scan {
    uint32_t generation = 0, epoch = 0;
    uint8_t scan_seq = 0;
    bool background = false, browse = false, join = false, capture_request = false;
    int request = 0;
};
struct mwx_softc {
    int sc_hwtype = MWX_HW_MT7902, sc_mcu_diag = 0;
    bool sc_fw_loaded = true, sc_suspended = false;
    ieee80211com sc_ic;
    mwx_vif sc_vif;
    unsigned sc_flags = 0, sc_rxfilter = 0, sc_rx_pkt_event = 0;
    uint8_t sc_lladdr[6] = {0x50, 1, 2, 3, 4, 5};
    struct { uint8_t num_streams = 2, antenna_mask = 3; bool has_2ghz = true, has_5ghz = true, has_6ghz = false; } sc_capa;
    uint8_t sc_scan_seq_num = 0;
    uint32_t sc_mcu_diag_scan_epoch = 0;
    mwx_queue sc_txmcuq, sc_rxfwdlq;
    struct { int mcu_rx_path_reply; } sc_mcu_wait[256] = {};
    ieee80211_state sc_ns_state = IEEE80211_S_INIT;
    int sc_ns_arg = 0, sc_newstate_task = 0, sc_sta_added = 0;
    void *sc_nswq = nullptr;
    int (*sc_newstate)(ieee80211com *, ieee80211_state, int) = nullptr;
};
struct mbuf { uint8_t bytes[4096] = {}; size_t length = 0; };
#define mtod(m,T) reinterpret_cast<T>((m)->bytes)
struct mt7921_mcu_reg_event { uint32_t reg, val; };
struct mwx_rx_path_result { uint32_t status; };
#define MWX_RX_PATH_CLOSED 0
static const uint8_t etheranyaddr[6] = {};
static const char *ieee80211_state_name[] = {"INIT", "SCAN", "AUTH", "ASSOC", "RUN"};
static const uint8_t mwx_channels_2ghz[] = {1, 6, 11, 14};
static const uint8_t mwx_channels_5ghz[] = {36, 149};
static char nmx_wifi_band;
static int forbidden_diagnostic_calls, lock_depth, queued, callbacks, host_probes, resets;
static int cleanup_calls, link_down_calls, width_calls;
static unsigned failing_cmd;
static int send_error, wait_error, allocation_count, fail_allocation;
struct Packet { unsigned cmd; std::vector<uint8_t> bytes; };
static std::vector<Packet> packets;
static std::vector<unsigned> operations;
static std::vector<std::string> boot_args;
static bool PE_parse_boot_argn(const char *name, void *, size_t) {
    boot_args.emplace_back(name); return false;
}
static void record(unsigned cmd, const void *data = nullptr, size_t size = 0) {
    Packet p{cmd, {}};
    if (size) p.bytes.assign(static_cast<const uint8_t *>(data), static_cast<const uint8_t *>(data) + size);
    packets.push_back(p); operations.push_back(cmd);
}
static int mwx_mcu_send_msg(mwx_softc *, unsigned cmd, void *data, size_t size,
    int *seq, const char * = nullptr, mwx_diag21_request * = nullptr, bool = false) {
    record(cmd, data, size); if (seq) *seq = int(packets.size());
    return cmd == failing_cmd ? send_error : 0;
}
static int mwx_mcu_wait_resp_int(mwx_softc *, unsigned cmd, int, uint32_t *status) {
    if (status) *status = 0;
    return cmd == failing_cmd ? wait_error : 0;
}
static int mwx_mcu_send_mbuf(mwx_softc *, unsigned cmd, mbuf *m, int *,
    const char * = nullptr, const mwx_mcu_diag_scan * = nullptr) {
    record(cmd, m->bytes, m->length); delete m;
    return cmd == failing_cmd ? send_error : 0;
}
static mbuf *mwx_mcu_alloc_msg(size_t size) {
    if (++allocation_count == fail_allocation) return nullptr;
    auto m = new mbuf; assert(size <= sizeof(m->bytes));
    memset(m->bytes, 0xbd, sizeof(m->bytes)); m->length = size; return m;
}
static uint32_t mwx_read(mwx_softc *, uint32_t) { ++forbidden_diagnostic_calls; return 0x7902; }
static int mwx_mcu_wait_resp_msg(mwx_softc *, unsigned, int, mbuf **) {
    ++forbidden_diagnostic_calls; return EIO;
}
static size_t mbuf_len(mbuf *m) { return m->length; }
static void m_freem(mbuf *m) { delete m; }
static int mwx_mcu_cmd_skipped(mwx_softc *, unsigned) { return 0; }
static void mwx_diag21_finish(mwx_softc *, const mwx_diag21_request &, unsigned, int) { ++forbidden_diagnostic_calls; }
static void mwx_mcu_diag_activation_sample(mwx_softc *, const char *, int) { ++forbidden_diagnostic_calls; }
static uint32_t mwx_diag17_invalidate(mwx_softc *) { return 0; }
static void mwx_diag17_checkpoint(mwx_softc *, int, uint32_t = 0) {}
static uint32_t mwx_diag17_scan_generation(mwx_softc *) { return 0; }
static bool mwx_mcu_diag_scan_mode(mwx_softc *) { return false; }
static void mwx_mcu_diag_scan_glo(mwx_softc *, int *) { ++forbidden_diagnostic_calls; }
static void mwx_mcu_diag_scan_context(mwx_softc *, int *) { ++forbidden_diagnostic_calls; }
static uint64_t mach_absolute_time() { ++forbidden_diagnostic_calls; return 0; }
static uint64_t mwx_diag21_elapsed_us(uint64_t, uint64_t) { return 0; }
static unsigned ieee80211_ieee2mhz(unsigned channel, unsigned flags) {
    return flags & IEEE80211_CHAN_2GHZ ? (channel == 14 ? 2484 : 2407 + 5 * channel) : 5000 + 5 * channel;
}
static uint32_t mwx_diag24_select(mwx_softc *, ieee80211_node *) { return 0; }
static void mwx_diag24_switch(mwx_softc *, uint32_t, mwx_diag24_channel, int) {}
static int mt7921_set_channel(mwx_softc *, mwx_diag24_channel * = nullptr, uint32_t = 0) { return 0; }
static void mwx_node_chan_width(ieee80211_node *, uint8_t *bw, uint8_t *center) {
    ++width_calls; *bw = 2; *center = 42;
}
static int splnet() { return ++lock_depth; }
static void splx(int) { assert(lock_depth > 0); --lock_depth; }
static void task_add(void *, int *) { ++queued; }
static void mwx_reset(mwx_softc *) { ++resets; }
static int mwx_mcu_set_deep_sleep(mwx_softc *, int) { return 0; }
static int mt7921_mcu_set_associated_bss(mwx_softc *, int) { return 0; }
static int mt7921_mac_sta_update(mwx_softc *, ieee80211_node *, int, int) { return 0; }
static int mt7921_mcu_set_associated_peer(mwx_softc *) { return 0; }
static int mt7921_mcu_set_rts_thresh(mwx_softc *, int, int) { return 0; }
static void mt7921_mac_set_timing(mwx_softc *) {}
static int mt7921_mcu_hw_scan_cancel(mwx_softc *sc) { sc->sc_flags &= ~(MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN); return 0; }
static void ieee80211_setmode(ieee80211com *, int) {}
static void ieee80211_set_link_state(ieee80211com *, int) { ++link_down_calls; }
static void ieee80211_node_cleanup(ieee80211com *, void *) { ++cleanup_calls; }
static int stack_state(ieee80211com *ic, ieee80211_state state, int) {
    ++callbacks; ic->ic_state = state;
    if (state == IEEE80211_S_SCAN && (ic->ic_flags & IEEE80211_F_ASCAN)) ++host_probes;
    return 0;
}
static void clear() {
    packets.clear(); operations.clear(); boot_args.clear(); failing_cmd = 0;
    send_error = wait_error = forbidden_diagnostic_calls = width_calls = 0;
    allocation_count = fail_allocation = 0;
    lock_depth = queued = callbacks = host_probes = resets = cleanup_calls = link_down_calls = 0;
}
static int run_cases(int argc, char **argv,
    std::initializer_list<std::pair<const char *, std::function<void()>>> cases) {
    int failed = 0, ran = 0;
    const std::string selected = argc > 1 ? argv[1] : "all";
    for (const auto &entry : cases) {
        if (selected != "all" && selected != entry.first) continue;
        ++ran; clear();
        try { entry.second(); printf("PASS %s\n", entry.first); }
        catch (const std::exception &e) { ++failed; printf("FAIL %s: %s\n", entry.first, e.what()); }
    }
    if (!ran) { fprintf(stderr, "Unknown case: %s\n", selected.c_str()); return 2; }
    return failed ? 1 : 0;
}
