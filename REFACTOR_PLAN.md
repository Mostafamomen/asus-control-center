# ASUS Control Center 2.0 — Refactor Plan

This document is the Stage 0 audit required before any code change. It records
what the 1.2.5 tree contains, what is kept, moved or removed, and why.

## 1. Baseline evidence

The starting branch was `1.25`, as required. Branch tips read from the
upstream repository on 2026-12-09:

| Ref | Commit |
|---|---|
| `1.25` | `0c020d411a28fbd3bb251f82c9a18912440641fc` |
| `release/1.2.5` | `55b4a3a43919155f34639a2c296b8fa2488bb5f2` |
| `main` | `165548a38d5ca556bbab7fb03af2c0208fab6331` |

Findings:

- `1.25` and `release/1.2.5` differ in exactly one file,
  `FINAL_RELEASE_CHECKLIST_1.2.5.md`. No source file differs, so no fix
  exists only in one of the two branches.
- `main` is **not** an equivalent baseline: it differs from `1.25` in 405
  files (1 401 insertions, 78 035 deletions). The refactor therefore starts
  from the 1.2.5 tree, never from `main`.
- The working copy `/home/mostafa/Downloads/asus-control-center-1.2.5`
  matches `release/1.2.5` file-for-file except
  `.github/workflows/flatpak.yml` (the local copy omits the `elfutils`
  install line). That local difference is pre-existing and unrelated to this
  refactor; it is left untouched.
- **The working copy had no `.git` directory**, so branch switching was not
  possible in place. A local repository was initialised from the existing
  files, the 1.2.5 tree was committed as the baseline
  (`ae29280`), and all work happens on the new branch `refactor/2.0`. The
  baseline commit is the rollback path; the upstream `1.25` branch is not
  touched.

## 2. What the tree is

ASUSCraft/ASUS Control Center is a C++20 GTK4 + libadwaita desktop
application (one `g++` command, `-Wall -Wextra`, 0 warnings at baseline).
90 C/C++ files, ~18 400 lines under `src/` plus the separate host agent.

Layers:

| Layer | Files | Role |
|---|---|---|
| Probes (read-only) | `src/probe/*` | sysfs, EDID, DMI, `/proc`, hwmon, `nvidia-smi` through a fixed argv |
| Controls (writes) | `src/control/*` | whitelist helper, asusd D-Bus client, GPU MUX, backlight, night light, touchpad, Soft Brightness Plus, host-agent client |
| Shared command table | `src/control/commands.cpp` | 23 command ids compiled into both the app and the agent |
| UI | `src/ui/*` | 14 pages plus the MyASUS-style widget kit |
| Account | `src/user/*` | local salted password login |
| i18n | `src/i18n/*` | positional EN/AR tables, count-checked at compile time |
| Host agent | `agent/` | unprivileged session-bus service, separate package |

Privileged surface at baseline: one polkit action, the whitelist-only
`data/acc-helper` (five verbs: `set-charge`, `set-charge-mode`, `set-perf`,
`set-gpu-mux`, `set-kbd`), the `xyz.ljones.Asusd` system-bus service, and the
host agent as a pure client-side bridge. The GUI never runs as root and keeps
no bus name of its own.

## 3. Current navigation inventory

The sidebar has 11 rows in three groups:

| # | Page id | Content |
|---|---|---|
| 0 | `home` | MyASUS-style dashboard: hero, laptop mock, stat tiles, warranty, updates |
| 1 | `customization` | hub with tabs: performance, battery, GPU, display |
| 2 | `hardware` | live device/CPU/GPU/memory/storage/battery/cooling/display cards |
| 3 | `diagnosis` | System Diagnosis (`sysdiag.cpp`): hardware and software checks + report |
| 4 | `systest` | System Testing (`systest.cpp`): 25 interactive/automatic tests |
| 5 | `quickactions` | shortcut grid to other pages |
| 6 | `sysmgr` | generic PC management: health, storage cleanup, startup, processes, updates |
| 7 | `softcenter` | generic software centre: apps, updates, drivers, Flatpak manager |
| 8 | `pcmanager` | generic PC management hub over sysmgr/sysdiag/softcenter |
| 9 | `support` | ASUS support links, warranty, specs shortcut |
| 10 | `settings` | language, theme, autostart, notifications, helper/agent status |

## 4. "CAN" investigation

The task asks what "CAN" refers to. A repository-wide search for the whole
word (C/C++ sources, headers, shell, CSS, YAML, Markdown) finds **no CAN-bus
code, no CAN device, no CAN library and no CAN-related hardware control**.
Every hit is the ordinary English verb ("can be distributed", "can never
drift"). There is nothing to remove or preserve; no dependency exists.

## 5. Keep / move / remove decisions

### Removed (generic PC management, out of the two-section product scope)

| File | What it does | Why it is safe to remove |
|---|---|---|
| `src/ui/pcmanager.cpp/.h` | hub over sysmgr/sysdiag/softcenter + quick tools (file manager, terminal, calculator…) | pure generic-PC UI; no ASUS hardware code |
| `src/ui/sysmgr.cpp/.h` | health, storage cleanup, startup list, process list, update centre | generic maintenance; its cleanup paths are not ASUS hardware |
| `src/ui/softcenter.cpp/.h` | app/update/driver listings, Flatpak install/remove | generic software management |
| `src/ui/quickactions.cpp/.h` | shortcut buttons to other pages | duplicate navigation once the nav is two sections |
| `src/ui/systest.cpp/.h` | 25 hardware/software tests, interactive windows | duplicate diagnostic surface: `sysdiag.cpp` already covers screen, keyboard, touchpad, RAM, USB, battery, thermal, storage, memory, fans and services |
| `src/ui/home.cpp/.h` | dashboard with stat tiles, warranty, laptop mock | duplicate system-information dashboard; every real value it shows is available in Controls or Scans |
| `src/ui/hubs.cpp/.h` | customization/hardware/support hubs | superseded by the new `controls.cpp` and `scans.cpp` |
| `src/ui/spark.cpp/.h` | cairo temperature trend line | used only by the removed dashboard |
| `src/control/portal.cpp/.h` | XDG Software portal launcher | used only by the removed software centre |

`sysdiag.cpp` is **kept**, not deleted: it is a real, read-only diagnostic
engine that belongs in Scans. Its shortcut panel to the removed `systest`
page is removed.

`specs.cpp` is **kept**: it is a read-only hardware snapshot used as the
"Hardware identification" detail view in Scans.

`pages.cpp` is **kept and edited**: battery, GPU, display, performance,
keyboard, touchpad and settings controls are the actual hardware controls.
The generic System and Support page builders are removed from it.

### Kept unchanged (backend)

All probes, all control backends still used by Controls/Scans (helper, asusd,
GPU MUX, backlight, night light, touchpad, Soft Brightness Plus, host agent),
the local account, the i18n mechanism, the host agent and the polkit helper.

### New

| File | Role |
|---|---|
| `src/ui/controls.h/.cpp` | Controls page: grouped tabs (Battery, Performance, GPU, Display, Keyboard & lighting, Touchpad) |
| `src/ui/scans.h/.cpp` | Scans page: structured read-only scan engine + report export, plus the retained detailed diagnostics tab |

## 6. Target navigation

Exactly two primary sidebar rows:

1. **Controls** — all supported laptop settings.
2. **Scans** — read-only detection, compatibility, integration, capability and
   diagnostic results.

Settings, About and Sign out move to the header menu (a menu is not a
primary navigation section). No third primary section exists.

Old page ids used by internal buttons are mapped: `home`/`customization`/
`system` → Controls; `diagnosis` → Scans; `battery`, `gpu`, `display`,
`performance` → the matching Controls tab.

## 7. Capability model for Scans

Every result is one of:

- **Supported** — provider plus a verified read, or a verified integration.
- **Detected** — hardware or interface found, not exercised.
- **Needs verification** — an interface exists but no safe proof is available.
- **Warning** — something is present but conflicting or degraded.
- **Failed** — a check ran and failed.
- **Not available** — the kernel/desktop exposes nothing.

Scans are read-only by default. No scan writes to hardware. Write capability is
reported separately as "not tested" unless an explicit user action in Controls
has verified it (the asusd profile and MUX paths re-read their state after a
write; the helper writes are verified by the helper itself).

## 8. Risks and mitigations

| Risk | Mitigation |
|---|---|
| Removing `home.cpp` leaves stale `AccUI` fields in `window.cpp` | `window.h` and `window.cpp` are rewritten together; the refresh loop keeps only fields that still exist |
| Removing `systest` breaks the sysdiag shortcut | the shortcut panel is removed from `sysdiag.cpp` |
| Old nav ids called by buttons/specs | a compatibility mapping in `controls.cpp`/`acc_ui_nav_to` |
| Losing useful hardware functionality | every removed file is audited above; probes/controls stay; `--specs` remains the full hardware report |
| Arabic/English tables drift | new strings are appended to both tables in the same order; the count assert still guards them |
| Packaging references deleted pages | Makefile source list, RPM spec, man page, metainfo and docs are updated in Stage 5 |

## 8. Build and verification gates

1. `make` with 0 warnings.
2. `./asus-control-center --check` (pure logic).
3. `./asus-control-center --self-test` (read-only hardware report).
4. GUI launch under a display (Wayland/Xvfb/Broadway as available), GTK log
   inspection, both pages reachable, exactly two nav rows.
5. `make -C agent` unchanged and passing `--check`.
6. RPM/DEB/Flatpak metadata consistency checked by inspection (building the
   packages needs sudo for build deps and is documented as such).

## 9. Execution order

- Stage 0: this audit (done).
- Stage 1: navigation/architecture cleanup.
- Stage 2: MyASUS-inspired Controls/Scans UI.
- Stage 3: reconnect verified hardware controls.
- Stage 4: structured diagnostics and reports.
- Stage 5: build system, packaging, docs.
- Stage 6: build, run, verify, report.
