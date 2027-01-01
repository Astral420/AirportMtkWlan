// Wire-format checks for the MT7902 Phase 3 MCU helpers.  The Python driver
// extracts the real production bodies and substitutes them at the marker.
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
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
#define MWX_DEV_LOG(...) ((void)0)
#define MWX_LOG(...) ((void)0)
#define ENOMEM_STUB 12
#define IEEE80211_STA_ONLY 1
#define ETHER_ADDR_LEN 6
#define IEEE80211_ADDR_LEN 6
#define IEEE80211_ADDR_EQ(a, b) (memcmp((a), (b), 6) == 0)
#define DEVNAME(sc) "mwx0"
#define panic(...) abort()
#define EXT_BSSID_START 0x10
#define HW_BSSID_0 0
#define IEEE80211_M_STA 1
#define IEEE80211_M_MONITOR 8
enum { MWX_HW_MT7921, MWX_HW_MT7922, MWX_HW_MT7902 };
// REG-DEFINITIONS
static const uint8_t etheranyaddr[6] = {0};
struct mwx_vif { uint8_t idx = 0, omac_idx = 0, band_idx = 0, wmm_idx = 0; };
struct mwx_node { uint16_t wcid = 5; };
#define IEEE80211_CHAN_2GHZ 0x80
#define IEEE80211_CHAN_5GHZ 0x100
struct ieee80211_channel { uint16_t ic_freq; uint32_t ic_flags; uint16_t ic_center_freq1; };
#define IEEE80211_CHAN_ANYC ((ieee80211_channel *)-1)
struct ieee80211_node { ieee80211_channel *ni_chan; };
enum ieee80211_state { IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH, IEEE80211_S_ASSOC, IEEE80211_S_RUN };
struct ieee80211com {
    int ic_opmode = IEEE80211_M_STA;
    uint8_t ic_myaddr[6] = {2, 0, 0, 0, 0, 1};
    ieee80211_state ic_state = IEEE80211_S_INIT;
    ieee80211_node *ic_bss = nullptr;
    ieee80211_channel *ic_ibss_chan = nullptr;
    ieee80211_channel ic_channels[16] = {};
};
struct mwx_softc {
    int sc_hwtype = 0;
    ieee80211com sc_ic;
    struct { uint8_t num_streams = 2; uint8_t antenna_mask = 3; } sc_capa;
    uint8_t sc_lladdr[6] = {2, 0, 0, 0, 0, 2};
    uint8_t sc_alpha2[2] = {'P', 'H'};
    bool sc_rx_path_strict = false;
};
static int nodeWidthCalls;
static uint8_t nodeWidthBw = 2, nodeWidthCenter = 42;
static void mwx_node_chan_width(ieee80211_node *, uint8_t *bw, uint8_t *center)
{
    nodeWidthCalls++;
    *bw = nodeWidthBw;
    *center = nodeWidthCenter;
}
static int ieee80211_mhz2ieee(int freq, int)
{
    return freq >= 5000 ? (freq - 5000) / 5 : (freq - 2407) / 5;
}

struct mbuf { std::vector<uint8_t> buf; size_t len = 0; };
#define mtod(m, t) ((t)((m)->buf.data()))
static mbuf *mwx_mcu_alloc_msg(size_t len) { auto *m = new mbuf; m->buf.assign(len, 0); m->len = len; return m; }
static void mwx_mcu_set_len(mbuf *m, void *end) { m->len = (uint8_t *)end - m->buf.data(); }
struct sent { uint32_t cmd; std::vector<uint8_t> bytes; bool waited; };
static std::vector<sent> sentMessages;
static int sendResult;
static int sendFailAt;   // 1-based index of the send that fails, 0 = none
static int sendCount;

static int record(uint32_t cmd, const void *data, size_t len, bool waited)
{
    sentMessages.push_back({cmd, std::vector<uint8_t>((const uint8_t *)data, (const uint8_t *)data + len), waited});
    return ++sendCount == sendFailAt ? sendResult : 0;
}
static bool strictDuringSend, strictDuringWait;
static int bootArgValue;
static bool bootArgPresent;
static int waitResult;
static uint32_t waitStatus;
static int waitCalls, waitSeqSeen;
static int mwx_mcu_send_msg(mwx_softc *sc, uint32_t cmd, void *data, size_t len, int *seqp)
{
    strictDuringSend = sc->sc_rx_path_strict;
    if (seqp != nullptr)
        *seqp = 3;
    return record(cmd, data, len, seqp != nullptr);
}
static int mwx_mcu_wait_resp_int(mwx_softc *sc, uint32_t, int seq, uint32_t *val)
{
    strictDuringWait = sc->sc_rx_path_strict;
    waitCalls++;
    waitSeqSeen = seq;
    if (val != nullptr)
        *val = waitStatus;
    return waitResult;
}
static void PE_parse_boot_argn(const char *, int *value, size_t)
{
    if (bootArgPresent)
        *value = bootArgValue;
}
static unsigned ieee80211_ieee2mhz(unsigned chan, unsigned flags)
{
    return (flags & IEEE80211_CHAN_5GHZ) ? 5000 + 5 * chan : 2407 + 5 * chan;
}
static int mwx_mcu_send_wait(mwx_softc *, uint32_t cmd, void *data, size_t len)
{
    return record(cmd, data, len, true);
}
static int mwx_mcu_send_mbuf(mwx_softc *, uint32_t cmd, mbuf *m, int *seqp)
{
    int rv = record(cmd, m->buf.data(), m->len, seqp != nullptr);
    delete m;
    return rv;
}
// STUBS
int mt7921_mcu_set_chan_info(struct mwx_softc *, int, bool = false, uint8_t = 0, uint8_t = 0, uint8_t = 0);

// PRODUCTION BODIES

static int failures;
#define CHECK(cond, text) do { if (cond) printf("PASS %s\n", text); else { printf("FAIL %s\n", text); failures++; } } while (0)

static void reset()
{
    strictDuringSend = strictDuringWait = false;
    bootArgPresent = false; bootArgValue = 0;
    waitResult = 0; waitStatus = 0; waitCalls = 0; waitSeqSeen = 0;
    sentMessages.clear();
    sendCount = 0;
    sendFailAt = 0;
    sendResult = 0;
}

int main()
{
    // S2: MCU RX filter payload
    {
        mwx_softc sc;
        reset();
        int rv = mt7921_mcu_set_rx_filter(&sc, MT7921_FILTER_ENABLE, 0, 0);
        std::vector<uint8_t> want(68, 0);
        want[4] = 1;                       // mode 1: apply fif as the whole config
        want[8] = 0x00; want[9] = 0x00; want[10] = 0x00; want[11] = 0x80;   // fif = BIT(31)
        CHECK(rv == 0 && sentMessages.size() == 1 && sentMessages[0].cmd == 0x0004000a &&
              sentMessages[0].bytes == want && !sentMessages[0].waited,
              "RX filter: command 0x0004000a, 68 bytes, mode 1, fif BIT(31), no reply wait");
        reset();
        mt7921_mcu_set_rx_filter(&sc, 0, 1, 0x44);
        CHECK(sentMessages[0].bytes[4] == 2 && sentMessages[0].bytes[12] == 0x44 && sentMessages[0].bytes[16] == 1,
              "RX filter: fif 0 selects mode 2 and carries bit_map and bit_op");
        reset();
        sendFailAt = 1;
        sendResult = ENOMEM_STUB;
        CHECK(mt7921_mcu_set_rx_filter(&sc, MT7921_FILTER_ENABLE, 0, 0) == ENOMEM_STUB,
              "RX filter: an enqueue failure is returned");
    }
    // S3: DEV/BSS enable, BSS WCID fields and failure handling
    {
        auto basicOf = [](const sent &m) { return (const mt76_connac_bss_basic_tlv *)(m.bytes.data() + 4); };
        mwx_softc sc; mwx_vif vif; mwx_node mn;
        sc.sc_hwtype = MWX_HW_MT7902;
        reset();
        int rv = mt7921_mcu_uni_add_dev(&sc, &vif, &mn, 1);
        CHECK(rv == 0 && sentMessages.size() == 2 && sentMessages[0].cmd == 0x00020001 && sentMessages[1].cmd == 0x00020002,
              "MT7902 enable sends DEV then BSS, both waited");
        CHECK(sentMessages.size() == 2 && basicOf(sentMessages[1])->bmc_tx_wlan_idx == 0 && basicOf(sentMessages[1])->sta_idx == 0 &&
              basicOf(sentMessages[1])->active == 1 && basicOf(sentMessages[1])->conn_state == 1,
              "MT7902 initial BSS enable carries WCID fields 0 with active and conn_state kept");
        reset();
        sc.sc_hwtype = MWX_HW_MT7921;
        mt7921_mcu_uni_add_dev(&sc, &vif, &mn, 1);
        CHECK(sentMessages.size() == 2 && basicOf(sentMessages[1])->bmc_tx_wlan_idx == 5 && basicOf(sentMessages[1])->sta_idx == 5,
              "MT7921 BSS enable still carries the node WCID");
        reset();
        sc.sc_hwtype = MWX_HW_MT7902;
        mt7921_mcu_uni_add_dev(&sc, &vif, &mn, 0);
        CHECK(sentMessages.size() == 2 && sentMessages[0].cmd == 0x00020002 && sentMessages[1].cmd == 0x00020001 &&
              basicOf(sentMessages[0])->sta_idx == 5 && basicOf(sentMessages[0])->bmc_tx_wlan_idx == 5,
              "MT7902 disable sends BSS then DEV and keeps the node WCID");
        reset();
        sc.sc_ic.ic_opmode = IEEE80211_M_MONITOR;
        mt7921_mcu_uni_add_dev(&sc, &vif, &mn, 1);
        CHECK(sentMessages.size() == 2 && basicOf(sentMessages[1])->sta_idx == 5,
              "MT7902 monitor enable is not changed");
        sc.sc_ic.ic_opmode = IEEE80211_M_STA;
        reset(); sendFailAt = 1; sendResult = 60;
        rv = mt7921_mcu_uni_add_dev(&sc, &vif, &mn, 1);
        CHECK(rv == 60 && sentMessages.size() == 1, "MT7902 positive DEV failure stops before BSS and is returned");
        reset(); sendFailAt = 1; sendResult = -5;
        rv = mt7921_mcu_uni_add_dev(&sc, &vif, &mn, 1);
        CHECK(rv == -5 && sentMessages.size() == 1, "MT7902 negative DEV failure stops before BSS");
        reset(); sendFailAt = 2; sendResult = 60;
        rv = mt7921_mcu_uni_add_dev(&sc, &vif, &mn, 1);
        CHECK(rv == 60 && sentMessages.size() == 2, "MT7902 BSS failure is returned");
        reset(); sendFailAt = 1; sendResult = 60;
        rv = mt7921_mcu_uni_add_dev(&sc, &vif, &mn, 0);
        CHECK(sentMessages.size() == 2, "MT7902 teardown still sends DEV disable after a BSS disable failure");
        sc.sc_hwtype = MWX_HW_MT7921;
        reset(); sendFailAt = 1; sendResult = 60;
        rv = mt7921_mcu_uni_add_dev(&sc, &vif, &mn, 1);
        CHECK(sentMessages.size() == 2, "MT7921 positive DEV failure keeps the upstream behaviour (BSS still sent)");
    }
    // S4: channel selection and validation
    {
        mwx_softc sc;
        ieee80211_channel ch1 = {2412, IEEE80211_CHAN_2GHZ, 0}, ch36 = {5180, IEEE80211_CHAN_5GHZ, 5210};
        ieee80211_channel noBand = {2412, 0, 0}, noFreq = {0, IEEE80211_CHAN_2GHZ, 0};
        ieee80211_node bss;
        sc.sc_ic.ic_bss = &bss;
        sc.sc_ic.ic_channels[6] = {2437, IEEE80211_CHAN_2GHZ, 0};
        auto chanBytes = []() { return sentMessages.at(0).bytes; };
        // MT7902 with a valid BSS channel uses it even while ic_state is still INIT (an AUTH task
        // from INIT must tune the selected AP, never the PHY default)
        sc.sc_hwtype = MWX_HW_MT7902;
        sc.sc_ic.ic_ibss_chan = &ch1;
        bss.ni_chan = &ch36;
        reset(); nodeWidthCalls = 0;
        int rv = mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH, false);
        auto b = sentMessages.empty() ? std::vector<uint8_t>() : chanBytes();
        CHECK(rv == 0 && b.size() == 76 && b[0] == 36 && b[1] == 42 && b[2] == 2 && b[4] == 2 && b[10] == 1 && nodeWidthCalls == 1,
              "MT7902 INIT-state call with a selected AP: BSS channel 36, negotiated 80 MHz, 76 bytes");
        // with no usable BSS channel the PHY default is used
        bss.ni_chan = IEEE80211_CHAN_ANYC;
        reset();
        rv = mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH, false);
        b = sentMessages.empty() ? std::vector<uint8_t>() : chanBytes();
        CHECK(rv == 0 && b.size() == 76 && b[0] == 1 && b[2] == 0, "MT7902 with an unset BSS channel uses the PHY default at 20 MHz");
        bss.ni_chan = &ch36;
        // invalid channels are rejected with EINVAL and nothing is sent
        bss.ni_chan = IEEE80211_CHAN_ANYC;   // no selected AP: the PHY default is what gets validated
        for (int n = 0; n < 4; n++) {
            sc.sc_ic.ic_ibss_chan = n == 0 ? nullptr : n == 1 ? IEEE80211_CHAN_ANYC : n == 2 ? &noFreq : &noBand;
            reset();
            rv = mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH, false);
            CHECK(rv == EINVAL && sentMessages.empty(), n == 0 ? "MT7902: NULL channel rejected" : n == 1 ? "MT7902: ANYC channel rejected" : n == 2 ? "MT7902: zero-frequency channel rejected" : "MT7902: channel without a band rejected");
        }
        // MT7902 after INIT: associated channel and negotiated width
        sc.sc_ic.ic_state = IEEE80211_S_RUN;
        sc.sc_ic.ic_ibss_chan = &ch1;
        bss.ni_chan = &ch36;
        reset(); nodeWidthCalls = 0;
        rv = mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH, false);
        b = sentMessages.empty() ? std::vector<uint8_t>() : chanBytes();
        CHECK(rv == 0 && b.size() == 76 && b[0] == 36 && b[1] == 42 && b[2] == 2 && b[10] == 1 && b[17] == 2 && b[18] == 42 && nodeWidthCalls == 1,
              "MT7902 RUN: BSS channel 36 with negotiated 80 MHz width and 5 GHz band");
        bss.ni_chan = IEEE80211_CHAN_ANYC;
        reset();
        rv = mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH, false);
        b = sentMessages.empty() ? std::vector<uint8_t>() : chanBytes();
        CHECK(rv == 0 && b.size() == 76 && b[0] == 1 && b[2] == 0, "MT7902 after INIT with an unset BSS channel uses the PHY default");
        reset(); sendFailAt = 1; sendResult = 60;
        CHECK(mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH, false) == 60, "MT7902: a channel command failure is returned");
        // MT7921/22 keep the channel-6 fallback
        sc.sc_hwtype = MWX_HW_MT7921;
        sc.sc_ic.ic_state = IEEE80211_S_INIT;
        sc.sc_ic.ic_ibss_chan = nullptr;
        reset();
        rv = mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH, false);
        b = sentMessages.empty() ? std::vector<uint8_t>() : chanBytes();
        CHECK(rv == 0 && b.size() == 76 && b[0] == 6, "MT7921 keeps the channel 6 fallback");
        sc.sc_ic.ic_ibss_chan = &ch1;
        bss.ni_chan = &ch36;
        reset(); nodeWidthCalls = 0;
        rv = mt7921_mcu_set_chan_info(&sc, MCU_EXT_CMD_CHANNEL_SWITCH, false);
        b = sentMessages.empty() ? std::vector<uint8_t>() : chanBytes();
        CHECK(rv == 0 && b[0] == 36 && b[2] == 2 && nodeWidthCalls == 1, "MT7921 INIT behaviour with a BSS channel is unchanged");
    }
    // S5: rate power tail record
    {
        mwx_softc sc;
        const size_t hdr = sizeof(mt76_connac_tx_power_limit_tlv), rec = sizeof(mt76_connac_sku_tlv);
        uint8_t chans[64];
        for (int i = 0; i < 64; i++) chans[i] = (uint8_t)(100 + i);
        auto run = [&](int hw, int band, int n, int last) {
            sc.sc_hwtype = hw;
            reset();
            return mt7921_mcu_rate_txpower_band(&sc, band, chans, n, last);
        };
        // 14 channels = one full batch + a tail of 6
        CHECK(run(MWX_HW_MT7921, MT_TX_PWR_BAND_2GHZ, 14, 1) == 0 && sentMessages.size() == 2 &&
              sentMessages[0].cmd == 0x0004005d && sentMessages[0].bytes.size() == hdr + 8 * rec &&
              sentMessages[1].bytes.size() == hdr + 6 * rec &&
              sentMessages[0].bytes[4] == 8 && sentMessages[1].bytes[4] == 8 &&
              sentMessages[0].bytes[6] == 0 && sentMessages[1].bytes[6] == 1,
              "MT7921: tail record keeps the upstream n_chan 8 and last_msg only on the final record");
        auto g = sentMessages;
        CHECK(run(MWX_HW_MT7902, MT_TX_PWR_BAND_2GHZ, 14, 1) == 0 && sentMessages.size() == 2 &&
              sentMessages[0].bytes == g[0].bytes && sentMessages[1].bytes.size() == hdr + 6 * rec &&
              sentMessages[1].bytes[4] == 6 && sentMessages[1].bytes[6] == 1,
              "MT7902: full record unchanged, tail record carries n_chan 6");
        {
            auto want = g[1].bytes;
            want[4] = 6;
            CHECK(sentMessages.size() == 2 && sentMessages[1].bytes == want, "MT7902 tail differs from the MT7921 tail only in n_chan");
        }
        CHECK(sentMessages.size() == 2 && sentMessages[0].bytes[5] == MT_TX_PWR_BAND_2GHZ && sentMessages[0].bytes[8] == 'P' &&
              sentMessages[0].bytes[hdr] == 100 && sentMessages[0].bytes[hdr + 1] == 0x28 && sentMessages[1].bytes[hdr] == 108,
              "MT7902: band, alpha2, channel numbers and 2 GHz CCK limit are as before");
        // 5 GHz: 45 channels = 5 full + tail of 5
        CHECK(run(MWX_HW_MT7902, MT_TX_PWR_BAND_5GHZ, 45, 1) == 0 && sentMessages.size() == 6 &&
              sentMessages[4].bytes[4] == 8 && sentMessages[5].bytes[4] == 5 && sentMessages[5].bytes[6] == 1 &&
              sentMessages[4].bytes[6] == 0 && sentMessages[5].bytes.size() == hdr + 5 * rec,
              "MT7902 45 channels: five full records then a tail of 5");
        CHECK(run(MWX_HW_MT7921, MT_TX_PWR_BAND_5GHZ, 45, 1) == 0 && sentMessages[5].bytes[4] == 8 && sentMessages[5].bytes[hdr + 1] == 0x7f,
              "MT7921 45 channels: tail keeps n_chan 8; 5 GHz limits are 127");
        // exact multiple: no tail, both chips send identical bytes (last_msg stays 0 as upstream)
        run(MWX_HW_MT7921, MT_TX_PWR_BAND_5GHZ, 16, 1);
        g = sentMessages;
        CHECK(run(MWX_HW_MT7902, MT_TX_PWR_BAND_5GHZ, 16, 1) == 0 && sentMessages.size() == 2 && g.size() == 2 &&
              sentMessages[0].bytes == g[0].bytes && sentMessages[1].bytes == g[1].bytes && sentMessages[1].bytes[6] == 0,
              "16 channels: no tail, identical bytes on MT7921 and MT7902");
        // last_msg is only set when the caller says so
        run(MWX_HW_MT7902, MT_TX_PWR_BAND_5GHZ, 14, 0);
        CHECK(sentMessages.size() == 2 && sentMessages[1].bytes[6] == 0 && sentMessages[1].bytes[4] == 6, "MT7902: is_last=0 leaves last_msg clear");
        // failure stops the sequence
        sc.sc_hwtype = MWX_HW_MT7902; reset(); sendFailAt = 2; sendResult = 60;
        CHECK(mt7921_mcu_rate_txpower_band(&sc, MT_TX_PWR_BAND_2GHZ, chans, 45, 1) == 60 && sentMessages.size() == 2,
              "MT7902: a failed record is returned and nothing further is sent");
    }
    // S6: guarded RX_PATH sender (default-on on MT7902 STA; mtk7902rxpath=0 disables)
    {
        mwx_softc sc;
        ieee80211_channel ch1 = {2412, IEEE80211_CHAN_2GHZ, 0}, ch36 = {5180, IEEE80211_CHAN_5GHZ, 0};
        sc.sc_hwtype = MWX_HW_MT7902;
        sc.sc_ic.ic_ibss_chan = &ch1;
        std::vector<uint8_t> want(76, 0);
        want[0] = 1; want[1] = 1; want[2] = 0; want[3] = 2; want[4] = 3; want[5] = 0; want[6] = 0; want[10] = 0;
        // selection matrix: boot-arg absent or non-zero enables it; 0 disables it
        reset();
        CHECK(mwx_mt7902_start_rx_path(&sc) == 0 && sentMessages.size() == 1 && sentMessages[0].cmd == 0x00004eed &&
              sentMessages[0].bytes == want && sentMessages[0].waited && waitCalls == 1 && waitSeqSeen == 3 &&
              strictDuringSend && strictDuringWait && !sc.sc_rx_path_strict,
              "RX_PATH boot-arg absent: enabled by default on MT7902 STA with strict reply matching");
        for (int v : {1, 2, 255}) {
            reset();
            bootArgPresent = true; bootArgValue = v;
            CHECK(mwx_mt7902_start_rx_path(&sc) == 0 && sentMessages.size() == 1 && sentMessages[0].bytes == want &&
                  waitCalls == 1 && strictDuringSend && strictDuringWait && !sc.sc_rx_path_strict,
                  v == 1 ? "RX_PATH boot-arg 1: enabled" : v == 2 ? "RX_PATH boot-arg 2: enabled" : "RX_PATH boot-arg 255: enabled");
        }
        reset();
        bootArgPresent = true; bootArgValue = 0;
        CHECK(mwx_mt7902_start_rx_path(&sc) == 0 && sentMessages.empty() && waitCalls == 0,
              "RX_PATH boot-arg 0: disabled, nothing sent");
        // chip and mode matrix (no-op regardless of boot-arg absence or =1)
        for (int hw : {MWX_HW_MT7921, MWX_HW_MT7922}) {
            sc.sc_hwtype = hw;
            reset();
            CHECK(mwx_mt7902_start_rx_path(&sc) == 0 && sentMessages.empty() && waitCalls == 0,
                  hw == MWX_HW_MT7921 ? "RX_PATH on MT7921 (absent boot-arg) is a no-op" : "RX_PATH on MT7922 (absent boot-arg) is a no-op");
            reset(); bootArgPresent = true; bootArgValue = 1;
            CHECK(mwx_mt7902_start_rx_path(&sc) == 0 && sentMessages.empty() && waitCalls == 0,
                  hw == MWX_HW_MT7921 ? "RX_PATH on MT7921 (=1) is a no-op" : "RX_PATH on MT7922 (=1) is a no-op");
        }
        sc.sc_hwtype = MWX_HW_MT7902; sc.sc_ic.ic_opmode = IEEE80211_M_MONITOR;
        reset();
        CHECK(mwx_mt7902_start_rx_path(&sc) == 0 && sentMessages.empty() && waitCalls == 0, "RX_PATH in monitor mode is a no-op");
        sc.sc_ic.ic_opmode = IEEE80211_M_STA;
        // 2 GHz payload (explicit =1)
        reset(); bootArgPresent = true; bootArgValue = 1;
        int rv = mwx_mt7902_start_rx_path(&sc);
        CHECK(rv == 0 && sentMessages.size() == 1 && sentMessages[0].cmd == 0x00004eed && sentMessages[0].bytes == want &&
              sentMessages[0].waited && waitCalls == 1 && waitSeqSeen == 3,
              "RX_PATH 2 GHz: command 0x4eed, 76 bytes, channel 1, 20 MHz, 2 streams mask 3, waited on its sequence");
        CHECK(strictDuringSend && strictDuringWait && !sc.sc_rx_path_strict, "RX_PATH strict reply matching is armed for the send and the wait, then cleared");
        // 5 GHz payload (default-on with boot-arg absent)
        sc.sc_ic.ic_ibss_chan = &ch36; reset();
        want[0] = 36; want[1] = 36; want[10] = 1;
        CHECK(mwx_mt7902_start_rx_path(&sc) == 0 && sentMessages.size() == 1 && sentMessages[0].bytes == want,
              "RX_PATH 5 GHz: channel 36 with band 1");
        // failures propagate and never leave strict matching armed
        reset(); sendFailAt = 1; sendResult = 12;
        CHECK(mwx_mt7902_start_rx_path(&sc) == 12 && waitCalls == 0 && !sc.sc_rx_path_strict, "RX_PATH send failure is returned without waiting");
        reset(); waitResult = 60;
        CHECK(mwx_mt7902_start_rx_path(&sc) == 60 && !sc.sc_rx_path_strict, "RX_PATH wait timeout is returned");
        reset(); waitStatus = 0x80000001;
        CHECK(mwx_mt7902_start_rx_path(&sc) == EIO && !sc.sc_rx_path_strict, "RX_PATH non-zero firmware status is returned as EIO");
        // validation: nothing is sent for a bad initial channel or stream mask
        ieee80211_channel both = {2412, IEEE80211_CHAN_2GHZ | IEEE80211_CHAN_5GHZ, 0}, none = {2412, 0, 0};
        ieee80211_channel nofreq = {0, IEEE80211_CHAN_2GHZ, 0}, skew = {2413, IEEE80211_CHAN_2GHZ, 0};
        ieee80211_channel *bad[] = {nullptr, IEEE80211_CHAN_ANYC, &both, &none, &nofreq, &skew};
        bool allRejected = true;
        for (auto *c : bad) {
            sc.sc_ic.ic_ibss_chan = c; reset();
            allRejected &= mwx_mt7902_start_rx_path(&sc) == EINVAL && sentMessages.empty() && waitCalls == 0 && !sc.sc_rx_path_strict;
        }
        CHECK(allRejected, "RX_PATH rejects NULL, ANYC, dual-band, band-less, zero-frequency and off-grid channels with EINVAL");
        sc.sc_ic.ic_ibss_chan = &ch1;
        for (int mask : {0, 1, 7}) {
            sc.sc_capa.antenna_mask = (uint8_t)mask; sc.sc_capa.num_streams = 2;
            reset();
            allRejected &= mwx_mt7902_start_rx_path(&sc) == EINVAL && sentMessages.empty();
        }
        CHECK(allRejected, "RX_PATH rejects a stream mask that disagrees with the stream count");
    }
    // CHECKS-7902
    printf("%s (%d failures)\n", failures ? "FAILED" : "PASS init bytes", failures);
    return failures ? 1 : 0;
}
