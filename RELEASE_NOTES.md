# ASUSCraft 1.3.0

ASUSCraft is a native GTK 4 / libadwaita laptop manager for ASUS laptops on
Linux, in the spirit of MyASUS. 1.3.0 audits every PC Health diagnostic,
detects the graphics wiring honestly (integrated, dedicated, hybrid or
unknown) and rebuilds the Testing section around the same engine, with
mocked-hardware tests that need no ASUS machine.

## Highlights since 1.2.5

- **1.2.7** fixed the battery controls (read-only firmware interfaces are no
  longer written, every write is read back), removed the OLED dimming slider
  from Display, fixed a host-agent client deadlock and enforced one agent per
  session bus with an interface-version handshake.
- **1.2.8** rebuilt the interface around one restrained palette (soft neutral
  canvas, white rounded cards, hairline borders, ASUS blue `#006CE1`), with
  matching light and dark skins generated from one rule set.
- **1.2.9** added PC Health, the diagnostics engine, PDF reports, history, GPU
  management and the multi-distribution packaging.
- **1.3.0** audits every diagnostic, adds honest graphics-mode detection and
  rebuilds Testing as a per-test runner with progress and previous results.

## Graphics mode: Integrated, Dedicated, Hybrid, Unknown

The mode describes **how the machine is wired**, not which GPU happens to
render one application. Three sources answer the same question independently,
in order of authority:

1. the firmware display MUX (`gpu_mux_mode`),
2. the supergfxctl daemon (`supergfxctl -g`),
3. the DRM connector that owns the internal panel (eDP).

A second source is always used to cross-check the first. The result is one of:

| Mode | Meaning |
|---|---|
| Integrated | the internal panel is on the integrated GPU and no discrete GPU is present |
| Dedicated | the internal panel is wired to the discrete GPU |
| Hybrid | both GPUs are present and the panel is on the integrated one, so the dGPU can sleep |
| Unknown | the available sources do not prove any of the above |

- The presence of NVIDIA hardware **never** implies Dedicated.
- A disagreement between sources is reported as a conflict, with each source
  and its value named, instead of being smoothed over.
- A single answer is reported with its caveat. A stopped `supergfxd` is named
  as a reason, not hidden.
- Intel and NVIDIA are detected independently, through DRM and PCI, so an
  Intel-only or NVIDIA-only machine classifies correctly.
- The evidence line names every source that agreed.
- Nothing here is inferred from a driver being loaded or unloaded.

## Testing section

Rebuilt from the same registry the PC Health page uses, so there is no second
implementation:

- Run a **single test**, a **whole category** or **everything**, with a
  progress bar and per-row results as they arrive.
- Five outcomes, mapped honestly onto the engine's four states: **Passed**
  (healthy), **Warning** (attention), **Failed** (problem), **Not Tested**
  (ran, could not read) and **Skipped** (not part of the last run).
- Readings are listed as **Detected** and are never counted as passes.
- Every row says what was checked, what was detected, why it has its status,
  which file or tool it came from, and what the user can do.
- The last-run timestamp and the **previous result** are kept so two runs can
  be compared by eye; the whole report is copyable.
- Interactive screen and keyboard tests stay apart, clearly labelled as
  user-judged. They are never counted as automated results.
- Nothing in the section writes to hardware; the one navigation button opens
  the PC Health page.

## Diagnostics audit

- One registry of 49 collectors across eight categories (system, processor,
  graphics, storage, battery, cooling, display, security).
- A check that cannot read anything is **Not Tested** with the reason. It is
  never counted as Healthy, and there is no invented health score.
- Checks are judged only by what they measured: temperatures against the
  kernel's own warning and critical thresholds, storage against real usage,
  battery health and cycle wear separately, fans against the CPU temperature
  rather than against 0 RPM.
- USB devices, the touchpad and other readings are **facts**, shown as
  detected, and are excluded from every count.
- Kernel taint is explained: a proprietary driver alone is expected; an
  unsigned module with Secure Boot on is the combination that matters.
- SMART is only trusted when smartctl returned a real NVMe/ATA log; a
  permission failure is Not Tested, not a failing drive.

## Packages

| Format | Artifact |
|---|---|
| Fedora / RHEL | `asus-control-center-1.3.0-1.fc45.x86_64.rpm`, `asuscraft-agent-1.3.0-1.fc45.x86_64.rpm` (+ source RPMs) |
| Debian / Ubuntu / Mint | `asus-control-center_1.3.0_amd64.deb`, `asuscraft-agent_1.3.0_amd64.deb` |
| Arch Linux | `packaging/arch/*/PKGBUILD` |
| AppImage | `ASUSCraft-1.3.0-x86_64.AppImage` (GTK4/libadwaita are system libraries) |
| Flatpak | `flatpak/io.github.asuscontrolcenter.asuscraft.yml` |

## Installation

```sh
# Fedora
sudo dnf install ./asus-control-center-1.3.0-1.fc45.x86_64.rpm
sudo dnf install ./asuscraft-agent-1.3.0-1.fc45.x86_64.rpm   # optional

# Debian / Ubuntu / Mint
sudo apt install ./asus-control-center_1.3.0_amd64.deb
sudo apt install ./asuscraft-agent_1.3.0_amd64.deb           # optional

# Arch Linux
cd packaging/arch/asus-control-center && makepkg -si
cd ../asuscraft-agent && makepkg -si                        # optional

# AppImage
chmod +x ASUSCraft-1.3.0-x86_64.AppImage
./ASUSCraft-1.3.0-x86_64.AppImage
```

Dependencies: GTK 4 and libadwaita 1.5+ (system libraries), polkit/pkexec for
hardware writes, hicolor icons. `asusctl`, `supergfxctl` and `iw` are optional
and are discovered at runtime.

## Tests and honesty

Verified on an ASUS Vivobook Pro 15 N6506CU (Intel Core Ultra 9 285H,
RTX 4050, 2880x1620 120 Hz OLED) with Fedora 45 / KDE Plasma:

- clean builds of the app and the agent, the full `--check` and agent
  `--check` suites, the helper sandbox, theme parity, AppStream and desktop
  validation, and the version/permission verifiers;
- the new mocked-hardware tests cover every diagnostic state, a missing or
  unreadable source, invalid command output, Intel-only, NVIDIA-only, hybrid
  and no-GPU machines, a MUX/supergfxctl disagreement, a missing driver and
  the report/history round trip;
- the diagnostics engine, the Testing section and PDF generation run
  headlessly on this hardware (the graphics verdict reports Hybrid here,
  confirmed by the firmware MUX, supergfxctl and the DRM connector);
- RPM and DEB packages were built and inspected, and the AppImage was
  extracted and executed with `--version`.

Not verified here: hardware write operations (they need an interactive
polkit prompt), installation on a real Debian or Arch system, a Flatpak build
(the builder is not available in this environment), and any second physical
ASUS model. The mocked tests exercise the classifiers, not the hardware.

## Known limitations

- Fan control is monitoring only where the firmware exposes no PWM.
- Integrated (iGPU-only) mode is offered only where the firmware exposes a
  verified dGPU power switch.
- The GPU MUX change is applied at shutdown and verified after the next
  boot; it is never applied automatically in-session.
- `AsusMuxDgpu` is only reported when the hardware and the daemon both exist;
  on a machine without a MUX the mode stays Hybrid with the connector and
  supergfxctl as evidence.
- SMART data needs read access to the raw device; without it the check is
  Not Tested with the reason.
- Linux does not report whether a panel is OLED, so that check is Not Tested
  rather than guessed.
- The AppImage does not bundle GTK4/libadwaita.
