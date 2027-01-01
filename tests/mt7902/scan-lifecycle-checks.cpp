// Host checks for the real Phase 4 scan, deferral, wire-timing, completion,
// stopped-guard, and fresh-firmware scan-state reset paths.
// Compiles twice: with -DAIRPORT_WCL and without (standalone SimpleMtkWlan).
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
#define htole16(x) ((uint16_t)(x))
#endif
#ifndef htole32
#define htole32(x) ((uint32_t)(x))
#endif
#ifndef le16toh
#define le16toh(x) ((uint16_t)(x))
#endif
#ifndef le32toh
#define le32toh(x) ((uint32_t)(x))
#endif

#define MWX_DEV_LOG(sc, ...) do { if (0) printf(__VA_ARGS__); } while (0)
#define DPRINTF(...) ((void)0)
#define DEVNAME(sc) "mwx0"
#define M_DEVBUF 0

#define ETHER_ADDR_LEN 6
#define IEEE80211_ADDR_LEN 6
#define IEEE80211_NWID_LEN 32
#define IEEE80211_CHAN_MAX 255
#define IFF_UP 0x1
#define IFF_DEBUG 0x4
#define IFF_RUNNING 0x40
#define LINK_STATE_DOWN 2
#define IFM_AUTO 0
#define IFM_MODE(x) (x)
enum ieee80211_phymode {
    IEEE80211_MODE_AUTO = 0,
    IEEE80211_MODE_11A = 1,
    IEEE80211_MODE_11B = 2,
    IEEE80211_MODE_11G = 3,
    IEEE80211_MODE_11N = 4,
    IEEE80211_MODE_11AC = 5,
    IEEE80211_MODE_11AX = 6,
};

#define IEEE80211_M_STA 1
#define IEEE80211_M_MONITOR 8
#define IEEE80211_F_ASCAN 0x00000001
#define IEEE80211_F_BGSCAN 0x00000002
#define IEEE80211_F_DISABLE_BG_AUTO_CONNECT 0x00000004
#define IEEE80211_F_HTON 0x00000008
#define IEEE80211_F_VHTON 0x00000010
#define IEEE80211_F_HEON 0x00000020
#define IEEE80211_F_QOS 0x00000040
#define IEEE80211_NODE_HT 0x1
#define IEEE80211_NODE_VHT 0x2
#define IEEE80211_CHAN_CCK 0x01
#define IEEE80211_CHAN_OFDM 0x02
#define IEEE80211_CHAN_DYN 0x04
#define IEEE80211_CHAN_A 0x08
#define IEEE80211_CHAN_HT20 0x10
#define IEEE80211_CHAN_HT40 0x20
#define IEEE80211_CHAN_VHT20 0x40
#define IEEE80211_CHAN_2GHZ 0x80
#define IEEE80211_CHAN_5GHZ 0x100
#define IEEE80211_CHAN_VHT40 0x200
#define IEEE80211_CHAN_VHT80 0x400
#define IEEE80211_CHAN_VHT160 0x800
#define IEEE80211_CHAN_DFS 0x1000
#define IEEE80211_CHAN_PASSIVE 0x2000

#define IEEE80211_EVT_STATE_CHANGED 1
#define IEEE80211_EVT_SCAN_ABORTED 9

#define MWX_FLAG_SCANNING 0x01
#define MWX_FLAG_BGSCAN 0x02
#define MT_DMA_DCR0(x) 0x2000
#define MT_DMA_DCR0_RXD_G5_EN 0x1
#define MT_WF_RFCR(x) 0x1000
#define MT_WF_RFCR_DROP_OTHER_UC 0x20
#define MT7921_FILTER_ENABLE (1U << 31)
#define MT_MCU2HOST_SW_INT_ENA 0x3000
#define MT_MCU_CMD_WAKE_RX_PCIE 0x1
#define MT_MCU_CMD_STOP_DMA 0x2
#define MT_MCU_CMD_STOP_DMA_FW_RELOAD 0x4
#define MT_PCIE_MAC_INT_ENABLE 0x3004
#define MT_CONN_ON_MISC 0x7c0600f0
#define MT_TOP_MISC2_FW_N9_RDY 0x3
#define MCU_EXT_CMD_SET_RX_PATH 0x4eed
#define MCU_EXT_CMD_CHANNEL_SWITCH 0x08
#define CMD_CBW_20MHZ 0
#define CMD_CBW_40MHZ 1
#define CMD_CBW_80MHZ 2
#define CMD_CBW_160MHZ 3

#define IEEE80211_IS_CHAN_2GHZ(c) (((c)->ic_flags & IEEE80211_CHAN_2GHZ) != 0)
#define IEEE80211_IS_MULTICAST(_a) (*(_a) & 0x01)
#define IEEE80211_ADDR_EQ(a, b) (memcmp((a), (b), 6) == 0)
#define IEEE80211_ADDR_EQ(a, b) (memcmp((a), (b), 6) == 0)
#define IEEE80211_ADDR_COPY(d, s) memcpy((d), (s), 6)
#define ether_sprintf(a) "00:11:22:33:44:55"

enum { MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902 };
enum ieee80211_state {
    IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH, IEEE80211_S_ASSOC, IEEE80211_S_RUN
};
static const char *ieee80211_state_name[] = {"INIT", "SCAN", "AUTH", "ASSOC", "RUN"};

// REG-DEFINITIONS

struct mbuf {
    std::vector<uint8_t> data;
};
static size_t mbuf_len(struct mbuf *m) { return m ? m->data.size() : 0; }
template <typename T>
static T mtod_impl(struct mbuf *m) { return reinterpret_cast<T>(m->data.data()); }
#define mtod(m, t) mtod_impl<t>(m)

struct ieee80211_channel { uint16_t ic_freq = 0; uint32_t ic_flags = 0; uint16_t ic_center_freq1 = 0; };
struct ieee80211_node {
    ieee80211_channel *ni_chan = nullptr;
    uint8_t ni_bssid[6] = {0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};
    unsigned ni_flags = 0, ni_chw = 0, ni_vht_chanwidth = 0, ni_vht_chan1 = 0, ni_htcaps = 0, ni_vhtcaps = 0;
};
struct ifmedia_entry { int ifm_media = IFM_AUTO; };
struct ifmedia { ifmedia_entry *ifm_cur = nullptr; };
struct ifq_t { int d = 0; };
struct net_stat_t { uint64_t inputPackets = 0, outputPackets = 0; };
struct ifnet {
    void *if_softc = nullptr;
    int if_flags = IFF_UP | IFF_RUNNING;
    char if_xname[16] = "mwx0";
    ifq_t if_snd;
    net_stat_t *netStat = nullptr;
};
struct arpcom { ifnet ac_if; uint8_t ac_enaddr[6] = {0x02, 0, 0, 0, 0, 1}; };
struct timeout { int d = 0; };
struct task { int d = 0; };
struct taskq { int d = 0; };
struct ieee80211_rateset { int d = 0; };

struct ieee80211com {
    arpcom ic_ac;
    void *ic_softc = nullptr;
    int ic_opmode = IEEE80211_M_STA;
    ieee80211_state ic_state = IEEE80211_S_INIT;
    unsigned ic_flags = 0;
    unsigned ic_modecaps = 0;
    uint16_t ic_curmode = IEEE80211_MODE_AUTO;
    uint8_t ic_scan_count = 0;
    uint16_t ic_htcaps = 0;
    uint32_t ic_vhtcaps = 0;
    uint8_t ic_sup_mcs[2] = {};
    ieee80211_rateset ic_sup_rates[8] = {};
    ieee80211_node *ic_bss = nullptr;
    ieee80211_channel *ic_ibss_chan = nullptr;
    ieee80211_channel ic_channels[IEEE80211_CHAN_MAX + 1] = {};
    uint8_t ic_myaddr[6] = {};
    ifmedia ic_media;
    timeout ic_bgscan_timeout;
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
    bool ic_wcl_join_requested = false;
    uint16_t ic_wcl_join_chan = 0;
    bool ic_wcl_scan_idle = false;
    bool ic_wcl_leaving = false;
    bool ic_wcl_mac_reconfig = false;
    uint8_t ic_des_esslen = 0;
    uint8_t ic_des_essid[32] = {};
    void (*ic_event_handler)(ieee80211com *, int, void *) = nullptr;
};
#define ic_if ic_ac.ac_if

struct mwx_node { uint16_t wcid = 1; };
struct mwx_vif { mwx_node vif_mn; };
struct mwx_hw_capa {
    bool has_2ghz = true;
    bool has_5ghz = true;
    bool has_6ghz = false;
    uint8_t num_streams = 2;
    uint8_t antenna_mask = 3;
    uint64_t chip_cap = 0;
};

struct mwx_softc {
    int sc_hwtype = MWX_HW_MT7902;
    void *sc_tag = (void *)1;
    ieee80211com sc_ic;
    mwx_vif sc_vif;
    mwx_hw_capa sc_capa;
    unsigned sc_flags = 0;
    int8_t sc_sta_added = 0;
    bool sc_detaching = false;
    int sc_suspended = 0;
    int8_t sc_fw_loaded = 1;
    int sc_hard_reset = 0;
    int sc_resetting = 0;
    int sc_stopping = 0;
    int sc_dma_stall_logged = 0;
    int sc_syspm_waking = 0;
    uint32_t sc_iface_changing = 0;
    bool sc_output_blocked = false;
    bool sc_mac_active = false;
    bool sc_mac_restoring = false;
    bool sc_mac_repair = false;
    uint8_t sc_mac_previous[6] = {};
    uint8_t sc_mac_requested[6] = {};
    uint8_t sc_lladdr[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    uint32_t sc_rxfilter = 0;
    uint32_t sc_intr_mask = 0;
    void *sc_dma_to = nullptr;
    void *sc_ih = nullptr;
    uint8_t sc_scan_seq_num = 0;
    uint32_t sc_scan_gen = 0;
    uint32_t sc_scan_done_gen = 0;
    uint32_t sc_scan_start_rx = 0;
    bool sc_scan_was_wildcard = false;
    uint32_t sc_scan_done_count = 0;
    int sc_scan_last_ieee80211_nodes = 0;
    uint32_t sc_rx_pkt_normal = 0;
    uint32_t sc_rx_pkt_normal_mcu = 0;
    uint32_t sc_rx_fill_fail = 0;
    uint64_t sc_last_bgscan_ns = 0;
    ieee80211_state sc_ns_state = IEEE80211_S_INIT;
    int sc_ns_arg = -1;
    int (*sc_newstate)(ieee80211com *, ieee80211_state, int) = nullptr;
    void *sc_bgscan_arg = nullptr;
    size_t sc_bgscan_arg_size = 0;
    taskq *sc_nswq = nullptr;
    task sc_bgscan_done_task;
    task sc_scan_task;
};

static const uint8_t etheranyaddr[6] = {};
static char nmx_wifi_band = 0;
static taskq systq_obj;
static taskq *systq = &systq_obj;
static const uint8_t mwx_channels_2ghz[] = {1, 6, 11};
static const uint8_t mwx_channels_5ghz[] = {36, 40, 44, 48};
#define MWX_NUM_2GHZ_CHANNELS 3
#define MWX_NUM_5GHZ_CHANNELS 4
static ieee80211_rateset ieee80211_std_rateset_11a, ieee80211_std_rateset_11b, ieee80211_std_rateset_11g;

namespace AirportWCL {
static bool scanUsesProbes(bool, bool active) { return active; }
static bool scanChannelSelected(const uint8_t *, bool, unsigned) { return true; }
}

// ---- recording stubs -------------------------------------------------------
static std::vector<std::string> trace;
static std::vector<mt76_connac_hw_scan_req> sentScanReqs;
static std::vector<uint8_t> sentCancelSeqs;
static int endScanCalls = 0;
static int scanTaskQueued = 0;
static int beginScanCalls = 0;
static int setmodeCalls = 0;
static enum ieee80211_phymode lastSetmode = IEEE80211_MODE_AUTO;
static int initHwCalls = 0;
static std::vector<int> initHwResults;
static int ensureDrvOwnCalls = 0;
static int ensureDrvOwnResult = 0;
static std::string lastEnsureDrvOwnCtx;
static uint32_t preinitMiscReg = 0;
static int preinitDmaDisableCalls = 0;
static int preinitFlrCalls = 0;
static int resetCalls = 0;
static bool observedAscanInNewstate = false;
static bool newstateCalled = false;
static bool rxDeafReturn = false;
static uint64_t fakeNowNs = 1000ULL * 1000000000ULL;

static void resetStubs()
{
    trace.clear();
    sentScanReqs.clear();
    sentCancelSeqs.clear();
    endScanCalls = 0;
    scanTaskQueued = 0;
    beginScanCalls = 0;
    setmodeCalls = 0;
    lastSetmode = IEEE80211_MODE_AUTO;
    initHwCalls = 0;
    initHwResults.clear();
    ensureDrvOwnCalls = 0;
    ensureDrvOwnResult = 0;
    lastEnsureDrvOwnCtx.clear();
    preinitMiscReg = 0;
    preinitDmaDisableCalls = 0;
    preinitFlrCalls = 0;
    resetCalls = 0;
    observedAscanInNewstate = false;
    newstateCalled = false;
    rxDeafReturn = false;
    fakeNowNs += 300ULL * 1000000000ULL;
}

static int splnet() { return 0; }
static void splx(int) {}
static uint64_t mach_absolute_time() { return fakeNowNs; }
static void absolutetime_to_nanoseconds(uint64_t t, uint64_t *out) { *out = t; }
static bool mwx_traffic_active(mwx_softc *, uint64_t) { return false; }
static void timeout_del(timeout *) {}
static void timeout_add_sec(void *, int) {}
static void task_del(taskq *, task *) {}
static void task_add(taskq *, task *t) { (void)t; scanTaskQueued++; trace.push_back("task_add(scan_task)"); }
static void free(void *, int, size_t) {}
static void ifq_clr_oactive(ifq_t *) {}
static int ieee80211_setmode(ieee80211com *ic, enum ieee80211_phymode mode)
{
    setmodeCalls++;
    lastSetmode = mode;
    ic->ic_curmode = mode;
    trace.push_back("setmode");
    return 0;
}
static void ieee80211_set_link_state(ieee80211com *, int) {}
static void ieee80211_node_cleanup(ieee80211com *, ieee80211_node *) {}
static void ieee80211_new_state(ieee80211com *, ieee80211_state, int) { trace.push_back("new_state"); }
static void ieee80211_begin_scan(ifnet *) { beginScanCalls++; trace.push_back("begin_scan"); }
static void ieee80211_end_scan(ifnet *) { endScanCalls++; trace.push_back("end_scan"); }
static int mwx_count_nodes(ieee80211com *) { return 0; }
static void mwx_scan_reset_rx_deaf(mwx_softc *) {}
static bool mwx_scan_check_rx_deaf(mwx_softc *, uint32_t, uint32_t, uint32_t, uint32_t) { return rxDeafReturn; }
static void mwx_reset(mwx_softc *) { resetCalls++; trace.push_back("mwx_reset"); }
static int mwx_ensure_drv_own(mwx_softc *, const char *ctx)
{
    ensureDrvOwnCalls++;
    lastEnsureDrvOwnCtx = ctx ? ctx : "";
    trace.push_back("ensure_drv_own");
    return ensureDrvOwnResult;
}
static int mwx_init_hardware(mwx_softc *)
{
    int idx = initHwCalls++;
    trace.push_back("init_hardware");
    if (idx < (int)initHwResults.size())
        return initHwResults[idx];
    return 0;
}
static void mwx_intr_publish(mwx_softc *, uint32_t) {}
static void mwx_set(mwx_softc *, uint32_t, uint32_t) {}
static void mwx_clear(mwx_softc *, uint32_t, uint32_t) {}
static void mwx_write(mwx_softc *, uint32_t, uint32_t) {}
static uint32_t mwx_read(mwx_softc *, uint32_t reg)
{
    if (reg == MT_CONN_ON_MISC)
        return preinitMiscReg;
    return 0;
}
static int mwx_dma_disable(mwx_softc *, int force)
{
    if (force)
        preinitDmaDisableCalls++;
    trace.push_back("dma_disable");
    return 0;
}
static int mwx_pci_flr(mwx_softc *, void *)
{
    preinitFlrCalls++;
    preinitMiscReg = 0;
    trace.push_back("pci_flr");
    return 0;
}
static bool mtkReadNvramAscii(const char *, const char *, char *, size_t) { return false; }
static char mtkParseBandOption(const char *, size_t) { return 0; }
static int PE_parse_boot_argn(const char *, void *, int) { return 0; }
static void mwx_update_stream_caps(mwx_softc *) {}
static void ieee80211_channel_init(ifnet *ifp)
{
    auto *ic = reinterpret_cast<ieee80211com *>(ifp);
    ic->ic_modecaps |= (1u << IEEE80211_MODE_AUTO);
    trace.push_back("channel_init");
}
static void ieee80211_media_init(ifnet *) { trace.push_back("media_init"); }
static int if_setlladdr(ifnet *, const uint8_t *) { return 0; }
static uint16_t ieee80211_ieee2mhz(uint8_t ch, int flags) { return (flags & IEEE80211_CHAN_5GHZ) ? (5000 + ch * 5) : (2407 + ch * 5); }
static int ieee80211_mhz2ieee(int freq, int) { return freq >= 5000 ? (freq - 5000) / 5 : (freq - 2407) / 5; }
static int mwx_mcu_set_deep_sleep(mwx_softc *, int) { return 0; }
static int mt7921_mcu_set_mac_enable(mwx_softc *, int, int) { return 0; }
static int mt7921_mcu_set_channel_domain(mwx_softc *) { return 0; }
static int mwx_mt7902_start_rx_path(mwx_softc *) { return 0; }
static int mt7921_mcu_set_rate_txpower(mwx_softc *) { return 0; }
static void mt7921_mac_reset_counters(mwx_softc *) {}
static void mwx_mac_wtbl_update(mwx_softc *, int) {}
static int mt7921_mcu_uni_add_dev(mwx_softc *, mwx_vif *, mwx_node *, int) { return 0; }
static int mt7921_mcu_set_tx(mwx_softc *, mwx_vif *) { return 0; }
static int mt7921_mcu_set_chan_info(mwx_softc *, int) { return 0; }
static int mt7921_set_channel(mwx_softc *) { return 0; }
static int mt7921_mcu_set_sniffer(mwx_softc *, int) { return 0; }
static int mt7921_mcu_set_beacon_filter(mwx_softc *, int) { return 0; }
struct OSObject {};
using IOReturn = int;
constexpr IOReturn kIOReturnSuccess = 0;
struct IOWorkLoop {
    using Action = IOReturn (*)(OSObject *, void *, void *, void *, void *);
    IOReturn runAction(Action fn, OSObject *t, void *a) { return fn(t, a, nullptr, nullptr, nullptr); }
};
struct pci_intr_handle : OSObject { IOWorkLoop *workloop = nullptr; };
using pci_intr_handle_t = pci_intr_handle *;
static void delay(int) {}
static void ieee80211_reset_scan(ifnet *) {}
static int mwx_mcu_wf_rf_pin_ctrl(mwx_softc *, uint8_t) { return 0; }
static int mt7921_mcu_set_rx_filter(mwx_softc *, uint32_t, uint8_t, uint32_t) { return 0; }
static int mt7921_mcu_set_associated_bss(mwx_softc *, int) { return 0; }
static int mt7921_mac_sta_update(mwx_softc *, ieee80211_node *, int, int) { return 0; }
static void mt7921_mac_set_timing(mwx_softc *) {}
static int mt7921_mcu_set_associated_peer(mwx_softc *) { return 0; }
static int mt7921_mcu_set_rts_thresh(mwx_softc *, int, int) { return 0; }
static void mwx_node_chan_width(ieee80211_node *, uint8_t *bw, uint8_t *c) { *bw = CMD_CBW_20MHZ; *c = 0; }

static mbuf *mwx_mcu_alloc_msg(size_t len)
{
    auto *m = new mbuf;
    m->data.assign(len, 0xA5);
    return m;
}
static int mwx_mcu_send_mbuf(mwx_softc *, uint32_t cmd, mbuf *m, void *)
{
    if (cmd == MCU_CE_CMD_START_HW_SCAN) {
        assert(m->data.size() == sizeof(mt76_connac_hw_scan_req));
        mt76_connac_hw_scan_req req;
        memcpy(&req, m->data.data(), sizeof(req));
        sentScanReqs.push_back(req);
        trace.push_back("mcu_hw_scan");
    }
    delete m;
    return 0;
}
static int mwx_mcu_send_msg(mwx_softc *, uint32_t cmd, const void *data, size_t len, void *)
{
    if (cmd == MCU_CE_CMD_CANCEL_HW_SCAN) {
        assert(len == 4);
        sentCancelSeqs.push_back(*reinterpret_cast<const uint8_t *>(data));
        trace.push_back("mcu_hw_scan_cancel");
    }
    return 0;
}

static int record_newstate(ieee80211com *ic, ieee80211_state nstate, int)
{
    newstateCalled = true;
    observedAscanInNewstate = (ic->ic_flags & IEEE80211_F_ASCAN) != 0;
    ic->ic_state = nstate;
    return 0;
}

// Forward declarations for production bodies
int mwx_preinit(struct mwx_softc *);
int mt7921_mcu_hw_scan(struct mwx_softc *, int);
int mt7921_mcu_hw_scan_cancel(struct mwx_softc *);

// PRODUCTION BODIES

static void initSoftc(mwx_softc &sc, int hwtype, ifmedia_entry &me, ieee80211_node &bss, ieee80211_channel &ch)
{
    sc = {};
    sc.sc_hwtype = hwtype;
    sc.sc_fw_loaded = 1;
    sc.sc_ic.ic_if.if_softc = &sc;
    sc.sc_ic.ic_softc = &sc;
    sc.sc_ic.ic_if.if_flags = IFF_UP | IFF_RUNNING;
    sc.sc_ic.ic_opmode = IEEE80211_M_STA;
    sc.sc_ic.ic_state = IEEE80211_S_INIT;
    sc.sc_ic.ic_media.ifm_cur = &me;
    ch.ic_freq = 2437;
    ch.ic_flags = IEEE80211_CHAN_2GHZ;
    bss.ni_chan = &ch;
    sc.sc_ic.ic_bss = &bss;
    sc.sc_ic.ic_ibss_chan = &ch;
    sc.sc_ic.ic_channels[1] = {2412, IEEE80211_CHAN_2GHZ, 0};
    sc.sc_ic.ic_channels[6] = {2437, IEEE80211_CHAN_2GHZ, 0};
    sc.sc_ic.ic_channels[36] = {5180, IEEE80211_CHAN_5GHZ, 0};
    sc.sc_ic.ic_channels[44] = {5220, IEEE80211_CHAN_5GHZ, 0};
    sc.sc_newstate = record_newstate;
}

int main()
{
    ifmedia_entry me;
    ieee80211_node bss;
    ieee80211_channel ch;

    // 1. P4-1 + P5a: Fresh-firmware scan-state reset and active channel-set
    //    initialization in mwx_preinit (MT7902 only; MT7921/22 unchanged)
    {
        resetStubs();
        mwx_softc sc;
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_flags = MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN;
        sc.sc_fw_loaded = 0;
        assert(mwx_preinit(&sc) == 0);
        assert((sc.sc_flags & (MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN)) == 0);
        assert(sc.sc_fw_loaded == 1);
        assert(setmodeCalls == 1);
        assert(lastSetmode == IEEE80211_MODE_AUTO);
        // setmode must run after media_init (which calls ieee80211_node_lateattach)
        int mediaIdx = -1, setmodeIdx = -1;
        for (size_t i = 0; i < trace.size(); ++i) {
            if (trace[i] == "media_init") mediaIdx = (int)i;
            if (trace[i] == "setmode") setmodeIdx = (int)i;
        }
        assert(mediaIdx >= 0 && setmodeIdx > mediaIdx);

        // If ic_curmode is no longer in ic_modecaps (e.g. -nohe after 11AX), fall back to AUTO
        resetStubs();
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_ic.ic_curmode = IEEE80211_MODE_11AX;
        sc.sc_fw_loaded = 0;
        assert(mwx_preinit(&sc) == 0);
        assert(setmodeCalls == 1);
        assert(lastSetmode == IEEE80211_MODE_AUTO);
        assert(sc.sc_ic.ic_curmode == IEEE80211_MODE_AUTO);

        // MT7921/22 preserve existing preinit scan flag and mode behavior
        for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922}) {
            resetStubs();
            initSoftc(sc, hw, me, bss, ch);
            sc.sc_flags = MWX_FLAG_SCANNING;
            sc.sc_fw_loaded = 0;
            assert(mwx_preinit(&sc) == 0);
            assert((sc.sc_flags & MWX_FLAG_SCANNING) != 0);
            assert(setmodeCalls == 0);
        }

        // Proposal B: MT7902 bounded EAGAIN retry in mwx_preinit()
        // 1) Transient EAGAIN recovers on the single retry
        resetStubs();
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_fw_loaded = 0;
        initHwResults = {EAGAIN, 0};
        assert(mwx_preinit(&sc) == 0);
        assert(initHwCalls == 2);
        assert(ensureDrvOwnCalls == 1);
        assert(lastEnsureDrvOwnCtx == "preinit-retry");
        assert(sc.sc_fw_loaded == 1);

        // 2) Persistent EAGAIN stops after 1 retry (2 total attempts)
        resetStubs();
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_fw_loaded = 0;
        initHwResults = {EAGAIN, EAGAIN, 0};
        assert(mwx_preinit(&sc) == EAGAIN);
        assert(initHwCalls == 2);
        assert(ensureDrvOwnCalls == 1);
        assert(sc.sc_fw_loaded == 0);

        // 3) Non-EAGAIN error does not retry
        resetStubs();
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_fw_loaded = 0;
        initHwResults = {EIO, 0};
        assert(mwx_preinit(&sc) == EIO);
        assert(initHwCalls == 1);
        assert(ensureDrvOwnCalls == 0);
        assert(sc.sc_fw_loaded == 0);

        // 4) EAGAIN while detaching does not retry
        resetStubs();
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_fw_loaded = 0;
        sc.sc_detaching = true;
        initHwResults = {EAGAIN, 0};
        assert(mwx_preinit(&sc) == EAGAIN);
        assert(initHwCalls == 1);
        assert(ensureDrvOwnCalls == 0);
        assert(sc.sc_fw_loaded == 0);

        // 5) Failed mwx_ensure_drv_own on retry aborts immediately with EIO
        resetStubs();
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_fw_loaded = 0;
        initHwResults = {EAGAIN, 0};
        ensureDrvOwnResult = EIO;
        assert(mwx_preinit(&sc) == EIO);
        assert(initHwCalls == 1);
        assert(ensureDrvOwnCalls == 1);
        assert(sc.sc_fw_loaded == 0);

        // 6) B1-Fix-1B: MT7902 EAGAIN with stale misc=0x00000001 escalates to DMA disable + PCIe FLR
        resetStubs();
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_fw_loaded = 0;
        preinitMiscReg = 0x00000001;
        initHwResults = {EAGAIN, 0};
        assert(mwx_preinit(&sc) == 0);
        assert(initHwCalls == 2);
        assert(preinitDmaDisableCalls == 1);
        assert(preinitFlrCalls == 1);
        assert(ensureDrvOwnCalls == 1);
        assert(sc.sc_fw_loaded == 1);

        // 7) B1-Fix-1B: MT7902 EAGAIN with clean misc=0 or inaccessible UINT32_MAX skips FLR
        for (uint32_t miscVal : {0u, UINT32_MAX}) {
            resetStubs();
            initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
            sc.sc_fw_loaded = 0;
            preinitMiscReg = miscVal;
            initHwResults = {EAGAIN, 0};
            assert(mwx_preinit(&sc) == 0);
            assert(initHwCalls == 2);
            assert(preinitDmaDisableCalls == 0);
            assert(preinitFlrCalls == 0);
            assert(ensureDrvOwnCalls == 1);
            assert(sc.sc_fw_loaded == 1);
        }

        // 8) MT7921/MT7922 retry EAGAIN up to 3 times without preinit-retry ownership or FLR (upstream 432451c)
        for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922}) {
            resetStubs();
            initSoftc(sc, hw, me, bss, ch);
            sc.sc_fw_loaded = 0;
            preinitMiscReg = 0x00000001;
            initHwResults = {EAGAIN, 0};
            assert(mwx_preinit(&sc) == 0);
            assert(initHwCalls == 2);
            assert(preinitDmaDisableCalls == 0);
            assert(preinitFlrCalls == 0);
            assert(ensureDrvOwnCalls == 0);
            assert(sc.sc_fw_loaded == 1);

            resetStubs();
            initSoftc(sc, hw, me, bss, ch);
            sc.sc_fw_loaded = 0;
            preinitMiscReg = 0x00000001;
            initHwResults = {EAGAIN, EAGAIN, EAGAIN};
            assert(mwx_preinit(&sc) == EAGAIN);
            assert(initHwCalls == 3);
            assert(preinitDmaDisableCalls == 0);
            assert(preinitFlrCalls == 0);
            assert(ensureDrvOwnCalls == 0);
            assert(sc.sc_fw_loaded == 0);
        }
    }

    // 2. P4-2: Shared stopped-scan guard across all 3 chips (mwx_scan + mwx_bgscan)
    for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902}) {
        // !IFF_RUNNING
        resetStubs();
        mwx_softc sc;
        initSoftc(sc, hw, me, bss, ch);
        sc.sc_ic.ic_if.if_flags = IFF_UP; // IFF_RUNNING clear
        sc.sc_flags = MWX_FLAG_BGSCAN;
        assert(mwx_scan(&sc) == 0);
        assert(sentScanReqs.empty() && sentCancelSeqs.empty());
        assert((sc.sc_flags & (MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN)) == 0);
        assert(sc.sc_ic.ic_state == IEEE80211_S_INIT);

        assert(mwx_bgscan(&sc.sc_ic) == ENETDOWN);
        assert(sentScanReqs.empty());
        assert((sc.sc_flags & (MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN)) == 0);

        // sc_detaching / sc_suspended / !sc_fw_loaded
        for (int cond = 0; cond < 3; ++cond) {
            resetStubs();
            initSoftc(sc, hw, me, bss, ch);
            if (cond == 0) sc.sc_detaching = true;
            if (cond == 1) sc.sc_suspended = 1;
            if (cond == 2) sc.sc_fw_loaded = 0;
            assert(mwx_scan(&sc) == 0);
            assert(mwx_bgscan(&sc.sc_ic) == ENETDOWN);
            assert(sentScanReqs.empty() && sentCancelSeqs.empty());
            assert((sc.sc_flags & (MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN)) == 0);
        }
    }

    // 3. P4-3 + P5a: Unsolicited initial WCL scan deferral + mode/channel reset
    //    (AIRPORT_WCL vs standalone)
    {
        for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902}) {
            resetStubs();
            me.ifm_media = IFM_AUTO;
            mwx_softc sc;
            initSoftc(sc, hw, me, bss, ch);
            sc.sc_ic.ic_curmode = IEEE80211_MODE_11A;
            sc.sc_ic.ic_scan_count = 3;
            assert(mwx_init_hw(&sc.sc_ic.ic_if) == 0);
#ifdef AIRPORT_WCL
            if (hw == MWX_HW_MT7902) {
                assert(beginScanCalls == 0);
                assert(setmodeCalls == 1);
                assert(lastSetmode == IEEE80211_MODE_AUTO);
                assert(sc.sc_ic.ic_curmode == IEEE80211_MODE_AUTO);
                assert(sc.sc_ic.ic_scan_count == 0);
                assert(sc.sc_ic.ic_wcl_scan_idle == true);
            } else {
                assert(beginScanCalls == 1);
                assert(setmodeCalls == 0);
            }
#else
            assert(beginScanCalls == 1);
            assert(setmodeCalls == 0);
#endif
        }

#ifdef AIRPORT_WCL
        // MT7902 WCL deferred init preserves an explicit non-AUTO media mode
        {
            resetStubs();
            ifmedia_entry fixedMe;
            fixedMe.ifm_media = 1; // non-IFM_AUTO
            mwx_softc sc;
            initSoftc(sc, MWX_HW_MT7902, fixedMe, bss, ch);
            sc.sc_ic.ic_curmode = IEEE80211_MODE_11A;
            sc.sc_ic.ic_scan_count = 2;
            assert(mwx_init_hw(&sc.sc_ic.ic_if) == 0);
            assert(beginScanCalls == 0);
            assert(setmodeCalls == 1);
            assert(lastSetmode == IEEE80211_MODE_11A);
            assert(sc.sc_ic.ic_curmode == IEEE80211_MODE_11A);
            assert(sc.sc_ic.ic_scan_count == 0);
            assert(sc.sc_ic.ic_wcl_scan_idle == true);
        }
        // MT7902 WCL: unsolicited INIT -> SCAN in newstate_task deferred
        resetStubs();
        mwx_softc sc;
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_ns_state = IEEE80211_S_SCAN;
        mwx_newstate_task(&sc);
        assert(sentScanReqs.empty());
        assert(sc.sc_ic.ic_wcl_scan_idle == true);
        assert(!newstateCalled);

        // Once WCL requests a scan, INIT -> SCAN proceeds immediately
        resetStubs();
        sc.sc_ic.ic_wcl_scan_requested = true;
        sc.sc_ic.ic_wcl_scan_idle = false;
        sc.sc_ns_state = IEEE80211_S_SCAN;
        mwx_newstate_task(&sc);
        assert(sentScanReqs.size() == 1);
        assert(newstateCalled);

        // Same when WCL requests a join
        resetStubs();
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_ic.ic_wcl_join_requested = true;
        sc.sc_ns_state = IEEE80211_S_SCAN;
        mwx_newstate_task(&sc);
        assert(sentScanReqs.size() == 1);
        assert(newstateCalled);
#endif
    }

    // 4. P4-4: Zero scan wire dwell/timeout on all Connac2 chips (upstream b3f1a1d + MT7902)
    {
        for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902}) {
            resetStubs();
            mwx_softc sc;
            initSoftc(sc, hw, me, bss, ch);
            assert(mt7921_mcu_hw_scan(&sc, 0) == 0);
            assert(sentScanReqs.size() == 1);
            const auto &r = sentScanReqs[0];
            assert(r.channels_num == 4);
            assert(le16toh(r.timeout_value) == 0);
            assert(le16toh(r.channel_min_dwell_time) == 0);
            assert(le16toh(r.channel_dwell_time) == 0);
        }
    }

    // 5. P4-4: Callback host probe (ASCAN) suppression on MT7902 only
    {
        for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902}) {
            resetStubs();
            mwx_softc sc;
            initSoftc(sc, hw, me, bss, ch);
            sc.sc_ic.ic_wcl_scan_requested = true;
            sc.sc_ic.ic_flags = IEEE80211_F_ASCAN;
            sc.sc_ns_state = IEEE80211_S_SCAN;
            mwx_newstate_task(&sc);
            assert(newstateCalled);
            if (hw == MWX_HW_MT7902) {
                assert(!observedAscanInNewstate); // masked inside callback
                assert((sc.sc_ic.ic_flags & IEEE80211_F_ASCAN) != 0); // restored afterwards
            } else {
                assert(observedAscanInNewstate); // untouched for MT7921/22
            }
        }
    }

    // 6. P4-5: Sequence wrap 126->127->0, malformed short-event rejection (all chips),
    //          stale/duplicate rejection, and no redundant MT7902 cancel on valid done.
    {
        for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902}) {
            resetStubs();
            mwx_softc sc;
            initSoftc(sc, hw, me, bss, ch);
            sc.sc_scan_seq_num = 125;

            for (uint8_t expectedSeq : {uint8_t(126), uint8_t(127), uint8_t(0)}) {
                resetStubs();
                assert(mt7921_mcu_hw_scan(&sc, 0) == 0);
                assert(sc.sc_scan_seq_num == expectedSeq);
                assert((sc.sc_flags & MWX_FLAG_SCANNING) != 0);

                // NULL mbuf rejected
                mt7921_mcu_scan_event(&sc, nullptr);
                assert((sc.sc_flags & MWX_FLAG_SCANNING) != 0);
                assert(scanTaskQueued == 0 && sentCancelSeqs.empty());

                // Short mbuf rejected on all chips without clearing flags
                mbuf shortEvt;
                shortEvt.data.assign(sizeof(mt76_connac_hw_scan_done) - 1, 0);
                shortEvt.data[0] = expectedSeq;
                mt7921_mcu_scan_event(&sc, &shortEvt);
                assert((sc.sc_flags & MWX_FLAG_SCANNING) != 0);
                assert(scanTaskQueued == 0 && sentCancelSeqs.empty());
                uint32_t doneBefore = sc.sc_scan_done_count;

                // Stale sequence rejected
                mbuf staleEvt;
                staleEvt.data.assign(sizeof(mt76_connac_hw_scan_done), 0);
                staleEvt.data[0] = (expectedSeq + 1) & 0x7f;
                mt7921_mcu_scan_event(&sc, &staleEvt);
                assert((sc.sc_flags & MWX_FLAG_SCANNING) != 0);
                assert(sc.sc_scan_done_count == doneBefore);
                assert(scanTaskQueued == 0 && sentCancelSeqs.empty());

                // Valid completion (also test high band bit 0x80 masked with & 0x7f)
                mbuf goodEvt;
                goodEvt.data.assign(sizeof(mt76_connac_hw_scan_done), 0);
                goodEvt.data[0] = expectedSeq | 0x80;
                mt7921_mcu_scan_event(&sc, &goodEvt);
                assert((sc.sc_flags & (MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN)) == 0);
                assert(sc.sc_scan_done_count == doneBefore + 1);
                assert(scanTaskQueued == 1);
                // Upstream b3f1a1d stopped sending redundant CANCEL_HW_SCAN after SCAN_DONE on all chips.
                assert(sentCancelSeqs.empty());

                // Duplicate completion after scan cleared must be ignored
                mt7921_mcu_scan_event(&sc, &goodEvt);
                assert(scanTaskQueued == 1);
                assert(sc.sc_scan_done_count == doneBefore + 1);
            }
        }
    }

    // 7. mwx_end_scan_task ignores stale completion in RUN unless BGSCAN is set
    {
        resetStubs();
        mwx_softc sc;
        initSoftc(sc, MWX_HW_MT7902, me, bss, ch);
        sc.sc_ic.ic_state = IEEE80211_S_RUN;
        sc.sc_ic.ic_flags = 0;
        sc.sc_scan_gen = 1;
        sc.sc_scan_done_gen = 1;
        mwx_end_scan_task(&sc);
        assert(endScanCalls == 0);

        sc.sc_ic.ic_flags = IEEE80211_F_BGSCAN;
        sc.sc_scan_gen = 2;
        sc.sc_scan_done_gen = 2;
        mwx_end_scan_task(&sc);
        assert(endScanCalls == 1);

        // Stale scan generation must be ignored even with BGSCAN set
        sc.sc_scan_gen = 3;
        sc.sc_scan_done_gen = 2;
        mwx_end_scan_task(&sc);
        assert(endScanCalls == 1);
    }

    printf("PASS scan-lifecycle (%s)\n",
#ifdef AIRPORT_WCL
           "AIRPORT_WCL"
#else
           "STANDALONE"
#endif
    );
    return 0;
}
