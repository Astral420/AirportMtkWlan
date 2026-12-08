// The queue runner and HAL detach are extracted from the driver. IRQ delivery
// and resource reclamation are modeled. A release is recorded without freeing
// objects that a blocked callback could still be using.
#include <cstdint>
#include <vector>

#define MWX_LOG(...) ((void)0)
#define IFF_RUNNING 1
#define MT_WFDMA0_HOST_INT_ENA 0

enum class Context { OutsideGate, GatedManagement, InterruptThread };
enum class Queue { Private, System, None };
enum class Release { NetworkStop, Irq, Queue, Txwi, Dma, Bar, Hal };

struct PendingWork {
    std::mutex lock;
    std::condition_variable cv;
    bool entered = false, proceed = false;

    static void run(void *arg)
    {
        auto &work = *static_cast<PendingWork *>(arg);
        std::unique_lock<std::mutex> lock(work.lock);
        work.entered = true;
        work.cv.notify_all();
        work.cv.wait(lock, [&] { return work.proceed; });
    }

    void waitForEntry()
    {
        std::unique_lock<std::mutex> guard(lock);
        assert(cv.wait_for(guard, std::chrono::seconds(3), [&] { return entered; }));
    }

    void finish(taskq *queue)
    {
        {
            std::lock_guard<std::mutex> guard(lock);
            proceed = true;
            cv.notify_all();
        }
        std::unique_lock<std::mutex> guard(queue->call->m);
        assert(queue->call->cv.wait_for(guard, std::chrono::seconds(3), [&] {
            return !queue->call->running;
        }));
    }
};

static bool active(taskq *queue)
{
    if (!queue)
        return false;
    IORecursiveLockLock(queue->lock);
    bool running = queue->inflight != 0;
    IORecursiveLockUnlock(queue->lock);
    return running;
}

struct Shutdown {
    Context context;
    PendingWork *work = nullptr;
    taskq *queue = nullptr;
    unsigned polls = 0, irqReadyAt = 1, irqDeliveries = 0;
    bool pmActive = false, irqRegistered = true, modelGateSleep = false;
    task lateWork{};
    bool checkSiblingAdmission = false, acceptedLateWork = false;
    std::vector<Release> releases;
    std::vector<Release> earlyReleases;

    void mark(Release event)
    {
        releases.push_back(event);
        if (active(queue) || pmActive)
            earlyReleases.push_back(event);
    }
};
static Shutdown *shutdown;

void IOSleep(unsigned ms)
{
    assert(ms == 1);
    auto &state = *shutdown;
    ++state.polls;
    if (state.polls == 1 && state.checkSiblingAdmission) {
        state.acceptedLateWork = task_add(systq, &state.lateWork);
        if (state.acceptedLateWork) {
            std::unique_lock<std::mutex> guard(systq->call->m);
            assert(systq->call->cv.wait_for(guard, std::chrono::seconds(3), [&] {
                return !systq->call->running && !systq->call->pending;
            }));
        }
    }
    const bool gateOpen = state.context == Context::OutsideGate || state.modelGateSleep;
    const bool eventThreadAvailable = state.context != Context::InterruptThread;
    if (state.irqRegistered && gateOpen && eventThreadAvailable && state.work &&
        state.polls == state.irqReadyAt) {
        ++state.irqDeliveries;
        state.work->finish(state.queue);
    }
}

struct IOPCIDevice {};
struct ifnet { int if_flags = IFF_RUNNING; };
struct Soft {
    struct { ifnet ic_if; } sc_ic;
    bool sc_detaching = false, sc_net_attached = true;
    void *sc_reset_to = nullptr, *sc_dma_to = nullptr, *sc_intr_to = nullptr, *sc_amsdu_to = nullptr;
    void *sc_ih = this;
    taskq *sc_nswq = nullptr;
    task sc_fullreset_task{}, sc_syspm_task{};
    int sc_memh = 1, sc_st = 0, sc_mems = 0;
};
struct PCI { int pa_pc = 0; };

void timeout_del(void **) {}
void timeout_free(void **) {}
void mwx_stop(ifnet *) { shutdown->mark(Release::NetworkStop); }
void mwx_amsdu_purge(Soft *sc) { assert(sc->sc_detaching && !sc->sc_ih); }
void pci_intr_disestablish(int, void *)
{
    shutdown->mark(Release::Irq);
    shutdown->irqRegistered = false;
}
void mwx_intr_arm(Soft *, uint32_t mask) { assert(mask == 0); }
void mwx_dma_disable(Soft *, int) {}
void ieee80211_ifdetach(ifnet *) {}
void observeQueueRelease(taskq *) { shutdown->mark(Release::Queue); }
void mwx_txwi_free(Soft *) { shutdown->mark(Release::Txwi); }
void mwx_dma_free(Soft *) { shutdown->mark(Release::Dma); }
void bus_space_unmap(int, int, int) { shutdown->mark(Release::Bar); }

class MtkMwx {
public:
    Soft *com;
    PCI *pci;
    bool taskQueueOwned = true;

    void releaseAll()
    {
        shutdown->mark(Release::Hal);
        com = nullptr;
        pci = nullptr;
    }
    bool drainFrontendCalls() { return true; }
    void detach(IOPCIDevice *);
};

// PRODUCTION DETACH

struct Case {
    const char *name;
    Context context;
    Queue worker;
    unsigned irqReadyAt;
    bool modelGateSleep;
    bool pmActive;
    bool baselineDrains;
    bool checkSiblingAdmission = false;
};

static bool check(const Case &test, bool expectCurrentGaps)
{
    assert(taskq_init());
    auto *local = taskq_create("detach-test", 1, 0, 0);
    assert(local);
    Shutdown state{test.context};
    state.irqReadyAt = test.irqReadyAt;
    state.modelGateSleep = test.modelGateSleep;
    state.pmActive = test.pmActive;
    state.checkSiblingAdmission = test.checkSiblingAdmission;
    task_set(&state.lateWork, [](void *) {}, nullptr, "late system queue submission");
    shutdown = &state;

    PendingWork waitForIrq;
    task callback{};
    if (test.worker != Queue::None) {
        state.work = &waitForIrq;
        state.queue = test.worker == Queue::Private ? local : systq;
        task_set(&callback, PendingWork::run, &waitForIrq, "host callback waiting for IRQ");
        assert(task_add(state.queue, &callback));
        waitForIrq.waitForEntry();
    }
    Soft sc;
    sc.sc_nswq = local;
    PCI pci;
    MtkMwx hal{&sc, &pci};
    hal.detach(nullptr);

    assert(!hal.com && !hal.pci && !hal.taskQueueOwned);
    assert((state.releases == std::vector<Release>{Release::NetworkStop, Release::Irq, Release::Queue,
        Release::Queue, Release::Txwi, Release::Dma, Release::Bar, Release::Hal}));
    const bool activeAtReturn = active(state.queue) || state.pmActive;
    const bool drained = state.earlyReleases.empty() && !activeAtReturn && !state.acceptedLateWork;
    const bool expectDrain = !expectCurrentGaps || test.baselineDrains;
    bool expectedGap = false;
    if (!expectDrain && test.checkSiblingAdmission)
        expectedGap = state.acceptedLateWork && !activeAtReturn && state.earlyReleases.empty();
    else if (!expectDrain && test.pmActive)
        expectedGap = activeAtReturn && state.polls == 0 && !state.earlyReleases.empty();
    else if (!expectDrain)
        expectedGap = activeAtReturn && state.polls == 5000 && state.irqDeliveries == 0 &&
            !state.earlyReleases.empty();
    const bool resultMatches = expectDrain ? drained : expectedGap;
    const char *status = resultMatches ? (expectDrain ? "PASS" : "XFAIL") : "FAIL";
    printf("%s %s (IRQ deliveries=%u, waits=%u, early release steps=%zu, "
        "owner active at return=%d, late admission=%d)\n", status, test.name, state.irqDeliveries,
        state.polls, state.earlyReleases.size(), activeAtReturn, state.acceptedLateWork);
    if (state.work && active(state.queue))
        state.work->finish(state.queue);
    taskq_destroy(local);
    taskq_destroy(systq);
    return resultMatches;
}

int main(int argc, char **argv)
{
    const bool expectCurrentGaps = argc == 2 && strcmp(argv[1], "--expect-current-gaps") == 0;
    const Case cases[] = {
        {"ordinary shutdown drains private work after IRQ", Context::OutsideGate, Queue::Private,
            1, false, false, true},
        {"ordinary shutdown drains system work after IRQ", Context::OutsideGate, Queue::System,
            1, false, false, true},
        {"gated management shutdown leaves an IRQ pending", Context::GatedManagement, Queue::Private,
            1, false, false, false},
        {"control: modeled gate-releasing sleep lets the IRQ run", Context::GatedManagement, Queue::System,
            1, true, false, true},
        {"IRQ-thread shutdown stalls IRQ delivery even with the gate open", Context::InterruptThread,
            Queue::Private, 1, true, false, false},
        {"private callback is active past the drain deadline", Context::OutsideGate, Queue::Private,
            5001, false, false, false},
        {"system callback is active past the drain deadline", Context::OutsideGate, Queue::System,
            5001, false, false, false},
        {"both queues are idle while an independent PM callback is active", Context::OutsideGate,
            Queue::None, 1, false, true, false},
        {"system queue accepts work while private queue drains", Context::OutsideGate,
            Queue::Private, 1, false, false, false, true},
    };
    bool success = true;
    for (const auto &test : cases)
        success &= check(test, expectCurrentGaps);
    return success ? 0 : 1;
}
