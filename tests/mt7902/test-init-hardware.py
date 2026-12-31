"""Verify MT7902 post-WFSYS MT_CONN_ON_MISC settle in real mwx_init_hardware()."""

import argparse
from pathlib import Path
import re
import subprocess


def extract(pattern, source):
    match = re.search(pattern, source, re.M | re.S)
    if not match:
        raise ValueError(f"Missing production definition: {pattern}")
    return match[0]


def fixture(source, mutate=None):
    hal = (source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    defs = "\n".join(
        line for line in regs.splitlines()
        if re.match(r"^#define\s+(?:MT_CONN_ON_MISC|MT_TOP_MISC2_FW_N9_RDY|"
                    r"MT_SWDEF_MODE|MT_SWDEF_NORMAL_MODE)\b", line)
    )
    fn = extract(r"^int\nmwx_init_hardware\(struct mwx_softc \*sc\)\n\{.*?^\}", hal)
    if mutate == "drop-misc-settle":
        mutated = re.sub(
            r"\n\tif \(sc->sc_hwtype == MWX_HW_MT7902\) \{.*?^\t\}\n",
            "\n",
            fn,
            count=1,
            flags=re.M | re.S,
        )
        if mutated == fn:
            raise ValueError("Mutation drop-misc-settle did not match production source")
        fn = mutated
    elif mutate == "broaden-to-792x":
        mutated = fn.replace("if (sc->sc_hwtype == MWX_HW_MT7902) {", "if (true) {", 1)
        if mutated == fn:
            raise ValueError("Mutation broaden-to-792x did not match production source")
        fn = mutated
    return "\n".join((PRELUDE, defs, fn, CHECKS))


PRELUDE = r"""
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#define MWX_DEV_LOG(...) ((void)0)
enum mwx_hw_type { MWX_HW_MT7921 = 7921, MWX_HW_MT7922 = 7922, MWX_HW_MT7902 = 7902 };
constexpr uint16_t MWX_WTBL_RESERVED = 19;

struct mwx_softc {
    enum mwx_hw_type sc_hwtype;
    struct { struct { uint16_t wcid; } vif_mn; } sc_vif;
};

static int dmaResetCalls, dmaDisableCalls, dmaDisableForce;
static int miscReads, pollCalls, pollTimeoutArg, mcuInitCalls, eepromCalls, macInitCalls;
static int dmaResetErr, pollErr, mcuInitErr, eepromErr;
static uint32_t miscValue;

static void resetStubs()
{
    dmaResetCalls = dmaDisableCalls = dmaDisableForce = 0;
    miscReads = pollCalls = pollTimeoutArg = mcuInitCalls = eepromCalls = macInitCalls = 0;
    dmaResetErr = pollErr = mcuInitErr = eepromErr = 0;
    miscValue = 0;
}

static int mwx_dma_reset(mwx_softc *, int fullreset)
{
    assert(fullreset == 1);
    ++dmaResetCalls;
    return dmaResetErr;
}
static int mwx_dma_disable(mwx_softc *, int force)
{
    ++dmaDisableCalls;
    dmaDisableForce = force;
    return 0;
}
static uint32_t mwx_read(mwx_softc *, uint32_t reg)
{
    assert(reg == 0x7c0600f0);
    ++miscReads;
    return miscValue;
}
static int mwx_poll(mwx_softc *, uint32_t reg, uint32_t val, uint32_t mask, int timeout)
{
    assert(reg == 0x7c0600f0 && val == 0 && mask == 0x3);
    ++pollCalls;
    pollTimeoutArg = timeout;
    if (pollErr == 0)
        miscValue = 0;
    return pollErr;
}
static void mwx_write(mwx_softc *, uint32_t, uint32_t) {}
static void mwx_barrier(mwx_softc *) {}
static int mt7921_mcu_init(mwx_softc *)
{
    ++mcuInitCalls;
    return mcuInitErr;
}
static int mt7921_mcu_set_eeprom(mwx_softc *)
{
    ++eepromCalls;
    return eepromErr;
}
static void mwx_mac_init(mwx_softc *) { ++macInitCalls; }
"""

CHECKS = r"""
#define CHECK(cond, msg) do { if (!(cond)) { printf("CONTRACT VIOLATION: %s\n", msg); return 42; } } while (0)

int main()
{
    /* 1. MT7902 cold boot: misc == 0 -> zero poll overhead, proceeds to MCU init. */
    resetStubs();
    mwx_softc sc{MWX_HW_MT7902, {{0}}};
    miscValue = 0;
    CHECK(mwx_init_hardware(&sc) == 0, "cold boot rv");
    CHECK(dmaResetCalls == 1 && dmaDisableCalls == 0, "cold boot dma");
    CHECK(miscReads == 1 && pollCalls == 0, "cold boot skip poll");
    CHECK(mcuInitCalls == 1 && eepromCalls == 1 && macInitCalls == 1, "cold boot init");

    /* 2. MT7902 wake settle: misc == 0x3 clears within poll -> proceeds to MCU init on attempt 1. */
    resetStubs();
    miscValue = MT_TOP_MISC2_FW_N9_RDY;
    pollErr = 0;
    CHECK(mwx_init_hardware(&sc) == 0, "wake 0x3 settle rv");
    CHECK(pollCalls == 1 && pollTimeoutArg == 200, "wake 0x3 poll args");
    CHECK(dmaResetCalls == 1 && dmaDisableCalls == 0 && mcuInitCalls == 1, "wake 0x3 proceeds");

    /* 3. MT7902 partial clear settle: misc == 0x1 clears within poll -> proceeds to MCU init. */
    resetStubs();
    miscValue = 0x1;
    pollErr = 0;
    CHECK(mwx_init_hardware(&sc) == 0, "wake 0x1 settle rv");
    CHECK(pollCalls == 1 && mcuInitCalls == 1, "wake 0x1 proceeds");

    /* 4. MT7902 stuck misc == 0x3 (timeout): parks DMA, skips MCU init, returns EAGAIN fast. */
    resetStubs();
    miscValue = MT_TOP_MISC2_FW_N9_RDY;
    pollErr = ETIMEDOUT;
    CHECK(mwx_init_hardware(&sc) == EAGAIN, "stuck 0x3 returns EAGAIN");
    CHECK(pollCalls == 1 && mcuInitCalls == 0 && dmaResetCalls == 1, "stuck 0x3 skips MCU init and extra WFSYS");
    CHECK(dmaDisableCalls == 1 && dmaDisableForce == 1, "stuck 0x3 parks DMA");

    /* 5. MT7902 stuck misc == 0x1 (173321 trace): parks DMA, skips MCU init, returns EAGAIN fast. */
    resetStubs();
    miscValue = 0x1;
    pollErr = ETIMEDOUT;
    CHECK(mwx_init_hardware(&sc) == EAGAIN, "stuck 0x1 returns EAGAIN");
    CHECK(pollCalls == 1 && mcuInitCalls == 0 && dmaDisableCalls == 1, "stuck 0x1 parks DMA");

    /* 6. MT7902 inaccessible BAR (misc == UINT32_MAX): immediate EIO without poll or extra reset. */
    resetStubs();
    miscValue = UINT32_MAX;
    CHECK(mwx_init_hardware(&sc) == EIO, "inaccessible BAR returns EIO");
    CHECK(pollCalls == 0 && mcuInitCalls == 0 && dmaResetCalls == 1 && dmaDisableCalls == 0,
        "inaccessible BAR no extra MMIO");

    /* 7. MT7921/MT7922 parity: never reads or polls MT_CONN_ON_MISC in mwx_init_hardware. */
    for (auto chip : {MWX_HW_MT7921, MWX_HW_MT7922}) {
        for (uint32_t m : {0x3u, 0x1u, UINT32_MAX}) {
            resetStubs();
            mwx_softc other{chip, {{0}}};
            miscValue = m;
            pollErr = ETIMEDOUT;
            CHECK(mwx_init_hardware(&other) == 0, "792x parity rv");
            CHECK(miscReads == 0 && pollCalls == 0 && mcuInitCalls == 1, "792x parity untouched");
        }
    }

    puts("PASS MT7902 post-WFSYS MT_CONN_ON_MISC settle and 792x parity");
    return 0;
}
"""


def run_variant(output, name, code, expect_violation):
    cpp = output / f"{name}.cpp"
    cpp.write_text(code)
    exe = output / name
    cmd = ["clang++", "-std=c++14", "-save-temps=obj", "-g",
           "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
           str(cpp), "-o", str(exe)]
    with (output / f"{name}-compile.log").open("x") as log:
        res = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT)
    if res.returncode != 0:
        print(f"ERROR {name} compile failed")
        return False
    run = subprocess.run([str(exe)], capture_output=True, text=True)
    (output / f"{name}-run.log").write_text(run.stdout + run.stderr)
    if expect_violation:
        ok = run.returncode == 42 and "CONTRACT VIOLATION" in run.stdout
        print(f"{'DETECTED' if ok else 'MISSED'} {name}")
        return ok
    ok = run.returncode == 0 and "PASS MT7902 post-WFSYS" in run.stdout
    print(f"{'PASS' if ok else 'FAIL'} {name}")
    return ok


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    output = args.output.absolute()
    output.mkdir()
    ok = True
    ok &= run_variant(output, "production", fixture(args.source), False)
    ok &= run_variant(output, "drop-misc-settle", fixture(args.source, "drop-misc-settle"), True)
    ok &= run_variant(output, "broaden-to-792x", fixture(args.source, "broaden-to-792x"), True)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
