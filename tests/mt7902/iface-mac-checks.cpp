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
        if (mode == 3) initFailures = 1;       // real late init failure, rollback init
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
        initFailures = failures;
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
// Synthetic self-stop from the interface worker or caller publication is
// intentionally not a framework acceptance case. The retained previous model
// records it separately; no reachable ordinary IOKit chain was established.
int main()
{
    for (auto test : {reservationAndRecovery, safeStopAndProgress, airportTransactions, simpleTransactions, deferredIrqAcrossStop, realOutputAndManagement, frontendStatus, realGatedCallbacks, timeoutAndDrain, queuedDrain, realFrontendStopTransfers, airportStopDrainsWatchdog, enableTimeoutNoStaleReady, macCompletionOwnership, macRestoreFailureAndEvents, frontendMacStoppedStateBeforeRelease, frontendMacRollbackWaitsForOutputStart, publicPowerLease, actualLookupAdmissionRace, completionSetupFailures})
        if (!test()) return 1;
    puts("PASS real init/preinit/owned stop, replay ordering, reset debt, rollback/publication repair and frontend status");
}
