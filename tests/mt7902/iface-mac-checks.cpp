static const uint8_t oldMac[6] = {2, 0, 0, 0, 0, 1};
static const uint8_t newMac[6] = {2, 0, 0, 0, 0, 2};
static const uint8_t thirdMac[6] = {2, 0, 0, 0, 0, 3};
static ieee80211_node bss;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return false; } } while (0)
static bool eq(const void *a, const void *b) { return memcmp(a, b, 6) == 0; }
static void prepare(mwx_softc &sc, MtkMwx &hal, int flags, const uint8_t *mac)
{
    resetRecorded();
    sc = mwx_softc{};
    sc.sc_ic.ic_if.if_softc = &sc;
    sc.sc_ic.ic_if.if_snd.queue = &sc.sc_ic.ic_if.if_snd.storage;
    sc.sc_ic.ic_mgtq.queue = &sc.sc_ic.ic_mgtq.storage;
    sc.sc_ic.ic_if.if_start = mwx_start;
    room = 128; txResult = doorbells = 0; bss.refs = 0;
    sc.sc_newstate = host_newstate;
    sc.sc_ic.ic_if.if_flags = flags;
    sc.sc_ic.ic_state = IEEE80211_S_RUN;
    sc.sc_sta_added = 1;
    sc.sc_ic.ic_opmode = IEEE80211_M_STA;
    sc.sc_ic.ic_bss = &bss;
    memcpy(sc.sc_ic.ic_myaddr, mac, 6);
    memcpy(sc.sc_ic.ic_ac.ac_enaddr, mac, 6);
    hal.com = &sc;
    g_sc = &sc;
}
static bool useRealHal = false;
IOReturn MtkMwx::enable(IONetworkInterface *net) { if (useRealHal) return enableReal(net); ++halEnables; return halEnableError; }
IOReturn MtkMwx::disable(IONetworkInterface *net) { if (useRealHal) return disableReal(net); ++halDisables; return halDisableError; }

static bool reservationAndRecovery()
{
    mwx_softc sc; MtkMwx hal;
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    uint32_t token = 0, other = 0;
    uint8_t previous[6]; bool running, replay;
    const uint8_t invalid[6] = {1, 0, 0, 0, 0, 0};
    CHECK(hal.reserveMacChange(invalid, 6, &token) == kIOReturnBadArgument);
    // Replay-first owns the publication and excludes a competing change.
    CHECK(hal.reserveMacChange(oldMac, 6, &token, previous, &running, &replay) == 0);
    CHECK(token && running && replay && eq(previous, oldMac));
    CHECK(hal.reserveMacChange(newMac, 6, &other) == kIOReturnBusy);
    CHECK(hal.finishMacChange(token, true) == 0);
    // Change-first excludes both the old replay and another changed address.
    CHECK(hal.reserveMacChange(newMac, 6, &token, previous, &running, &replay) == 0);
    CHECK(!replay && eq(previous, oldMac));
    CHECK(hal.reserveMacChange(oldMac, 6, &other) == kIOReturnBusy);
    CHECK(hal.reserveMacChange(thirdMac, 6, &other) == kIOReturnBusy);
    CHECK(hal.finishMacChange(token + 1, false) == kIOReturnNotReady);
    mwx_reset(&sc);
    CHECK(sc.sc_reset_deferred == 1 && !sc.sc_resetting && resetTasks == 0);
    CHECK(!mwx_request_fullreset(&sc, "SER", MWX_FULLRESET_SER));
    CHECK(sc.sc_reset_deferred == 2 && fullresetTasks == 0);
    CHECK(hal.finishMacChange(token, false) == 0);
    CHECK(sc.sc_resetting && fullresetTasks == 1 && sc.sc_fullreset_last_reason == MWX_FULLRESET_SER);
    // Submission rejection retains the one-shot request and has no phantom owner.
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    rejectTask = true;
    CHECK(!mwx_request_fullreset(&sc, "SER", MWX_FULLRESET_SER));
    CHECK(!sc.sc_resetting && sc.sc_reset_deferred == 2);
    rejectTask = false;
    mwx_reset(&sc);
    CHECK(sc.sc_resetting && sc.sc_reset_deferred == 0);
    // A PM reservation retains recovery until its actual collection releases it.
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    sc.sc_syspm_request = MWX_SYSPM_REQUEST_WAITING;
    CHECK(!mwx_request_fullreset(&sc, "SER", MWX_FULLRESET_SER));
    CHECK(sc.sc_reset_deferred == 2 && !sc.sc_resetting);
    sc.sc_syspm_request = MWX_SYSPM_REQUEST_DONE;
    CHECK(workloop.runAction(mwx_syspm_collect_gated, &interruptHandle, &sc) == 0);
    CHECK(sc.sc_syspm_request == MWX_SYSPM_REQUEST_IDLE && sc.sc_resetting && fullresetTasks == 1);
    // Cooldown preserves an acknowledged one-shot request and its strongest reason.
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    sc.sc_fullreset_last_at_us = nowUs;
    CHECK(!mwx_request_fullreset(&sc, "SER", MWX_FULLRESET_SER));
    CHECK(sc.sc_reset_deferred == 2 && !sc.sc_resetting);
    nowUs += 30000000;
    mwx_reset(&sc);
    CHECK(sc.sc_resetting && fullresetTasks == 1 && sc.sc_fullreset_last_reason == MWX_FULLRESET_SER);
    return true;
}

static bool safeStopAndProgress()
{
    mwx_softc sc; MtkMwx hal;
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    mwx_stop_ctx ctx{};
    sc.sc_ih = nullptr;
    CHECK(mwx_stop_begin(&sc, &ctx, 0) == kIOReturnNotAttached);
    pci_intr_handle missing;
    sc.sc_ih = &missing;
    CHECK(mwx_stop_begin(&sc, &ctx, 0) == kIOReturnNotAttached);
    sc.sc_ih = &interruptHandle;
    workloop.outerGate = true;
    CHECK(mwx_stop_begin(&sc, &ctx, 0) == kIOReturnNotReady);
    workloop.outerGate = false;
    uint32_t token;
    CHECK(hal.reserveMacChange(newMac, 6, &token) == 0);
    sc.sc_intr_pending = 0x45;
    waitProbe = [] { assert(!workloop.inGate()); assert(g_sc->sc_intr_pending == 0x45); assert(g_sc->sc_output_blocked); };
    CHECK(hal.stopInterfaceOwned(token) == 0);
    CHECK(stopFinishes == 1 && sc.sc_intr_pending == 0x45 && eq(lastMgmt, oldMac));
    CHECK(hal.stopInterfaceOwned(token) == 0 && stopFinishes == 1);
    waitProbe = nullptr;
    CHECK(hal.startInterfaceOwned(token) == 0);
    CHECK(hal.finishMacChange(token, true) == 0);
    CHECK(eq(sc.sc_ic.ic_myaddr, newMac) && !sc.sc_output_blocked);
    return true;
}

static bool airportTransactions()
{
    for (int mode = 0; mode < 10; ++mode) {
        mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
        AirportItlwm app;
        prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
        app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
        if (mode == 1) sc.sc_fw_loaded = false; // real cold preinit
        if (mode == 2) warmFailOnce = 1;       // real warm failure + reload
        if (mode == 3) initFailures = 2;       // real late init failure (persists across warm_fail reload), rollback init
        if (mode == 4) bsdFailAt = 1;          // OS publication rejected before mutation
        if (mode == 5) { bsdPublishError = EIO; } // OS rollback also rejected
        if (mode == 6) { sc.sc_fw_loaded = false; hardwareFailAt = 1; }
        if (mode == 7) net.failPropertyAt = 1;
        if (mode == 8) net.failProperty = true;
        if (mode == 9) acFailAt = 1;
        auto status = app.setHardwareAddress(newMac, 6);
        if (mode <= 2) {
            CHECK(status == 0 && eq(sc.sc_ic.ic_myaddr, newMac));
            CHECK(eq(net.bsd.ac_enaddr, newMac) && eq(sc.sc_ic.ic_ac.ac_enaddr, newMac));
            CHECK(eq(lastMgmt, oldMac) && stopFinishes == 1 && !sc.sc_mac_repair);
            if (mode) CHECK(hardwareCalls == 1);
        } else {
            CHECK(status != 0 && eq(sc.sc_ic.ic_myaddr, oldMac) && !sc.sc_iface_changing);
            CHECK(!sc.sc_ic.ic_wcl_mac_reconfig);
            if (mode == 5 || mode == 8) {
                CHECK(sc.sc_mac_repair && sc.sc_output_blocked);
                CHECK(!(sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)));
                bsdPublishError = 0;
                net.failProperty = false;
                CHECK(app.setHardwareAddress(oldMac, 6) == 0);
                CHECK(!sc.sc_mac_repair && eq(net.bsd.ac_enaddr, oldMac));
            } else CHECK(eq(net.bsd.ac_enaddr, oldMac) && (sc.sc_ic.ic_if.if_flags & IFF_RUNNING));
        }
        // Successful replay leaves firmware and task counts unchanged.
        int starts = inits, stops = stopFinishes;
        const auto identity = sc.sc_ic.ic_myaddr;
        CHECK(app.setHardwareAddress(identity, 6) == 0);
        CHECK(inits == starts && stopFinishes == stops && !sc.sc_iface_changing);
    }
    return true;
}
static bool simpleTransactions()
{
    for (int failures : {0, 1, 2}) {
        mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
        SimpleMtkWlan app;
        prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
        app.fHalService = &hal; app.fNetIf = &net; app.watchdogTimer = &dog;
        IOEthernetAddress address; memcpy(address.bytes, newMac, 6);
        initFailures = failures * 2;
        auto status = app.setHardwareAddress(&address);
        CHECK((status == 0) == (failures == 0));
        CHECK(eq(sc.sc_ic.ic_myaddr, failures ? oldMac : newMac));
        CHECK(!sc.sc_iface_changing);
        if (failures == 2) CHECK(!(sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)));
        memcpy(address.bytes, thirdMac, 6);
        CHECK(app.setHardwareAddress(&address) == 0 && eq(sc.sc_ic.ic_myaddr, thirdMac));
    }
    return true;
}
static IOReturn hostInterrupt(OSObject *, void *arg, void *, void *, void *) {
    assert(workloop.inGate());
    mwx_intr_timeout(arg);
    return 0;
}
static bool deferredIrqAcrossStop()
{
    for (auto cause : {MT_INT_RX_DONE_WM, MT_INT_RX_DONE_WM2}) {
        mwx_softc sc; MtkMwx hal;
        prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
        rxDrains = txCompletions = continuations = 0;
        sc.sc_intr_to = 1;
        irqHost = cause;
        rxMore = 4;
        workloop.runAction(hostInterrupt, &interruptHandle, &sc);
        CHECK(irqHost == 0 && sc.sc_intr_pending == unsigned(cause) && rxDrains == 4 && continuations);
        // Hardware was ACKed. The worker has only the software continuation.
        waitProbe = [] {
            assert(!workloop.inGate() && g_sc->sc_output_blocked);
            if (g_sc->sc_intr_pending) {
                workloop.runAction(hostInterrupt, &interruptHandle, g_sc);
                assert(g_sc->sc_intr_pending == 0 && rxDrains == 5);
                irqHost = MT_INT_TX_DONE_ALL;
                workloop.runAction(hostInterrupt, &interruptHandle, g_sc);
                assert(txCompletions == 1);
            }
        };
        uint32_t token;
        CHECK(hal.reserveMacChange(newMac, 6, &token) == 0);
        CHECK(hal.stopInterfaceOwned(token) == 0);
        CHECK(rxDrains == 5 && txCompletions == 1 && !sc.sc_intr_pending);
        CHECK(lastDrained == (cause == MT_INT_RX_DONE_WM ? &sc.sc_rxfwdlq : &sc.sc_rxmcuq));
        waitProbe = nullptr;
        sc.sc_intr_pending = cause;
        mwx_intr_arm(&sc, 0);
        CHECK(sc.sc_intr_pending == 0 && irqEnabled == 0);
        CHECK(hal.finishMacChange(token, false) == 0);
    }
    return true;
}
static bool realOutputAndManagement()
{
    mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    AirportItlwm airport; airport.fHalService = &hal;
    SimpleMtkWlan simple; simple.fHalService = &hal;
    // Both real frontend dequeue paths stay closed even while net80211 is RUN.
    sc.sc_output_blocked = true;
    CHECK(AirportItlwm::outputStartGated(&airport, &net, nullptr, nullptr, nullptr) == kIOReturnNoResources);
    CHECK(SimpleMtkWlan::outputStartGated(&simple, &net, nullptr, nullptr, nullptr) == kIOReturnNoResources);
    CHECK(net.dequeues == 0);
    CHECK(AirportItlwm::outputPacketGated(&airport, new mbuf, nullptr, nullptr, nullptr) == kIOReturnOutputDropped);
    CHECK(SimpleMtkWlan::outputPacketGated(&simple, new mbuf, nullptr, nullptr, nullptr) == kIOReturnOutputDropped);
    CHECK(ifq_empty(&sc.sc_ic.ic_if.if_snd));
    sc.sc_output_blocked = false;
    CHECK(AirportItlwm::outputStartGated(&airport, &net, nullptr, nullptr, nullptr) == 0 && net.dequeues == 1);
    CHECK(SimpleMtkWlan::outputStartGated(&simple, &net, nullptr, nullptr, nullptr) == 0 && net.dequeues == 2);
    for (int mode = 0; mode < 4; ++mode) {
        prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
        room = mode == 1 ? 0 : 8;
        sc.sc_ic.ic_if.if_snd.oactive = true;
        auto data = new mbuf; data->node = &bss;
        sc.sc_ic.ic_if.if_snd.queue->packets.push_back(data);
        if (mode == 2) for (int i = 0; i < 65; ++i) {
            auto m = new mbuf; m->node = &bss; ++bss.refs;
            sc.sc_ic.ic_mgtq.queue->packets.push_back(m);
        }
        if (mode == 3) txResult = EIO;
        mwx_stop_ctx ctx{};
        CHECK(mwx_stop_begin(&sc, &ctx, 0) == 0);
        CHECK(ifq_len(&sc.sc_ic.ic_if.if_snd) == 1 );
        CHECK(sc.sc_output_blocked && !(sc.sc_ic.ic_if.if_flags & IFF_RUNNING));
        if (mode == 0) CHECK(mgmtSends == 1 && !ctx.tx_rv && doorbells == 1 && eq(lastMgmt, oldMac));
        if (mode == 1) CHECK(ctx.tx_full && ctx.tx_rv == ENOSPC && mgmtSends == 0);
        if (mode == 2) CHECK(ctx.tx_rv == EBUSY && !mq_empty(&sc.sc_ic.ic_mgtq));
        if (mode == 3) CHECK(ctx.tx_rv == EIO && sc.sc_ic.ic_if.if_oerrors == 1);
        delete ifq_dequeue(&sc.sc_ic.ic_if.if_snd);
        while (auto m = mq_dequeue(&sc.sc_ic.ic_mgtq)) { --m->node->refs; delete m; }
        CHECK(!bss.refs);
    }
    return true;
}
static bool frontendStatus()
{
    mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
    prepare(sc, hal, 0, oldMac);
    AirportItlwm app; app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog; app.power_state = 1;
    halEnableError = kIOReturnNotReady;
    CHECK(app.enable(nullptr) == kIOReturnNotReady && dog.enables == 0 && baseDisables == 1);
    halEnableError = 0;
    CHECK(app.enable(nullptr) == 0 && dog.enables == 1);
    halDisableError = kIOReturnNotReady;
    CHECK(app.disableAdapter(nullptr) == kIOReturnNotReady && dog.cancels == 0);
    CHECK(app.disable(nullptr) == 0 && linkStatusCalls == 1); // historical link-only
    dog = WatchdogTimer{};
    SimpleMtkWlan simple; simple.fHalService = &hal; simple.fNetIf = &net; simple.watchdogTimer = &dog;
    int disables = baseDisables;
    CHECK(simple.disable(nullptr) == kIOReturnNotReady && !dog.cancels && baseDisables == disables);
    halDisableError = 0;
    CHECK(simple.disable(nullptr) == 0 && dog.cancels == 1);
    return true;
}
static IOReturn gatedInvoke(std::function<IOReturn()> fn)
{
    return workloop.runAction([](OSObject *, void *arg, void *, void *, void *) -> IOReturn {
        auto result = (*(std::function<IOReturn()> *)arg)();
        assert(workloop.inGate()); // caller reacquires its original gate on return
        return result;
    }, nullptr, &fn);
}
static bool realGatedCallbacks()
{
    mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    SimpleMtkWlan simple; simple.fHalService = &hal; simple.fNetIf = &net; simple.watchdogTimer = &dog;
    AirportItlwm airport; airport.fHalService = &hal; airport.fNetIf = airport.bsdInterface = &net; airport.watchdogTimer = &dog; airport.power_state = 1;
    useRealHal = true;
    auto caller = std::this_thread::get_id();
    std::atomic<unsigned> irqServices{0};
    static std::thread::id callerId;
    static std::atomic<unsigned> *irqCount;
    callerId = caller; irqCount = &irqServices;
    waitProbe = [] {
        assert(!workloop.inGate() && std::this_thread::get_id() != callerId);
        auto worker = std::this_thread::get_id();
        std::thread irq([worker] {
            assert(std::this_thread::get_id() != worker && std::this_thread::get_id() != callerId);
            workloop.eventThread = true;
            workloop.runAction([](OSObject *, void *, void *, void *, void *) -> IOReturn {
                irqHost = MT_INT_TX_DONE_ALL | MT_INT_RX_DONE_WM2;
                irqEnabled = 0xff;
                mwx_intr(g_sc);
                ++*irqCount;
                return 0;
            }, nullptr, nullptr);
        });
        irq.join();
    };
    CHECK(gatedInvoke([&] { return simple.disable(&net); }) == 0);
    CHECK(sc.sc_ic.ic_if.if_flags == 0 && irqServices > 0 && stopFinishes == 1);
    CHECK(gatedInvoke([&] { return simple.enable(&net); }) == 0);
    CHECK(sc.sc_ic.ic_if.if_flags & IFF_RUNNING);
    int starts = inits, stops = stopFinishes;
    CHECK(gatedInvoke([&] { return airport.setHardwareAddress(oldMac, 6); }) == 0);
    CHECK(inits == starts && stopFinishes == stops);
    CHECK(gatedInvoke([&] { return airport.setHardwareAddress(newMac, 6); }) == 0);
    CHECK(eq(sc.sc_ic.ic_myaddr, newMac));
    bsdFailAt = bsdPublishes + 1;
    CHECK(gatedInvoke([&] { return airport.setHardwareAddress(thirdMac, 6); }) != 0);
    CHECK(eq(sc.sc_ic.ic_myaddr, newMac) && (sc.sc_ic.ic_if.if_flags & IFF_RUNNING));
    waitProbe = nullptr;
    int base = baseEnables, before = inits;
    workloop.eventThread = true;
    CHECK(gatedInvoke([&] { return simple.enable(&net); }) == kIOReturnNotReady);
    CHECK(gatedInvoke([&] { return airport.setHardwareAddress(thirdMac, 6); }) == kIOReturnNotReady);
    workloop.eventThread = false;
    CHECK(baseEnables == base && inits == before && !sc.sc_iface_changing);
    rejectSyncTask = true;
    CHECK(gatedInvoke([&] { return airport.setHardwareAddress(thirdMac, 6); }) == kIOReturnNotAttached);
    CHECK(!sc.sc_iface_changing && !sc.sc_sync_work && (sc.sc_ic.ic_if.if_flags & IFF_RUNNING));
    rejectSyncTask = false;
    useRealHal = false;
    puts("PASS real gated callbacks: distinct caller/worker/IRQ threads, continued IRQ service, replay, rollback, event rejection and submission failure");
    return true;
}
static std::mutex blockedMutex;
static std::condition_variable blockedCv;
static bool blockEntered, unblockWorker;
static bool timeoutAndDrain()
{
    mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    AirportItlwm app; app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
    memcpy(net.bsd.ac_enaddr, oldMac, 6);
    blockEntered = unblockWorker = false;
    waitProbe = [] {
        std::unique_lock<std::mutex> lock(blockedMutex);
        blockEntered = true; blockedCv.notify_all();
        blockedCv.wait(lock, [] { return unblockWorker; });
    };
    deadlineMilliseconds = 30;
    CHECK(gatedInvoke([&] { return app.setHardwareAddress(newMac, 6); }) == kIOReturnTimeout);
    CHECK(blockEntered && sc.sc_sync_work && sc.sc_iface_changing && !sc.sc_frontend_calls);
    std::atomic<bool> drained{false};
    std::thread detach([&] { assert(hal.drainFrontendCalls()); drained = true; });
    while (!gatedInvoke([&] { return sc.sc_frontend_closing ? 1 : 0; })) std::this_thread::yield();
    CHECK(!drained && hal.beginFrontendCall() == kIOReturnNotAttached);
    { std::lock_guard<std::mutex> lock(blockedMutex); unblockWorker = true; blockedCv.notify_all(); }
    detach.join();
    while (hal.refs.load() != 1) std::this_thread::yield();
    CHECK(drained && !sc.sc_sync_work && !sc.sc_iface_changing && !sc.sc_frontend_calls);
    CHECK(sc.sc_mac_repair && sc.sc_output_blocked && !(sc.sc_ic.ic_if.if_flags & IFF_RUNNING));
    CHECK(eq(sc.sc_ic.ic_myaddr, oldMac) && eq(net.bsd.ac_enaddr, oldMac));
    waitProbe = nullptr; deadlineMilliseconds = 6000;
    puts("PASS timeout/late worker: no stale publication; active detach drains; reference/token balanced and stopped repair debt retained");
    return true;
}
static bool queuedDrain()
{
    mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    SimpleMtkWlan app; app.fHalService = &hal; app.fNetIf = &net; app.watchdogTimer = &dog;
    IOEthernetAddress address; memcpy(address.bytes, newMac, 6);
    holdSyncTask = true;
    IOReturn result = -1;
    std::thread caller([&] { result = gatedInvoke([&] { return app.setHardwareAddress(&address); }); });
    while (!gatedInvoke([&] { return sc.sc_sync_work ? 1 : 0; })) std::this_thread::yield();
    std::atomic<bool> drained{false};
    std::thread detach([&] { assert(hal.drainFrontendCalls()); drained = true; });
    while (!gatedInvoke([&] { return sc.sc_frontend_closing ? 1 : 0; })) std::this_thread::yield();
    CHECK(!drained && stopFinishes == 0 && sc.sc_frontend_calls == 1);
    auto pending = queuedSyncTask;
    holdSyncTask = false;
    std::thread worker(pending); worker.join();
    caller.join(); detach.join();
    while (hal.refs.load() != 1) std::this_thread::yield();
    CHECK(result == 0 && drained && !sc.sc_sync_work && !sc.sc_iface_changing && !sc.sc_frontend_calls);
    puts("PASS queued detach: closes admission, waits through queued work and caller publication, balanced references");
    return true;
}
template<class Frontend>
static bool runFrontendStopTransfer(bool separateProvider, bool held)
{
    mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog; IOPCIDevice provider;
    IOWorkLoop providerLoop;
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    Frontend app; app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
    auto *loop = separateProvider ? &providerLoop : &workloop;
    provider.loop = loop;
    CHECK(app.frontendLifecycle.prepare(&app, &workloop, loop));
    app.stopThreadCall = thread_call_allocate([](void *arg, void *) {
        auto *self = (Frontend *)arg;
        self->stopProvider(self->stopProviderArgument);
        self->frontendLifecycle.finishStop();
    }, &app);
    provider.beforeClose = [&] { assert(sc.sc_detaching && app.resourcesReleased == 1); };
    // Pin admission before the first HAL lookup, then race both framework
    // stop callers. Both must wait; no teardown allocation is permitted.
    CHECK(app.frontendLifecycle.enter());
    std::atomic<bool> returned{false}, duplicateReturned{false};
    failAllocations = true;
    std::thread first([&] {
        auto invoke = [&] { app.stop(&provider); if (held) assert(loop->inGate()); return 0; };
        if (held) loop->runAction([](OSObject *, void *arg, void *, void *, void *) -> IOReturn {
            auto *fn = (decltype(invoke) *)arg;
            return (*fn)();
        }, nullptr, &invoke);
        else invoke(); // client-side finalize route: no provider gate
        // Framework is allowed to close/detach immediately here.
        assert(sc.sc_detaching && app.resourcesReleased == 1);
        provider.close(); provider.detach();
        returned = true;
    });
    for (;;) {
        IOLockLock(app.frontendLifecycle.lock);
        bool closed = app.frontendLifecycle.closing;
        IOLockUnlock(app.frontendLifecycle.lock);
        if (closed) break;
        std::this_thread::yield();
    }
    failAllocations = true;
    std::thread duplicate([&] {
        auto invoke = [&] { app.stop(&provider); if (held) assert(loop->inGate()); return 0; };
        if (held) loop->runAction([](OSObject *, void *arg, void *, void *, void *) -> IOReturn {
            return (*(decltype(invoke) *)arg)();
        }, nullptr, &invoke);
        else invoke();
        duplicateReturned = true;
    });
    std::thread irq([&] {
        workloop.eventThread = true;
        workloop.runAction(hostInterrupt, nullptr, &sc);
        workloop.eventThread = false;
    });
    irq.join();
    CHECK(!returned && !duplicateReturned && !app.resourcesReleased);
    CHECK(app.setHardwareAddressForTest() == kIOReturnNotAttached);
    app.frontendLifecycle.leave();
    first.join(); duplicate.join();
    failAllocations = false;
    CHECK(returned && duplicateReturned && app.resourcesReleased == 1 && sc.sc_detaching && !provider.open && !provider.attached);
    CHECK(app.frontendLifecycle.stopped && app.frontendLifecycle.mainWait && workloop.attached > 0);
    // Gate stays usable until every sleeper has reacquired and returned.
    CHECK(app.frontendLifecycle.mainWait->runAction([](OSObject *, void *, void *, void *, void *) { return 0; }) == 0);
    return true;
}
static bool realFrontendStopTransfers()
{
    for (bool held : {false, true}) {
        CHECK(runFrontendStopTransfer<SimpleMtkWlan>(true, held));
        CHECK(runFrontendStopTransfer<AirportItlwm>(false, held));
    }
    puts("PASS synchronous actual frontend stop: shared Airport provider loop, distinct Simple PCI loop, client finalize, duplicate completion, lookup admission race, retained wait gates");
    return true;
}
static bool airportStopDrainsWatchdog()
{
    for (bool held : {false, true}) {
        mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog; IOPCIDevice provider;
        IOWorkLoop watchdogLoop;
        prepare(sc, hal, 0, oldMac);
        AirportItlwm app;
        app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net;
        app.watchdogTimer = &dog; app.fWatchdogWorkLoop = &watchdogLoop;
        watchdogLoop.retain();
        defaultGate.owner = &app;
        provider.loop = &workloop;
        CHECK(app.frontendLifecycle.prepare(&app, &workloop, provider.loop));
        app.stopThreadCall = thread_call_allocate([](void *arg, void *) {
            auto *self = static_cast<AirportItlwm *>(arg);
            self->stopProvider(self->stopProviderArgument);
            self->frontendLifecycle.finishStop();
        }, &app);
        useRealHal = true;
        CHECK(app.enableAdapter(&net) == kIOReturnSuccess && dog.enabled);
        std::mutex lock;
        std::condition_variable changed;
        bool attemptingRearm = false, releaseRearm = false;
        std::atomic<bool> retired{false}, returned{false};
        dog.beforeRearm = [&] {
            assert(!retired && watchdogLoop.inGate());
            std::unique_lock<std::mutex> guard(lock);
            attemptingRearm = true;
            changed.notify_all();
            changed.wait(guard, [&] { return releaseRearm; });
            assert(!retired);
        };
        hal.beforeDetach = [&] {
            assert(!dog.enabled && dog.cancels == 1 && !app.watchdogTimer && !app.fWatchdogWorkLoop);
            retired = true;
        };
        std::thread callback([&] {
            watchdogLoop.runAction([](OSObject *owner, void *, void *, void *, void *) -> IOReturn {
                auto *self = static_cast<AirportItlwm *>(owner);
                self->watchdogAction(self->watchdogTimer);
                return 0;
            }, &app, nullptr);
        });
        {
            std::unique_lock<std::mutex> guard(lock);
            changed.wait(guard, [&] { return attemptingRearm; });
        }
        std::thread stop([&] {
            if (held) gatedInvoke([&] { app.stop(&provider); return 0; });
            else app.stop(&provider);
            provider.close(); provider.detach();
            returned = true;
        });
        while (!gatedInvoke([&] { return sc.sc_frontend_closing ? 1 : 0; }))
            std::this_thread::yield();
        const bool waiting = !retired && !returned;
        {
            std::lock_guard<std::mutex> guard(lock);
            releaseRearm = true;
            changed.notify_all();
        }
        callback.join(); stop.join();
        defaultGate.owner = nullptr;
        useRealHal = false;
        CHECK(waiting && retired && returned && !dog.enabled && dog.timeouts == 2);
    }
    puts("PASS Airport stop drains the real watchdog callback on its own loop before HAL detach");
    return true;
}
static std::atomic<unsigned> lateReadyEvents{0};
static bool enableTimeoutNoStaleReady()
{
    mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
    prepare(sc, hal, 0, oldMac);
    SimpleMtkWlan app; app.fHalService = &hal; app.fNetIf = &net; app.watchdogTimer = &dog;
    lateReadyEvents = 0;
    sc.sc_ic.ic_event_handler = [](ieee80211com *, int event, void *) {
        if (event == IEEE80211_EVT_DRIVER_READY) ++lateReadyEvents;
    };
    blockEntered = unblockWorker = false;
    waitProbe = [] {
        std::unique_lock<std::mutex> lock(blockedMutex);
        blockEntered = true; blockedCv.notify_all();
        blockedCv.wait(lock, [] { return unblockWorker; });
    };
    useRealHal = true; deadlineMilliseconds = 30;
    CHECK(gatedInvoke([&] { return app.enable(&net); }) == kIOReturnTimeout);
    CHECK(sc.sc_sync_work && sc.sc_iface_changing && !dog.enabled && lateReadyEvents == 0);
    { std::lock_guard<std::mutex> lock(blockedMutex); unblockWorker = true; blockedCv.notify_all(); }
    CHECK(hal.drainFrontendCalls());
    while (hal.refs.load() != 1) std::this_thread::yield();
    CHECK(!lateReadyEvents && !sc.sc_iface_changing && !(sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)));
    CHECK(sc.sc_output_blocked && !sc.sc_sync_work && !sc.sc_frontend_calls);
    waitProbe = nullptr; useRealHal = false; deadlineMilliseconds = 6000;
    puts("PASS late enable: actual init notification wrapper suppresses stale READY, abandoned start stops before releasing its token");
    return true;
}
static bool macCompletionOwnership()
{
    for (bool callerFirst : {false, true}) {
        mwx_softc sc; MtkMwx hal;
        prepare(sc, hal, 0, oldMac);
        uint32_t token, competing;
        CHECK(hal.reserveMacChange(newMac, 6, &token) == 0);
        holdSyncTask = true; deadlineMilliseconds = 10;
        CHECK(hal.startInterfaceOwned(token) == kIOReturnTimeout);
        auto worker = queuedSyncTask; holdSyncTask = false;
        if (callerFirst) CHECK(hal.finishMacChange(token, false, true) == kIOReturnTimeout);
        CHECK(hal.reserveMacChange(thirdMac, 6, &competing) == kIOReturnBusy);
        std::thread late(worker); late.join();
        if (!callerFirst) {
            CHECK(sc.sc_iface_changing == token);
            CHECK(hal.startInterfaceOwned(token, true) == kIOReturnNotReady);
            CHECK(hal.reserveMacChange(thirdMac, 6, &competing) == kIOReturnBusy);
            CHECK(hal.finishMacChange(token, false, true) == 0);
        }
        CHECK(!sc.sc_iface_changing && sc.sc_mac_repair && sc.sc_output_blocked);
        CHECK(!(sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)));
        deadlineMilliseconds = 6000;
    }
    puts("PASS MAC owner spans caller-first and worker-first timeout cleanup; competing operations cannot enter either interval");
    return true;
}
static bool macRestoreFailureAndEvents()
{
    for (int restoreFailure : {0, 1, 2}) {
        mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
        prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
        AirportItlwm app; app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
        static unsigned internal, external;
        internal = external = 0;
        sc.sc_ic.ic_event_handler = [](ieee80211com *ic, int event, void *) {
            if (event == IEEE80211_EVT_DRIVER_READY || event == IEEE80211_EVT_DRIVER_STOPPED) {
                if (AirportWCL::consumeMacReconfiguration(ic->ic_wcl_mac_reconfig, event == IEEE80211_EVT_DRIVER_READY)) ++internal;
                else ++external;
            }
        };
        bsdFailAt = 1;
        if (restoreFailure == 1) rejectSyncAt = 4;
        if (restoreFailure == 2) failRestoreExecution = true;
        CHECK(app.setHardwareAddress(newMac, 6) != 0);
        CHECK(!sc.sc_iface_changing && eq(sc.sc_ic.ic_myaddr, oldMac));
        if (restoreFailure != 0) CHECK(sc.sc_mac_repair && !(sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)));
#ifdef AIRPORT_WCL
        CHECK(internal == 1 && external == 0 && !sc.sc_ic.ic_wcl_mac_reconfig);
#endif
    }
    // Address-only changes and replays never synthesize a hardware transition.
    mwx_softc sc; MtkMwx hal; NetInterface net;
    prepare(sc, hal, 0, oldMac);
    AirportItlwm app; app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net;
    static unsigned events; events = 0;
    sc.sc_ic.ic_event_handler = [](ieee80211com *, int, void *) { ++events; };
    CHECK(app.setHardwareAddress(newMac, 6) == 0 && app.setHardwareAddress(newMac, 6) == 0);
    CHECK(!events && !inits && !stopFinishes);
    puts("PASS restore submission/execution failures and real WCL consumer predicate; stopped change and replay emit no fabricated lifecycle events");
    return true;
}
template<class Frontend, class SetMac>
static bool macStoppedStateBeforeRelease(SetMac setMac)
{
    // Exercise both the late initial stop and a failed restore submission.
    for (bool lateStop : {false, true}) {
        mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
        prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
        Frontend app;
        app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
        OSObject *savedGateOwner = defaultGate.owner;
        defaultGate.owner = &app;   // the production frontend gate is owned by the frontend
        dog.enable();
        unsigned stoppedCallbacks = 0;
        app.beforeLinkChange = [&] {
            ++stoppedCallbacks;
            assert(sc.sc_iface_changing && !dog.enabled && sc.sc_output_blocked);
            uint32_t competing;
            assert(hal.reserveMacChange(thirdMac, 6, &competing) == kIOReturnBusy);
            assert(hal.enableReal(&net) == kIOReturnNotReady);
        };
        if (lateStop) {
            blockEntered = unblockWorker = false;
            waitProbe = [] {
                std::unique_lock<std::mutex> lock(blockedMutex);
                blockEntered = true;
                blockedCv.notify_all();
                blockedCv.wait(lock, [] { return unblockWorker; });
            };
            deadlineMilliseconds = 30;
            CHECK(setMac(app, newMac) == kIOReturnTimeout && sc.sc_iface_changing);
            {
                std::lock_guard<std::mutex> lock(blockedMutex);
                unblockWorker = true;
                blockedCv.notify_all();
            }
            while (hal.refs.load() != 1) std::this_thread::yield();
        } else {
            acFailAt = 1;
            rejectSyncAt = 4;
            CHECK(setMac(app, newMac) != kIOReturnSuccess);
        }
        waitProbe = nullptr;
        deadlineMilliseconds = 6000;
        CHECK(!sc.sc_iface_changing && sc.sc_mac_repair && sc.sc_output_blocked);
        CHECK(!dog.enabled && dog.cancels == 1 && stoppedCallbacks == 1);
        CHECK(!(sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)));
        CHECK(setMac(app, thirdMac) == kIOReturnSuccess && eq(sc.sc_ic.ic_myaddr, thirdMac));
        CHECK(hal.enableReal(&net) == kIOReturnSuccess);
        CHECK(sc.sc_ic.ic_if.if_flags & IFF_RUNNING);
        defaultGate.owner = savedGateOwner;
    }
    return true;
}

static bool frontendMacStoppedStateBeforeRelease()
{
    CHECK(macStoppedStateBeforeRelease<AirportItlwm>([](AirportItlwm &app, const uint8_t *address) {
        return app.setHardwareAddress(address, IEEE80211_ADDR_LEN);
    }));
    CHECK(macStoppedStateBeforeRelease<SimpleMtkWlan>([](SimpleMtkWlan &app, const uint8_t *address) {
        IOEthernetAddress value;
        memcpy(value.bytes, address, IEEE80211_ADDR_LEN);
        return app.setHardwareAddress(&value);
    }));
    puts("PASS both MAC frontends reconcile link and watchdog before releasing failed or timed-out ownership");
    return true;
}
// Regression: an in-flight outputStart() is entering the shared gate while the
// MAC rollback's frontend stopped callback blocks in the output-thread
// shutdown. The finish must run that callback off the shared gate, keep the
// reservation token and ordinary output admission held until outputStart()
// has finished, and only then release; competing enable and MAC requests stay
// excluded throughout. Covers the caller-thread rollback of a running replay
// whose publication and rollback both fail (the traced Airport failure) and
// the late-worker reconciliation after the caller's initial stop times out.
template<class Frontend, class SetMac, class StartGated>
static bool macRollbackWaitsForOutputStart(SetMac setMac, StartGated startGated)
{
    for (bool workerFinish : {false, true}) {
        mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
        prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
        Frontend app;
        app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
        OSObject *savedGateOwner = defaultGate.owner;
        defaultGate.owner = &app;   // the production frontend gate is owned by the frontend
        dog.enable();
        if (workerFinish) {
            // No failure injection: the running change times out in its
            // pre-publication owned stop; the caller parks its finish and the
            // late worker runs the reconciliation.
            deadlineMilliseconds = 30;
            blockEntered = unblockWorker = false;
            waitProbe = [] {
                std::unique_lock<std::mutex> lock(blockedMutex);
                blockEntered = true; blockedCv.notify_all();
                blockedCv.wait(lock, [] { return unblockWorker; });
            };
        } else {
            // Running replay whose publication and rollback both fail: the
            // rollback repairs through the owned stop and reconciles here.
            bsdPublishError = acPublishError = true;
        }
        std::mutex mutex; std::condition_variable cv;
        bool outputStartReady = false, releaseOutputStart = false;
        bool tokenHeldAfterOutputStart = false;
        uint32_t competing = 0;
        app.beforeLinkChange = [&] {
            // Frontend stopped callback, before the link change: the watchdog
            // already stopped and the reconciliation runs off the shared gate
            // while the token excludes competing operations.
            assert(!workloop.inGate());
            assert(!dog.enabled && sc.sc_iface_changing && sc.sc_output_blocked);
            assert(hal.reserveMacChange(thirdMac, 6, &competing) == kIOReturnBusy);
            assert(hal.enableReal(&net) == kIOReturnNotReady);
            { std::lock_guard<std::mutex> lock(mutex); releaseOutputStart = true; cv.notify_all(); }
        };
        app.afterLinkChange = [&] {
            // The output-thread shutdown wait returned: outputStart() has
            // finished while the reservation is still held.
            tokenHeldAfterOutputStart = sc.sc_iface_changing != 0;
        };
        outputStartsFinished = outputThreadStops = 0;
        IOReturn outputStartStatus = kIOReturnSuccess;
        std::thread outputThread([&] {
            { std::unique_lock<std::mutex> lock(outputThreadMutex); outputStartInFlight = true; }
            { std::lock_guard<std::mutex> lock(mutex); outputStartReady = true; cv.notify_all(); }
            { std::unique_lock<std::mutex> lock(mutex); cv.wait(lock, [&] { return releaseOutputStart; }); }
            // outputStart() enters the shared gate on the output thread.
            outputStartStatus = workloop.runAction(startGated, &app, &net);
            { std::unique_lock<std::mutex> lock(outputThreadMutex);
              outputStartInFlight = false; ++outputStartsFinished; outputThreadCv.notify_all(); }
        });
        { std::unique_lock<std::mutex> lock(mutex); cv.wait(lock, [&] { return outputStartReady; }); }
        IOReturn status = setMac(app, workerFinish ? newMac : oldMac);
        if (workerFinish) {
            CHECK(status == kIOReturnTimeout && sc.sc_iface_changing);
            { std::lock_guard<std::mutex> lock(blockedMutex); unblockWorker = true; blockedCv.notify_all(); }
            while (hal.refs.load() != 1) std::this_thread::yield();
            waitProbe = nullptr;
            deadlineMilliseconds = 6000;
        } else {
            CHECK(status == kIOReturnError);
        }
        outputThread.join();
        CHECK(outputStartsFinished == 1 && outputThreadStops == 1);
        CHECK(outputStartStatus == kIOReturnNoResources); // admission closed while held
        CHECK(tokenHeldAfterOutputStart);
        CHECK(!sc.sc_iface_changing && sc.sc_mac_repair && sc.sc_output_blocked);
        CHECK(!dog.enabled && dog.cancels == 1);
        CHECK(!(sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)));
        // The exclusion lifts with the release: a clean follow-up change and
        // the next enable may enter again.
        bsdPublishError = acPublishError = false;
        CHECK(setMac(app, thirdMac) == kIOReturnSuccess && eq(sc.sc_ic.ic_myaddr, thirdMac));
        CHECK(hal.enableReal(&net) == kIOReturnSuccess);
        CHECK(sc.sc_ic.ic_if.if_flags & IFF_RUNNING);
        defaultGate.owner = savedGateOwner;
    }
    return true;
}
static bool frontendMacRollbackWaitsForOutputStart()
{
    CHECK(macRollbackWaitsForOutputStart<AirportItlwm>([](AirportItlwm &app, const uint8_t *address) {
        return app.setHardwareAddress(address, IEEE80211_ADDR_LEN);
    }, &AirportItlwm::outputStartGated));
    CHECK(macRollbackWaitsForOutputStart<SimpleMtkWlan>([](SimpleMtkWlan &app, const uint8_t *address) {
        IOEthernetAddress value;
        memcpy(value.bytes, address, IEEE80211_ADDR_LEN);
        return app.setHardwareAddress(&value);
    }, &SimpleMtkWlan::outputStartGated));
    puts("PASS MAC rollback waits off the shared gate for the in-flight outputStart() before releasing the token; competing operations stay excluded (both frontends, caller and late-worker finishes)");
    return true;
}
static bool publicPowerLease()
{
    for (bool skywalk : {false, true}) {
        mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog; IOPCIDevice provider;
        prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
        AirportItlwm app; app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
        CHECK(app.frontendLifecycle.prepare(&app, &workloop, &workloop));
        std::atomic<bool> stopReturned{false};
        std::thread closer;
        finalPowerCallback = [&] {
            CHECK(app.frontendLifecycle.calls == 1 && sc.sc_frontend_calls == 1);
            closer = std::thread([&] { app.stop(&provider); stopReturned = true; });
            for (;;) {
                IOLockLock(app.frontendLifecycle.lock);
                bool closed = app.frontendLifecycle.closing;
                IOLockUnlock(app.frontendLifecycle.lock);
                if (closed) break;
                std::this_thread::yield();
            }
            assert(!stopReturned && !app.resourcesReleased && app.fNetIf);
            return true;
        };
        apple80211_power_data on{1, {1, 0, 0, 0}};
        CHECK((skywalk ? app.setPOWER((IO80211SkywalkInterface *)nullptr, &on) : app.setPOWER((OSObject *)nullptr, &on)) == 0);
        closer.join(); finalPowerCallback = nullptr;
        CHECK(stopReturned && app.resourcesReleased == 1 && !sc.sc_frontend_calls);
    }
    puts("PASS Airport OSObject and Skywalk power entry retains admission through final postMessage while synchronous stop waits");
    return true;
}
static bool actualLookupAdmissionRace()
{
    mwx_softc sc; MtkMwx hal; NetInterface net; IOPCIDevice provider;
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    SimpleMtkWlan app; app.fHalService = &hal; app.fNetIf = &net;
    std::mutex mutex; std::condition_variable cv; bool reached = false, resume = false;
    frontendLookupProbe = [&] {
        std::unique_lock<std::mutex> hold(mutex);
        assert(app.frontendLifecycle.calls == 1 && !sc.sc_frontend_calls);
        reached = true; cv.notify_all(); cv.wait(hold, [&] { return resume; });
        assert(app.fHalService == &hal && !app.resourcesReleased);
    };
    IOReturn status = -1;
    std::thread caller([&] { status = app.setHardwareAddress(nullptr); });
    { std::unique_lock<std::mutex> hold(mutex); cv.wait(hold, [&] { return reached; }); }
    std::atomic<bool> stopReturned{false};
    std::thread stop([&] { app.stop(&provider); stopReturned = true; });
    for (;;) {
        IOLockLock(app.frontendLifecycle.lock);
        bool closed = app.frontendLifecycle.closing;
        IOLockUnlock(app.frontendLifecycle.lock);
        if (closed) break;
        std::this_thread::yield();
    }
    // claimStop publishes lifecycle closure first; the stop owner closes HAL
    // admission on the shared gate afterwards. An entrant paused before its
    // first HAL lookup is only deterministically rejected once that closure
    // completed, so wait for it under the same gate before resuming it.
    for (;;) {
        std::lock_guard<std::recursive_mutex> gate(workloop.gate);
        if (sc.sc_frontend_closing) break;
        std::this_thread::yield();
    }
    CHECK(!stopReturned && !app.resourcesReleased);
    { std::lock_guard<std::mutex> hold(mutex); resume = true; cv.notify_all(); }
    caller.join(); stop.join(); frontendLookupProbe = nullptr;
    CHECK(status == kIOReturnNotAttached && stopReturned && !app.frontendLifecycle.calls);
    puts("PASS actual RAII race seam before first HAL lookup: controller admission pins retirement, closing HAL rejects entrant, teardown completes after lease exit");
    return true;
}
static bool completionSetupFailures()
{
    for (bool separate : {false, true}) for (bool attachment : {false, true})
        for (int failure = 1; failure <= (separate ? 2 : 1); ++failure) {
            IOWorkLoop main, provider; OSObject owner; MtkMwxLifecycle lifecycle;
            CHECK(lifecycle.init());
            gateAllocations = gateAttachments = 0;
            failGateAllocationAt = attachment ? 0 : failure;
            failGateAttachmentAt = attachment ? failure : 0;
            CHECK(!lifecycle.prepare(&owner, &main, separate ? &provider : &main));
            lifecycle.free();
            CHECK(main.refs == 1 && provider.refs == 1 && !main.attached && !provider.attached);
        }
    failGateAllocationAt = failGateAttachmentAt = 0;
    puts("PASS completion resource setup failures: each allocation/attachment boundary balances shared and distinct workloop references without removing unattached gates");
    return true;
}

#ifndef P2B_BASELINE
// ---- P2b-2: deferred owner, driven through the real reserve/finish/late-worker paths ----
static void resetPublication()
{
    stdPubResult = 0; bsdLinkStateResult = true; hostLinkStatusResult = true;
    stdPubAttempts = stdPubSuccess = bsdDownCalls = flushCalls = 0;
    linkStatusCalls = 0; failGateDispatch = 0; failThreadCallAlloc = false;
    outputStopResult = 0; outputStopCalls = outputFlushes = 0; linkOrder.clear();
}
struct StubOps { unsigned drains = 0, reconciles = 0, failDrains = 0; IOReturn drainResult = 0, reconcileResult = 0; };
static IOReturn stubDrain(void *c) { auto *s = static_cast<StubOps *>(c); ++s->drains; if (s->failDrains) { --s->failDrains; return kIOReturnTimeout; } return s->drainResult; }
static IOReturn stubReconcile(void *c, mwx_reconcile_state *) { auto *s = static_cast<StubOps *>(c); ++s->reconciles; return s->reconcileResult; }

struct OwnerRig {
    mwx_softc sc; MtkMwx hal; NetInterface net; uint32_t token = 0;
    OwnerRig() { prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac); resetPublication(); }
    IOReturn reserve(const mwx_mac_stop_ops &ops)
    { uint8_t prev[6]; bool wasRunning, replay; return hal.reserveMacChange(newMac, 6, &token, prev, &wasRunning, &replay, &ops); }
    mwx_mac_drain *owner() { return sc.sc_mac_drain_owner; }
    bool held() { return sc.sc_iface_changing == token && token != 0 && owner() && anyThreadCallPending(); }
    bool idle() { return !sc.sc_iface_changing && !sc.sc_mac_drain_owner && liveThreadCalls.empty() && hal.refs.load() == 1; }
    bool excluded() { uint32_t competing; return hal.reserveMacChange(thirdMac, 6, &competing) == kIOReturnBusy &&
                                              hal.enableReal(&net) == kIOReturnNotReady && sc.sc_output_blocked; }
};

static bool ownerRecordsStepAndRetainsToken()
{
    OwnerRig r; StubOps stub; OSObject frontend;
    mwx_mac_stop_ops ops = { &stub, stubDrain, stubReconcile, &frontend };
    CHECK(r.reserve(ops) == kIOReturnSuccess && r.owner() && r.owner()->token == r.token && frontend.objRefs == 1);
    stub.drainResult = kIOReturnTimeout;                                   // stage DRAIN
    CHECK(r.hal.finishMacChange(r.token, false, true) == kIOReturnTimeout); // the actual error reaches the caller
    CHECK(r.held() && r.excluded() && r.owner()->step == MWX_STEP_DRAIN && stub.drains == 1 && stub.reconciles == 0);
    CHECK(pumpThreadCalls(1) == 1 && stub.drains == 2 && stub.reconciles == 0 && r.held());
    stub.drainResult = 0; stub.reconcileResult = kIOReturnTimeout;         // same status, next stage
    CHECK(pumpThreadCalls(1) == 1 && r.owner()->step == MWX_STEP_RECONCILE && stub.drains == 3 && stub.reconciles == 1);
    CHECK(pumpThreadCalls(1) == 1 && stub.drains == 3 && stub.reconciles == 2 && r.held() && r.excluded());
    stub.reconcileResult = 0;
    CHECK(pumpThreadCalls() == 1);
    CHECK(stub.drains == 3 && stub.reconciles == 3 && r.idle() && frontend.objRefs == 0);
    puts("PASS owner keeps the token and exclusion through failed drain and reconcile; the same Timeout at two stages resumes the right operation; no repeated drain");
    return true;
}

static bool ownerRetriesCompletionOnly()
{
    OwnerRig r; StubOps stub;
    mwx_mac_stop_ops ops = { &stub, stubDrain, stubReconcile, nullptr };
    CHECK(r.reserve(ops) == kIOReturnSuccess);
    failGateDispatch = 1;                                                   // completion misses dispatch before entry
    CHECK(r.hal.finishMacChange(r.token, false, true) == kIOReturnNotReady); // dispatch error reaches the caller
    CHECK(r.held() && r.excluded() && r.owner()->step == MWX_STEP_RELEASE && !r.owner()->completion_observed);
    CHECK(stub.drains == 1 && stub.reconciles == 1);
    CHECK(pumpThreadCalls() == 1);
    CHECK(stub.drains == 1 && stub.reconciles == 1 && r.idle());           // completion only: no repeated drain or reconcile
    puts("PASS HAL completion dispatch miss: owner retained, token held, retry runs completion only and the frontend callback count is unchanged");
    return true;
}

static bool ownerUnstagedAndAllocationPaths()
{
    {   // Unstaged finish (running commit): owner unlinked under the gate, never-armed owner freed by the caller.
        OwnerRig r; StubOps stub; OSObject frontend;
        mwx_mac_stop_ops ops = { &stub, stubDrain, stubReconcile, &frontend };
        CHECK(r.reserve(ops) == kIOReturnSuccess && r.owner());
        CHECK(r.hal.finishMacChange(r.token, true, false) == kIOReturnSuccess);
        CHECK(stub.drains == 0 && stub.reconciles == 0 && r.idle() && frontend.objRefs == 0);
    }
    {   // Pre-admission allocation failures hold no token and leave no state.
        for (int mode = 0; mode < 2; ++mode) {
            OwnerRig r; StubOps stub; mwx_mac_stop_ops ops = { &stub, stubDrain, stubReconcile, nullptr };
            if (mode == 0) failAllocations = true; else failThreadCallAlloc = true;
            CHECK(r.reserve(ops) == kIOReturnNoMemory);
            failAllocations = false; failThreadCallAlloc = false;
            CHECK(!r.sc.sc_iface_changing && !r.sc.sc_mac_active && r.idle());
        }
    }
    {   // A rejected reservation frees its pre-reserved owner.
        OwnerRig r; StubOps stub; OSObject frontend;
        mwx_mac_stop_ops ops = { &stub, stubDrain, stubReconcile, &frontend };
        CHECK(r.reserve(ops) == kIOReturnSuccess);
        uint32_t competing; uint8_t prev[6]; bool wr, rp;
        CHECK(r.hal.reserveMacChange(thirdMac, 6, &competing, prev, &wr, &rp, &ops) == kIOReturnBusy);
        CHECK(liveThreadCalls.size() == 1 && frontend.objRefs == 1);
        CHECK(r.hal.finishMacChange(r.token, true, false) == kIOReturnSuccess && r.idle() && frontend.objRefs == 0);
    }
    {   // Stale owner storage while a successor holds the slot: completion observes a foreign slot,
        // permits disposal, and leaves the successor's owner pointer and token untouched.
        OwnerRig r; StubOps stub; mwx_mac_stop_ops ops = { &stub, stubDrain, stubReconcile, nullptr };
        CHECK(r.reserve(ops) == kIOReturnSuccess);
        mwx_mac_drain *successor = r.owner();
        mwx_mac_drain *stale = mwx_mac_drain_alloc(&r.hal, &r.sc, &defaultGate, &ops);
        CHECK(stale != nullptr);
        stale->step = MWX_STEP_RELEASE; stale->token = r.token - 1;
        CHECK(mwx_mac_drain_advance(stale) == kIOReturnNotReady);
        CHECK(r.owner() == successor && r.sc.sc_iface_changing == r.token && liveThreadCalls.size() == 1);
        CHECK(stub.drains == 0 && stub.reconciles == 0);
        CHECK(r.hal.finishMacChange(r.token, true, false) == kIOReturnSuccess && r.idle());
    }
    puts("PASS owner paths: unstaged free, pre-admission allocation failures, rejected reservation frees owner, stale owner observes foreign slot");
    return true;
}

struct AirportOwnerRig : OwnerRig {
    WatchdogTimer dog; AirportItlwm app; OSObject *savedOwner;
    AirportOwnerRig() {
        app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
        savedOwner = defaultGate.owner; defaultGate.owner = &app; dog.enable();
    }
    ~AirportOwnerRig() { defaultGate.owner = savedOwner; }
    IOReturn begin() {
        mwx_mac_stop_ops ops = { &app, AirportItlwm::macDrain, AirportItlwm::macReconcile, &app };
        if (reserve(ops) != kIOReturnSuccess) return kIOReturnError;
        return hal.finishMacChange(token, false, true);
    }
};

static bool airportPublicationFailuresEndToEnd()
{
    {   // Decisive: different status, EAPOL inactive, first standard publication fails.
        AirportOwnerRig r; stdPubResult = kIOReturnError;
        CHECK(r.begin() == kIOReturnError);                                // publication error reaches the caller
        CHECK(r.held() && r.excluded());
        auto *o = r.owner();
        CHECK(o->step == MWX_STEP_RECONCILE && o->rstate.pub == MWX_PUB_STANDARD && o->rstate.status_set && !o->rstate.pub_done);
        CHECK(r.app.currentStatus == kIONetworkLinkValid && stdPubAttempts == 1 && r.dog.cancels == 1 && linkStatusCalls == 1);
        stdPubResult = 0;
        CHECK(pumpThreadCalls() == 1);
        CHECK(stdPubAttempts == 2 && stdPubSuccess == 1 && r.dog.cancels == 1 && linkStatusCalls == 1);
        CHECK(r.idle() && r.app.objRefs == 0);
    }
    {   // The same Timeout at the publication stage resumes reconcile, not drain.
        AirportOwnerRig r; stdPubResult = kIOReturnTimeout;
        CHECK(r.begin() == kIOReturnTimeout && r.owner()->step == MWX_STEP_RECONCILE);
        stdPubResult = 0;
        CHECK(pumpThreadCalls() == 1 && r.dog.cancels == 1 && stdPubSuccess == 1 && r.idle());
    }
    {   // Bookkeeping failure: nothing published, obligation intact, retried before publishing.
        AirportOwnerRig r; hostLinkStatusResult = false;
        CHECK(r.begin() == kIOReturnError && !r.owner()->rstate.status_set && stdPubAttempts == 0);
        CHECK(r.app.currentStatus != kIONetworkLinkValid && r.held());
        hostLinkStatusResult = true;
        CHECK(pumpThreadCalls() == 1 && linkStatusCalls == 2 && stdPubAttempts == 1 && r.dog.cancels == 1 && r.idle());
    }
    {   // Same status with EAPOL activity: a latch dispatch miss loses nothing; one direct publication succeeds.
        AirportOwnerRig r; r.app.currentStatus = kIONetworkLinkValid; r.app.eapolTransportActive = true;
        defaultGate.owner = nullptr;
        CHECK(r.begin() != kIOReturnSuccess && !r.owner()->rstate.latched && r.app.eapolTransportActive);
        defaultGate.owner = &r.app; bsdLinkStateResult = false;            // first direct publication fails
        CHECK(pumpThreadCalls(1) == 1 && r.owner()->rstate.pub == MWX_PUB_DIRECT && !r.app.eapolTransportActive && !r.owner()->rstate.pub_done);
        bsdLinkStateResult = true;
        CHECK(pumpThreadCalls() == 1 && bsdDownCalls == 2 && stdPubAttempts == 0 && r.dog.cancels == 1 && r.idle());
    }
    {   // Same status, no EAPOL activity: nothing to publish; completes on the first attempt.
        AirportOwnerRig r; r.app.currentStatus = kIONetworkLinkValid;
        CHECK(r.begin() == kIOReturnSuccess && stdPubAttempts == 0 && bsdDownCalls == 0 && linkStatusCalls == 0 && r.idle());
    }
    puts("PASS Airport end-to-end: latched publication survives failures with the token held, one drain, honest results, completion after the successful publication");
    return true;
}

static bool simpleBookkeepingFailureEndToEnd()
{
    OwnerRig r; WatchdogTimer dog; SimpleMtkWlan app;
    app.fHalService = &r.hal; app.fNetIf = app.bsdInterface = &r.net; app.watchdogTimer = &dog; dog.enable();
    mwx_mac_stop_ops ops = { &app, SimpleMtkWlan::macDrain, SimpleMtkWlan::macReconcile, &app };
    CHECK(r.reserve(ops) == kIOReturnSuccess);
    hostLinkStatusResult = false;
    CHECK(r.hal.finishMacChange(r.token, false, true) == kIOReturnError && r.held() && r.excluded());
    CHECK(dog.cancels == 1 && linkStatusCalls == 1);
    hostLinkStatusResult = true;
    CHECK(pumpThreadCalls() == 1 && dog.cancels == 1 && linkStatusCalls == 2 && r.idle());
    puts("PASS Simple end-to-end: failed bookkeeping keeps the token and is retried without a second drain");
    return true;
}


// Standing from revs 3-4: the fire may complete (release + free) before the submitter resumes.
static bool ownerFireCompletesBeforeSubmitterResumes()
{
    OwnerRig r; StubOps stub; OSObject frontend;
    mwx_mac_stop_ops ops = { &stub, stubDrain, stubReconcile, &frontend };
    CHECK(r.reserve(ops) == kIOReturnSuccess);
    stub.failDrains = 1; fireOnEnter = true;
    CHECK(r.hal.finishMacChange(r.token, false, true) == kIOReturnTimeout);   // the saved status of the caller's own attempt
    CHECK(stub.drains == 2 && stub.reconciles == 1);                          // the fire ran attempt 2 to completion first
    CHECK(r.idle() && frontend.objRefs == 0);                                // ASan: no touch of the freed owner afterwards
    puts("PASS handoff race: the fire completes and frees the owner before the submitter resumes; the caller returns its saved status without touching the owner");
    return true;
}

static bool ownerBackoffProgression()
{
    OwnerRig r; StubOps stub; mwx_mac_stop_ops ops = { &stub, stubDrain, stubReconcile, nullptr };
    CHECK(r.reserve(ops) == kIOReturnSuccess);
    stub.drainResult = kIOReturnTimeout;
    CHECK(r.hal.finishMacChange(r.token, false, true) == kIOReturnTimeout);
    ThreadCall *call = liveThreadCalls.front();
    const unsigned expectNext[] = { 200, 400, 800, 1000, 1000, 1000 };      // 100 -> x2 -> 1 s cap
    uint64_t prev = call->deadline;
    for (unsigned next : expectNext) {
        CHECK(r.owner() && r.owner()->backoff_ms == next && r.held());
        CHECK(pumpThreadCalls(1) == 1);
        CHECK(call->deadline >= prev); prev = call->deadline;                // absolute, never in the past
    }
    stub.drainResult = 0;
    CHECK(pumpThreadCalls() == 1 && r.idle());
    puts("PASS owner backoff: 100 -> 200 -> 400 -> 800 -> 1000 ms cap, absolute deadlines, one drain attempt per fire");
    return true;
}

static bool ownerRecoveryAdmitsNextChange()
{
    OwnerRig r; StubOps stub; mwx_mac_stop_ops ops = { &stub, stubDrain, stubReconcile, nullptr };
    CHECK(r.reserve(ops) == kIOReturnSuccess);
    stub.reconcileResult = kIOReturnError;
    CHECK(r.hal.finishMacChange(r.token, false, true) == kIOReturnError && r.held() && r.excluded());
    uint8_t before[6]; memcpy(before, r.sc.sc_ic.ic_myaddr, 6);
    uint32_t competing; uint8_t prev[6]; bool wr, rp;
    CHECK(r.hal.reserveMacChange(thirdMac, 6, &competing, prev, &wr, &rp) == kIOReturnBusy);   // no identity change while held
    CHECK(eq(r.sc.sc_ic.ic_myaddr, before));
    stub.reconcileResult = 0;
    CHECK(pumpThreadCalls() == 1 && r.idle());
    CHECK(r.sc.sc_mac_repair && r.sc.sc_output_blocked);                       // repair debt as reviewed
    stub = StubOps();                                                           // a later change is admitted only now, and commits
    CHECK(r.reserve(ops) == kIOReturnSuccess && r.hal.finishMacChange(r.token, true, false) == kIOReturnSuccess && r.idle());
    puts("PASS recovery: no identity change while the owner holds the token; after confirmed reconciliation the next MAC change is admitted and commits");
    return true;
}

static bool ownerParksDetachUntilRecovered()
{
    OwnerRig r; StubOps stub; OSObject frontend;
    mwx_mac_stop_ops ops = { &stub, stubDrain, stubReconcile, &frontend };
    CHECK(r.reserve(ops) == kIOReturnSuccess);
    stub.drainResult = kIOReturnTimeout;
    CHECK(r.hal.finishMacChange(r.token, false, true) == kIOReturnTimeout && r.held());
    std::atomic<bool> drained{false};
    std::thread detach([&] { assert(r.hal.drainFrontendCalls()); drained = true; });
    while (!gatedInvoke([&] { return r.sc.sc_frontend_closing ? 1 : 0; })) std::this_thread::yield();
    CHECK(!drained && r.hal.beginFrontendCall() == kIOReturnNotAttached);
    uint32_t competing; uint8_t prev[6]; bool wr, rp;
    CHECK(r.hal.reserveMacChange(thirdMac, 6, &competing, prev, &wr, &rp) == kIOReturnNotAttached);
    CHECK(r.sc.sc_iface_changing && r.owner() && r.hal.refs.load() > 1 && frontend.objRefs == 1);   // resources stay live
    stub.drainResult = 0;
    CHECK(pumpThreadCalls() == 1);                                              // owner confirms, releases, wakes the parked drain
    detach.join();
    while (r.hal.refs.load() != 1) std::this_thread::yield();
    CHECK(drained && r.idle() && frontend.objRefs == 0);
    puts("PASS detach run: a pending owner parks frontend drain, resources stay live and new reservations are refused, then retire after the owner completes");
    return true;
}

// Standing from rev 6: a recovery that cleared EAPOL state must not leave a stale flag that makes a
// later eligible enable return early. The assertions are on resulting state, not counters.
static bool eapolEnableAfterMacRecoveryIsNotStale()
{
    AirportOwnerRig r;
    auto *ic = r.hal.get80211Controller();
    auto makeEligible = [&] { ic->ic_wcl_enterprise = true; ic->ic_state = IEEE80211_S_RUN; ic->ic_if.if_flags |= IFF_RUNNING; };
    auto enable = [&] { return r.app.getCommandGate()->runAction(AirportItlwm::setEAPOLTransportGated, (void *)(uintptr_t)1); };
    r.app.currentStatus = kIONetworkLinkValid;            // same status: the link was already published down
    makeEligible();
    CHECK(enable() == kIOReturnSuccess);
    CHECK(r.app.eapolTransportActive && r.net.bsdLinkUp && r.net.outputRunning);
    ic->ic_if.if_snd.queue->lockEnqueue(new mbuf());       // EAPOL-era packet sits in the output queue
    CHECK(r.begin() == kIOReturnSuccess);                 // MAC-change rollback recovery
    CHECK(!r.app.eapolTransportActive && !r.net.bsdLinkUp && !r.net.outputRunning);
    CHECK(bsdDownCalls == 1 && outputStopCalls == 1 && stdPubAttempts == 0 && linkStatusCalls == 0);
    CHECK(ic->ic_if.if_snd.queue->packets.empty() && r.idle());
    makeEligible();                                       // eligibility restored by a successful re-enable
    CHECK(enable() == kIOReturnSuccess);
    CHECK(r.app.eapolTransportActive && r.net.bsdLinkUp && r.net.outputRunning);   // a stale flag would return early
    puts("PASS EAPOL: recovery from an EAPOL-active same-status state publishes one BSD down, clears the flag and queues, and a later eligible enable really raises the link and restarts output");
    return true;
}

// Ordinary link transitions (no MAC change) keep their reviewed order, stop exactly once, and the
// stop result is only logged: the production setLinkStatus of both frontends, not a fake.
static bool ordinaryLinkTransitionsKeepOrderAndStopOnce()
{
    {   // Airport
        OwnerRig r; AirportItlwm app; app.fHalService = &r.hal; app.fNetIf = app.bsdInterface = &r.net;
        const UInt32 valid = kIONetworkLinkValid, active = kIONetworkLinkValid | kIONetworkLinkActive;
        app.currentStatus = active; resetPublication();
        CHECK(app.setLinkStatus(valid, nullptr, 0, nullptr));
        CHECK(linkOrder == "STFD");                            // framework first, then stop, flush, gated down publication
        CHECK(outputStopCalls == 1 && outputFlushes == 1 && stdPubAttempts == 1 && app.currentStatus == valid);
        CHECK(app.setLinkStatus(valid, nullptr, 0, nullptr) && linkOrder == "STFD" && outputStopCalls == 1);   // unchanged: early return
        resetPublication(); app.currentStatus = active; outputStopResult = kIOReturnTimeout;
        CHECK(app.setLinkStatus(valid, nullptr, 0, nullptr));  // a failed stop is logged, effects still complete once
        CHECK(linkOrder == "STFD" && outputStopCalls == 1 && stdPubAttempts == 1);
        resetPublication();
        CHECK(app.setLinkStatus(active, nullptr, 0, nullptr) && linkOrder == "SUL" && outputStopCalls == 0);
        resetPublication();
        CHECK(app.setLinkStatus(valid | kIONetworkLinkNoNetworkChange, nullptr, 0, nullptr) && linkOrder == "S" && outputStopCalls == 0);
    }
    {   // Simple: no currentStatus, no early return, no standalone publication
        OwnerRig r; SimpleMtkWlan app; app.fHalService = &r.hal; app.fNetIf = app.bsdInterface = &r.net; resetPublication();
        const UInt32 valid = kIONetworkLinkValid, active = kIONetworkLinkValid | kIONetworkLinkActive;
        CHECK(app.setLinkStatus(valid, nullptr, 0, nullptr) && linkOrder == "STF" && outputStopCalls == 1);
        CHECK(app.setLinkStatus(valid, nullptr, 0, nullptr) && linkOrder == "STFSTF" && outputStopCalls == 2);   // no early return
        resetPublication(); outputStopResult = kIOReturnTimeout;
        CHECK(app.setLinkStatus(valid, nullptr, 0, nullptr) && linkOrder == "STF" && outputStopCalls == 1);
        resetPublication();
        CHECK(app.setLinkStatus(active, nullptr, 0, nullptr) && linkOrder == "SU" && outputStopCalls == 0);
    }
    puts("PASS ordinary link transitions: framework status first, exactly one stop, flush and publication in the reviewed order, a failed stop is only logged");
    return true;
}

// The authoritative output stop (compiled under __PRIVATE_SPI__): a failed stop blocks any
// reconciliation, a later stage failing with the same numeric status never repeats a stop
// that succeeded.
static bool outputStopSpiDrainAndStages()
{
    {
        AirportOwnerRig r; outputStopResult = kIOReturnTimeout;
        CHECK(r.begin() == kIOReturnTimeout && r.owner()->step == MWX_STEP_DRAIN);
        CHECK(outputStopCalls == 1 && linkStatusCalls == 0 && stdPubAttempts == 0 && outputFlushes == 0);
        CHECK(r.held() && r.excluded());
        outputStopResult = 0; stdPubResult = kIOReturnTimeout;          // output drains; publication then times out
        CHECK(pumpThreadCalls(1) == 1 && r.owner()->step == MWX_STEP_RECONCILE && outputStopCalls == 2);
        stdPubResult = 0;
        CHECK(pumpThreadCalls() == 1);
        CHECK(outputStopCalls == 2 && outputFlushes == 2 && r.dog.cancels == 2 && r.idle());
    }
    {
        OwnerRig r; WatchdogTimer dog; SimpleMtkWlan app;
        app.fHalService = &r.hal; app.fNetIf = app.bsdInterface = &r.net; app.watchdogTimer = &dog; dog.enable();
        mwx_mac_stop_ops ops = { &app, SimpleMtkWlan::macDrain, SimpleMtkWlan::macReconcile, &app };
        CHECK(r.reserve(ops) == kIOReturnSuccess);
        outputStopResult = kIOReturnTimeout;
        CHECK(r.hal.finishMacChange(r.token, false, true) == kIOReturnTimeout && outputStopCalls == 1 && linkStatusCalls == 0);
        outputStopResult = 0;
        CHECK(pumpThreadCalls() == 1 && outputStopCalls == 2 && linkStatusCalls == 1 && r.idle());
    }
    puts("PASS SPI output stop: a failed stop blocks reconciliation and is retried alone; a stop that succeeded is never repeated by later-stage failures");
    return true;
}

// The late sync worker owns the finish after the caller's stop times out: a failing
// reconcile there must also leave the owner armed with the token held.
static bool lateWorkerFailureHoldsToken()
{
    mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac); resetPublication();
    AirportItlwm app; app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
    OSObject *savedOwner = defaultGate.owner; defaultGate.owner = &app;
    dog.enable();
    blockEntered = unblockWorker = false;
    waitProbe = [] {
        std::unique_lock<std::mutex> lock(blockedMutex);
        blockEntered = true; blockedCv.notify_all();
        blockedCv.wait(lock, [] { return unblockWorker; });
    };
    deadlineMilliseconds = 30;
    stdPubResult = kIOReturnError;
    CHECK(app.setHardwareAddress(newMac, 6) == kIOReturnTimeout && sc.sc_iface_changing);
    { std::lock_guard<std::mutex> lock(blockedMutex); unblockWorker = true; blockedCv.notify_all(); }
    for (int i = 0; i < 20000 && !anyThreadCallPending(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    waitProbe = nullptr; deadlineMilliseconds = 6000;
    CHECK(anyThreadCallPending() && sc.sc_iface_changing && sc.sc_mac_drain_owner && dog.cancels == 1);
    CHECK(sc.sc_output_blocked && hal.enableReal(&net) == kIOReturnNotReady);
    stdPubResult = 0;
    CHECK(pumpThreadCalls() == 1);
    while (hal.refs.load() != 1) std::this_thread::yield();
    CHECK(!sc.sc_iface_changing && !sc.sc_mac_drain_owner && liveThreadCalls.empty());
    CHECK(dog.cancels == 1 && stdPubAttempts == 2 && stdPubSuccess == 1);
    defaultGate.owner = savedOwner;
    puts("PASS late-worker finish: failed reconcile arms the owner, token and exclusion stay held, recovery runs once and releases");
    return true;
}

static bool resetDriverReadyReentrantMacChangeNoDeadlock()
{
    /*
     * B1-Fix-1A regression: both mwx_reset_task() and mwx_fullreset() run on
     * sc_nswq and emit IEEE80211_EVT_DRIVER_READY inside mwx_init().  macOS WCL
     * synchronously re-enters setHardwareAddress() from ResetInterface(1).
     * Keeping sc_resetting == 1 across mwx_init() rejects that re-entry with
     * kIOReturnBusy instead of deadlocking sc_nswq for 6 s and latching
     * sc_mac_repair = true.
     */
    static AirportItlwm *activeApp = nullptr;
    static int driverReadyEvents = 0;
    static int observedResetting = 0;
    static IOReturn reentrantMacStatus = kIOReturnSuccess;
    static IOReturn reentrantEnableStatus = kIOReturnSuccess;
    auto handler = [](ieee80211com *ic, int event, void *) {
        if (event != IEEE80211_EVT_DRIVER_READY)
            return;
        auto *sc = static_cast<mwx_softc *>(ic->ic_if.if_softc);
        ++driverReadyEvents;
        observedResetting = sc->sc_resetting;
        reentrantMacStatus = activeApp->setHardwareAddress(newMac, 6);
        reentrantEnableStatus = activeApp->fHalService->enable(activeApp->fNetIf);
    };

    for (int chip : {MWX_HW_MT7902, MWX_HW_MT7921, MWX_HW_MT7922}) {
        for (bool fullReset : {false, true}) {
            mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
            AirportItlwm app;
            prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
            sc.sc_hwtype = chip;
            app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
            activeApp = &app;
            driverReadyEvents = 0;
            observedResetting = -1;
            reentrantMacStatus = kIOReturnSuccess;
            reentrantEnableStatus = kIOReturnSuccess;
            sc.sc_ic.ic_event_handler = handler;
            useRealHal = true;

            if (fullReset) {
                sc.sc_resetting = 1;
                CHECK(mwx_fullreset(&sc, nullptr) == 0);
            } else {
                sc.sc_resetting = 1;
                sc.sc_hard_reset = true;
                mwx_reset_task(&sc);
            }
            CHECK(sc.sc_resetting == 0);
            CHECK(!sc.sc_mac_repair);
            CHECK((sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)) == (IFF_UP | IFF_RUNNING));
#ifdef AIRPORT_WCL
            CHECK(driverReadyEvents == 1);
            CHECK(observedResetting == 1);
            CHECK(reentrantMacStatus == kIOReturnBusy);
            CHECK(reentrantEnableStatus == kIOReturnNotReady);
#endif
            // After reset finishes and clears sc_resetting, MAC change and disable/enable work cleanly.
            sc.sc_ic.ic_event_handler = nullptr;
            CHECK(app.setHardwareAddress(newMac, 6) == kIOReturnSuccess);
            CHECK(eq(sc.sc_ic.ic_myaddr, newMac) && !sc.sc_mac_repair);
            CHECK(hal.disableReal(&net) == kIOReturnSuccess);
            CHECK(hal.enableReal(&net) == kIOReturnSuccess);
            useRealHal = false;

            // Error path during reset must never leak sc_resetting == 1.
            prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
            sc.sc_hwtype = chip;
            hardwareFailAt = 1;
            if (fullReset) {
                sc.sc_resetting = 1;
                initFailures = 2;
                (void)mwx_fullreset(&sc, nullptr);
            } else {
                sc.sc_resetting = 1;
                sc.sc_hard_reset = true;
                mwx_reset_task(&sc);
            }
            CHECK(sc.sc_resetting == 0);
            CHECK(!sc.sc_mac_repair);
        }
    }
    activeApp = nullptr;
    puts("PASS B1-Fix-1A: reset_task and fullreset hold sc_resetting across DRIVER_READY, blocking re-entrant MAC change without deadlock or sc_mac_repair");
    return true;
}

#endif  // P2B_BASELINE

// ---- Negative control: compiles against the pre-owner baseline (3397c90) and against the owner. ----
// A failed output drain must not release the MAC reservation. The baseline discards the stop
// result and releases the token, so the first assertion fails there; the owner holds it.
template<class Frontend, class SetMac>
static bool drainTimeoutKeepsReservationHeld(SetMac setMac)
{
    mwx_softc sc; MtkMwx hal; NetInterface net; WatchdogTimer dog;
    prepare(sc, hal, IFF_UP | IFF_RUNNING, oldMac);
    Frontend app;
    app.fHalService = &hal; app.fNetIf = app.bsdInterface = &net; app.watchdogTimer = &dog;
    dog.enable();
    outputStopResult = kIOReturnTimeout;                    // the output thread does not drain
    acFailAt = 1; rejectSyncAt = 4;                         // rollback path: reconcile is staged
    CHECK(setMac(app, newMac) != kIOReturnSuccess);
    CHECK(sc.sc_iface_changing != 0);                       // BASELINE FAILS HERE: token already released
#ifndef P2B_BASELINE
    uint32_t competing; uint8_t prev[6]; bool wr, rp;
    CHECK(hal.reserveMacChange(thirdMac, 6, &competing, prev, &wr, &rp) == kIOReturnBusy);
    outputStopResult = 0;                                   // output drains; recovery completes
    CHECK(pumpThreadCalls() >= 1);
    while (hal.refs.load() != 1) std::this_thread::yield();
    CHECK(!sc.sc_iface_changing && setMac(app, thirdMac) == kIOReturnSuccess);
#endif
    outputStopResult = 0; acFailAt = rejectSyncAt = 0;
    return true;
}
static void resetPublication_() { outputStopResult = 0; outputStopCalls = outputFlushes = 0; acFailAt = rejectSyncAt = 0; }
static bool outputDrainTimeoutKeepsReservationHeld()
{
    bool airport = drainTimeoutKeepsReservationHeld<AirportItlwm>([](AirportItlwm &app, const uint8_t *address) { return app.setHardwareAddress(address, 6); });
    resetPublication_();
    bool simple = drainTimeoutKeepsReservationHeld<SimpleMtkWlan>([](SimpleMtkWlan &app, const uint8_t *address) {
        IOEthernetAddress a; memcpy(a.bytes, address, 6); return app.setHardwareAddress(&a); });
    if (!airport || !simple) return false;      // each frontend is judged on its own: both fail on the baseline
    puts("PASS control: a failed output drain keeps the MAC reservation held (fails on the 3397c90 baseline)");
    return true;
}

// Synthetic self-stop from the interface worker or caller publication is
// intentionally not a framework acceptance case. The retained previous model
// records it separately; no reachable ordinary IOKit chain was established.
int main()
{
#ifdef P2B_BASELINE
    for (auto test : {outputDrainTimeoutKeepsReservationHeld})
        if (!test()) return 1;
#else
    for (auto test : {reservationAndRecovery, safeStopAndProgress, airportTransactions, simpleTransactions, deferredIrqAcrossStop, realOutputAndManagement, frontendStatus, realGatedCallbacks, timeoutAndDrain, queuedDrain, realFrontendStopTransfers, airportStopDrainsWatchdog, enableTimeoutNoStaleReady, macCompletionOwnership, macRestoreFailureAndEvents, frontendMacStoppedStateBeforeRelease, frontendMacRollbackWaitsForOutputStart, ownerRecordsStepAndRetainsToken, ownerRetriesCompletionOnly, ownerFireCompletesBeforeSubmitterResumes, ownerBackoffProgression, ownerRecoveryAdmitsNextChange, ownerParksDetachUntilRecovered, eapolEnableAfterMacRecoveryIsNotStale, ordinaryLinkTransitionsKeepOrderAndStopOnce, ownerUnstagedAndAllocationPaths, airportPublicationFailuresEndToEnd, simpleBookkeepingFailureEndToEnd, lateWorkerFailureHoldsToken, outputStopSpiDrainAndStages, publicPowerLease, actualLookupAdmissionRace, completionSetupFailures, resetDriverReadyReentrantMacChangeNoDeadlock, outputDrainTimeoutKeepsReservationHeld})
        if (!test()) return 1;
#endif
    puts("PASS real init/preinit/owned stop, replay ordering, reset debt, rollback/publication repair and frontend status");
}
