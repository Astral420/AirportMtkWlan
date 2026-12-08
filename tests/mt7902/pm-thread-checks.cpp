// The controller PM callbacks are production bodies. The framework, HAL
// scheduling and controller admission here are host models.
static void resetFixture();
static std::atomic<unsigned> pmIrqVisits{0};

static void observePmIrq()
{
    assert(!workloop.inGate());
    std::thread irq([] {
        onEventThread = true;
        pmGate.runAction([](OSObject *, void *, void *, void *, void *) -> IOReturn {
            ++pmIrqVisits;
            return kIOReturnSuccess;
        });
    });
    irq.join();
}

template<class Test>
static bool withBothPmFrontends(Test test)
{
    for (bool standalone : {false, true}) {
        resetFixture();
        mwx_softc sc;
        sc.sc_ic.ic_if.if_flags = IFF_UP | IFF_RUNNING;
        sc.sc_intr_admit = sc.sc_intr_mask;
        queuedPower = &sc;
        AirportMtkWlanHal hal(sc);
        PolicyMaker policy;
        NetInterface net;
        if (standalone) {
            SimpleMtkWlan app(&hal, &policy, &net);
            if (!test(app, sc, policy, standalone)) return false;
        } else {
            AirportItlwm app{&hal, &policy, &net, &net};
            if (!test(app, sc, policy, standalone)) return false;
        }
    }
    return true;
}

static bool frontendPmWrappers()
{
    return withBothPmFrontends([](auto &app, mwx_softc &sc, PolicyMaker &policy, bool standalone) {
        if (app.registerWithPolicyMaker(&policy) != 0 || policy.registrations != 1) return false;
        pmIrqVisits = 0;
        interfaceStopProbe = observePmIrq;
        threadedPower = true;
        for (unsigned ordinal : {0U, 0U, 1U, 1U}) {
            if (app.setPowerState(ordinal, &policy) != IOPMAckImplied ||
                app.pmRequested != ordinal || app.pmAchieved != ordinal || app.pmStatus != 0 ||
                policy.acks || app.frontendLifecycle.calls)
                return false;
        }
        if (app.pmPowerState != kPowerStateOn || stopped != 1 || pmIrqVisits != 1 || sc.sc_suspended)
            return false;
        return !standalone || sc.sc_ic.ic_if.if_flags == IFF_UP;
    });
}

static bool failedStopCannotPark()
{
    return withBothPmFrontends([](auto &app, mwx_softc &sc, PolicyMaker &policy, bool) {
        if (app.registerWithPolicyMaker(&policy) != 0) return false;
        stopPrepareError = kIOReturnNotReady;
        auto result = app.setPowerState(kPowerStateOff, &policy);
        return result == kIOReturnNotReady && app.pmRequested == kPowerStateOff &&
            app.pmAchieved == kPowerStateCount && app.pmPowerState == kPowerStateCount &&
            app.pmStatus == result && !policy.acks && !app.frontendLifecycle.calls &&
            !stopped && !sc.sc_suspended && sc.sc_intr_admit == sc.sc_intr_mask &&
            sc.sc_ic.ic_if.if_flags == (IFF_UP | IFF_RUNNING);
    });
}

static std::mutex pmBlockMutex;
static std::condition_variable pmBlockCv;
static bool pmBlockEntered, pmUnblock;

static void pausePmTransition()
{
    std::unique_lock<std::mutex> lock(pmBlockMutex);
    pmBlockEntered = true;
    pmBlockCv.notify_all();
    pmBlockCv.wait(lock, [] { return pmUnblock; });
}

static void releasePmTransition()
{
    std::lock_guard<std::mutex> lock(pmBlockMutex);
    pmUnblock = true;
    pmBlockCv.notify_all();
}

static bool pmInFlight(bool detach)
{
    return withBothPmFrontends([&](auto &app, mwx_softc &sc, PolicyMaker &policy, bool) {
        if (app.registerWithPolicyMaker(&policy) != 0) return false;
        pmBlockEntered = pmUnblock = false;
        interfaceStopProbe = pausePmTransition;
        threadedPower = true;
        std::atomic<bool> returned{false}, drained{false};
        IOReturn off = kIOReturnError;
        std::thread request([&] {
            off = app.setPowerState(kPowerStateOff, &policy);
            returned = true;
        });
        {
            std::unique_lock<std::mutex> lock(pmBlockMutex);
            pmBlockCv.wait(lock, [] { return pmBlockEntered; });
        }
        // In XNU the driver callback is still in flight, so the async
        // acknowledgement timeout has not started and On cannot be dispatched.
        bool blocked = !returned && policy.acks == 0;
        std::thread stop;
        if (detach) {
            stop = std::thread([&] { app.frontendLifecycle.closeAndDrain(); drained = true; });
            std::unique_lock<std::mutex> guard(app.frontendLifecycle.lock);
            app.frontendLifecycle.changed.wait(guard, [&] { return app.frontendLifecycle.closing; });
            guard.unlock();
            blocked = blocked && !drained &&
                app.setPowerState(kPowerStateOn, &policy) == kIOReturnNotAttached;
        }
        releasePmTransition();
        request.join();
        if (stop.joinable()) stop.join();
        interfaceStopProbe = nullptr;
        if (!blocked || off != IOPMAckImplied || policy.acks || !returned ||
            app.pmRequested != kPowerStateOff || app.pmAchieved != kPowerStateOff ||
            app.pmStatus != off || !sc.sc_suspended)
            return false;
        if (detach) return drained && !app.frontendLifecycle.calls;
        return app.setPowerState(kPowerStateOn, &policy) == IOPMAckImplied &&
            !policy.acks && app.pmRequested == kPowerStateOn && app.pmAchieved == kPowerStateOn;
    });
}

static bool frontendPmTeardown() { return pmInFlight(true); }
static bool frontendPmCompletionOrdering()
{
    if (!pmInFlight(false)) return false;
    return withBothPmFrontends([](auto &app, mwx_softc &, PolicyMaker &policy, bool) {
        policy.registerResult = kIOReturnNotReady;
        if (app.registerWithPolicyMaker(&policy) != kIOReturnNotReady || policy.registrations != 1)
            return false;
        if (app.setPowerState(kPowerStateCount, &policy) != kIOReturnBadArgument) return false;
        return pmGate.runAction([](OSObject *, void *arg, void *, void *, void *) -> IOReturn {
            using App = typename std::remove_reference<decltype(app)>::type;
            return static_cast<App *>(arg)->setPowerState(kPowerStateOff, nullptr);
        }, &app) == kIOReturnNotReady && !policy.acks;
    });
}
