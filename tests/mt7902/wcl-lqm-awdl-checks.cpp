// Host checks for Phase 4 WCL LQM wire contracts (Tahoe 0x1dc & Sequoia 0x150)
// and P4-7 minimal default-safe first-fault scalar tracking (real production bodies).
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "WCL_HEADER"

static int devLogCalls = 0;
#define MWX_DEV_LOG(sc, ...) do { devLogCalls++; } while (0)

// PRODUCTION STRUCTS

struct mwx_softc {
    bool sc_detaching = false;
    struct mwx_first_fault sc_ff = {};
};

// PRODUCTION BODIES

int main()
{
    // 1. Tahoe LQM 0x1dc contract & zero-delta rejection
    {
        AirportWCL::LqmBeaconUpdate u = {};
        assert(!AirportWCL::makeBeaconUpdate(0, -60, -95, u));
        assert(u.snapshotValid == 0 && u.countersValid == 0 && u.beaconValid == 0);

        assert(AirportWCL::makeBeaconUpdate(8, -62, -95, u));
        assert(sizeof(u) == 0x1dc);
        assert(u.rssiValid == 1);
        assert(u.rssi == -62);
        assert(u.core0Rssi == -62 && u.core1Rssi == -62);
        assert(u.snrValid == 1 && u.snr == 33);
        assert(u.noiseValid == 1 && u.noise == -95);
        assert(u.receivedDelta == 8 && u.scheduledDelta == 8);
        assert(u.beaconValid == 1);
        assert(u.snapshotValid == 1);
        assert(u.countersValid == 1);

        // Extreme clamping & non-negative noise handling
        assert(AirportWCL::makeBeaconUpdate(1, -200, 0, u));
        assert(u.core0Rssi == -127 && u.snrValid == 0 && u.noiseValid == 0);
        assert(u.snapshotValid == 1 && u.countersValid == 1);
    }

    // 2. Sequoia LQM 0x150 layout contract
    {
        AirportWCL::SequoiaLqmUpdate seq = {};
        assert(sizeof(seq) == 0x150);
        seq.rssiValid = 1;
        seq.rssi = -58;
        assert(seq.rssi == -58);
    }

    // 3. P4-7 First-fault tracking: null/detaching safety, latching, generations, 64-record budget
    {
        devLogCalls = 0;

        // Null and detaching must be complete no-ops
        mwx_ff_begin_generation(nullptr, MWX_FF_PHASE_ATTACH);
        mwx_ff_record_phase(nullptr, MWX_FF_PHASE_INIT_HW, -5, 0x1234, 7);
        assert(devLogCalls == 0);

        mwx_softc det;
        det.sc_detaching = true;
        mwx_ff_begin_generation(&det, MWX_FF_PHASE_ATTACH);
        mwx_ff_record_phase(&det, MWX_FF_PHASE_INIT_HW, -5, 0x1234, 7);
        assert(devLogCalls == 0);
        assert(det.sc_ff.generation == 0 && det.sc_ff.log_used == 0 && det.sc_ff.first_err_latched == 0);

        // Normal attach -> success -> first error -> subsequent error does NOT overwrite first error
        mwx_softc sc;
        mwx_ff_begin_generation(&sc, MWX_FF_PHASE_ATTACH);
        assert(sc.sc_ff.generation == 1);
        assert(sc.sc_ff.last_phase == MWX_FF_PHASE_ATTACH);
        assert(sc.sc_ff.first_err_latched == 0);
        assert(sc.sc_ff.log_used == 1 && devLogCalls == 1);

        mwx_ff_record_phase(&sc, MWX_FF_PHASE_PREINIT, 0, 0, 0);
        assert(sc.sc_ff.last_phase == MWX_FF_PHASE_PREINIT);
        assert(sc.sc_ff.first_err_latched == 0);

        mwx_ff_record_phase(&sc, MWX_FF_PHASE_INIT_HW, 60 /* ETIMEDOUT */, 0x0004000a, 11);
        assert(sc.sc_ff.first_err_latched == 1);
        assert(sc.sc_ff.first_err_phase == MWX_FF_PHASE_INIT_HW);
        assert(sc.sc_ff.first_err_code == 60);
        assert(sc.sc_ff.first_err_cid == 0x0004000a);
        assert(sc.sc_ff.first_err_seq == 11);

        // Second error in same generation updates last_phase only; first error stays latched
        mwx_ff_record_phase(&sc, MWX_FF_PHASE_SCAN, 5 /* EIO */, 0x9999, 22);
        assert(sc.sc_ff.last_phase == MWX_FF_PHASE_SCAN);
        assert(sc.sc_ff.first_err_phase == MWX_FF_PHASE_INIT_HW);
        assert(sc.sc_ff.first_err_code == 60);
        assert(sc.sc_ff.first_err_cid == 0x0004000a);
        assert(sc.sc_ff.first_err_seq == 11);

        // Recovery generation clears first-error latch while retaining attachment log budget
        uint32_t usedBeforeReset = sc.sc_ff.log_used;
        mwx_ff_begin_generation(&sc, MWX_FF_PHASE_RESET);
        assert(sc.sc_ff.generation == 2);
        assert(sc.sc_ff.first_err_latched == 0);
        assert(sc.sc_ff.first_err_code == 0);
        assert(sc.sc_ff.log_used == usedBeforeReset + 1);

        // Exhaust hard 64-record budget and verify suppression + continued host-state accuracy
        for (int i = 0; i < 100; ++i) {
            mwx_ff_record_phase(&sc, MWX_FF_PHASE_RUN, i == 80 ? 22 : 0, 0x77, (uint32_t)i);
        }
        assert(sc.sc_ff.log_used == MWX_FF_LOG_BUDGET);
        assert(devLogCalls == (int)MWX_FF_LOG_BUDGET);
        assert(sc.sc_ff.log_suppressed == (usedBeforeReset + 1 + 100) - MWX_FF_LOG_BUDGET);
        // Even after log budget exhaustion, host first-error latch still captures error at i==80
        assert(sc.sc_ff.first_err_latched == 1);
        assert(sc.sc_ff.first_err_phase == MWX_FF_PHASE_RUN);
        assert(sc.sc_ff.first_err_code == 22);
        assert(sc.sc_ff.first_err_cid == 0x77);
        assert(sc.sc_ff.first_err_seq == 80);
    }

    printf("PASS wcl-lqm-awdl\n");
    return 0;
}
