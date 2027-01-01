"""Exercise the actual firmware loader and lookup with recorded MCU calls."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys


def extract(pattern, source):
    match = re.search(pattern, source, re.MULTILINE | re.DOTALL)
    if not match:
        raise ValueError(f"Missing production definition: {pattern}")
    return match[0]


def fixture(source):
    hal = (source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    fwdata = (source / "include/FwData.h").read_text()
    bundle = (source / "include/FwBinary.cpp").read_text().replace('#include "FwData.h"', "")
    lines = hal.splitlines() + regs.splitlines()
    constants = (
        r"#define\s+(?:MT79\d\d_(?:ROM_PATCH|FIRMWARE_WM)|"
        r"PCI_PRODUCT_MEDIATEK_\w+|"
        r"MT_CONN_ON_MISC|MT_TOP_MISC2_FW_N9_RDY|MCU_CMD_FW_SCATTER|"
        r"FW_FEATURE_\w+|FW_START_OVERRIDE|PATCH_SEC_TYPE_\w+)\s"
    )
    structures = ("mwx_patch_hdr", "mwx_patch_sec", "mwx_fw_trailer", "mwx_fw_region", "mwx_mcu_txd")
    return "\n".join((
        PRELUDE,
        "\n".join(line for line in lines if re.match(constants, line)),
        "\n".join(extract(rf"^struct {name} \{{.*?^\}} __packed(?: __aligned\(\d+\))?;", regs)
                  for name in structures),
        extract(r"^#define MWX_FW_CHUNK_SIZE[^\n]+", hal),
        extract(r"^enum mwx_hw_type \{.*?^\};", hal),
        extract(r"^struct FwDesc \{.*?(?=^static inline bool uncompressFirmware)", fwdata),
        bundle,
        "#define malloc allocate\n#define loadfirmware copyFirmware",
        extract(r"^static (?:inline )?int\nloadfirmware\(.*?^\}", hal),
        "#undef loadfirmware\n#undef malloc",
        STUBS,
        "static mwx_hw_type attachType(uint16_t product)\n{\n"
        "\tmwx_softc state;\n\tmwx_softc *sc = &state;\n"
        "\tconst struct { uint32_t pa_id; } args{uint32_t(product) << 16};\n"
        "\tconst auto *pa = &args;\n#define PCI_PRODUCT(id) ((id) >> 16)\n"
        + extract(r"^\tif \(PCI_PRODUCT\(pa->pa_id\).*?^\t\tsc->sc_hwtype = MWX_HW_MT7921;$", hal)
        + "\n#undef PCI_PRODUCT\n\treturn sc->sc_hwtype;\n}",
        "#define free release",
        extract(r"^static const char \*\nmwx_hw_name\(.*?^\}", hal),
        extract(r"^int\nmwx_load_firmware\(.*?^\}", hal),
        "#undef free",
        extract(r"^const char \*\nMtkMwx::getFirmwareVersion\(.*?^\}", hal),
        extract(r"^const char \*\nMtkMwx::getFirmwareName\(.*?^\}", hal),
        CHECKS,
    ))


PRELUDE = r"""
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#ifndef __packed
#define __packed __attribute__((packed))
#endif
#ifndef __aligned
#define __aligned(bytes) __attribute__((aligned(bytes)))
#endif
#define be32toh(value) __builtin_bswap32(value)
#define le32toh(value) (value)
#define M_DEVBUF 0
#define M_WAITOK 0
#define MWX_LOG(...) ((void)0)
#define MWX_DEV_LOG(...) ((void)0)

static int step, fault, dataObjects;
static std::map<void *, size_t> allocations;

static int result(int error = EIO)
{
    return ++step == fault ? error : 0;
}

struct OSData {
    const void *bytes;
    size_t length;

    static OSData *withBytes(const void *bytes, size_t length)
    {
        ++dataObjects;
        return new OSData{bytes, length};
    }
    size_t getLength() const { return length; }
    const void *getBytesNoCopy() const { return bytes; }
    void release() { --dataObjects; delete this; }
};

static void *allocate(size_t length, int, int)
{
    if (result(ENOMEM) != 0)
        return nullptr;
    void *buffer = std::malloc(length);
    assert(buffer != nullptr);
    assert(allocations.emplace(buffer, length).second);
    return buffer;
}

static void release(void *buffer, int, size_t length)
{
    assert(allocations.at(buffer) == length);
    allocations.erase(buffer);
    std::free(buffer);
}
"""

STUBS = r"""
struct mwx_softc {
    enum mwx_hw_type sc_hwtype = MWX_HW_MT7921;
    bool sc_is_mt7920 = false;
    bool sc_detaching = false;
};
struct MtkMwx {
    mwx_softc *com;
    const char *getFirmwareName();
    const char *getFirmwareVersion();
};

static const char *expectedPatch, *expectedRam;
static int lookups, acquires, releases, sends;
static bool warm, wrongBlob;

static int loadfirmware(const char *name, u_char **buffer, size_t *length)
{
    if (strcmp(name, lookups++ == 0 ? expectedPatch : expectedRam) != 0) {
        wrongBlob = true;
        return EINVAL;
    }
    return copyFirmware(name, buffer, length);
}

static uint32_t mwx_read(mwx_softc *, int) { return warm ? MT_TOP_MISC2_FW_N9_RDY : 0; }
static uint32_t mwx_get_data_mode(mwx_softc *, uint32_t) { return 0; }
static uint32_t mwx_mcu_gen_dl_mode(uint8_t) { return 0; }
static void delay(int) {}
static int mwx_mcu_patch_sem_ctrl(mwx_softc *, int acquire)
{
    if (acquire)
        ++acquires;
    else
        ++releases;
    return result();
}
static int mwx_mcu_init_download(mwx_softc *, uint32_t, uint32_t, uint32_t) { return result(); }
static int mwx_mcu_send_firmware(mwx_softc *, int command, const void *, uint32_t length, int chunk)
{
    assert(command == MCU_CMD_FW_SCATTER);
    assert(length > 0 && chunk == MWX_FW_CHUNK_SIZE);
    ++sends;
    return result();
}
static int mwx_mcu_start_patch(mwx_softc *) { return result(); }
static int mwx_mcu_start_firmware(mwx_softc *, uint32_t, uint32_t) { return result(); }
static int mwx_poll(mwx_softc *, int, int, int, int) { return result(); }
"""

CHECKS = r"""
static void reset(int failure)
{
    assert(allocations.empty() && dataObjects == 0);
    step = lookups = acquires = releases = sends = 0;
    fault = failure;
    warm = wrongBlob = false;
}

int main()
{
    assert(attachType(0x7961) == MWX_HW_MT7921);
    assert(attachType(0x0608) == MWX_HW_MT7921);
    assert(attachType(0x7922) == MWX_HW_MT7922);
    assert(attachType(0x0616) == MWX_HW_MT7922);
    assert(attachType(0x7902) == MWX_HW_MT7902);
    const struct {
        enum mwx_hw_type type;
        const char *name, *patch, *ram;
    } expected[] = {
        {MWX_HW_MT7921, "MT7921", "mwx-mt7961_patch_mcu_1_2_hdr", "mwx-mt7961_ram_code_1"},
        {MWX_HW_MT7922, "MT7922", "mwx-mt7922_patch_mcu_1_1_hdr", "mwx-mt7922_ram_code_1"},
        {MWX_HW_MT7902, "MT7902", "mwx-mt7902_patch_mcu_1_1_hdr", "mwx-mt7902_ram_code_1"},
    };
    int failures = 0;
    for (const auto &chip : expected) {
        mwx_softc sc{chip.type};
        MtkMwx hal{&sc};
        expectedPatch = chip.patch;
        expectedRam = chip.ram;
        assert(strcmp(hal.getFirmwareName(), chip.ram) == 0);
        assert(strcmp(hal.getFirmwareVersion(), chip.name) == 0);

        reset(0);
        int status = mwx_load_firmware(&sc);
        if (wrongBlob) {
            puts("CONTRACT VIOLATION firmware selection");
            return 42;
        }
        assert(status == 0 && lookups == 2 && acquires == 1 && releases == 1 && sends >= 2);
        const int operations = step;
        for (int failure = 1; failure <= operations; ++failure) {
            reset(failure);
            assert(mwx_load_firmware(&sc) == (failure <= 2 ? ENOMEM : EIO));
            assert(acquires == (failure >= 3) && releases == (failure > 3));
            assert(!wrongBlob);
            ++failures;
        }

        reset(0);
        warm = true;
        assert(mwx_load_firmware(&sc) == 0 && step == 0 && lookups == 0);
    }
    reset(0);
    u_char *buffer = nullptr;
    size_t length = 0;
    assert(copyFirmware("mwx-unknown", &buffer, &length) == ENOENT && !buffer && step == 0);
    printf("PASS three firmware pairs and %d operation failure schedules\n", failures);
}
"""


def run_variant(output, name, code, expected):
    fixture_path = output / f"{name}.cpp"
    fixture_path.write_text(code)
    executable = output / name
    compile_argv = ["clang++", "-std=gnu++14", "-save-temps=obj", "-g",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    str(fixture_path), "-o", str(executable)]
    with (output / f"{name}-compile.log").open("x") as log:
        compile_result = subprocess.run(compile_argv, stdout=log, stderr=subprocess.STDOUT)
    record = {"compile": compile_argv, "compile_exit": compile_result.returncode}
    if compile_result.returncode == 0:
        run_result = subprocess.run([str(executable)], capture_output=True, text=True)
        (output / f"{name}-run.log").write_text(run_result.stdout + run_result.stderr)
        record.update(argv=run_result.args, exit=run_result.returncode)
        marker = "CONTRACT VIOLATION firmware selection" if expected else "PASS three firmware pairs"
        if run_result.returncode == expected and marker in run_result.stdout:
            record["status"] = "DETECTED" if expected else "PASS"
    record.setdefault("status", "ERROR")
    print(f"{record['status']} {name}")
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.absolute()
    output.mkdir()
    code = fixture(args.source)
    assignment = "rompatch = MT7902_ROM_PATCH;"
    if code.count(assignment) != 1:
        raise ValueError("MT7902 firmware mutation anchor changed")
    results = {
        "firmware": run_variant(output, "firmware", code, 0),
        "negative": run_variant(output, "wrong-patch", code.replace(assignment, "rompatch = MT7922_ROM_PATCH;"), 42),
    }
    (output / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    return int(any(result["status"] == "ERROR" for result in results.values()))


if __name__ == "__main__":
    sys.exit(main())
