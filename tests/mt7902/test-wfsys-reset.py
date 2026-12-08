"""Trace actual WFSYS reset and BAR window selection with host MMIO stubs."""

import argparse
from pathlib import Path
import re
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    hal = (args.source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (args.source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    definitions = "\n".join(
        line for line in regs.splitlines()
        if re.match(r"^#define\s+(?:MT7921_HIF_REMAP_|MWX_HIF_REG_|MT_WFSYS_SW_RST_B|WFSYS_SW_)", line)
    )
    functions = (
        ("static inline void", "mwx_barrier"), ("static inline uint32_t", "mwx_rmw"),
        ("static inline uint32_t", "mt7921_map_reg_l1"), ("uint32_t", "mwx_reg_addr"),
        ("int", "mwx_wfsys_reset"),
    )
    extracted = []
    for kind, name in functions:
        match = re.search(rf"^{kind}\n{name}\(.*?^\}}", hal, re.M | re.S)
        if not match:
            raise ValueError(f"Missing production function: {name}")
        extracted.append(match[0])
    output = args.output.absolute()
    output.mkdir()
    cpp = output / "wfsys-reset.cpp"
    cpp.write_text("\n".join((PRELUDE, definitions, *extracted, CHECKS)))
    executable = output / "wfsys-reset"
    command = ["clang++", "-std=c++14", "-save-temps=obj", "-g", "-fsanitize=address,undefined",
               "-fno-sanitize-recover=all", str(cpp), "-o", str(executable)]
    with (output / "compile.log").open("x") as log:
        log.write(repr(command) + "\n")
        log.flush()
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)
    with (output / "run.log").open("x") as log:
        subprocess.run([str(executable)], stdout=log, stderr=subprocess.STDOUT, check=True)
    print((output / "run.log").read_text(), end="")


PRELUDE = r"""
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#define nitems(array) (sizeof(array) / sizeof(*(array)))
#define DPRINTF(...) ((void)0)
#define DEVNAME(sc) "mwx0"
#define BUS_SPACE_BARRIER_READ 1
#define BUS_SPACE_BARRIER_WRITE 2
struct mwx_softc { int sc_st, sc_memh, sc_mems; };
uint32_t mwx_reg_addr(mwx_softc *, uint32_t);
[[noreturn]] static void panic(const char *, ...) { std::abort(); }

static const uint32_t selector = 0xfe24c, window = 0x40140;
static std::vector<uint32_t> samples, resetWrites, delays;
static size_t sampleIndex, selections, barriers;
static uint32_t bus_space_read_4(int, int handle, uint32_t reg)
{
    assert(handle != 0);
    if (reg == selector)
        return 0xabcd0100;
    assert(reg == window);
    return samples.at(sampleIndex++);
}
static void bus_space_write_4(int, int handle, uint32_t reg, uint32_t value)
{
    assert(handle != 0);
    if (reg == selector) {
        assert(value == 0xabcd1800);
        ++selections;
    } else {
        assert(reg == window);
        resetWrites.push_back(value);
    }
}
static void bus_space_barrier(int, int handle, uint32_t, uint32_t, int)
{
    assert(handle != 0);
    ++barriers;
}
static void delay(uint32_t usec) { delays.push_back(usec); }
"""

CHECKS = r"""
static void check(std::vector<uint32_t> input, int handle, int result,
    size_t mapCount, std::vector<uint32_t> writes, size_t pollWaits)
{
    samples.swap(input);
    resetWrites.clear();
    delays.clear();
    sampleIndex = selections = barriers = 0;
    mwx_softc sc{0, handle, 0x100000};
    assert(mwx_wfsys_reset(&sc) == result);
    assert(sampleIndex == samples.size());
    assert(selections == mapCount && barriers == mapCount);
    assert(resetWrites == writes);
    if (writes.empty()) {
        assert(delays.empty());
    } else {
        assert(delays.size() == pollWaits + 1 && delays.front() == 50000);
        for (size_t i = 1; i < delays.size(); ++i)
            assert(delays[i] == 10);
    }
}

int main()
{
    check({}, 0, ENXIO, 0, {}, 0);
    check({UINT32_MAX}, 1, EIO, 1, {}, 0);
    check({0xa1, UINT32_MAX}, 1, EIO, 2, {0xa0}, 0);
    check({0xa1, 0x44, UINT32_MAX}, 1, EIO, 3, {0xa0, 0x45}, 0);
    check({0xa1, 0x44, 0x1, UINT32_MAX}, 1, EIO, 3, {0xa0, 0x45}, 1);
    check({0xa1, 0x44, 0x11}, 1, 0, 3, {0xa0, 0x45}, 0);
    std::vector<uint32_t> samples(50003, 0x1);
    samples[0] = 0xa1;
    samples[1] = 0x44;
    samples.back() = 0x11;
    check(samples, 1, 0, 3, {0xa0, 0x45}, 50000);
    samples.back() = 0x1;
    check(samples, 1, ETIMEDOUT, 3, {0xa0, 0x45}, 50001);
    puts("PASS WFSYS reset register trace and exact polling boundary");
}
"""


if __name__ == "__main__":
    main()
