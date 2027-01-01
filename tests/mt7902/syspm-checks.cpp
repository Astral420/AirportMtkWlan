static void resetFixture()
{
    sends = sleeps = freed = resets = deepSleep = fwOwn = disabledAspm = stopped = 0;
    taskRemoved = timeoutRemoved = fullreset = writes = reads = gated = 0;
    quiesce = unquiesce = reinitRuns = dmaResets = polls = refills = 0;
    sendError = ownError = quiesceError = unquiesceError = dmaReinitError = fwOwnError = 0;
    enableError = inits = 0;
    flrCalls = flrError = drvOwnRetryCalls = drvOwnRetryError = initHwCalls = gloWrites = 0;
    mgmtSends = mgmtOnlySends = txStarts = mgmtOnlyStarts = dataStarts = 0;
    amsduPurges = prepareRuns = outsideGateDelays = gatedDepth = 0;
    txHasRoom = true;
    lastStopDeauth = lastStopTxFull = false;
    status = 0;
    timeout = false;
    ready = reloadReady = true;
    dmaBusy = reloadRegisterInaccessible = dummyFailsInGated = gloInaccessible = false;
    flrClearsMisc = initHwFailFirst = initHwFailLeavesMisc = false;
    dummyCr = 0;
    glo = hostIntEna = pcieIntEna = mcuIntEna = 0;
    postedHost = postedMcu = dmaIndex = 0;
    queuedPower = nullptr;
    wakeOverlapProbe = nullptr;
    beforeWorker = afterWorker = beforePublication = nullptr;
    powerSleepProbe = dmaPollProbe = nullptr;
    taskAddProbe = nullptr;
    beforeRebuild = interfaceInitProbe = interfaceStopProbe = nullptr;
    onEventThread = rejectTask = deferWorker = powerQueued = legacyMode = false;
    syspmPolicyExplicit = syspmArgPresent = false;
    syspmArgValue = 0;
    nullMainGate = false;
    hostSleepDeadlineMs = 0;
    commandSleeps = 0;
    powerSleeps = 0; stopPrepareError = 0; threadedPower = false;
    req.fill(0xff);
}

static int mwx_sys_resume(mwx_softc *sc)
{
    queuedPower = sc;
    MtkMwx hal{sc};
    return hal.systemPower(false) == kIOReturnSuccess ? 0 : sc->sc_syspm_result;
}

static bool requestPublicPower(AirportItlwm &controller, PolicyMaker &policy,
    unsigned ordinal = kPowerStateOn)
{
    controller.pmRequested = UINT64_MAX;
    const auto result = controller.setPowerState(ordinal, &policy);
    return result <= IOPMAckImplied && policy.acks == 0 &&
        controller.pmRequested == ordinal && controller.pmAchieved == controller.pmPowerState &&
        controller.pmStatus == result;
}

static bool dmaRunning()
{
    return (glo & (MT_WFDMA0_GLO_CFG_TX_DMA_EN |
        MT_WFDMA0_GLO_CFG_RX_DMA_EN)) ==
        (MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN);
}

static bool ringIrqsArmed(const mwx_softc &sc)
{
    return hostIntEna == sc.sc_intr_mask && hostIntEna != 0;
}

static bool mcuIrqsArmed()
{
    return pcieIntEna == 0xff &&
        (mcuIntEna & MT_MCU_EVENT_MASK) == MT_MCU_EVENT_MASK;
}

static bool requestMatches(uint8_t suspend)
{
    const std::array<uint8_t, 16> expected{2, 0, 0, 0, 0, 0, 12, 0, suspend};
    return req == expected;
}

static void checkRequest(uint8_t suspend)
{
    assert(requestMatches(suspend));
}

static bool firmwareRejectedSuspend(int chip)
{
    resetFixture();
    mwx_softc sc;
    sc.sc_hwtype = chip;
    sc.sc_syspm_want = true;
    sc.sc_syspm_request = MWX_SYSPM_REQUEST_WAITING;
    status = 0x80000000;
    mwx_syspm_task(&sc);
    if (!requestMatches(1) || sends != 1 || freed != 1 || resets != 0 ||
        sleeps != 0)
        return false;
    return sc.sc_syspm_result == EIO && sc.sc_syspm_last_error == EIO &&
        sc.sc_syspm_failures == 1 && sc.sc_syspm_request == MWX_SYSPM_REQUEST_DONE &&
        sc.sc_syspm_last_step == MWX_SYSPM_STEP_HIF && !sc.sc_suspended &&
        !sc.sc_sys_suspended && !sc.sc_syspm_recovery && deepSleep == 0 &&
        quiesce == 0 && fwOwn == 0;
}

static bool firmwareRejectedResume(int chip, bool reloadSucceeds)
{
    resetFixture();
    mwx_softc sc;
    sc.sc_hwtype = chip;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    status = 3;
    reloadReady = reloadSucceeds;
    const int result = mwx_sys_resume(&sc);
    if (!requestMatches(0) || sends != 1 || freed != 1 || unquiesce != 1 ||
        fullreset != 1 || sc.sc_syspm_fw_reloads != 1 || disabledAspm != 2 ||
        taskRemoved != 2 || timeoutRemoved != 1 || sc.sc_suspended ||
        sc.sc_sys_suspended)
        return false;
    if (reloadSucceeds)
        return result == 0 && sc.sc_syspm_last_step == MWX_SYSPM_STEP_DONE &&
            !sc.sc_syspm_recovery && dmaRunning() && ringIrqsArmed(sc) &&
            mcuIrqsArmed();
    /*
     * A failed reload must not look like an awake, healthy wake: recovery
     * stays owed, the DMA/IRQ gate stays closed, MCU events stay deliverable.
     */
    return result == EIO && sc.sc_syspm_last_step == MWX_SYSPM_STEP_HIF &&
        sc.sc_syspm_recovery && !dmaRunning() &&
        hostIntEna == 0 && mcuIrqsArmed();
}

static bool retryAfterFailedReload()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    status = 3;
    reloadReady = false;
    if (mwx_sys_resume(&sc) != EIO || !sc.sc_syspm_recovery ||
        sc.sc_suspended || sc.sc_sys_suspended)
        return false;
    const int reloads = sc.sc_syspm_fw_reloads;
    const int sendsAfterRejection = sends;
    /* A repeated wake retries one reload; it cannot report success first. */
    if (mwx_sys_resume(&sc) != EIO || !sc.sc_syspm_recovery ||
        sc.sc_syspm_fw_reloads != reloads + 1 ||
        sends != sendsAfterRejection || hostIntEna != 0 || dmaRunning())
        return false;
    reloadReady = true;
    if (mwx_sys_resume(&sc) != 0 || sc.sc_syspm_recovery ||
        sc.sc_syspm_last_step != MWX_SYSPM_STEP_DONE ||
        sc.sc_syspm_fw_reloads != reloads + 2 || !dmaRunning() ||
        !ringIrqsArmed(sc) || !mcuIrqsArmed())
        return false;
    /* A verified recovery restores the normal fast path. */
    const int sendsBefore = sends;
    return mwx_sys_resume(&sc) == 0 && sends == sendsBefore;
}

static bool recoveryBlocksSuspend()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    status = 3;
    reloadReady = false;
    if (mwx_sys_resume(&sc) != EIO || !sc.sc_syspm_recovery)
        return false;
    resetFixture();
    sc.sc_syspm_recovery = true;
    const int writesBefore = writes;
    return mwx_sys_suspend(&sc) == ENXIO && writes == writesBefore &&
        quiesce == 0 && sends == 0 && fwOwn == 0;
}

static bool ownershipFailureKeepsGuard()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    ownError = ENXIO;
    const int result = mwx_sys_resume(&sc);
    return result == ENXIO && sc.sc_suspended && sc.sc_sys_suspended &&
        !sc.sc_syspm_recovery && sends == 0 && fullreset == 0 &&
        unquiesce == 0 && reads == 0;
}

static bool unquiesceFailureKeepsGuard()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    unquiesceError = EIO;
    dummyCr = MT_WFDMA_NEED_REINIT;
    const int result = mwx_sys_resume(&sc);
    if (result != ETIMEDOUT || !sc.sc_suspended || !sc.sc_sys_suspended ||
        fullreset != 0 || sc.sc_syspm_recovery || unquiesce != 1)
        return false;
    unquiesceError = 0;
    return mwx_sys_resume(&sc) == 0 && !sc.sc_suspended &&
        !sc.sc_sys_suspended && unquiesce == 2 && dmaRunning() &&
        ringIrqsArmed(sc);
}

static bool firmwareLostSkipsGate()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    ready = false;
    const int result = mwx_sys_resume(&sc);
    /* The stale gate is never reopened before the reload rebuilds rings. */
    return result == 0 && fullreset == 1 && unquiesce == 0 &&
        reinitRuns == 0 && !sc.sc_suspended && !sc.sc_sys_suspended &&
        !sc.sc_syspm_recovery && dmaRunning() && ringIrqsArmed(sc);
}

static bool allOnesLatchRejected()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    dummyCr = UINT32_MAX;
    const int result = mwx_sys_resume(&sc);
    /*
     * Before the fix, 0xffffffff satisfied NEED_REINIT, skipping the ring
     * rebuild and reopening DMA/IRQs over unknown rings.
     */
    if (result != 0 || reinitRuns != 1 || dmaResets != 0 || unquiesce != 0 ||
        fullreset != 1 || !dmaRunning() || !ringIrqsArmed(sc))
        return false;
    /* An unreadable latch inside the gated body must not touch the gate. */
    resetFixture();
    sc.sc_suspended = sc.sc_sys_suspended = true;
    sc.sc_syspm_recovery = false;
    sc.sc_hard_reset = false;
    dummyFailsInGated = true;
    reloadReady = false;
    if (mwx_sys_resume(&sc) != EIO || reinitRuns != 1 || dmaResets != 0 ||
        fullreset != 1 || unquiesce != 0 || !sc.sc_syspm_recovery ||
        hostIntEna != 0 || !mcuIrqsArmed())
        return false;
    reloadReady = true;
    return mwx_sys_resume(&sc) == 0 && !sc.sc_syspm_recovery &&
        dmaRunning() && ringIrqsArmed(sc);
}

static bool refillFailureKeepsTrafficDisabled()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    dmaReinitError = EIO;
    reloadReady = false;
    const int result = mwx_sys_resume(&sc);
    /*
     * The ring rebuild disabled DMA and the interrupt gates, then failed.
     * Nothing may re-arm them until a verified reload owns the rings again.
     */
    if (result != EIO || reinitRuns != 1 || dmaResets != 1 || unquiesce != 0 ||
        fullreset != 1 || dmaRunning() || hostIntEna != 0 ||
        !sc.sc_syspm_recovery || !mcuIrqsArmed())
        return false;
    reloadReady = true;
    if (mwx_sys_resume(&sc) != 0 || sc.sc_syspm_recovery || !dmaRunning() ||
        !ringIrqsArmed(sc) || !mcuIrqsArmed())
        return false;
    return sc.sc_syspm_last_step == MWX_SYSPM_STEP_DONE;
}

static bool legacyOwnershipFailure()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = true;
    MtkMwx hal{&sc};
    queuedPower = &sc;
    legacyMode = true;
    ownError = EIO;
    hal.resume();
    if (hal.systemPower(false) != kIOReturnIOError || !sc.sc_suspended ||
        !sc.sc_fw_loaded || sc.sc_hard_reset || writes || resets || fullreset)
        return false;
    ownError = 0;
    if (hal.systemPower(false) != kIOReturnSuccess || sc.sc_suspended ||
        !sc.sc_fw_loaded || sc.sc_hard_reset || resets || fullreset != 1 ||
        sends || !ringIrqsArmed(sc))
        return false;
    sc.sc_suspended = true;
    hal.resume();
    return !sc.sc_suspended && !sc.sc_fw_loaded && sc.sc_hard_reset &&
        resets == 1 && fullreset == 1;
}

static bool inaccessibleDuringReload()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    ready = false;
    reloadReady = false;
    reloadRegisterInaccessible = true;
    const int result = mwx_sys_resume(&sc);
    if (result != EIO || fullreset != 1 || sends != 0 ||
        sc.sc_syspm_last_step == MWX_SYSPM_STEP_DONE || !sc.sc_syspm_recovery ||
        !mcuIrqsArmed() || hostIntEna != 0)
        return false;
    reloadRegisterInaccessible = false;
    reloadReady = true;
    return mwx_sys_resume(&sc) == 0 && !sc.sc_syspm_recovery &&
        sc.sc_syspm_last_step == MWX_SYSPM_STEP_DONE && dmaRunning();
}

static bool airportWakeFailure()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = 1;
    ownError = EIO;
    if (!requestPublicPower(controller, policy) || controller.wakeStatus != kIOReturnIOError || inits ||
        net.messages || policy.acks != 0 || controller.stats != 1 ||
        controller.pmPowerState != kPowerStateCount || !sc.sc_suspended)
        return false;
    controller.power_state = 0;
    apple80211_power_data request{1, {1, 0, 0, 0}};
    if (controller.setPOWER(nullptr, &request) != kIOReturnIOError ||
        controller.powerRequests != 0 || controller.power_state ||
        net.messages || controller.stats != 2 || inits)
        return false;
    ownError = 0;
    return controller.setPOWER(nullptr, &request) == kIOReturnSuccess &&
        controller.powerRequests == 1 && controller.power_state == 1 &&
        net.messages == 1 && !sc.sc_suspended && inits == 1;
}

static bool airportEnableFailureRetry()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = 1;
    enableError = EIO;
    if (!requestPublicPower(controller, policy) || controller.wakeStatus != kIOReturnError || inits != 1 ||
        policy.acks != 0 || net.messages != 0 ||
        (sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)) != 0 ||
        sc.sc_suspended || sc.sc_sys_suspended)
        return false;
    /*
     * HAL init failed, so IFF_UP was cleared: the next wake retries the
     * enable instead of reporting "already up" over a dead interface.
     */
    enableError = 0;
    if (!requestPublicPower(controller, policy) || policy.acks != 0 || net.messages != 1 || inits != 2 ||
        (sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)) !=
        (IFF_UP | IFF_RUNNING))
        return false;
    /* setPOWER must propagate the same failure and gate its notification. */
    resetFixture();
    sc.sc_ic.ic_if.if_flags = 0;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    AirportMtkWlanHal hal2(sc);
    PolicyMaker policy2;
    NetInterface net2;
    AirportItlwm controller2{&hal2, &policy2, &net2, &net2};
    controller2.power_state = 0;
    enableError = EIO;
    apple80211_power_data request{1, {1, 0, 0, 0}};
    if (controller2.setPOWER(nullptr, &request) != kIOReturnError ||
        inits != 1 || controller2.power_state != 0 || net2.messages != 0 ||
        (sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)) != 0)
        return false;
    enableError = 0;
    return controller2.setPOWER(nullptr, &request) == kIOReturnSuccess &&
        inits == 2 && controller2.power_state == 1 && net2.messages == 1 &&
        (sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)) ==
        (IFF_UP | IFF_RUNNING);
}

static int overlapCalls;
static bool overlapRejected;

static void checkOverlappingAirportWake(mwx_softc *sc)
{
    ++overlapCalls;
    AirportMtkWlanHal hal(*sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    apple80211_power_data request{1, {1, 0, 0, 0}};
    const IOReturn wcl = controller.setPOWER(nullptr, &request);
    const bool wclUnchanged = controller.power_state == 0;
    controller.power_state = 1;
    controller.setPowerStateOn();
    overlapRejected &= wcl == kIOReturnNotReady && wclUnchanged &&
        controller.wakeStatus == kIOReturnNotReady && policy.acks == 0 &&
        net.messages == 0 && inits == 0;
}

static bool airportWakeOverlap()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    MtkMwx hal{&sc};
    overlapCalls = 0;
    overlapRejected = true;
    wakeOverlapProbe = checkOverlappingAirportWake;

    // HIF response, failed reload, then verified retry. The probe enters
    // through both Airport paths while the original worker is executing.
    status = 3;
    reloadReady = false;
    if (hal.systemPower(false) != kIOReturnIOError || !sc.sc_syspm_recovery ||
        overlapCalls != 2 || sc.sc_syspm_waking)
        return false;
    reloadReady = true;
    return hal.systemPower(false) == kIOReturnSuccess && overlapCalls == 3 &&
        overlapRejected && !sc.sc_syspm_recovery && !sc.sc_syspm_waking;
}

static bool powerRequestReservation(bool legacy)
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    legacyMode = legacy;
    MtkMwx hal{&sc};
    overlapCalls = 0;
    overlapRejected = true;
    beforeWorker = afterWorker = checkOverlappingAirportWake;
    if (hal.systemPower(false) != kIOReturnSuccess || overlapCalls != 2 ||
        !overlapRejected || sc.sc_syspm_request != MWX_SYSPM_REQUEST_IDLE)
        return false;

    sc.sc_suspended = sc.sc_sys_suspended = true;
    beforeWorker = afterWorker = nullptr;
    rejectTask = true;
    if (hal.systemPower(false) != kIOReturnNotAttached ||
        sc.sc_syspm_request != MWX_SYSPM_REQUEST_IDLE)
        return false;
    rejectTask = false;
    deferWorker = true;
    powerSleeps = 0;
    if (hal.systemPower(false) != kIOReturnTimeout || powerSleeps != 600 ||
        sc.sc_syspm_request != MWX_SYSPM_REQUEST_ABANDONED ||
        hal.systemPower(true) != kIOReturnNotReady)
        return false;
    runPowerWorker(&sc);
    if (sc.sc_syspm_request != MWX_SYSPM_REQUEST_IDLE || sc.sc_suspended)
        return false;

    sc.sc_suspended = sc.sc_sys_suspended = true;
    onEventThread = true;
    if (hal.systemPower(false) != kIOReturnNotReady || powerSleeps != 600 ||
        sc.sc_syspm_request != MWX_SYSPM_REQUEST_ABANDONED)
        return false;
    onEventThread = false;
    runPowerWorker(&sc);
    return sc.sc_syspm_request == MWX_SYSPM_REQUEST_IDLE &&
        hal.systemPower(false) == kIOReturnSuccess;
}

static std::mutex requestSchedule;
static std::condition_variable requestChanged;
static bool waiterSleeping, waiterMayCollect;

static void waitToCollectPowerResult()
{
    std::unique_lock<std::mutex> lock(requestSchedule);
    waiterSleeping = true;
    requestChanged.notify_one();
    requestChanged.wait(lock, [] { return waiterMayCollect; });
}

static bool independentPowerCallers()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    deferWorker = true;
    powerSleepProbe = waitToCollectPowerResult;
    waiterSleeping = waiterMayCollect = false;
    MtkMwx hal{&sc};
    IOReturn first = kIOReturnBusy;
    std::thread waiter([&] { first = hal.systemPower(false); });
    {
        std::unique_lock<std::mutex> lock(requestSchedule);
        requestChanged.wait(lock, [] { return waiterSleeping; });
    }
    const IOReturn beforePickup = hal.systemPower(true);
    runPowerWorker(&sc);
    const IOReturn beforeCollection = hal.systemPower(false);
    {
        std::lock_guard<std::mutex> lock(requestSchedule);
        waiterMayCollect = true;
        requestChanged.notify_one();
    }
    waiter.join();
    powerSleepProbe = nullptr;
    return first == kIOReturnSuccess && beforePickup == kIOReturnNotReady &&
        beforeCollection == kIOReturnNotReady && sends == 1 &&
        sc.sc_syspm_request == MWX_SYSPM_REQUEST_IDLE && !sc.sc_suspended;
}

static bool suspendWhileRecoveryIsOwed()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    status = 3;
    reloadReady = false;
    if (mwx_sys_resume(&sc) != EIO || !sc.sc_syspm_recovery)
        return false;
    queuedPower = &sc;
    MtkMwx hal{&sc};
    sc.sc_syspm_want = false;
    const int writesBefore = writes;
    return hal.systemPower(true) == kIOReturnIOError &&
        writes == writesBefore && quiesce == 0 && fwOwn == 0 &&
        sc.sc_syspm_recovery;
}

static bool faultBeforePublication(bool retained, bool ringFault)
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    ready = retained;
    dummyCr = MT_WFDMA_NEED_REINIT;
    queuedPower = &sc;
    MtkMwx hal{&sc};
    beforePublication = ringFault ? +[](mwx_softc *) { dmaIndex = 1; } : +[](mwx_softc *sc) {
        workloop.runAction([](OSObject *, void *arg, void *, void *, void *) {
            auto *sc = static_cast<mwx_softc *>(arg);
            assert(sc->sc_fw_loaded && sc->sc_intr_admit == mwx_intr_firmware_mask(sc));
            postedMcu = MT_MCU_CMD_STOP_DMA;
            return kIOReturnSuccess;
        }, &interruptHandle, sc);
    };
    if (hal.systemPower(false) != kIOReturnNotReady || !sc.sc_syspm_recovery ||
        sc.sc_intr_admit || sc.sc_syspm_request != MWX_SYSPM_REQUEST_IDLE ||
        hostIntEna || dmaRunning() || sends != int(retained))
        return false;
    beforePublication = nullptr;
    return hal.systemPower(false) == kIOReturnSuccess && ringIrqsArmed(sc) &&
        !sc.sc_syspm_wake_fault && !sc.sc_syspm_recovery;
}

static bool busyDmaAllowsGatedWork()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    dmaBusy = true;
    dmaPollProbe = [] {
        std::thread control([] {
            /* Use try_lock so a regression fails without hanging the run. */
            assert(workloop.gate.try_lock());
            workloop.runAction([](OSObject *, void *arg, void *, void *, void *) {
                const auto *sc = static_cast<const mwx_softc *>(arg);
                assert(sc->sc_intr_admit == 0 && hostIntEna == 0 && dmaBusy && !dmaRunning());
                assert(dmaResets == 0 && sc->sc_dma_rebuilding);
                return kIOReturnSuccess;
            }, &interruptHandle, queuedPower);
            workloop.gate.unlock();
        });
        control.join();
        dmaBusy = false;
    };
    if (mwx_sys_resume(&sc) || !ringIrqsArmed(sc) || polls != 1 ||
        dmaResets != 1 || refills != 3)
        return false;

    resetFixture();
    sc.sc_suspended = sc.sc_sys_suspended = true;
    dmaBusy = true;
    dmaPollProbe = [] {
        queuedPower->sc_rxq.mq_map = nullptr;
        dmaBusy = false;
    };
    return mwx_sys_resume(&sc) == EAGAIN && !ringIrqsArmed(sc) &&
        !dmaResets && !refills && sc.sc_syspm_recovery;
}

static bool activeDmaAbortsRetainedRefill()
{
    const unsigned bits[] = {MT_WFDMA0_GLO_CFG_TX_DMA_EN, MT_WFDMA0_GLO_CFG_RX_DMA_EN,
        MT_WFDMA0_GLO_CFG_TX_DMA_BUSY, MT_WFDMA0_GLO_CFG_RX_DMA_BUSY};
    static unsigned reassert;
    for (unsigned bit : bits) {
        resetFixture();
        mwx_softc sc;
        sc.sc_suspended = sc.sc_sys_suspended = true;
        reassert = bit;
        beforeRebuild = [] { glo |= reassert; };
        if (mwx_sys_resume(&sc) || dmaResets || refills || fullreset != 1 || !ringIrqsArmed(sc))
            return false;
    }
    return true;
}

static int wakeReadyEvents, wakeStoppedEvents;
static void observeWakeInit(ieee80211com *ic, int event, void *)
{
    auto *sc = static_cast<mwx_softc *>(ic->ic_if.if_softc);
    if (event == IEEE80211_EVT_DRIVER_READY) {
        assert(ringIrqsArmed(*sc) && (ic->ic_if.if_flags & IFF_RUNNING));
        ++wakeReadyEvents;
    } else if (event == IEEE80211_EVT_DRIVER_STOPPED) {
        assert(hostIntEna == 0 && !(ic->ic_if.if_flags & IFF_RUNNING));
        ++wakeStoppedEvents;
    }
}

static bool nestedInitFailureRetry(bool pm)
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    sc.sc_ic.ic_if.if_flags = IFF_UP;
    sc.sc_ic.ic_event_handler = observeWakeInit;
    queuedPower = &sc;
    wakeReadyEvents = wakeStoppedEvents = 0;
    ready = false;
    enableError = EIO;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = pm;
    apple80211_power_data request{1, {1, 0, 0, 0}};
    const bool failed = pm ? requestPublicPower(controller, policy) &&
        controller.wakeStatus == kIOReturnIOError :
        controller.setPOWER(nullptr, &request) == kIOReturnIOError;
    if (!failed || net.messages || wakeReadyEvents || wakeStoppedEvents != 1 ||
        !sc.sc_syspm_recovery || sc.sc_ic.ic_if.if_flags != IFF_UP ||
        controller.pmPowerState != kPowerStateCount || policy.acks != 0)
        return false;
    enableError = 0;
    const bool retried = pm ? requestPublicPower(controller, policy) &&
        controller.wakeStatus == kIOReturnSuccess :
        controller.setPOWER(nullptr, &request) == kIOReturnSuccess;
    return retried && policy.acks == 0 && net.messages == 1 &&
        wakeReadyEvents == 1 && wakeStoppedEvents == 1 && inits == 2;
}

static bool offAfterIncompleteOn(bool timeoutWake)
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = 1;
    deferWorker = timeoutWake;
    enableError = timeoutWake ? 0 : EIO;
    if (!requestPublicPower(controller, policy) || policy.acks != 0 || net.messages ||
        controller.wakeStatus != (timeoutWake ? kIOReturnTimeout : kIOReturnError))
        return false;
    if (timeoutWake)
        runPowerWorker(&sc);
    if (sc.sc_sys_suspended || controller.pmPowerState != kPowerStateCount)
        return false;
    deferWorker = false;
    enableError = 0;
    if (!requestPublicPower(controller, policy, kPowerStateOff) ||
        controller.sleepStatus != kIOReturnSuccess || !sc.sc_sys_suspended || policy.acks != 0)
        return false;
    return requestPublicPower(controller, policy) && policy.acks == 0 && net.messages == 1 &&
        controller.wakeStatus == kIOReturnSuccess && !sc.sc_sys_suspended;
}

static bool partialOffRemainsFailed(bool ownershipFails)
{
    resetFixture();
    mwx_softc sc;
    sc.sc_ic.ic_if.if_flags = IFF_UP | IFF_RUNNING;
    queuedPower = &sc;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = 1;
    controller.pmPowerState = kPowerStateOn;
    fwOwnError = ownershipFails ? EIO : 0;
    unquiesceError = ownershipFails ? EIO : 0;
    quiesceError = ownershipFails ? 0 : EIO;
    for (unsigned repeat = 0; repeat < 2; ++repeat) {
        if (!requestPublicPower(controller, policy, kPowerStateOff) || policy.acks != 0 ||
            controller.pmPowerState != kPowerStateCount || controller.sleepStatus != kIOReturnIOError ||
            sends != (ownershipFails ? 2 : 1) || fwOwn != int(ownershipFails) || sc.sc_ic.ic_if.if_flags || !sc.sc_sys_suspended)
            return false;
    }
    fwOwnError = unquiesceError = quiesceError = 0;
    if (!requestPublicPower(controller, policy) || controller.wakeStatus != kIOReturnSuccess ||
        !ringIrqsArmed(sc) || policy.acks != 0)
        return false;
    return requestPublicPower(controller, policy, kPowerStateOff) && policy.acks == 0 &&
        controller.sleepStatus == kIOReturnSuccess && sc.sc_sys_suspended;
}

static bool oppositeInterfaceRequestsDoNotMutate()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    sc.sc_ic.ic_if.if_flags = IFF_UP;
    sc.sc_ic.ic_wcl_mac_reconfig = true;
    queuedPower = &sc;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    WatchdogTimer watchdog;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = 1;
    controller.watchdogTimer = &watchdog;
    static AirportItlwm *nested;
    nested = &controller;
    interfaceInitProbe = [] {
        apple80211_power_data off{1, {0, 0, 0, 0}};
        assert(nested->setPOWER(nullptr, &off) == kIOReturnNotReady);
        auto *ic = nested->fHalService->get80211Controller();
        assert(ic->ic_if.if_flags == IFF_UP && ic->ic_wcl_mac_reconfig);
        assert(nested->power_state && !nested->fNetIf->messages && nested->watchdogTimer->enabled);
    };
    if (!requestPublicPower(controller, policy) || controller.wakeStatus != kIOReturnSuccess ||
        policy.acks != 0 || controller.pmPowerState != kPowerStateOn || sc.sc_ic.ic_if.if_flags != (IFF_UP | IFF_RUNNING))
        return false;
    interfaceInitProbe = nullptr;
    if (controller.setPowerState(kPowerStateOn, &policy) != IOPMAckImplied || policy.acks) return false;
    interfaceStopProbe = [] {
        assert(nested->enableAdapter(nested->bsdInterface) == kIOReturnNotReady);
        assert(nested->fHalService->com->sc_iface_changing && nested->watchdogTimer->enabled);
    };
    int priorCancels = watchdog.cancels;
    apple80211_power_data off{1, {0, 0, 0, 0}};
    return controller.setPOWER(nullptr, &off) == kIOReturnSuccess && !controller.power_state &&
        !sc.sc_ic.ic_if.if_flags && !watchdog.enabled && watchdog.cancels == priorCancels + 1;
}

static bool associatedShutdownIsGated(bool associated, bool txFull)
{
    resetFixture();
    mwx_softc sc;
    sc.sc_ic.ic_if.if_flags = IFF_UP | IFF_RUNNING;
    sc.sc_intr_pending = 1;
    if (associated) {
        sc.sc_ic.ic_state = IEEE80211_S_RUN;
        sc.sc_sta_added = 1;
        sc.sc_ic.ic_opmode = IEEE80211_M_STA;
        sc.sc_ic.ic_bss = reinterpret_cast<void *>(1);
    }
    txHasRoom = !txFull;
    queuedPower = &sc;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = 1;
    controller.pmPowerState = kPowerStateOn;
    if (!requestPublicPower(controller, policy, kPowerStateOff))
        return false;
    /*
     * One gated prepare, one bounded worker, output closed, pending IRQ
     * work and partial A-MSDU cleared while the gate was held.
     */
    if (prepareRuns != 1 || stopped != 1 || sc.sc_intr_pending != 0 ||
        amsduPurges != 1 || sc.sc_ic.ic_if.if_flags != 0 ||
        sc.sc_ic.ic_xflags != 0) {
        printf("associated=%d full=%d prepare=%d stopped=%d pending=%u purge=%d flags=%x xflags=%x mgmt=%d mgmtOnly=%d tx=%d mgmtTx=%d dataTx=%d delay=%d\n",
            associated, txFull, prepareRuns, stopped, sc.sc_intr_pending,
            amsduPurges, sc.sc_ic.ic_if.if_flags, sc.sc_ic.ic_xflags,
            mgmtSends, mgmtOnlySends, txStarts, mgmtOnlyStarts, dataStarts,
            outsideGateDelays);
        return false;
    }
    if (!associated)
        return !lastStopDeauth && !lastStopTxFull && mgmtSends == 0 &&
            txStarts == 0 && outsideGateDelays == 0 && dataStarts == 0;
    if (!lastStopDeauth || outsideGateDelays != 1)
        return false;
    if (txFull)
        return lastStopTxFull && mgmtSends == 0 && txStarts == 0 &&
            dataStarts == 0;
    return !lastStopTxFull && mgmtSends == 1 && mgmtOnlySends == 1 &&
        txStarts == 1 && mgmtOnlyStarts == 1 && dataStarts == 0;
}

static bool inGateSetPowerAwake(int chip)
{
    resetFixture();
    mwx_softc sc;
    sc.sc_hwtype = chip;
    queuedPower = &sc;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = 0;
    apple80211_power_data onReq{1, {1, 0, 0, 0}};
    bool stillGated = false;
    const IOReturn res = workloop.runAction([](OSObject *, void *a, void *b, void *c, void *) -> IOReturn {
        auto *ctrl = static_cast<AirportItlwm *>(a);
        auto *req = static_cast<apple80211_power_data *>(b);
        assert(workloop.inGate() && !workloop.onThread());
        IOReturn r = ctrl->setPOWER(nullptr, req);
        *static_cast<bool *>(c) = workloop.inGate();
        return r;
    }, &interruptHandle, &controller, &onReq, &stillGated);
    return res == kIOReturnSuccess && stillGated && !workloop.inGate() &&
        inits == 1 && powerSleeps == 0 && controller.power_state == 1 &&
        controller.powerRequests == 1 && controller.stats == 1 &&
        net.messages == 1 &&
        (sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)) == (IFF_UP | IFF_RUNNING);
}

static bool inGateSetPowerSuspended(int chip)
{
    resetFixture();
    mwx_softc sc;
    sc.sc_hwtype = chip;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = 0;
    static std::thread *asyncWorker;
    std::thread worker;
    asyncWorker = &worker;
    taskAddProbe = [](mwx_softc *target) {
        *asyncWorker = std::thread([target] {
            /* Wait until commandSleep releases the gate, then inject one spurious wakeup. */
            workloop.runAction([](OSObject *, void *arg, void *, void *, void *) -> IOReturn {
                auto *s = static_cast<mwx_softc *>(arg);
                assert(s->sc_syspm_request == MWX_SYSPM_REQUEST_WAITING);
                pmGate.commandWakeup(s);
                return kIOReturnSuccess;
            }, &interruptHandle, target);
            runPowerWorker(target);
        });
    };
    apple80211_power_data onReq{1, {1, 0, 0, 0}};
    bool stillGated = false;
    int sleepsBeforeEnable = 0;
    interfaceInitProbe = nullptr;
    const IOReturn res = workloop.runAction([](OSObject *, void *a, void *b, void *c, void *) -> IOReturn {
        auto *ctrl = static_cast<AirportItlwm *>(a);
        auto *req = static_cast<apple80211_power_data *>(b);
        assert(workloop.inGate() && !workloop.onThread());
        IOReturn r = ctrl->setPOWER(nullptr, req);
        *static_cast<bool *>(c) = workloop.inGate();
        return r;
    }, &interruptHandle, &controller, &onReq, &stillGated);
    if (worker.joinable())
        worker.join();
    taskAddProbe = nullptr;
    sleepsBeforeEnable = commandSleeps;
    return res == kIOReturnSuccess && stillGated && !workloop.inGate() &&
        powerSleeps == 0 && sleepsBeforeEnable >= 2 && sends == 1 &&
        !sc.sc_suspended && !sc.sc_sys_suspended && !sc.sc_syspm_recovery &&
        sc.sc_syspm_request == MWX_SYSPM_REQUEST_IDLE &&
        dmaRunning() && ringIrqsArmed(sc) && mcuIrqsArmed() &&
        inits == 1 && controller.power_state == 1 &&
        controller.powerRequests == 1 && controller.stats == 1 &&
        net.messages == 1 &&
        (sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)) == (IFF_UP | IFF_RUNNING);
}

static bool inGateSetPowerTimeoutAndNullGate()
{
    resetFixture();
    mwx_softc sc;
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    deferWorker = true;
    hostSleepDeadlineMs = 25;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = 0;
    apple80211_power_data onReq{1, {1, 0, 0, 0}};
    bool stillGated = false;
    const IOReturn timedOut = workloop.runAction([](OSObject *, void *a, void *b, void *c, void *) -> IOReturn {
        auto *ctrl = static_cast<AirportItlwm *>(a);
        auto *req = static_cast<apple80211_power_data *>(b);
        IOReturn r = ctrl->setPOWER(nullptr, req);
        *static_cast<bool *>(c) = workloop.inGate();
        return r;
    }, &interruptHandle, &controller, &onReq, &stillGated);
    if (timedOut != kIOReturnTimeout || !stillGated || workloop.inGate() ||
        powerSleeps != 0 || commandSleeps != 1 || inits != 0 ||
        controller.power_state != 0 || net.messages != 0 ||
        sc.sc_syspm_request != MWX_SYSPM_REQUEST_ABANDONED)
        return false;
    runPowerWorker(&sc);
    if (sc.sc_syspm_request != MWX_SYSPM_REQUEST_IDLE || sc.sc_suspended)
        return false;

    /* Missing main command gate rejects in-gate non-event-thread callers before submission. */
    resetFixture();
    sc.sc_suspended = sc.sc_sys_suspended = true;
    queuedPower = &sc;
    nullMainGate = true;
    MtkMwx halNull{&sc};
    stillGated = false;
    const IOReturn noGate = workloop.runAction([](OSObject *, void *a, void *b, void *, void *) -> IOReturn {
        auto *h = static_cast<MtkMwx *>(a);
        IOReturn r = h->systemPower(false);
        *static_cast<bool *>(b) = workloop.inGate();
        return r;
    }, &interruptHandle, &halNull, &stillGated);
    return noGate == kIOReturnNotReady && stillGated && !powerQueued &&
        sc.sc_syspm_request == MWX_SYSPM_REQUEST_IDLE;
}

static bool mt7902DefaultLegacySyspm()
{
    // 1. MT7902 default (boot-arg absent): legacy stop + wake reload, zero HIF sends
    resetFixture();
    syspmPolicyExplicit = true;
    mwx_softc sc;
    sc.sc_hwtype = MWX_HW_MT7902;
    sc.sc_ic.ic_if.if_flags = IFF_UP | IFF_RUNNING;
    queuedPower = &sc;
    if (mwx_syspm_enabled(&sc))
        return false;
    AirportMtkWlanHal hal(sc);
    PolicyMaker policy;
    NetInterface net;
    AirportItlwm controller{&hal, &policy, &net, &net};
    controller.power_state = 1;
    controller.pmPowerState = kPowerStateOn;
    if (!requestPublicPower(controller, policy, kPowerStateOff) ||
        controller.sleepStatus != kIOReturnSuccess || sends != 0 ||
        !sc.sc_suspended || sc.sc_sys_suspended || sc.sc_syspm_failures != 0 ||
        sc.sc_syspm_suspends != 1)
        return false;
    if (!requestPublicPower(controller, policy, kPowerStateOn) ||
        controller.wakeStatus != kIOReturnSuccess || sends != 0 ||
        fullreset != 1 || sc.sc_syspm_fw_reloads != 1 ||
        sc.sc_syspm_resumes != 1 || sc.sc_syspm_failures != 0 ||
        sc.sc_suspended || sc.sc_sys_suspended || !ringIrqsArmed(sc) ||
        !dmaRunning() || inits != 1 || net.messages != 1 ||
        (sc.sc_ic.ic_if.if_flags & (IFF_UP | IFF_RUNNING)) != (IFF_UP | IFF_RUNNING))
        return false;

    // 2. MT7902 explicit amtk_syspm=1 diagnostic override still enables HIF suspend/resume
    resetFixture();
    syspmPolicyExplicit = true;
    syspmArgPresent = true;
    syspmArgValue = 1;
    sc = mwx_softc{};
    sc.sc_hwtype = MWX_HW_MT7902;
    sc.sc_ic.ic_if.if_flags = IFF_UP | IFF_RUNNING;
    queuedPower = &sc;
    if (!mwx_syspm_enabled(&sc))
        return false;
    MtkMwx hifHal{&sc};
    if (hifHal.systemPower(true) != kIOReturnSuccess || sends != 1 ||
        !sc.sc_sys_suspended || fullreset != 0)
        return false;
    if (hifHal.systemPower(false) != kIOReturnSuccess || sends != 2 ||
        sc.sc_sys_suspended || fullreset != 0)
        return false;

    // 3. MT7902 explicit amtk_syspm=0 stays legacy
    resetFixture();
    syspmPolicyExplicit = true;
    syspmArgPresent = true;
    syspmArgValue = 0;
    sc.sc_hwtype = MWX_HW_MT7902;
    if (mwx_syspm_enabled(&sc))
        return false;

    // 4. MT7921 and MT7922 default (boot-arg absent): HIF suspend/resume unchanged
    for (int chip : {MWX_HW_MT7921, MWX_HW_MT7922}) {
        resetFixture();
        syspmPolicyExplicit = true;
        mwx_softc c;
        c.sc_hwtype = chip;
        c.sc_ic.ic_if.if_flags = IFF_UP | IFF_RUNNING;
        queuedPower = &c;
        if (!mwx_syspm_enabled(&c))
            return false;
        MtkMwx h{&c};
        if (h.systemPower(true) != kIOReturnSuccess || sends != 1 ||
            !c.sc_sys_suspended || fullreset != 0)
            return false;
        if (h.systemPower(false) != kIOReturnSuccess || sends != 2 ||
            c.sc_sys_suspended || fullreset != 0)
            return false;

        // 5. MT7921 and MT7922 explicit amtk_syspm=0 opt-out still uses legacy
        resetFixture();
        syspmPolicyExplicit = true;
        syspmArgPresent = true;
        syspmArgValue = 0;
        c = mwx_softc{};
        c.sc_hwtype = chip;
        c.sc_ic.ic_if.if_flags = IFF_UP | IFF_RUNNING;
        queuedPower = &c;
        if (mwx_syspm_enabled(&c))
            return false;
        MtkMwx hLegacy{&c};
        if (hLegacy.systemPower(true) != kIOReturnSuccess || sends != 0 ||
            !c.sc_suspended || c.sc_sys_suspended)
            return false;
        if (hLegacy.systemPower(false) != kIOReturnSuccess || sends != 0 ||
            fullreset != 1 || c.sc_syspm_fw_reloads != 1)
            return false;
    }
    return true;
}

static bool mt7902ProposalESuspendParkAndFlrEscalation()
{
    /* Hunk E1: MT7902 legacy suspend parks WFDMA TX/RX; 7921/7922 leave GLO_CFG untouched. */
    resetFixture();
    mwx_softc sc7902;
    sc7902.sc_hwtype = MWX_HW_MT7902;
    glo = MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN;
    if (mwx_suspend_legacy(&sc7902) != 0 || !sc7902.sc_suspended || dmaRunning())
        return false;

    resetFixture();
    mwx_softc sc7902BadBar;
    sc7902BadBar.sc_hwtype = MWX_HW_MT7902;
    glo = MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN;
    gloInaccessible = true;
    const int gloWritesBefore = gloWrites;
    if (mwx_suspend_legacy(&sc7902BadBar) != 0 || !sc7902BadBar.sc_suspended ||
        !dmaRunning() || gloWrites != gloWritesBefore)
        return false;

    for (int chip : {MWX_HW_MT7921, MWX_HW_MT7922}) {
        resetFixture();
        mwx_softc scOther;
        scOther.sc_hwtype = chip;
        glo = MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN;
        if (mwx_suspend_legacy(&scOther) != 0 || !scOther.sc_suspended || !dmaRunning())
            return false;
    }

    /* Hunk E3a: MT7902 fullreset retry escalates to DMA disable + PCIe FLR on stale misc. */
    resetFixture();
    mwx_softc scFlr;
    scFlr.sc_hwtype = MWX_HW_MT7902;
    initHwFailFirst = true;
    initHwFailLeavesMisc = true;
    flrClearsMisc = true;
    reloadReady = true;
    if (mwx_fullreset(&scFlr, nullptr) != 0 || flrCalls != 1 ||
        drvOwnRetryCalls != 1 || initHwCalls != 2 || !scFlr.sc_fw_loaded)
        return false;

    /* Hunk E3b: MT7902 fullreset retry does NOT call FLR when misc == 0. */
    resetFixture();
    mwx_softc scCleanMisc;
    scCleanMisc.sc_hwtype = MWX_HW_MT7902;
    initHwFailFirst = true;
    initHwFailLeavesMisc = false;
    reloadReady = true;
    if (mwx_fullreset(&scCleanMisc, nullptr) != 0 || flrCalls != 0 ||
        drvOwnRetryCalls != 1 || initHwCalls != 2 || !scCleanMisc.sc_fw_loaded)
        return false;

    /* Hunk E3c: MT7902 fullreset retry does NOT call FLR when misc == UINT32_MAX. */
    resetFixture();
    mwx_softc scInaccessible;
    scInaccessible.sc_hwtype = MWX_HW_MT7902;
    initHwFailFirst = true;
    reloadRegisterInaccessible = true;
    reloadReady = false;
    if (mwx_fullreset(&scInaccessible, nullptr) == 0 || flrCalls != 0 ||
        drvOwnRetryCalls != 1 || initHwCalls != 2)
        return false;

    /* Hunk E3d: MT7902 fullreset retry stops before attempt 2 if driver-own fails. */
    resetFixture();
    mwx_softc scOwnFail;
    scOwnFail.sc_hwtype = MWX_HW_MT7902;
    initHwFailFirst = true;
    initHwFailLeavesMisc = true;
    flrClearsMisc = true;
    drvOwnRetryError = EIO;
    if (mwx_fullreset(&scOwnFail, nullptr) != EIO || flrCalls != 1 ||
        drvOwnRetryCalls != 1 || initHwCalls != 1 || scOwnFail.sc_fw_loaded)
        return false;

    /* Hunk E3e: MT7921/MT7922 fullreset retry never triggers FLR or MT7902 drv-own retry. */
    for (int chip : {MWX_HW_MT7921, MWX_HW_MT7922}) {
        resetFixture();
        mwx_softc scParity;
        scParity.sc_hwtype = chip;
        initHwFailFirst = true;
        initHwFailLeavesMisc = true;
        reloadReady = true;
        if (mwx_fullreset(&scParity, nullptr) != 0 || flrCalls != 0 ||
            drvOwnRetryCalls != 0 || initHwCalls != 2 || !scParity.sc_fw_loaded)
            return false;
    }

    /* B1-Fix-1A: mwx_fullreset keeps sc_resetting == 1 across mwx_init() and clears it after return. */
    for (int chip : {MWX_HW_MT7902, MWX_HW_MT7921, MWX_HW_MT7922}) {
        resetFixture();
        mwx_softc scReset;
        scReset.sc_hwtype = chip;
        scReset.sc_ic.ic_if.if_flags = IFF_UP | IFF_RUNNING;
        reloadReady = true;
        static int observedInInit;
        observedInInit = -1;
        static mwx_softc *probedSc;
        probedSc = &scReset;
        interfaceInitProbe = [] { observedInInit = probedSc->sc_resetting; };
        bool initStarted = false;
        if (mwx_fullreset(&scReset, &initStarted) != 0 || !initStarted ||
            observedInInit != 1 || scReset.sc_resetting != 0)
            return false;
        interfaceInitProbe = nullptr;
    }
    return true;
}

int main()
{
    for (int chip : {7902, 7922}) {
        resetFixture();
        mwx_softc sc;
        sc.sc_hwtype = chip;
        sc.sc_ic.ic_if.if_flags = IFF_RUNNING;
        assert(mwx_sys_suspend(&sc) == 0);
        checkRequest(1);
        assert(stopped == 1 && deepSleep == (chip != 7902) && fwOwn == 1);
        /* One gated stop prepare plus one gated quiesce. */
        assert(quiesce == 1 && gated == 2 && polls == 1);
        assert(!dmaRunning() && hostIntEna == 0 && pcieIntEna == 0);
        assert(sc.sc_suspended && sc.sc_sys_suspended &&
            sc.sc_syspm_last_step == MWX_SYSPM_STEP_DONE &&
            !sc.sc_syspm_recovery);
        assert(mwx_sys_resume(&sc) == 0);
        checkRequest(0);
        assert(sends == 2 && freed == 2 && resets == 0 && fullreset == 0);
        assert(reinitRuns == 1 && dmaResets == 1 && unquiesce == 1);
        assert(dmaRunning() && ringIrqsArmed(sc) && mcuIrqsArmed());
        assert(!sc.sc_suspended && !sc.sc_sys_suspended &&
            sc.sc_syspm_last_step == MWX_SYSPM_STEP_DONE);
    }
    puts("PASS HIF request bytes, gated DMA/IRQ transitions on MT7902 and MT7922");

    resetFixture();
    mwx_softc sc;
    sendError = ENOBUFS;
    assert(mwx_sys_suspend(&sc) == ENOBUFS);
    assert(freed == 0 && quiesce == 0 && fwOwn == 0 && !sc.sc_suspended);
    sendError = 0;
    timeout = true;
    assert(mwx_sys_suspend(&sc) == ETIMEDOUT);
    assert(sc.sc_mcu_timeouts == 1 && sleeps == 300 && resets == 1);
    assert(quiesce == 0 && fwOwn == 0 && !sc.sc_suspended);
    ownError = ENXIO;
    assert(mwx_sys_suspend(&sc) == ENXIO);
    assert(sends == 2 && sc.sc_syspm_last_step == MWX_SYSPM_STEP_DRV_OWN);
    puts("PASS enqueue failure, bounded wait timeout and driver ownership error");

    resetFixture();
    status = 3;
    std::array<uint8_t, 16> command{};
    assert(mwx_mcu_send_wait(&sc, MCU_UNI_CMD_HIF_CTRL, command.data(), command.size()) == EIO);
    puts("PASS common wait rejects non-zero UNI status (upstream 57eb78f)");

    int failed = 0;
    for (int chip : {7902, 7922}) {
        const bool suspend = firmwareRejectedSuspend(chip);
        const bool resume = firmwareRejectedResume(chip, true);
        const bool failedReload = firmwareRejectedResume(chip, false);
        printf("MT%d firmware rejection: suspend=%s resume=%s reload-error=%s\n",
            chip, suspend ? "PASS" : "FAIL", resume ? "PASS" : "FAIL",
            failedReload ? "PASS" : "FAIL");
        failed += !suspend + !resume + !failedReload;
    }
    const struct { const char *name; bool passed; } wake[] = {
        {"real frontend PM wrappers", frontendPmWrappers()},
        {"controlling-driver completion before next callback", frontendPmCompletionOrdering()},
        {"failed stop never parks either product", failedStopCannotPark()},
        {"active controlling-driver callback and teardown", frontendPmTeardown()},
        {"repeated wake retries failed reload", retryAfterFailedReload()},
        {"recovery blocks suspect suspend", recoveryBlocksSuspend()},
        {"driver ownership failure", ownershipFailureKeepsGuard()},
        {"unquiesce failure keeps guard", unquiesceFailureKeepsGuard()},
        {"firmware lost skips stale gate", firmwareLostSkipsGate()},
        {"all-ones reinit latch rejected", allOnesLatchRejected()},
        {"refill failure keeps DMA/IRQ off", refillFailureKeepsTrafficDisabled()},
        {"legacy wake ownership failure", legacyOwnershipFailure()},
        {"inaccessible register during reload", inaccessibleDuringReload()},
        {"suspend while recovery is owed", suspendWhileRecoveryIsOwed()},
        {"Airport acknowledgement and retry after failure", airportWakeFailure()},
        {"Airport enable failure stays retryable", airportEnableFailureRetry()},
        {"Airport overlapping wait and reload reject premature success", airportWakeOverlap()},
        {"request reservation covers submission, collection, timeout and event thread",
            powerRequestReservation(false)},
        {"legacy mode uses the bounded shared reservation", powerRequestReservation(true)},
        {"two callers cannot overwrite a pending direction or completed result",
            independentPowerCallers()},
        {"retained wake refuses pending SER before IRQ publication", faultBeforePublication(true, false)},
        {"retained wake refuses pending RX fault before IRQ publication", faultBeforePublication(true, true)},
        {"reload wake refuses pending SER before IRQ publication", faultBeforePublication(false, false)},
        {"reload wake refuses pending RX fault before IRQ publication", faultBeforePublication(false, true)},
        {"retained DMA polls outside the IRQ gate and revalidates before refill",
            busyDmaAllowsGatedWork()},
        {"WCL entry retries failed nested initialization", nestedInitFailureRetry(false)},
        {"same PM On ordinal retries failed nested initialization", nestedInitFailureRetry(true)},
        {"Off runs after enable failure leaves the HAL awake", offAfterIncompleteOn(false)},
        {"Off runs after an abandoned wake completes", offAfterIncompleteOn(true)},
        {"partial Off quiesce failure remains visible through retry", partialOffRemainsFailed(false)},
        {"partial Off ownership failure remains visible through retry", partialOffRemainsFailed(true)},
        {"WCL and PM Off preserve an active wake, and enable preserves an active disable",
            oppositeInterfaceRequestsDoNotMutate()},
        {"associated PM Off deauth and output cutoff share the IRQ gate",
            associatedShutdownIsGated(true, false)},
        {"associated PM Off full TX ring is a bounded failed send",
            associatedShutdownIsGated(true, true)},
        {"PM Off without an association sends no deauth",
            associatedShutdownIsGated(false, false)},
        {"all four newly asserted EN or BUSY bits block retained refill", activeDmaAbortsRetainedRefill()},
        {"in-gate setPOWER(1) while awake enables MT7902", inGateSetPowerAwake(7902)},
        {"in-gate setPOWER(1) while awake enables MT7922", inGateSetPowerAwake(7922)},
        {"in-gate setPOWER(1) while suspended wakes via commandSleep on MT7902", inGateSetPowerSuspended(7902)},
        {"in-gate setPOWER(1) while suspended wakes via commandSleep on MT7922", inGateSetPowerSuspended(7922)},
        {"in-gate setPOWER(1) timeout abandons cleanly and missing gate rejects",
            inGateSetPowerTimeoutAndNullGate()},
        {"MT7902 defaults to legacy stop+reload syspm while MT7921/7922 keep HIF default",
            mt7902DefaultLegacySyspm()},
        {"MT7902 Proposal E parks DMA on legacy suspend and escalates FLR on stale fullreset misc",
            mt7902ProposalESuspendParkAndFlrEscalation()},
    };
    for (const auto &check : wake) {
        printf("%s wake %s\n", check.passed ? "PASS" : "FAIL", check.name);
        failed += !check.passed;
    }
    return failed != 0;
}
