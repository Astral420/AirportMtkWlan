# MT7902 Experimental Installation & Boot-Args Guide

> **Current Status (After Phase 4):** Ready for **user-elected experimental hardware testing (P5a smoke test)** on macOS 26 Tahoe (and Sequoia / standalone). All 14 MT7902 host unit suites, 29 upstream regression suites, and 4 Release kext builds (B1–B4) pass. Real MT7902 hardware reliability (repeated cold/warm boots, long-term traffic, sleep/wake) has **not** been certified yet — keep a known-good OpenCore USB backup before modifying your main EFI.

---

## 1. Which Build Should You Install?

Use the **Wi-Fi Only** build that matches your macOS version. Do **not** install Bluetooth kexts or load two Wi-Fi drivers at once.

| Your macOS Version | Build Target | Kext Produced | Notes |
|---|---|---|---|
| **macOS 26 Tahoe** (Darwin 25.x) | **B1** (`tahoe`, `wifi-only=1`) | `AirportMtkWlan.kext` | **Primary MT7902 test target.** Native macOS Wi-Fi menu / Control Center. |
| **macOS 15.2+ Sequoia** (Darwin 24.2+) | **B2** (`sequoia`, `wifi-only=1`) | `AirportMtkWlan.kext` | Native Sequoia Wi-Fi (different Skywalk layout from Tahoe — never mix B1 and B2!). |
| **macOS 13–14** (or standalone test) | **B3** (`SimpleMtkWlan`) | `SimpleMtkWlan.kext` | Legacy standalone driver (requires SimpleMTK client, not native AirPort menu). |

*(Build B4 is Tahoe with AWDL/AirDrop enabled for MT7921/MT7922 regression testing — MT7902 explicitly disables AWDL even in B4, so stick with B1 on Tahoe.)*

---

## 2. Quick Automated Installation (Recommended)

Instead of using the upstream graphical installer, use the lossless OpenCore helper script: [mt7902-efi-install.sh](../tools/mt7902-efi-install.sh).

- **Never deletes files:** any previous kext and `config.plist` are moved/copied into a timestamped backup folder on your EFI **and** on your Desktop before anything changes.
- **Previews first by default:** running without `--apply` does a safe `--dry-run` showing exactly what would change without touching your EFI.
- **Never reboots automatically:** you inspect the changes and reboot yourself.

### Step 1 — Preview (Dry Run, touches nothing)
```bash
# Auto-detects & mounts your Boot EFI, builds a fresh Tahoe Wi-Fi-Only kext (B1), and previews changes:
sudo ./tools/mt7902-efi-install.sh --boot-efi --os tahoe --rxpath 1
```
*(Or just mount your Boot EFI to inspect it in Finder/Terminal: `sudo ./tools/mt7902-efi-install.sh --mount-boot-efi`. To install an already-built `.kext` instead of building a new one, add `--kext /path/to/AirportMtkWlan.kext`.)*

### Step 2 — Apply to Boot EFI (after checking the preview)
```bash
sudo ./tools/mt7902-efi-install.sh --boot-efi --os tahoe --rxpath 1 --apply
```
If you want to specify a country code (for example `US` or `PH`):
```bash
sudo ./tools/mt7902-efi-install.sh --boot-efi --os tahoe --rxpath 1 --cc US --apply
```
If you prefer to target a specific EFI partition manually (e.g. a rescue USB at `disk2s1`):
```bash
sudo ./tools/mt7902-efi-install.sh --efi-disk disk2s1 --os tahoe --rxpath 1 --apply
```

### Step 3 — Reboot & Capture Live Evidence
1. Reboot manually.
2. Right after macOS boots, start the continuous live monitor in Terminal:
   ```bash
   sudo ./tools/mt7902-live-monitor.sh --bind-wifi
   ```
   Let it run as long as you want while you scan, connect, browse, and test `1.1.1.1` ping. Press **`Ctrl-C`** when finished to save the full session folder + `SUMMARY.txt` to your Desktop.

### Rolling Back If Anything Goes Wrong
Every `--apply` prints an exact rollback command pointing at your Desktop backup, e.g.:
```bash
sudo ./tools/mt7902-efi-install.sh --efi-disk disk0s1 --restore ~/Desktop/mt7902-efi-backups/<timestamp> --apply
```
(Or boot from your rescue OpenCore USB and copy `config.plist` back from `EFI/OC/_mt7902-backups/<timestamp>/`.)

---

## 3. Manual OpenCore Checklist (If You Prefer Editing Yourself)

1. Build the kext cleanly outside the repo:
   ```bash
   ./tools/mt7902-run-b1-b3.sh --source . --out-root ~/Desktop/mt7902-builds
   ```
   Your Tahoe kext will be inside `~/Desktop/mt7902-builds/<run-id>/B1/AirportMtkWlan.kext`.
2. Mount your EFI partition (`sudo diskutil mount disk0s1`) and back up `EFI/OC/config.plist` + any existing `AirportMtkWlan.kext`.
3. Copy `AirportMtkWlan.kext` into `EFI/OC/Kexts/`.
4. In `EFI/OC/config.plist`:
   - **`Kernel -> Add`**: Enable `AirportMtkWlan.kext` (`Arch: x86_64`, `ExecutablePath: Contents/MacOS/AirportMtkWlan`, `PlistPath: Contents/Info.plist`, `MinKernel: 25.0.0`, `MaxKernel: 25.99.99` for Tahoe; `24.2.0`–`24.99.99` for Sequoia).
   - **Disable conflicting Wi-Fi kexts** (`SimpleMtkWlan.kext`, `itlwm.kext`, `AirportItlwm.kext`, `MtkWireless.kext`, `mtkwm.kext`) — never load two Wi-Fi drivers for the same card.
   - **`Kernel -> Quirks -> DisableIoMapper`**: Must be **`true`** (the driver uses direct physical DMA rings).
   - **`NVRAM -> Add -> 7C436110-AB2A-4BBB-A880-FE41995C9F82 -> boot-args`**: Add `mtk7902rxpath=1` for the first test (see flag guide below).
   - Make sure no ACPI SSDT is hiding your `14C3:7902` PCI device, and nothing is installed in `/Library/Extensions/`.

---

## 4. Flags & Boot-Args Explained in Plain English

These go inside OpenCore `NVRAM -> Add -> 7C436110-AB2A-4BBB-A880-FE41995C9F82 -> boot-args` (space-separated alongside your existing flags like `-v`).

### Recommended Starting Flags for MT7902 First Test (P5a)

| Flag | Recommended First Test | Plain-English Explanation |
|---|---|---|
| `mtk7902rxpath=1` | **Use `1` first** | Tells the MT7902 chip to run an extra startup command ("turn on the receive radio path") right after setting the country/channel domain. If omitted, this defaults to `0` (off). The earlier working 0030 test used `1`, so start with `1` to get a baseline; once you see how it behaves, you can test removing it (`0`) to compare. |
| `mtk_cc=XX` | Optional (e.g. `mtk_cc=US` or `mtk_cc=PH`) | Sets your 2-letter Wi-Fi country/regulatory code so the card unlocks the right 2.4 GHz and 5 GHz channels and legal transmit power for your region. Without it, the card falls back to a safe world-default (`00`) until macOS or your router announces a country. |

### Safety / Troubleshooting Flags (Only Use If Needed)

| Flag | What It Does in Plain English | When to Try It |
|---|---|---|
| `-mtkwlanoff` | **Emergency kill switch.** Tells the driver to refuse to attach to the Wi-Fi card at boot without touching your EFI again. | If the driver causes a boot hang or kernel panic — type this at the OpenCore picker or add it to boot-args to boot cleanly without Wi-Fi. |
| `-nohe` (or `amtk_he=0`) | Disables **Wi-Fi 6 (802.11ax)** and falls back to **Wi-Fi 5 (802.11ac)**. | If your router connects briefly and drops, or fails authentication/data transfer on a Wi-Fi 6 router. |
| `-novht` | Disables **Wi-Fi 5 (802.11ac)** and falls back to **Wi-Fi 4 (802.11n)**. | Deep troubleshooting if 5 GHz high-speed modes fail to pass traffic. |
| `-noht40` | Limits channel width to narrow **20 MHz** (no 40 MHz bonding). | If wide channels cause instability or failed channel switches. |
| `-mtknoamsdu` | Turns off **TX packet bundling (A-MSDU)** — sends one network packet per Wi-Fi frame instead of packing several together. | If Wi-Fi connects and pings work, but heavy downloads stall or drop packets. |
| `amtk_pmf=0` | Disables **Protected Management Frames (802.11w / PMF)** (default is `1`, on). | If an older WPA2 router rejects your login or immediately kicks you off during handshake. |
| `amtk_autoreset=0` | Turns off the driver's **automatic crash/stall self-reset** (default is `1`, on). | Useful when debugging a hang so the card stays frozen in its exact first-fault state for log capture instead of resetting itself. |
| `amtk_syspm=0` | Disables **sleep/wake power-management reloads** (default is `1`, on). | If waking from sleep causes a freeze or loses the Wi-Fi card. *(Note: MT7902 sleep/wake is not yet validated.)* |
| `-mtkallowaspm` | Tells the driver **not** to disable PCIe power saving (ASPM) on the card. By default, the driver turns ASPM **off** because MediaTek PCIe cards often lock up under aggressive PCIe sleep. | Normally leave this **out**. Only try if testing power consumption later. |
| `-mtknoparentaspm` / `-mtkforceparentaspm` | Controls whether the driver also turns off ASPM on the motherboard's **PCIe root port** above the Wi-Fi card (auto-skipped on AMD parent bridges by default to avoid hangs). | Only for motherboard-specific PCIe link drops. |

### Optional NVRAM Band Preference (Not a boot-arg)
Under OpenCore `NVRAM -> Add -> 7C436110-AB2A-4BBB-A880-FE41995C9F82`, you can add a separate key named `mtk-wifi-band`:
- **Unset (default)**: Prefers 5 GHz (scans 5 GHz first and hides 2.4 GHz duplicates of the same network name).
- **`2`**: Neutral — shows both 2.4 GHz and 5 GHz equally with no preference.
- **`5`**: 5 GHz only — ignores 2.4 GHz completely.

### Old Experiment Flags That Are **NOT** Used in This Build
If your `config.plist` still has any of these leftover from earlier MT7902 experiments, they do **nothing** in this upstream-ported build (you can safely remove them to keep your `boot-args` clean):
- `mtk_skip=...` — Removed (historical suppression workaround; never faked in this port).
- `mtk7902nohome=...` — Removed (the extra unsolicited initial home-channel switch is already absent by default).
- `mtk7902mcudiag=...` — Removed (experimental diagnostic modes 1–6 are deferred to P6; lightweight default-safe first-fault tracking is always on).
- `mtk7902scanwd=...` / `mtk7902keepaspm=...` — Removed (replaced by upstream bounded recovery and `-mtkallowaspm`).
- `bt_pcie_srs=1` / `bt-transport-override=0` / `-mtkawdl` / `-mtkrsdb` — Only apply to Bluetooth / MT7921–7922 AWDL; not used for MT7902 Wi-Fi-only testing.
