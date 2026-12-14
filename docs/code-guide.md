# ASUS Control Center Code Guide

Per-file responsibilities, how to build/run, what is live, and what the
hardware does not support. Matched to the 2.0 two-section UI (Controls and
Scans).

The app is C++20 (`g++ -std=gnu++20`). GTK4 and libadwaita expose a C API
(and libadwaita has no official C++ binding), so the sources call that API
directly from C++; every `.cpp` file is still plain procedural code.
Build with `make` - it uses `g++` and links no extra C++ runtime beyond the
standard library.

## Source map

| File | Responsibility |
|---|---|
| `src/main.cpp` | App entry: i18n/locale, login gate, 2-second refresh tick, and the read-only `--specs` / `--self-test` hardware report plus `--check` logic assertions. |
| `src/i18n/i18n.cpp` / `.h` | English/Arabic string tables (count-checked with `G_STATIC_ASSERT`); the toggle also flips text direction (LTR/RTL). |
| `src/probe/probe.cpp` / `.h` | Shared helpers: read a sysfs file as trimmed string / int, check path existence. |
| `src/probe/battery.cpp` | Reads the battery node: %, Wh (now/full/design), cycles, status, charge limit. |
| `src/probe/dmi.cpp` | Motherboard/DMI identity strings. |
| `src/probe/hwmon.cpp` | Walks `/sys/class/hwmon` for CPU/board/NVMe temperatures and fan RPMs. |
| `src/probe/gpu.cpp` | GPU telemetry: `nvidia-smi` with a fixed argv through the command table (no shell), AMD sysfs, Intel name only. Cached for 2 s. Unknown fields stay -1 and render as "—". |
| `src/probe/display.cpp` | Parses the internal panel EDID -> resolution, refresh rate, backlight level. |
| `src/probe/sysinfo.cpp` | OS name, RAM size, NVMe model, CPU name. |
| `src/probe/load.cpp` / `.h` | Live CPU load (`/proc/stat` deltas), memory (`/proc/meminfo`), disk (`statvfs`). |
| `src/probe/devs.cpp` / `.h` | **Portability layer**: discovers the battery node, charge-limit file, `asus-armoury` firmware attributes (kernel >= 6.17) with the ASUS WMI platform dir as fallback, the pending-reboot flag, keyboard LED and internal display. No model names are compared. |
| `src/probe/desktop.cpp` / `.h` | GNOME / KDE detection from `$XDG_CURRENT_DESKTOP` and `$DESKTOP_SESSION`, cached. |
| `src/control/ctl.cpp` / `.h` | The privileged write API (`set_perf`, `set_charge`, `set_charge_mode`, `set_gpu_mux`, `set_kbd`): validates against the shared whitelist, then hands the change to the host layer. |
| `src/control/commands.cpp` / `.h` | **The fixed command table**, compiled into both the app and the agent: every command id, its program (fixed candidate list), fixed arguments and one validated argument slot. Also the helper's verb/value whitelist. |
| `src/control/hostcmd.cpp` / `.h` | **One way to reach the host**: `acc_host_run()` uses the agent when connected and runs locally otherwise. |
| `src/control/agent.cpp` / `.h` | Client for the host agent: detection (NameHasOwner -> StartServiceByName -> GetInfo), state, and method calls. The app owns no bus name. |
| `src/control/asusd.cpp` / `.h` | asusd (asusctl) D-Bus client: platform profile, AC/battery profiles, GPU MUX queue and `asus-shutdown` state. Every setter re-reads the service and fails unless the value really changed. |
| `src/control/gfx.cpp` / `.h` | GPU/dGPU state: the graphics-mode verdict (`acc_gpu_probe` reads the firmware MUX, supergfxctl and the eDP owner; the pure `acc_gpu_classify` turns them into Integrated/Dedicated/Hybrid/Unknown with evidence and conflict reporting, and is unit-tested with mocked probes), runtime power, supergfxd conflicts, the firmware dGPU switch, and the advanced management snapshot (supergfxctl modes, switcheroo-control, driver vs PCI power state). Integrated mode is never offered from a file's existence alone, an NVIDIA GPU never implies Dedicated, and a mode switch is a separate, confirmed action. |
| `src/control/muxreq.cpp` / `.h` | The MUX request record: classify the request after a reboot as pending / verified / failed, and explain the reason from the journal. |
| `src/control/backlight.cpp` / `.h` | Hardware panel backlight via logind `Session.SetBrightness` (user session, no root). |
| `src/control/brightness.cpp` / `.h` | OLED dim bridge: reads/writes one GSettings key of the bundled Soft Brightness Plus extension, clamped 10-100 %. |
| `src/control/softdim.cpp` / `.h` | The app's wrapper around the extension management (local or through the agent). |
| `src/control/sbp_local.cpp` / `.h` | Copies the bundled Soft Brightness Plus extension into the user's extension folder, compiles its schema, points it at the internal panel and enables it. |
| `src/control/nightlight.cpp` / `.h` | Night light on both desktops: GNOME through the colour schema, KDE through the `NightColor` group of `kwinrc`. |
| `src/control/nlsettings.cpp` / `.h` | The only place that reads or writes the GNOME night-light schema, one key at a time. |
| `src/control/touchpadctl.cpp` / `.h` | Touchpad switch through the desktop's own setting (GNOME schema), gated on GNOME in both the local and agent paths. |
| `src/user/user.cpp` / `.h` | Local account for the login page: salted PBKDF2-HMAC-SHA256 password, config forced to 0600, boot-scoped "stay signed in". |
| `src/ui/window.cpp` / `.h` | Main window: header, the sidebar (Home, PC Health, Controls with its groups, Scans), stack (home, health, controls, scans, settings), theme/language rebuild, refresh glue, `--page` and the offscreen `--screenshot` mode. Settings lives in the header menu, not the sidebar. |
| `src/ui/health.cpp` / `.h` | The PC Health dashboard: the diagnostics engine in a worker thread, the four-state summary, per-area result cards, PDF export and the local history (open/compare/delete). |
| `src/ui/gpu_manage.cpp` / `.h` | The GPU management card under Graphics: tool/mode discovery, driver vs PCI power state, and the confirmed supergfxctl switch. |
| `src/ui/controls.cpp` / `.h` | The Controls section: a stack over the eight control groups. Maps old page ids to the right group. |
| `src/ui/scans.cpp` / `.h` | The Scans section: the structured read-only scan engine (device, ASUS compatibility, Linux integration, hardware interfaces, environment), report export, and the retained detailed diagnostics tab. |
| `src/ui/pages.cpp` / `.h` | The control groups: Battery, Performance, GPU, Display, Keyboard, Touchpad, plus the secondary Settings page. Each is a MyASUS-style `.accentcard` with honest state and gated controls. |
| `src/ui/sysdiag.cpp` / `.h` | The Testing section (Scans → Testing): it lists the registry of `src/diag/diag.h`, runs one test, one category or everything through `acc_diag_run_with()`, shows progress, five outcome counts, the last-run timestamp and the previous result, and keeps the interactive screen/keyboard tests apart. It adds no checks of its own and writes nothing. |
| `src/diag/diag.cpp` / `.h` | The headless diagnostics engine: one registry of 49 collectors for system, CPU, GPU, storage, battery, cooling, display and security; four honest states; checks (judged) versus facts (reported); text export; the pure classifiers the mocked tests cover. No UI, no hardware writes. |
| `src/diag/diagreport.cpp` | The offline A4 PDF report: Cairo PDF surface + Pango, branded, no serial numbers, with warnings, recommendations and skipped tests. |
| `src/diag/diaghistory.cpp` | Local diagnostic history: TSV files in a 0700 directory (0600 files), list/load/save/delete and the comparison between two reports. |
| `src/ui/specs.cpp` / `.h` | "Laptop specifications" dialog: a read-only snapshot of everything the probes know, plus per-control support status. Opened from Scans. |
| `src/ui/mcui.cpp` / `.h` | **MyASUS UI kit**: `mc_page`, `mc_page_head`, `mc_panel`, `mc_card`, `mc_group`, `mc_feature`, `mc_row`, `mc_switch`, `mc_primary`, `mc_pill`, the brand mark and the grayscale wrapper. |
| `src/ui/ring.cpp` / `.h` | Cairo doughnut gauge used by the battery and thermal cards. |
| `src/ui/theme.cpp` / `.h` | Light/dark choice, preference keyfile, stylesheet path, cairo colors, autostart and notification prefs. |
| `src/ui/theme.css` / `theme-dark.css` | The two skins: every class name exists in both, with the palette defined in the comments at the top. |
| `src/ui/login.cpp` / `.h` | First-run account creation / sign-in page, with the language and theme switches. |
| `agent/main.cpp` | **The host agent**: an unprivileged, D-Bus-activated session service. It runs the shared command table on the host, on a thread with a watchdog. It holds no privilege. |
| `agent/Makefile` | Builds the agent (`make -C agent`), its self test (`--check`) and its installation. |
| `data/acc-helper` | Installed at `/usr/libexec/asus-control-center/acc-helper`. Whitelist-only bash: five verbs, every value hard-coded, no eval. Shared by the native app and the agent. |
| `data/*.policy` / `*.desktop.in` / icon | Polkit action / desktop entry / app icon. |
| `Makefile` | `make` -> one GCC command, `-Wall -Wextra`, 0 warnings; `make test` -> `--check`, helper syntax check and `--self-test`. |

## Build & run

```sh
make                                # compile (0 warnings expected)
./asus-control-center --check       # pure-logic assertions (no hardware)
./asus-control-center --self-test   # read-only hardware report
./asus-control-center               # run the GUI

make -C agent                       # the host agent (a separate package)
./agent/asuscraft-agent --check     # the agent's self test
```

`ACC_DEBUG=1 ./asus-control-center` enables extra debug prints.

## Navigation

Exactly two primary sidebar rows:

- `controls` - Battery care, Performance, Graphics, Display, Keyboard
  backlight, Touchpad (tabs inside the section)
- `scans` - the structured scan plus the detailed diagnostics tab

`settings` is a secondary stack page opened from the header menu. Old page
ids (`home`, `customization`, `battery`, `gpu`, `display`, `performance`,
`system`, `hardware`, `diagnosis`, `support`, `systest`) are mapped to these
sections by `resolve_page()` in `window.cpp` and `acc_controls_select()`.

## What is live vs. needs approval

| Control | Status |
|---|---|
| Gauges, labels, temperature trend (read-only telemetry) | Live |
| Login page / remembered username | Local only (PBKDF2-HMAC-SHA256, no plaintext) |
| Laptop specifications sheet | Live, read-only snapshot |
| Charge limit 60/80/100 + charging policy | Live via polkit helper, verified by the helper |
| Performance profile | Live via **asusd** (read-back verified); helper only when asusd is absent |
| GPU MUX (Hybrid/Ultimate) | Requested through the helper, queued through asusd when the EC refuses; applies at shutdown + restart |
| Keyboard LED level 0-3 | Live (`set-kbd`) when the LED node exists |
| NVIDIA telemetry | Read-only from `nvidia-smi` |
| Touchpad on/off | Through GNOME's own setting; unsupported elsewhere |
| Night light / Eye care | GNOME (colour schema) and KDE (`kwinrc`) |
| Scans | Read-only detection and diagnostics; write capability is never tested silently |

## Known hardware limits (honest states)

- Fans: monitoring only - hwmon exposes RPMs but no manual control.
- `charge_mode` is read from the WMI/armoury file; "—" when unreadable.
- An unknown charge threshold clears all limit radios and shows "—".
- GPU driver state (`/proc/modules`) and the live MUX mode are shown
  separately; one is never inferred from the other.
- Without a `dgpu_disable` attribute, "Integrated only" is disabled with the
  reason. The NVIDIA driver is not unloaded as a substitute.
- A queued MUX write is labelled queued, never live, until a restart.
- Values the probes cannot read are shown as "—", never as 0.
