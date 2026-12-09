# Test Report

Every result below was actually executed in this working copy on
2026-12-09. Nothing is marked as passed without a command and its output.

## Environment

| | |
|---|---|
| Machine | ASUS Vivobook Pro 15 N6506CU (Intel Core Ultra 9 285H, RTX 4050 Laptop, 2880x1620 OLED) |
| OS | Fedora Linux 45 (Workstation), kernel 7.3.8-300.fc45.x86_64 |
| Desktop during tests | KDE Plasma on Wayland; the GUI was also exercised headlessly (GTK Broadway) |
| Compiler | g++ (GCC) 16.2.1 |
| GTK / libadwaita / GLib | 4.24.2 / 1.10.0 / 2.90.1 |
| Baseline | the 1.2.5 tree (matches upstream `release/1.2.5`) |
| Working branch | local `refactor/2.0` (upstream `1.25` untouched) |

## Automated checks

| # | Command | Result |
|---|---|---|
| 1 | `make clean && make` | **PASS** - exit 0, 0 warnings with `-Wall -Wextra` |
| 2 | `./asus-control-center --check` | **PASS** - `0 failure(s)` |
| 3 | `./asus-control-center --self-test` | **PASS** - exit 0 on real hardware |
| 4 | `make test` | **PASS** - exit 0 (`--check`, `bash -n data/acc-helper`, `--self-test`) |
| 5 | `bash -n data/acc-helper` | **PASS** |
| 6 | `make -C agent` | **PASS** - exit 0, 0 warnings |
| 7 | `./agent/asuscraft-agent --check` | **PASS** - `0 failure(s)` |
| 8 | `./asus-control-center --version` | **PASS** - `asuscraft 2.0.0` |

## Real backend data (read-only harness on this laptop)

| Probe | Observed |
|---|---|
| Battery | ok, 74 %, discharging, AC offline, 15.53 V, 36 W, 46/62/75 Wh now/full/design, 535 cycles, OEM S560647, limit 0 % |
| CPU | Intel Core Ultra 9 285H, 16 logical / 16 cores, ~1.8 GHz live of 5.4 GHz max, governor `powersave`, 62 °C |
| GPUs | Intel `i915` (`8086:7D51`) and NVIDIA RTX 4050 (`10DE:28A1`, driver `nvidia`), detected independently |
| Display outputs | internal eDP connected/enabled with modes; HDMI/DP disconnected - read live |
| Applications | 164 discovered: 133 desktop entries, 27 Flatpak, 4 Steam; categories game/graphics/dev/AV/utility/other |
| NVIDIA processes | real driver data (compute process with memory) plus a process holding `/dev/nvidia*` open |
| NVIDIA tools | `nvidia-smi` 620.73.04, `nvidia-settings`, `nvidia-modprobe`, `vulkaninfo` available; `glxinfo` marked unusable on Wayland |
| Offload | PRIME prefix generated (`__NV_PRIME_RENDER_OFFLOAD=1 ...`) |
| History | a sample is stored in `~/.local/share/asus-control-center/battery-history.tsv` |

## GUI verification

The window was driven headlessly on GTK Broadway while the widget tree
(type, label, visibility, visible stack child) was dumped. A pixel
screenshot could not be inspected in this environment (images are returned
to the model as raw data), so structure was verified instead.

| # | Test | Result |
|---|---|---|
| 9 | Launch on the real Wayland session | **PASS** - 4 s, no GTK critical/error, closed cleanly |
| 10 | Primary sidebar rows | **PASS** - exactly `Controls` and `Scans` |
| 11 | Nested Controls rows | **PASS** - Battery care, Performance, Graphics, Display, Keyboard backlight, Touchpad, Applications, Device |
| 12 | No horizontal Controls tab bar | **PASS** |
| 13 | Selecting each of the 8 rows | **PASS** - the Controls stack child matches every time |
| 14 | Clicking `Controls` | **PASS** - the category rows collapse and re-open; content stays on its group |
| 15 | Clicking `Scans` | **PASS** - outer stack becomes `scans` |
| 16 | Scans overview | **PASS** - `Run scan` produces all five groups |
| 17 | Scans diagnostics tab | **PASS** - built lazily on first open |
| 18 | Theme toggle (destroy/rebuild) | **PASS** - exit 0 after the stale-pointer fix |
| 19 | Language toggle (destroy/rebuild) | **PASS** - exit 0 |
| 20 | Arabic + RTL + dark boot | **PASS** - exit 0, no app warnings |
| 21 | Battery history expander | **PASS** - with 3 stored samples the trend is drawn and no empty-state text remains |
| 22 | Battery health report | **PASS** - 83 % health / 17 % wear / 80 %-range message from real data |
| 23 | Application library | **PASS** - `164 / 164` rows, filters and search wired |
| 24 | GPU preference | **PASS** - clicking Auto writes `[gpu-prefs] jarvis.desktop=nvidia` and opens the launch-command dialog |
| 25 | Device center | **PASS** - CPU, Intel/NVIDIA GPUs, OEM S560647 battery, `wlo1` Wi-Fi `iwlwifi`, `enp46s0` Ethernet `r8169`, NVIDIA HDA audio |

## Scan reports

| # | Test | Result |
|---|---|---|
| 26 | Text report | **PASS** - written |
| 27 | JSON report | **PASS** - valid JSON (`python3 json.load`), 32 results, 5 groups |
| 28 | HTML report | **PASS** - 5 group tables, details blocks, escaped text |

Status distribution of the 32 results on this machine: 14 Supported, 14
Detected, 1 Needs verification (storage check), 3 Not available (dGPU
switch, software dimming, touchpad on KDE). No check failed.

## Packaging

| # | Test | Result |
|---|---|---|
| 29 | `bash packaging/build-rpm.sh` | **PASS** - app and agent RPMs (+ src/debuginfo/debugsource) |
| 30 | RPM contents | **PASS** - binary, helper, polkit policy, desktop file, icons, metainfo, man page, extension; agent binary, D-Bus service and extension |
| 31 | `appstreamcli validate --no-net` | **PASS** |
| 32 | `desktop-file-validate` | **PASS** (one optional-category hint) |
| 33 | `rpmspec -q` | **PASS** - both packages 2.0.0 |
| 34 | `dpkg-parsechangelog` | **PASS** - 2.0.0 entry |
| 35 | Flatpak manifest YAML parse | **PASS** |

## Not run, and why

| Test | Reason |
|---|---|
| Hardware **write** tests (charge limit, profile, MUX, keyboard LED) | deliberately not performed: no safe automated plan for EC writes. The write paths are the existing providers (helper re-read, asusd read-back). |
| Polkit authentication prompt | needs an interactive session and changes hardware. |
| DEB package build | `debhelper` is not installed on this Fedora host. |
| Flatpak bundle | `flatpak-builder` and the GNOME SDK runtime are not installed here. |
| Per-process GPU utilisation | the NVIDIA driver does not expose it; the column is reported as unknown. |
| Automatic per-app launch | the preference is stored and the exact PRIME launch command is shown/copied; the app does not launch arbitrary desktop entries itself. |
| Visual screenshot review | images are not presented visually to the model here; the widget tree was verified instead. |

## Observations and limitations

- The Broadway backend prints `Gdk-WARNING: Duplicate call to
  gdk_frame_timings_submitted()`. It comes from the headless Broadway path,
  not the application; the real Wayland run had no such warning.
- The OLED dimming probe can print a non-fatal `No such method
  SoftBrightness` when the extension service is not running.
- All EDID files were empty during the final Display check (a MUX state), so
  the panel resolution and model honestly showed "—" instead of a stale
  value; they are re-read on every refresh.
- On KDE the touchpad control reports "not available" by design (KDE has its
  own touchpad panel).
