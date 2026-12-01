// The mbuf allocation, trimming, SKU builder and band dispatcher are real.
// Firmware below validates MT7902's count against the records actually sent.
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#define __packed __attribute__((packed))
#define KASSERT(x) assert(x)
#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::string(__func__) + ": " #x); } while (0)
#define MWX_HW_MT7902 7902
#define MT_SKU_POWER_LIMIT 161
#define MT_TX_PWR_BAND_2GHZ 1
#define MT_TX_PWR_BAND_5GHZ 2
#define MT_TX_PWR_BAND_6GHZ 3
#define MCU_CE_CMD_SET_RATE_TX_POWER 0x4005d
#define nitems(a) (sizeof(a) / sizeof((a)[0]))
#define M_DONTWAIT 0
struct mwx_softc {
    int sc_hwtype = 7902;
    char sc_alpha2[4] = {'P', 'H', 0, 0};
    struct { bool has_2ghz = true, has_5ghz = true, has_6ghz = true; } sc_capa;
};
struct mwx_mcu_txd { uint8_t bytes[64]; };
struct mbuf { std::vector<uint8_t> bytes; int offset = 0, len = 0, packet_len = 0; };
#define mtod(m,T) reinterpret_cast<T>((m)->bytes.data() + (m)->offset)
static unsigned allocations, fail_allocation, fail_send, live_buffers;
static bool validate_firmware;
static std::vector<std::vector<uint8_t>> packets;
static mbuf *MCLGETL(void *, int, size_t size) {
    if (++allocations == fail_allocation) return nullptr;
    ++live_buffers; auto m = new mbuf; m->bytes.resize(size); return m;
}
static void mbuf_setlen(mbuf *m, int len) { m->len = len; }
static void mbuf_pkthdr_setlen(mbuf *m, int len) { m->packet_len = len; }
static int mbuf_pkthdr_len(mbuf *m) { return m->packet_len; }
static void m_adj(mbuf *m, int amount) {
    if (amount >= 0) m->offset += amount;
    m->len -= amount >= 0 ? amount : -amount;
    m->packet_len -= amount >= 0 ? amount : -amount;
    assert(m->len >= 0 && m->offset + m->len <= int(m->bytes.size()));
}
static int mwx_mcu_send_mbuf(mwx_softc *sc, unsigned cmd, mbuf *m, void *reply) {
    assert(cmd == MCU_CE_CMD_SET_RATE_TX_POWER && reply == nullptr);
    assert(m->len == m->packet_len && m->offset == 64);
    packets.emplace_back(mtod(m, uint8_t *), mtod(m, uint8_t *) + m->len);
    delete m; --live_buffers;
    if (packets.size() == fail_send) return EIO;
    const auto &p = packets.back();
    // Hardware is simulated, so this is a protocol contract, not a claim that
    // a particular firmware revision reports this exact status/error code.
    if (validate_firmware && sc->sc_hwtype == MWX_HW_MT7902 && p.size() != 44U + p[4] * 162U)
        return EPROTO;
    return 0;
}
// PRODUCTION_FUNCTIONS

static void clear() {
    CHECK(live_buffers == 0); packets.clear(); allocations = fail_allocation = fail_send = 0;
    validate_firmware = false;
}
static void batches() {
    static_assert(sizeof(mt76_connac_sku_tlv) == 162, "SKU wire record");
    static_assert(sizeof(mt76_connac_tx_power_limit_tlv) == 44, "power header");
    unsigned configurations = 0, corrected_tails = 0;
    for (int chip : {7902, 7921, 7922}) for (unsigned mask = 0; mask < 8; ++mask) {
        clear(); mwx_softc sc; sc.sc_hwtype = chip;
        sc.sc_capa = {bool(mask & 1), bool(mask & 2), bool(mask & 4)};
        validate_firmware = true;
        CHECK(mt7921_mcu_set_rate_txpower(&sc) == 0);
        size_t index = 0;
        for (unsigned band = 1; band <= 3; ++band) {
            if (!(mask & (1U << (band - 1)))) continue;
            const unsigned totals[] = {14, 45, 109};
            const unsigned expected_first[] = {1, 36, 1}, expected_last[] = {14, 165, 233};
            unsigned channels = 0;
            for (unsigned remaining = totals[band - 1]; remaining > 0;) {
                const auto &p = packets.at(index++); unsigned count = std::min(remaining, 8U);
                CHECK(p.size() == 44 + count * 162);
                CHECK(p[4] == (chip == 7902 ? count : 8));
                CHECK(p[5] == band && p[6] == (count < 8 && !(mask >> band)));
                CHECK(p[8] == 'P' && p[9] == 'H' && p[10] == 0 && p[11] == 0);
                if (channels == 0) CHECK(p[44] == expected_first[band - 1]);
                if (count < 8) {
                    CHECK(p[44 + (count - 1) * 162] == expected_last[band - 1]);
                    if (chip == 7902) ++corrected_tails;
                }
                channels += count; remaining -= count;
            }
            CHECK(channels == totals[band - 1]);
        }
        CHECK(index == packets.size() && live_buffers == 0); ++configurations;
    }
    CHECK(configurations == 24 && corrected_tails == 12);
    puts("  24 chip/band configurations; 14/45/109 channels; 8/6/5 record lengths 1340/1016/854");
}
static void boundaries() {
    uint8_t chans[109]; for (unsigned i = 0; i < sizeof(chans); ++i) chans[i] = i + 1;
    for (int chip : {7902, 7921, 7922}) for (int count : {0, 1, 7, 8, 9, 14, 16, 45, 109})
    for (int last : {0, 1}) {
        clear(); mwx_softc sc; sc.sc_hwtype = chip;
        CHECK(mt7921_mcu_rate_txpower_band(&sc, 1, chans, count, last) == 0);
        CHECK(packets.size() == unsigned((count + 7) / 8));
        unsigned channel = 0;
        for (const auto &p : packets) {
            unsigned records = (p.size() - 44) / 162;
            CHECK(p[4] == (chip == 7902 ? records : 8));
            CHECK(p[6] == (last && records < 8));
            for (unsigned n = 0; n < records; ++n) CHECK(p[44 + n * 162] == chans[channel++]);
        }
        CHECK(channel == unsigned(count));
    }
    puts("  54 chip/count combinations, each with both last-band settings");
}
static void unaffected_bytes() {
    clear(); mwx_softc sc; CHECK(mt7921_mcu_set_rate_txpower(&sc) == 0); auto mt7902 = packets;
    for (int chip : {7921, 7922}) {
        clear(); sc.sc_hwtype = chip; CHECK(mt7921_mcu_set_rate_txpower(&sc) == 0);
        CHECK(packets.size() == mt7902.size());
        for (size_t i = 0; i < packets.size(); ++i) {
            auto expected = mt7902[i]; expected[4] = 8; CHECK(packets[i] == expected);
        }
    }
}
static void failures() {
    for (int chip : {7902, 7921, 7922}) for (unsigned failed = 1; failed <= 22; ++failed)
    for (bool allocation : {false, true}) {
        clear(); mwx_softc sc; sc.sc_hwtype = chip;
        if (allocation) fail_allocation = failed; else fail_send = failed;
        CHECK(mt7921_mcu_set_rate_txpower(&sc) == (allocation ? ENOMEM : EIO));
        CHECK(packets.size() == failed - (allocation ? 1 : 0));
        CHECK(allocations == failed && live_buffers == 0);
    }
    puts("  allocation and submission failure at every batch on all three chips (132 cases)");
}
int main(int argc, char **argv) {
    const std::string selected = argc > 1 ? argv[1] : "all";
    int failed = 0, ran = 0;
    for (auto entry : {std::make_pair("batches", batches), std::make_pair("boundaries", boundaries),
                      std::make_pair("unaffected-bytes", unaffected_bytes), std::make_pair("failures", failures)}) {
        if (selected != "all" && selected != entry.first) continue;
        ++ran;
        try { entry.second(); printf("PASS %s\n", entry.first); }
        catch (const std::exception &e) { ++failed; printf("FAIL %s: %s\n", entry.first, e.what()); }
    }
    return !ran ? 2 : failed ? 1 : 0;
}
