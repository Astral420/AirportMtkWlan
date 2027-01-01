// Host DMA mappings, ring indices and doorbells. No device or kernel access.
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#ifndef __packed
#define __packed __attribute__((packed))
#endif
#ifndef __aligned
#define __aligned(bytes) __attribute__((aligned(bytes)))
#endif
#define DPRINTF(...) ((void)0)
#define KASSERT assert
#define MWX_DEV_LOG(...) ((void)0)
#define MWX_LOG(...) ((void)0)
#define DEVNAME(sc) "mwx0"
#define M_DONTWAIT 0
#define nitems(array) (sizeof(array) / sizeof(*(array)))
#define htole16(value) (value)
#define htole32(value) (value)
#define MSEC_TO_NSEC(value) ((value) * 1000000)
#define BUS_DMA_WRITE 1
#define BUS_DMA_NOWAIT 2
#define BUS_DMASYNC_PREWRITE 0
#define BUS_DMASYNC_POSTWRITE 1
#define mtod(m, type) reinterpret_cast<type>((m)->bytes + (m)->offset)
#define MBUF_LIST_INITIALIZER() {}

struct mbuf {
    alignas(4) uint8_t bytes[256] = {};
    size_t offset = 128;
    size_t length = 4;
    uint32_t id = 1;
    int frees = 0;
};
struct dma_map {
    size_t dm_mapsize = 0;
    int dm_nsegs = 0;
    struct { uint32_t ds_addr, ds_len; } dm_segs[1];
};
struct mwx_desc { uint32_t buf0, buf1, info, ctrl; };
struct mbuf_list { mbuf *packet = nullptr; };
struct mwx_queue_data { mbuf *md_mbuf; void *md_txwi; dma_map *md_map; };
struct mwx_queue {
    uint32_t mq_regbase = 0;
    int mq_count = 4, mq_prod = 0, mq_cons = 0, mq_wakeme = 0;
    dma_map *mq_map = nullptr;
    mwx_queue_data *mq_data = nullptr;
    mwx_desc *mq_desc = nullptr;
};
struct OSObject {};
using IOReturn = int;
constexpr IOReturn kIOReturnSuccess = 0;
struct IOWorkLoop {
    using Action = IOReturn (*)(OSObject *, void *, void *, void *, void *);
    IOReturn runAction(Action action, OSObject *target, void *arg, void *arg1 = nullptr,
        void *arg2 = nullptr)
    {
        return action(target, arg, arg1, arg2, nullptr);
    }
};
struct InterruptHandle : OSObject { IOWorkLoop *workloop; };
using pci_intr_handle_t = InterruptHandle *;
static IOWorkLoop loop;
static InterruptHandle interruptHandle;
static pci_intr_handle_t fixtureInterrupt()
{
    interruptHandle.workloop = &loop;
    return &interruptHandle;
}
struct IOLock {};
static void IOLockLock(IOLock *) {}
static void IOLockUnlock(IOLock *) {}
static void OSSynchronizeIO() {}
struct mwx_softc {
    mwx_queue sc_txq, sc_txmcuq, sc_txfwdlq, sc_rxq, sc_rxmcuq, sc_rxfwdlq;
    const mwx_queue *sc_rx_ring = nullptr;
    void *sc_dmat = nullptr;
    IOLock *sc_mcu_lock = nullptr;
    uint32_t sc_mcu_seq = 0;
    uint32_t sc_dma_reset_gen = 0;
    uint32_t sc_fwdl_reset_gen = 0;
    volatile int8_t sc_dma_resetting = 0;
    int8_t sc_sta_added = 0;
    struct { mbuf *mcu_m; uint32_t mcu_cmd, mcu_int; int mcu_error; volatile int mcu_done; uint8_t mcu_state; } sc_mcu_wait[16] = {};
    uint32_t sc_mcu_timeouts = 0;
    pci_intr_handle_t sc_ih = fixtureInterrupt();
    uint32_t sc_dma_rebuilding = 0;
    bool sc_detaching = false;
    // Mirrors the production rebuild admission inputs.
    bool sc_memh = true;
    int sc_syspm_waking = 0;
    bool sc_syspm_wake_fault = false;
};

static void (*mapHook)(), (*cleanupHook)(), (*sleepHook)(), (*fillHook)();
static int generation, timeouts, mapCount, rxDeliveredAt;
static mbuf *rxPacket;
static std::vector<uint32_t> doorbells;
static std::vector<dma_map *> selected;

static void resetFixture()
{
    mapHook = cleanupHook = sleepHook = fillHook = nullptr;
    rxPacket = nullptr;
    rxDeliveredAt = -1;
    timeouts = mapCount = generation = 0;
    doorbells.clear();
    selected.clear();
}

static size_t mbuf_pkthdr_len(mbuf *m) { return m->length; }
static size_t m_leadingspace(mbuf *m) { return m->offset; }
static void m_freem(mbuf *m) { assert(++m->frees == 1); }
static mbuf *m_prepend(mbuf *m, int n, int) { m->offset -= n; m->length += n; return m; }
static mbuf *MCLGETL(void *, int, size_t) { assert(false); return nullptr; }
static void mbuf_setlen(mbuf *, size_t) { assert(false); }
static void mbuf_pkthdr_setlen(mbuf *, size_t) { assert(false); }
static int mbuf_copydata(mbuf *, size_t, size_t, void *) { assert(false); return EINVAL; }
static int m_defrag(mbuf *, int) { assert(false); return EINVAL; }
static int splnet() { return 1; }
static void splx(int) {}
static void IODelay(int) {}
static int bus_dmamap_load_mbuf(void *, dma_map *map, mbuf *m, int)
{
    ++mapCount;
    selected.push_back(map);
    map->dm_mapsize = m->length;
    map->dm_nsegs = 1;
    map->dm_segs[0] = {m->id * 0x1000, uint32_t(m->length)};
    if (mapHook) {
        auto *hook = mapHook;
        mapHook = nullptr;
        hook();
    }
    return 0;
}
static void bus_dmamap_unload(void *, dma_map *map) { map->dm_nsegs = 0; }
static void bus_dmamap_sync(void *, dma_map *, int, size_t, int) {}
static void mwx_dma_tx_cleanup(mwx_softc *, mwx_queue *)
{
    if (cleanupHook)
        cleanupHook();
}
static void mwx_write(mwx_softc *, uint32_t, uint32_t value) { doorbells.push_back(value); }
static uint32_t mwx_read(mwx_softc *, uint32_t) { return 0; }
static bool mwx_dma_rings_allocated(mwx_softc *) { return true; }
static int mwx_dma_disable(mwx_softc *, int) { return 0; }
static int mwx_wfsys_reset(mwx_softc *) { return 0; }
static void mwx_queue_reset(mwx_softc *, mwx_queue *q) { q->mq_prod = q->mq_cons = 0; }
static int mwx_queue_fill(mwx_softc *, mwx_queue *)
{
    if (fillHook) {
        auto *hook = fillHook;
        fillHook = nullptr;
        hook();
    }
    return 0;
}
static void mwx_dma_enable(mwx_softc *) { ++generation; }
static void mwx_txwi_reclaim_all(mwx_softc *) {}
static void mwx_mcu_retire_all(mwx_softc *) {}
static uint64_t fakeNowUs = 1000000;
static uint64_t mwx_now_us() { return fakeNowUs += 1000; }
static void mwx_reset(mwx_softc *) { ++timeouts; }
static void tsleep_nsec(void *, int, const char *, uint64_t)
{
    if (sleepHook) {
        auto *hook = sleepHook;
        sleepHook = nullptr;
        hook();
    }
}
static void mwx_dma_rx_dequeue(mwx_softc *, mwx_queue *, mbuf_list *list, int, bool *)
{
    list->packet = rxPacket;
    rxPacket = nullptr;
}
static bool ml_empty(mbuf_list *list) { return !list->packet; }
static void mwx_dma_rx_process(mwx_softc *, mbuf_list *list)
{
    assert(list->packet);
    m_freem(list->packet);
    rxDeliveredAt = generation;
}

// PRODUCTION BODIES

struct mock_ring {
    mwx_softc sc{};
    dma_map descriptors{}, maps[4]{};
    mwx_queue_data entries[4]{};
    mwx_desc ring[4]{};

    mock_ring()
    {
        resetFixture();
        sc.sc_txmcuq.mq_map = &descriptors;
        sc.sc_txmcuq.mq_data = entries;
        sc.sc_txmcuq.mq_desc = ring;
        for (int i = 0; i < 4; ++i)
            entries[i].md_map = &maps[i];
    }
};

static mock_ring *active;
static mbuf *other, *newReply;

static bool twoProducers()
{
    mock_ring fixture;
    active = &fixture;
    mbuf a, b;
    b.id = 2;
    other = &b;
    mapHook = [] {
        assert(mwx_dma_tx_enqueue(&active->sc, &active->sc.sc_txmcuq, other) == 0);
    };
    assert(mwx_dma_tx_enqueue(&fixture.sc, &fixture.sc.sc_txmcuq, &a) == 0);
    assert(mapCount == 2 && doorbells.size() == 2);
    // Both callers report success. The queue keeps only A, mapped to B's address.
    return selected[0] == selected[1] && doorbells[0] == doorbells[1] &&
        fixture.entries[0].md_mbuf == &a && fixture.ring[0].buf0 == b.id * 0x1000;
}

static bool retryAcrossReset()
{
    mock_ring fixture;
    active = &fixture;
    fixture.sc.sc_txmcuq.mq_prod = 3;
    cleanupHook = [] { assert(mwx_dma_reset(&active->sc, 0) == 0); };
    mbuf request;
    int seq = 0;
    const auto command = MCU_UNI_CMD_STA_REC_UPDATE;
    const int result = mwx_mcu_send_mbuf(&fixture.sc, command, &request, &seq);
    assert(generation == 1);
    return result == 0 && seq == 1 && mapCount == 2 && doorbells.size() == 1 &&
        fixture.entries[0].md_mbuf == &request && request.frees == 0;
}

static bool oldWaiterConsumesNewResult()
{
    mock_ring fixture;
    active = &fixture;
    mbuf previous, replacement, reply;
    const auto command = MCU_UNI_CMD_STA_REC_UPDATE;
    int oldSeq = 0;
    assert(mwx_mcu_send_mbuf(&fixture.sc, command, &previous, &oldSeq) == 0);
    assert(oldSeq == 1);
    other = &replacement;
    newReply = &reply;
    static bool slotReused = false;
    slotReused = false;
    sleepHook = [] {
        assert(mwx_dma_reset(&active->sc, 1) == 0);
        for (int i = 0; i < 14; ++i)
            (void)mwx_mcu_next_seq(&active->sc);
        int newSeq = 0;
        assert(mwx_mcu_send_mbuf(&active->sc, MCU_UNI_CMD_STA_REC_UPDATE, other, &newSeq) == 0);
        if (newSeq == 1) {
            slotReused = true;
            active->sc.sc_mcu_wait[newSeq].mcu_m = newReply;
            active->sc.sc_mcu_wait[newSeq].mcu_int = 7;
            active->sc.sc_mcu_wait[newSeq].mcu_done = 1;
        }
    };
    uint32_t status = 0;
    const int rv = mwx_mcu_wait_resp_int(&fixture.sc, command, oldSeq, &status, true, 0);
    return slotReused && rv == 0 &&
        status == 7 && generation == 1 && timeouts == 0 && reply.frees == 1;
}

static bool localRxBatchCrossesReset()
{
    mock_ring fixture;
    mbuf event;
    active = &fixture;
    rxPacket = &event;
    fillHook = [] { assert(mwx_dma_reset(&active->sc, 1) == 0); };
    assert(!mwx_dma_rx_done(&fixture.sc, &fixture.sc.sc_rxfwdlq));
    assert(event.frees == 1 && generation == 1);
    return rxDeliveredAt == generation;
}

int main(int argc, char **argv)
{
    {
        mock_ring fixture;
        mbuf a, b;
        assert(mwx_dma_tx_enqueue(&fixture.sc, &fixture.sc.sc_txmcuq, &a) == 0);
        assert(mwx_dma_tx_enqueue(&fixture.sc, &fixture.sc.sc_txmcuq, &b) == 0);
        assert(selected[0] != selected[1] && doorbells[0] == 1 && doorbells[1] == 2);
        puts("CONTROL sequential producers reach different DMA entries");
    }
    const bool expectGaps = argc == 2 && strcmp(argv[1], "--expect-current-gaps") == 0;
    // Upstream 57eb78f fixed retryAcrossReset (sc_dma_reset_gen) and
    // oldWaiterConsumesNewResult (mcu_state slot ownership); direct
    // mwx_dma_tx_enqueue without sc_mcu_lock and localRxBatchCrossesReset
    // remain tracked known gaps.
    const struct { const char *name; bool observed; bool knownGap; } results[] = {
        {"two producers selected the same DMA map and rang the same doorbell", twoProducers(), true},
        {"a busy request retried successfully across a DMA reset", retryAcrossReset(), false},
        {"a pre-reset waiter accepted a post-reset slot's result", oldWaiterConsumesNewResult(), false},
        {"an RX batch detached before reset was dispatched after reset", localRxBatchCrossesReset(), true},
    };
    bool ok = true;
    for (const auto &item : results) {
        printf("%s %s\n", item.observed ? "KNOWN GAP" : "PASS prevented:", item.name);
        ok &= item.observed == (expectGaps && item.knownGap);
    }
    return ok ? 0 : 1;
}
