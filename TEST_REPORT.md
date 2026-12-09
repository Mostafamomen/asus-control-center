# Test Report

Every result below was actually executed in this working copy on
2026-12-09. Nothing is marked as passed without a command and its output.

## Environment

| | |
|---|---|
| Machine | ASUS Vivobook Pro 15 N6506CU (Intel Core Ultra 9 285H, RTX 4050 Laptop, 2880x1620 OLED) |
| OS | Fedora Linux 45 (Workstation), kernel 7.3.8-300.fc45.x86_64 |
| Desktop during tests | KDE Plasma on Wayland (the app itself was also exercised headlessly) |
| Compiler | g++ (GCC) 16.2.1 |
| GTK / libadwaita / GLib | 4.24.2 / 1.10.0 / 2.90.1 |
| Baseline | the 1.2.5 tree (matches upstream `release/1.2.5`) |

## Automated checks

| # | Command | Result |
|---|---|---|
| 1 | `make clean && make` | **PASS** - exit 0, 0 warnings, 0 errors with `-Wall -Wextra` |
| 2 | `./asus-control-center --check` | **PASS** - `0 failure(s)` (MUX lifecycle, journal reason, supergfxd detection, command table, helper whitelist, touchpad backend) |
| 3 | `./asus-control-center --self-test` | **PASS** - exit 0 on real hardware; every probe printed, missing values shown as "—" |
| 4 | `make test` | **PASS** - exit 0 (`--check`, `bash -n data/acc-helper`, `--self-test`) |
| 5 | `bash -n data/acc-helper` | **PASS** - no syntax error |
| 6 | `make -C agent` | **PASS** - exit 0, 0 warnings |
| 7 | `./agent/asuscraft-agent --check` | **PASS** - `0 failure(s)` after the command-table prune |
| 8 | `./asus-control-center --version` | **PASS** - `asuscraft 2.0.0` |

## GUI verification

The GUI was launched for real and also driven headlessly (GTK Broadway
backend) while the widget tree was dumped (type, label, visibility, active
stack child). A screenshot could not be visually inspected in this
environment: the image is returned to the model as raw data, so structural
verification was used instead.

| # | Test | Result |
|---|---|---|
| 9 | Launch on the real Wayland session | **PASS** - ran 4 s, no GTK critical/error output, then closed cleanly |
| 10 | Sidebar primary rows | **PASS** - exactly `Controls` and `Scans` |
| 11 | Nested Controls list | **PASS** - Battery care, Performance, Graphics, Display, Keyboard backlight, Touchpad underneath Controls |
| 12 | No horizontal Controls tab bar | **PASS** - the toggle-button tab labels are gone from the content area |
| 13 | Selecting `Graphics` | **PASS** - Controls stack child becomes `gpu` |
| 14 | Selecting `Battery care`, `Performance`, `Display`, `Keyboard backlight`, `Touchpad` | **PASS** - the stack child matches each (`battery`, `performance`, `display`, `keyboard`, `touchpad`) |
| 15 | Clicking `Controls` | **PASS** - the six category rows hide (collapse) while the Controls content stays on its current group; a second click re-opens them |
| 16 | Clicking `Scans` | **PASS** - outer stack child becomes `scans`; the Controls rows stay as they were |
| 17 | Scans overview tab | **PASS** - `Run scan` executes and renders all five result groups |
| 18 | Scans diagnostics tab | **PASS** - built lazily on first selection and shown |
| 19 | Arabic + RTL + dark theme boot | **PASS** - exit 0, both stacks built, no warnings from the app |

Scan results on this machine (real values): laptop model, CPU, GPU, memory,
battery, display and cooling **Detected**; ASUS laptop and ASUS kernel
interfaces **Detected**; asusd, host agent, control helper and polkit policy
**Supported**; performance profile, charge limit, charging policy, GPU MUX,
keyboard backlight, panel backlight, night light and touchpad **Supported**;
dGPU power switch and OLED software dimming **Not available** (the reasons are
shown in the details).

## Packaging

| # | Test | Result |
|---|---|---|
| 20 | `bash packaging/build-rpm.sh` | **PASS** - app and agent RPMs built (plus src/debuginfo/debugsource) |
| 21 | RPM contents (`rpm -qlp`) | **PASS** - binary, helper, polkit policy, desktop file, icons, metainfo, man page, bundled extension; agent binary, D-Bus service file and extension |
| 22 | `appstreamcli validate --no-net` | **PASS** - validation successful (1 pedantic note) |
| 23 | `desktop-file-validate` | **PASS** - valid (one hint about an optional extra category) |
| 24 | `rpmspec -q` | **PASS** - `asus-control-center 2.0.0`, `asuscraft-agent 2.0.0` |
| 25 | `dpkg-parsechangelog` | **PASS** - 2.0.0 entry parses |
| 26 | Flatpak manifest YAML parse | **PASS** |

## Not run, and why

| Test | Reason |
|---|---|
| Hardware **write** tests (charge limit, profile, MUX, keyboard LED) | deliberately not performed. No safe, justified plan exists for flashing EC state from an automated run, and the task forbids destructive tests. The write paths are the existing, verified 1.2.5 providers (helper re-read, asusd read-back). |
| Polkit authentication prompt | needs an interactive session and changes hardware; not exercised. |
| DEB package build | `debhelper` is not installed on this Fedora host. The RPM path was built instead. |
| Flatpak bundle | `flatpak-builder` and the `org.gnome.Sdk` runtime are not installed here. The manifest parses and its files were checked. |
| Visual screenshot inspection | the image is not presented visually to the model in this environment; the widget tree was verified instead. |
| KDE touchpad control | reported as unavailable by design - the app does not duplicate KDE's own touchpad panel. |

## Observations

- The Broadway backend prints `Gdk-WARNING: Duplicate call to
  gdk_frame_timings_submitted()`. It comes from the headless Broadway
  compositor path, not from the application; the real Wayland run had no such
  warning.
- One headless run printed `OLED dimming: GDBus.Error ... No such method
  SoftBrightness`. This is the existing, non-fatal probe of the Soft
  Brightness Plus service when the extension is not running; it does not
  abort the app.
