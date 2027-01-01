"""Exercise the actual HAL PCI admission path using host PCI config stubs."""

import argparse
from pathlib import Path
import re
import subprocess


def extract(pattern, source):
    match = re.search(pattern, source, re.MULTILINE | re.DOTALL)
    if not match:
        raise ValueError(f"Missing production PCI match definition: {pattern}")
    return match[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--expect-mt7902", action="store_true")
    args = parser.parse_args()
    hal = (args.source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    compat = (args.source / "mtk80211/compat.h").read_text()
    output = args.output.absolute()
    output.mkdir()
    fixture = output / "pci-match.cpp"
    executable = output / "pci-match"
    fixture.write_text("\n".join((
        "#include <cassert>\n#include <cstdint>\n#include <cstdio>",
        "#define MWX_LOG(...) ((void)0)",
        "#define nitems(array) (sizeof(array) / sizeof(*(array)))",
        "\n".join(re.findall(r"^#define PCI_(?:VENDOR_MEDIATEK|PRODUCT_MEDIATEK_\w+)[ \t]+0x[0-9a-fA-F]+", hal, re.M)),
        extract(r"^struct pci_matchid \{.*?^\};", compat),
        extract(r"^static inline int\npci_matchbyid\(.*?^\}", compat),
        extract(r"^static const struct pci_matchid mwx_devices\[\] = \{.*?^\};", hal),
        """
enum { kIOPCIConfigVendorID = 0, kIOPCIConfigDeviceID = 2 };
struct IOPCIDevice {
    uint16_t vendor;
    uint16_t device;
    uint16_t configRead16(int reg) {
        return reg == kIOPCIConfigVendorID ? vendor : device;
    }
};
struct MtkMwx {
    bool mwx_match(IOPCIDevice *);
};
""",
        extract(r"^bool\nMtkMwx::mwx_match\(IOPCIDevice \*device\)\n\{.*?^\}", hal),
        """
int main() {
    MtkMwx driver;
    assert(!driver.mwx_match(nullptr));
    const uint16_t existing[] = {0x7961, 0x0608, 0x7922, 0x0616, 0x7920};
    for (uint16_t product : existing) {
        IOPCIDevice supported = {0x14c3, product};
        IOPCIDevice wrongVendor = {0x1234, product};
        assert(driver.mwx_match(&supported));
        assert(!driver.mwx_match(&wrongVendor));
    }
    IOPCIDevice unknown = {0x14c3, 0xffff};
    IOPCIDevice wrongVendor7902 = {0x1234, 0x7902};
    IOPCIDevice mt7902 = {0x14c3, 0x7902};
    assert(!driver.mwx_match(&unknown));
    assert(!driver.mwx_match(&wrongVendor7902));
    assert(driver.mwx_match(&mt7902) == EXPECT_MT7902);
    puts(EXPECT_MT7902 ? "PASS MT7902 admission" : "UNSUPPORTED MT7902 upstream");
    puts("PASS MT7921/MT7922 admission and PCI rejection controls");
}
""",
    )))
    subprocess.run([
        "clang++", "-std=c++14", "-save-temps=obj", "-fsanitize=address,undefined",
        f"-DEXPECT_MT7902={int(args.expect_mt7902)}", str(fixture), "-o", str(executable),
    ], check=True)
    subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
