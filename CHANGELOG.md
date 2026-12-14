# Changelog

The complete history since 1.2.5 is the 1.3.0, 1.2.9, 1.2.8 and 1.2.7 entries
below.

## 1.3.0 (2026-12-14)

- **Every PC Health diagnostic audited.** The engine is now one registry of
  49 collectors across eight categories, each answering what was checked,
  what was detected, why it has its status and what the user can do. A check
  that cannot read anything is Not Tested with the reason, never Healthy.
- **Readings are facts, not passes.** USB devices, the touchpad and similar
  readable values are reported as "Detected" and are excluded from the four
  status counts, so a readable string can no longer look like a passing test.
- **Honest graphics-mode detection** (`acc_gpu_probe`/`acc_gpu_classify`):
  Integrated, Dedicated, Hybrid or Unknown, from the firmware MUX,
  supergfxctl and the DRM connector that owns eDP, cross-checked with the
  evidence spelled out. The presence of an NVIDIA GPU never implies
  Dedicated, a disagreement is reported as a conflict, a lone source is
  reported with its caveat, and Intel and NVIDIA are detected independently.
- **Testing section rebuilt** on the same registry, replacing the ad-hoc
  checks and the duplicated PC Health worker: run one test, one category or
  everything, with a progress bar, five outcome counts (passed, warning,
  failed, not tested, skipped), the last-run timestamp, the previous result
  and a copyable report. Interactive screen/keyboard tests stay separate and
  user-judged. Nothing there writes to hardware.
- **GPU management card** shows the detected wiring with its evidence and
  explains when a change takes effect (logout for supergfxctl, next power-on
  for a queued MUX change).
- **Mocked-hardware unit tests** for the diagnostics and the graphics
  verdict: every status, missing and unreadable sources, invalid tool output,
  Intel-only, NVIDIA-only, hybrid and no-GPU machines, a MUX/supergfxctl
  disagreement, a missing driver and the report/history round trip. The test
  suite needs no ASUS machine.
- Smaller fixes: the touchpad fact no longer double-frees, the taint, fan,
  cycle and SMART classifiers are unit-tested, and documentation screenshots
  wait for the Testing run to finish.

## 1.2.9 (2026-12-13)

- **PC Health dashboard** (new primary section): system, CPU, GPU, storage,
  battery, cooling, display and security checks. Each result says what was
  checked, what was detected (with units) and what to do. Four states only:
  Healthy, Attention, Problem, Not Tested. There is no invented score, and
  a check that cannot run is Not Tested, never Healthy.
- **Diagnostics engine** (`src/diag/`): a headless, structured engine shared
  by the dashboard, the PDF report and the history. It reads the kernel,
  the existing probes and fixed-argv tools; it never writes to hardware.
  Available headlessly as `asus-control-center --diag` and
  `--diag-pdf FILE`.
- **PDF PC Health report**: generated offline with Cairo/Pango (no new
  dependency), branded, A4, with measured values and units, warnings and
  recommendations, failed/unsupported/skipped sections. Serial numbers are
  not included. The save path is chosen by the user.
- **Diagnostic history**: local-only, newest first, with open, compare and
  delete. Files are 0600 in a 0700 directory and are never uploaded.
- **GPU management under Graphics**: supergfxctl modes when the tool and the
  daemon are present, switcheroo-control detection, NVIDIA driver state kept
  separate from the PCI power state, and mode switching only after an
  explicit confirmation with a logout/reboot warning.
- **Battery / AC graphics advice**: recommends Hybrid on battery or warns
  when the dGPU is awake or the MUX is in Ultimate, but never switches
  automatically.
- **Six diagnostic scopes** (quick, full, battery, graphics, storage,
  security) reachable from Scans.
- **Packaging**: Fedora RPM, Debian DEB for the app and the agent, Arch Linux
  PKGBUILDs and an AppImage.
- Fixed: the NVIDIA GPU is detected even when its DRM driver is not loaded;
  the throttle check samples a live window instead of treating a boot-time
  counter as current throttling; SMART permission failures are Not Tested
  instead of a false "drive failing"; the charge-limit preset never shows a
  false 100 % for an unreadable value.

## 1.2.8 (2026-12-13)

- New interface, inspired by macOS and Apple's system apps while staying a
  native GTK4 / libadwaita application: a white navigation rail, a soft
  neutral canvas, a floating rounded content panel, white cards with
  hairline borders and restrained shadows, and ASUS blue (`#006CE1`) as the
  only saturated colour.
- Both skins are generated from one rule set with a token palette, so the
  light and dark themes can no longer drift apart. Typography, spacing,
  radii and control sizes are consistent across every page.
- Motion is restrained to short colour/border transitions; no decorative
  gradients remain in the interface.
- Packages for three distributions: Fedora RPM, Debian DEB for both the app
  and the host agent, and Arch Linux PKGBUILDs. The Flatpak manifest is
  kept and verified.
- `make uninstall` now removes every installed file, and the RPM no longer
  depends on an undefined `%{_metainfodir}` macro.
- All 1.2.7 fixes are retained: agent deadlock, one agent per session bus,
  interface handshake, charge-limit discovery and unreadable-limit display.

## 1.2.7 (2026-12-13)

- Controls and Scans: two primary sections, with the Controls sidebar
  grouping Battery, Performance, Graphics, Display, Keyboard and Touchpad.
- Display: the OLED software-dimming slider is removed, together with its
  callbacks. The section keeps the panel model, resolution, refresh rate,
  outputs, the hardware backlight, eye-care (night light) and e-reading.
- Battery: a charge limit that cannot be read no longer shows the 100 %
  preset as active. Charge-limit discovery prefers the writable file the
  helper actually writes, and a read-only interface is explained instead
  of being offered as a control.
- Battery: every write is verified by read-back; the helper now names a
  read-only firmware attribute or a firmware refusal instead of failing
  silently, and the UI reports the exact failure.
- Host agent: fixed a self-deadlock in the client probe (the same mutex was
  taken twice), which could hang the whole app as soon as an installed
  agent was detected.
- Host agent: exactly one instance per session bus. A second agent exits
  instead of taking the D-Bus name from the running one, the client checks
  the agent's interface version before calling it, and a failed probe is
  retried instead of being cached forever.
- Host agent: the idle timer is only touched from the main thread, and
  SIGTERM/SIGINT shut the service down cleanly.
- Versioning: the unreleased 2.0.0 identifiers are aligned with the 1.2.7
  release the branch is published as.
- Fedora packaging: both RPM specs, the desktop entry, the icons, the
  polkit policy and the host agent are installed and removed by the
  packages; no development binary has to be copied by hand.

## 10.2

- Cross-DE support: GNOME 51 and KDE Plasma 6.8.
- Night-light toggle: GNOME settings-daemon DBus or KDE kwinrc + KWin DBus.
- Touchpad enable/disable: GNOME gsettings or xinput fallback for KDE/Wayland.
- Desktop-environment probe (`desktop.cpp`) cached at startup; unsupported controls disabled automatically.

## 1.0.0-rc1

- ASUSCraft release candidate.
- GPU MUX Hybrid and Ultimate support.
- System Diagnosis, System Manager, PC Manager, Software Center.
- Security Center with read-only checks.
- Arabic and English localization improvements.
- Known limitations documented.
