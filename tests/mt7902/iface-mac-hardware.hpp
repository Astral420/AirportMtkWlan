/* Hardware/OS edges; init, preinit and stop are extracted production bodies. */
#define MWX_HW_MT7921 7921
#define MWX_HW_MT7902 7902
#define MWX_HW_MT7922 7922
#define MWX_FLAG_SCANNING 1
#define MWX_FLAG_BGSCAN 2
#define IEEE80211_F_BGSCAN 4
#define IEEE80211_F_ASCAN 8
#define IEEE80211_EVT_DRIVER_STOPPED 1
#define MT_WFDMA0_GLO_CFG 1
#define MT_WFDMA0_GLO_CFG_TX_DMA_EN 1
#define MT_WFDMA0_GLO_CFG_RX_DMA_EN 4
#define MT_DMA_DCR0(x) 2
#define MT_DMA_DCR0_RXD_G5_EN 1
#define MT_WF_RFCR(x) 3
#define MT_WF_RFCR_DROP_OTHER_UC 1
#define MT_MCU2HOST_SW_INT_ENA 4
#define MT_PCIE_MAC_INT_ENABLE 5
#define MT_MCU_CMD_WAKE_RX_PCIE 1
#define MT_MCU_CMD_STOP_DMA 2
#define MT_MCU_CMD_STOP_DMA_FW_RELOAD 4
#define MT_CONN_ON_MISC 6
#define MT_TOP_MISC2_FW_N9_RDY 0x3
#define MT_CONN_ON_LPCTL 7
#define PCIE_LPCR_HOST_OWN_SYNC (1U << 2)
#define MCU_EXT_CMD_SET_RX_PATH 1
#define MT7921_FILTER_ENABLE (1U << 31)
#define M_DEVBUF 0
enum ieee80211_phymode {
    IEEE80211_MODE_AUTO = 0,
    IEEE80211_MODE_11A = 1,
    IEEE80211_MODE_11B = 2,
    IEEE80211_MODE_11G = 3,
    IEEE80211_MODE_11N = 4,
    IEEE80211_MODE_11AC = 5,
    IEEE80211_MODE_11AX = 6,
};
#define IFM_AUTO 0
#define IFM_MODE(x) (x)
#define IEEE80211_F_HTON 1
#define IEEE80211_F_VHTON 2
#define IEEE80211_F_HEON 4
#define IEEE80211_F_QOS 8
#define IEEE80211_CHAN_2GHZ 1
#define IEEE80211_CHAN_CCK 2
#define IEEE80211_CHAN_OFDM 4
#define IEEE80211_CHAN_DYN 8
#define IEEE80211_CHAN_HT20 16
#define IEEE80211_CHAN_5GHZ 32
#define IEEE80211_CHAN_A 64
#define IEEE80211_CHAN_HT40 128
#define IEEE80211_CHAN_VHT20 256
#define IEEE80211_CHAN_VHT40 512
#define IEEE80211_CHAN_VHT80 1024
#define IEEE80211_CHAN_DFS 2048
#define IEEE80211_CHAN_PASSIVE 4096
#define IEEE80211_CHAN_VHT160 8192
static int ieee80211_std_rateset_11b, ieee80211_std_rateset_11g, ieee80211_std_rateset_11a;
static void *systq = nullptr;
static int nmx_wifi_band;
static const uint8_t etheranyaddr[6] = {};
static const uint8_t mwx_channels_2ghz[] = {1}, mwx_channels_5ghz[] = {36};
#define MWX_NUM_2GHZ_CHANNELS 1
#define MWX_NUM_5GHZ_CHANNELS 1
static bool mtkReadNvramAscii(const char *, const char *, char *, size_t) { return false; }
static int mtkParseBandOption(char *, size_t) { return 0; }
static bool PE_parse_boot_argn(const char *, void *, size_t) { return false; }
static int ieee80211_ieee2mhz(int c, int) { return c; }
static void mwx_update_stream_caps(mwx_softc *) {}
static void ieee80211_channel_init(ifnet *) {}
static void ieee80211_media_init(ifnet *) {}
static int ieee80211_setmode(ieee80211com *, enum ieee80211_phymode) { return 0; }
static void mwx_intr_publish(mwx_softc *, uint32_t) {}
static void mwx_set(mwx_softc *, int, int) {}
static void mwx_clear(mwx_softc *, int, int) {}
static uint32_t irqHost, irqEnabled;
static void mwx_write(mwx_softc *, int reg, uint32_t v) {
    if (reg == 102) irqHost &= ~v;
    else if (reg == 103) irqEnabled = v;
    else ++doorbells;
}
static uint32_t mwx_read(mwx_softc *, int reg) {
    if (reg == 102) return irqHost;
    if (reg == 103) return irqEnabled;
    if (reg == MT_CONN_ON_MISC || reg == MT_CONN_ON_LPCTL) return 0;
    return 5;
}
static int mwx_ensure_drv_own(mwx_softc *, const char *) { return 0; }
static int mwx_dma_disable(mwx_softc *, int) { return 0; }
static int mwx_pci_flr(mwx_softc *, int) { return 0; }
static void mwx_dump_dma_state(mwx_softc *, const char *) {}
static int mwx_mcu_drv_pmctrl(mwx_softc *) { return 0; }
static int mwx_init_hardware(mwx_softc *) { return ++hardwareCalls == hardwareFailAt ? EIO : 0; }
static int mwx_mcu_set_deep_sleep(mwx_softc *, int) { if (waitProbe) waitProbe(); return 0; }
static int mt7921_mcu_set_mac_enable(mwx_softc *, int, int enable) {
    if (waitProbe) waitProbe();
    if (enable && warmFailOnce) { --warmFailOnce; return EIO; }
    return 0;
}
static int mt7921_mcu_set_channel_domain(mwx_softc *) { return 0; }
static int mt7921_mcu_set_rate_txpower(mwx_softc *) { return 0; }
static void mt7921_mac_reset_counters(mwx_softc *) {}
static void mwx_mac_wtbl_update(mwx_softc *, uint16_t) {}
static int mt7921_mcu_uni_add_dev(mwx_softc *, mwx_vif *, mwx_node *, int) { return 0; }
static int mt7921_mcu_set_tx(mwx_softc *, mwx_vif *) {
    if (initFailures) { --initFailures; return EIO; } // late firmware init error
    return 0;
}
static int mt7921_mcu_set_chan_info(mwx_softc *, int) { return 0; }
static int mt7921_set_channel(mwx_softc *) { return 0; }
static int mt7921_mcu_set_sniffer(mwx_softc *, int) { return 0; }
static int mt7921_mcu_set_rx_filter(mwx_softc *, uint32_t, uint8_t, uint32_t) { return 0; }
static int mwx_mt7902_start_rx_path(mwx_softc *) { return 0; }
static int mwx_mcu_wf_rf_pin_ctrl(mwx_softc *, uint8_t) { return 0; }
static void mwx_cancel_nswq_tasks(mwx_softc *) {}
static bool mwx_drain_nswq(mwx_softc *) { return true; }
static void mwx_clear_setkey_queue(mwx_softc *) {}
enum { MWX_FF_PHASE_INIT_HW = 3, MWX_FF_PHASE_RESET = 7 };
static void mwx_ff_begin_generation(mwx_softc *, uint32_t) {}
static void mwx_ff_record_phase(mwx_softc *, uint32_t, int32_t, uint32_t, uint32_t) {}
static int mt7921_mcu_set_beacon_filter(mwx_softc *, int) { return 0; }
static void mwx_scan_reset_rx_deaf(mwx_softc *) {}
static void timeout_add_sec(int *, int) {}
static int ieee80211_new_state(ieee80211com *, int, int) { return 0; }
static void ieee80211_begin_scan(ifnet *) {}
static void task_del(void *, int *) { assert(!workloop.inGate()); if (waitProbe) waitProbe(); }
static void timeout_del(int *) {}
static int splnet() { return 0; }
static void splx(int) {}
static void delay(int) { assert(!workloop.inGate()); if (waitProbe) waitProbe(); }
static void free(void *, int, size_t) {}
static int mt7921_mcu_hw_scan_cancel(mwx_softc *) { return 0; }
static int mt7921_mcu_set_associated_bss(mwx_softc *, int) { return 0; }
static int mt7921_mac_sta_update(mwx_softc *, ieee80211_node *, int, int) { return 0; }
static int host_newstate(ieee80211com *ic, int state, int) { ++stopFinishes; ic->ic_state = state; return 0; }
int mwx_init_hw(ifnet *);
#define IEEE80211_EVT_DRIVER_RESET_BEGIN 201


#define MWX_TXWI_RESERVED 8
#define MT_DMA_CPU_IDX 8
struct ether_header { char bytes[14]; };
static void *mbuf_pkthdr_rcvif(mbuf *m) { return m->node; }
static uint32_t mbuf_pkthdr_len(mbuf *) { return 64; }
static size_t mbuf_len(mbuf *) { return 64; }
static mbuf *m_pullup(mbuf *m, size_t) { return m; }
static mbuf *ieee80211_encap(ifnet *, mbuf *m, ieee80211_node **ni) { *ni = m->node; ++(*ni)->refs; return m; }
static void ieee80211_release_node(ieee80211com *, ieee80211_node *ni) { assert(ni->refs > 0); --ni->refs; }
static int mwx_tx(mwx_softc *sc, mbuf *m, ieee80211_node *, bool) {
    if (!txResult) { --room; ++sc->sc_txq.mq_prod; }
    delete m;
    return txResult;
}

#define TEST_HARNESS 1
#ifndef IEEE80211_EVT_DRIVER_READY
#define IEEE80211_EVT_DRIVER_READY 202
#endif
#define MT_WFDMA0_HOST_INT_STA 102
#define MT_WFDMA0_HOST_INT_ENA 103
#define MT_MCU_CMD 104
#define MT_INT_RX_DONE_WM 1
#define MT_INT_RX_DONE_WM2 2
#define MT_INT_RX_DONE_DATA 4
#define MT_INT_TX_DONE_ALL 8
#define HOST_TX_DONE_INT_ENA15 16
#define MT_INT_MCU_CMD 32
static uint32_t mwx_intr_calls;
static unsigned rxMore, rxDrains, txCompletions;
static mwx_queue *lastDrained;
static bool mwx_request_fullreset(mwx_softc *, const char *, uint32_t);
static void mwx_dma_tx_done(mwx_softc *) { ++txCompletions; }
static void mwx_dma_tx_cleanup(mwx_softc *, mwx_queue *) { ++txCompletions; }
static bool mwx_dma_rx_done(mwx_softc *, mwx_queue *q) {
    ++rxDrains; lastDrained = q;
    if (rxMore) { --rxMore; return true; }
    return false;
}
int mwx_intr(void *);
