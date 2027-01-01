#!/usr/bin/env python3
"""Run the real Phase 4 scan, deferral, wire-timing, completion, and stopped-guard bodies."""

import argparse
from pathlib import Path
import re
import subprocess

FUNCTIONS = (
    ("int", "mwx_init_hw"),
    ("int", "mwx_scan"),
    ("void", "mwx_newstate_task"),
    ("int", "mwx_bgscan"),
    ("int", "mwx_preinit"),
    ("int", "mt7921_mcu_hw_scan"),
    ("int", "mt7921_mcu_hw_scan_cancel"),
    ("void", "mwx_end_scan_task"),
    ("void", "mt7921_mcu_scan_event"),
)
DEFINES = (
    r"MCU_CE_CMD_START_HW_SCAN|MCU_CE_CMD_CANCEL_HW_SCAN|"
    r"SCAN_FUNC_RANDOM_MAC|SCAN_FUNC_SPLIT_SCAN|MT76_HW_SCAN_IE_LEN|"
    r"MT76_HW_SCAN_DONE_MAX_CHANNEL_NUM"
)
STRUCTS = (
    r"^struct mt76_connac_mcu_scan_ssid \{.*?^\} __packed;",
    r"^struct mt76_connac_mcu_scan_channel \{.*?^\} __packed;",
    r"^struct mt76_connac_mcu_scan_match \{.*?^\} __packed;",
    r"^struct mt76_connac_hw_scan_req \{.*?^\} __packed;",
    r"^struct mt76_connac_hw_scan_done \{.*?^\} __packed;",
)


def extract(source, kind, name):
    match = re.search(rf"^(?:static )?{kind}\n{name}\(.*?^\}}", source, re.M | re.S)
    if not match:
        raise ValueError(f"Missing production function: {name}")
    return match[0]


def build(template, hal, regs, output, name, extra_flags=(), mutation=None):
    prelude, checks = template.split("// PRODUCTION BODIES")
    definitions = "\n".join(
        line for line in regs.replace("\\\n", " ").splitlines()
        if re.match(rf"^#define\s+(?:{DEFINES})\b", line)
    )
    for pattern in STRUCTS:
        match = re.search(pattern, regs, re.M | re.S)
        if not match:
            raise ValueError("Missing production struct: " + pattern)
        definitions += "\n" + match[0]

    bodies = []
    for kind, function in FUNCTIONS:
        body = extract(hal, kind, function)
        if mutation and mutation[0] == function:
            if body.count(mutation[1]) != 1:
                raise ValueError("mutation anchor changed: " + mutation[1])
            body = body.replace(mutation[1], mutation[2])
        bodies.append(body)

    source = output / f"{name}.cpp"
    source.write_text("\n".join((
        prelude.replace("// REG-DEFINITIONS", definitions),
        "\n".join(bodies),
        checks,
    )))
    executable = output / name
    cmd = [
        "clang++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-function", "-Wno-unused-parameter", "-Wno-unused-variable",
        "-Wno-missing-field-initializers", "-Wno-reorder-init-list", "-Wno-format",
        *extra_flags, str(source), "-o", str(executable),
    ]
    subprocess.run(cmd, check=True)
    return executable


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    hal = (args.source / "SimpleMtkWlan/hal_mwx/MtkMwx.cpp").read_text()
    regs = (args.source / "SimpleMtkWlan/hal_mwx/if_mwxreg.h").read_text()
    template = Path(__file__).with_name("scan-lifecycle-checks.cpp").read_text()
    output = args.output.absolute()
    output.mkdir()

    ok = True
    ok &= subprocess.run([str(build(template, hal, regs, output, "scan-wcl", ("-DAIRPORT_WCL",)))]).returncode == 0
    ok &= subprocess.run([str(build(template, hal, regs, output, "scan-standalone"))]).returncode == 0

    controls = (
        (
            "mt7902-nonzero-dwell",
            ("-DAIRPORT_WCL",),
            ("mt7921_mcu_hw_scan", "\treq->timeout_value = 0;", "\treq->timeout_value = htole16(nchan * 120);"),
        ),
        (
            "accept-short-scan-done",
            ("-DAIRPORT_WCL",),
            ("mt7921_mcu_scan_event", "if (m == NULL || mbuf_len(m) < sizeof(*event)) {\n\t\tMWX_DEV_LOG(sc,\n\t\t    \"scan done ignored: malformed short event len=%zu min=%zu\\n\",\n\t\t    m != NULL ? mbuf_len(m) : 0, sizeof(*event));\n\t\treturn;\n\t}", "if (m == NULL) return;"),
        ),
        (
            "mt7902-redundant-cancel",
            ("-DAIRPORT_WCL",),
            ("mt7921_mcu_scan_event", "\tsc->sc_flags &= ~(MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN);", "\tmt7921_mcu_hw_scan_cancel(sc);\n\tsc->sc_flags &= ~(MWX_FLAG_SCANNING | MWX_FLAG_BGSCAN);"),
        ),
        (
            "drop-stopped-scan-guard",
            ("-DAIRPORT_WCL",),
            ("mwx_scan", "if ((ifp->if_flags & IFF_RUNNING) == 0 || sc->sc_detaching ||\n\t    sc->sc_suspended || !sc->sc_fw_loaded) {", "if (0) {"),
        ),
        (
            "drop-wcl-scan-deferral",
            ("-DAIRPORT_WCL",),
            ("mwx_init_hw", "if (sc->sc_hwtype == MWX_HW_MT7902 &&\n\t    !ic->ic_wcl_scan_requested && !ic->ic_wcl_join_requested) {", "if (0) {"),
        ),
        (
            "drop-preinit-setmode",
            ("-DAIRPORT_WCL",),
            ("mwx_preinit", "if (sc->sc_hwtype == MWX_HW_MT7902) {\n\t\tif ((ic->ic_modecaps & (1 << ic->ic_curmode)) == 0)\n\t\t\tic->ic_curmode = IEEE80211_MODE_AUTO;\n\t\tieee80211_setmode(ic, (enum ieee80211_phymode)ic->ic_curmode);\n\t}", "if (0) {}"),
        ),
        (
            "drop-preinit-eagain-retry",
            ("-DAIRPORT_WCL",),
            ("mwx_preinit", "const int max_attempts = (sc->sc_hwtype == MWX_HW_MT7902) ? 2 : 3;", "const int max_attempts = 1;"),
        ),
        (
            "drop-deferred-init-setmode",
            ("-DAIRPORT_WCL",),
            ("mwx_init_hw", "ieee80211_setmode(ic, (enum ieee80211_phymode)ic->ic_curmode);", "(void)0;"),
        ),
        (
            "drop-ascan-mask",
            ("-DAIRPORT_WCL",),
            ("mwx_newstate_task", "if (mask_ascan)\n\t\t\tic->ic_flags &= ~IEEE80211_F_ASCAN;", "if (0) ic->ic_flags &= ~IEEE80211_F_ASCAN;"),
        ),
    )

    for name, flags, mutation in controls:
        exe = build(template, hal, regs, output, name, flags, mutation)
        detected = subprocess.run([str(exe)], stdout=subprocess.DEVNULL).returncode != 0
        print(("DETECTED " if detected else "MISSED ") + name)
        ok &= detected

    raise SystemExit(0 if ok else 1)


if __name__ == "__main__":
    main()
