//
//  MtkMwx.hpp
//  SimpleMtkWlan
//
//  Created by laobamac (王孝慈) on 2026/5/17.
//  Copyright © 2026 laobamac (王孝慈). All rights reserved.
//

/*
 * MediaTek MT7922 HAL for SimpleMtkWlan.
 *
 * The driver body is ported from OpenBSD if_mwx.  This header only exposes
 * the SimpleMtkWlan HAL boundary; OpenBSD driver internals stay in MtkMwx.cpp.
 */

#ifndef MtkMwx_hpp
#define MtkMwx_hpp

#include <compat.h>
#include <HAL/MtkHalService.hpp>
#include <HAL/MtkDriverInfo.hpp>
#include <HAL/MtkDriverController.hpp>

/*
 * The HAL-side AWDL engine (channel visiting, peer radio, off-channel task)
 * was written for Tahoe and gated to __MAC_26_0, which left Sequoia's
 * getAwdlChannel() returning 0: awdl0 came up but never learned the channel,
 * so no AW availability-window-start event was ever posted and AirDrop saw no
 * peers. The engine is OS-agnostic (MtkAwdl:: / MwxOffchannel), so build it
 * for Sequoia as well.
 */
#if defined(MTK_NATIVE_AWDL) && defined(AIRPORT_WCL) && \
    (__IO80211_TARGET == __MAC_26_0 || __IO80211_TARGET == __MAC_15_2)
#define MTK_AWDL_HAL 1
#endif

struct mwx_softc;
struct pci_attach_args;

// Frontend reconciliation after a MAC change owns two ordered operations:
// drain output, then reconcile link state. Each returns kIOReturnSuccess only
// when that operation is complete; any other status means it must be retried,
// and the status is reported as-is, never used to decide what to resume.
enum { MWX_PUB_NONE, MWX_PUB_STANDARD, MWX_PUB_DIRECT };
struct mwx_reconcile_state {
    bool latched;      // written only by the frontend's gated latch step
    uint8_t pub;       // link-down publication obligation, latched once
    bool status_set;   // link-status bookkeeping succeeded
    bool pub_done;     // written only after a successful publication
};
struct mwx_mac_stop_ops {
    void *context;
    IOReturn (*drain)(void *context);   // watchdog stop + output-thread stop
    IOReturn (*reconcile)(void *context, struct mwx_reconcile_state *state);
    OSObject *frontend;   // retained by the deferred owner for its lifetime; may be NULL
};
enum mwx_mac_step { MWX_STEP_DRAIN, MWX_STEP_RECONCILE, MWX_STEP_RELEASE };

// This admission/completion state belongs to the controller, not the retiring
// HAL. Its lock lives from init to free; wait gates remain attached through
// every stop caller's commandSleep reacquisition.
class MtkMwxLifecycle {
public:
    IOLock *lock = nullptr;
    IOWorkLoop *mainLoop = nullptr, *providerLoop = nullptr;
    IOCommandGate *mainWait = nullptr, *providerWait = nullptr;
    bool closing = false, stopping = false, stopped = false;
    bool mainAttached = false, providerAttached = false;
    unsigned calls = 0;

    bool init() { lock = IOLockAlloc(); return lock != nullptr; }
    bool prepare(OSObject *owner, IOWorkLoop *main, IOWorkLoop *provider) {
        mainLoop = main;
        providerLoop = provider != main ? provider : nullptr;
        if (mainLoop) mainLoop->retain();
        if (providerLoop) providerLoop->retain();
        if (mainLoop) {
            mainWait = IOCommandGate::commandGate(owner);
            if (!mainWait || mainLoop->addEventSource(mainWait) != kIOReturnSuccess)
                return false;
            mainAttached = true;
        }
        if (providerLoop) {
            providerWait = IOCommandGate::commandGate(owner);
            if (!providerWait || providerLoop->addEventSource(providerWait) != kIOReturnSuccess)
                return false;
            providerAttached = true;
        }
        return true;
    }
    bool enter() {
        if (!lock) return false;
        IOLockLock(lock);
        bool admitted = !closing;
        if (admitted) ++calls;
        IOLockUnlock(lock);
        return admitted;
    }
    void leave() {
        IOLockLock(lock);
        --calls;
        IOLockWakeup(lock, this, false);
        IOLockUnlock(lock);
    }
    void closeAndDrain() {
        if (!lock) return;
        IOLockLock(lock);
        closing = true;
        IOLockUnlock(lock);
        wait(false);
    }
    // Closure precedes the first HAL/resource lookup in stop.
    bool claimStop() {
        IOLockLock(lock);
        closing = true;
        bool owner = !stopping;
        stopping = true;
        IOLockUnlock(lock);
        return owner;
    }
    IOCommandGate *heldGate() {
        if (mainLoop && mainLoop->inGate()) return mainWait;
        if (providerLoop && providerLoop->inGate()) return providerWait;
        return nullptr;
    }
    void wait(bool completion) {
        IOCommandGate *gate = heldGate();
        if (gate) {
            // IOCommandGate sleep opens and restores the actual held loop's
            // recursive gate. Never remove this event source during stop.
            gate->runAction([](OSObject *, void *arg, void *which, void *, void *) -> IOReturn {
                auto *state = (MtkMwxLifecycle *)arg;
                for (;;) {
                    IOLockLock(state->lock);
                    bool done = which ? state->stopped : state->calls == 0;
                    IOLockUnlock(state->lock);
                    if (done) break;
                    uint64_t deadline;
                    clock_interval_to_deadline(10, kMillisecondScale, &deadline);
                    state->heldGate()->commandSleep(state, deadline, THREAD_UNINT);
                }
                return kIOReturnSuccess;
            }, this, completion ? this : nullptr);
        } else {
            IOLockLock(lock);
            while (completion ? !stopped : calls != 0)
                IOLockSleep(lock, this, THREAD_UNINT);
            IOLockUnlock(lock);
        }
    }
    void finishStop() {
        IOLockLock(lock);
        stopped = true;
        IOLockWakeup(lock, this, false);
        IOLockUnlock(lock);
    }
    void free() {
        if (mainWait) { if (mainAttached) mainLoop->removeEventSource(mainWait); mainWait->release(); }
        if (providerWait) { if (providerAttached) providerLoop->removeEventSource(providerWait); providerWait->release(); }
        if (mainLoop) mainLoop->release();
        if (providerLoop) providerLoop->release();
        if (lock) IOLockFree(lock);
    }
};

class MtkMwx : public MtkHalService, MtkDriverInfo, MtkDriverController {
    OSDeclareDefaultStructors(MtkMwx)

public:
    bool attach(IOPCIDevice *device) override;
    void detach(IOPCIDevice *device) override;
    IOReturn enable(IONetworkInterface *interface) override;
    IOReturn disable(IONetworkInterface *interface) override;
    // Every publication, including replay, owns the snapshot until finish.
    IOReturn reserveMacChange(const uint8_t *address, uint32_t addrBytes,
        uint32_t *token, uint8_t *previous = nullptr, bool *wasRunning = nullptr,
        bool *replay = nullptr, const struct mwx_mac_stop_ops *ops = nullptr);
    IOReturn stopInterfaceOwned(uint32_t token);
    IOReturn startInterfaceOwned(uint32_t token, bool restoring = false);
    IOReturn finishMacChange(uint32_t token, bool commit, bool repair = false);
    bool dataOutputAllowed() const;
    // Scoped frontend lifetime, including caller-side publication after a wait.
    IOReturn beginFrontendCall();
    void endFrontendCall();
    bool onFrontendWorker() const;
    void closeFrontendCalls();
    bool drainFrontendCalls();
    IOReturn legacyPower(bool suspend);
    IOReturn runInterfaceWork(uint32_t token, bool start, bool restoring = false);
    IOCommandGate *interfaceCommandGate() { return getMainCommandGate(); }
    struct ieee80211com *get80211Controller() override;
    MtkDriverInfo *getDriverInfo() override;
    MtkDriverController *getDriverController() override;
    void free() override;

    const char *getFirmwareVersion() override;
    int16_t getBSSNoise() override;
    bool is5GBandSupport() override;
    bool isMT7922() override;
    bool isMT7902() override;
    int getTxNSS() override;
    const char *getFirmwareName() override;
    UInt32 supportedFeatures() override;
    const char *getFirmwareCountryCode() override;
    uint32_t getTxQueueSize() override;
    uint32_t getRxRateKbps() override;
    int getRxRateMcs() override;

    void clearScanningFlags() override;
    void debugPoll() override;
#if defined(MTK_AWDL_HAL)
    IOReturn transmitAwdlAnnouncement(const uint8_t *, size_t, MtkAwdl::TxKind, uint8_t, bool) override;
    void flushAwdlData() override;
    uint8_t getAwdlChannel(bool &allowed, uint8_t *visitHome = nullptr, uint8_t *windowChannel = nullptr) override;
    void serviceAwdlSlots(const uint8_t *, const MtkAwdl::VisitIntent * = nullptr) override;
    bool readAwdlAnnouncementCompletions(MtkAwdl::AnnouncementCompletions &) override;
    IOReturn setAwdlMacAddress(const uint8_t *, bool) override;
    IOReturn tuneAwdlPeer(const MtkAwdl::PeerTuneRequest &) override;
    bool readAwdlWtblDiag(MtkAwdl::WtblDiag &) override;
#endif
    void publishHealthDiagnostics();
    void suspend() override;
    void resume() override;
    IOReturn systemPower(bool suspend);
    /* Linux btmtk-style BT subsystem reset over the CONN/HIF remap window.
     * Optional out-params expose the BT core readback (device ID, BT_MISC,
     * WF_SUBSYS_RST, CONN V3) so the caller can publish it for diagnosis. */
    int resetBtSubsystem(uint32_t *devId = nullptr, uint32_t *btMisc = nullptr,
                         uint32_t *rguWf = nullptr, uint32_t *connV3 = nullptr);
    void systemPowerStats(uint32_t out[9]);
    IOReturn setCountryCode(const char *cc) override;
    IOReturn setMulticastList(IOEthernetAddress *addr, int count) override;
#ifdef AIRPORT_WCL
    IOReturn setScanHomeAwayTime(uint32_t timeMs) override;
#endif

    static bool mwx_match(IOPCIDevice *device);

    IOEthernetController *mwxController();
    int mwxSleepNsec(void *ident, int priority, const char *wmesg, uint64_t timo);
    void mwxWakeup(void *ident);

private:
    void releaseAll();

    bool taskQueueOwned;
    struct mwx_softc *com;
    struct pci_attach_args *pci;
};

// A live callback pins the HAL/controller until publication/rollback is finished.
class MtkMwxFrontendCall {
    MtkMwx *hal = nullptr;
    MtkMwxLifecycle *lifecycle = nullptr;
public:
    IOReturn status;
    template<class Controller> explicit MtkMwxFrontendCall(Controller *owner) {
        lifecycle = &owner->frontendLifecycle;
        if (!lifecycle->enter()) {
            lifecycle = nullptr;
            status = kIOReturnNotAttached;
            return;
        }
        // Only access fHalService after controller admission pins retirement.
        hal = OSDynamicCast(MtkMwx, owner->fHalService);
        status = hal ? hal->beginFrontendCall() : kIOReturnNotAttached;
        if (status != kIOReturnSuccess) hal = nullptr;
    }
    ~MtkMwxFrontendCall() {
        if (hal) hal->endFrontendCall();
        if (lifecycle) lifecycle->leave();
    }
    MtkMwxFrontendCall(const MtkMwxFrontendCall &) = delete;
    MtkMwxFrontendCall &operator=(const MtkMwxFrontendCall &) = delete;
};

#endif /* MtkMwx_hpp */
