# ASUS Control Center 2.0 - Independent Engineering Audit

Date: 2026-12-09
Branch audited: `refactor/2.0` (local), baseline upstream `1.25` /
`release/1.2.5`
Platform: Fedora 45, KDE Plasma Wayland, ASUS Vivobook Pro 15 N6506CU
(Intel Core Ultra 9 285H + RTX 4050 Laptop), kernel 7.3.8.

Method: read every source file, then verify claims against the live machine
with **read-only** commands. No hardware setting was changed during this
audit. Statuses used: PASS, FAIL, BLOCKED, NOT TESTED.

---

## 1. Hardware capability matrix

Legend for **Access**: R = verified read; W = write interface exists and is
used; W? = write interface exists but support is unverified (never used);
- = not exposed. "Verified by" is how a successful write is proven.

| Area | Detected on this unit | Interface | Access | Verified by | Status |
|---|---|---|---|---|---|
| Battery telemetry | BAT0, 74 %, 15.53 V, 36 W, 535 cycles | `/sys/class/power_supply/BAT0` | R | sysfs values cross-checked with `--self-test` | PASS |
| Battery health | 62.2 / 75.0 Wh = 83 % | calculated from measured Wh | R | full/design, never current charge | PASS |
| Charge limit | current limit 0 % | `charge_control_end_threshold` | R W | helper writes and re-reads | PASS |
| Charging policy | Standard (0) | `asus-armoury/.../charge_mode` (fallback WMI) | R W | helper writes and re-reads | PASS |
| AC adapter | AC0, offline | `power_supply/AC0/online` | R | sysfs | PASS |
| Platform profile | balanced, choices quiet/balanced/performance | sysfs + asusd | R W | asusd property read-back; helper read-back | PASS |
| Fan control | 1 fan sensor, **no pwm file anywhere** | hwmon `fan1_input` only | R | absence checked in every hwmon device | Monitoring only |
| Thermal sensors | coretemp, acpitz, nvme | hwmon | R | live values | PASS |
| GPU MUX | live=hybrid, queued=ultimate | `gpu_mux_mode` + asusd armoury | R W | queued value + post-reboot request record; helper exit 5 = unconfirmed | PASS (with restart) |
| dGPU power switch | **absent** (`dgpu_disable` not exposed) | - | - | file checked, not assumed | Unsupported (honest) |
| NVIDIA runtime power | driver loaded, GPU awake (2 W) | `/proc/modules`, nvidia-smi | R | live | PASS (read) |
| Intel graphics | i915, 8086:7D51 | PCI + DRM | R | live | PASS (read) |
| Keyboard backlight | LED present, level 0 | `/sys/class/leds/*kbd_backlight*` | R W | helper writes and re-reads | PASS |
| Panel backlight | `intel_backlight` | `/sys/class/backlight` + logind | R W | logind `Session.SetBrightness` | PASS |
| OLED software dimming | Soft Brightness Plus not installed | GSettings schema (extension) | R W | extension D-Bus/GSettings | Unsupported until installed (honest) |
| Display / refresh | EDID currently unreadable (0-byte edid in this MUX state); eDP connector connected | DRM EDID + connectors | R | connector status/modes read live; resolution shows "—" when EDID is empty | PASS (honest "—") |
| Night light | KDE Night Color available | `kwinrc [NightColor]` | R W | value read back | PASS |
| Touchpad | GNOME schema not applicable on KDE | desktop setting | R W | gated on GNOME in both paths | Unsupported on KDE (honest) |
| asusd | active | `xyz.ljones.Asusd` | R W | property read-back | PASS |
| asus-shutdown hook | enabled | systemd | R | `systemctl is-enabled` | PASS |
| Host agent | installed, D-Bus activated | `io.github.asuscontrolcenter.Agent` | R W | method calls | PASS |
| Polkit helper | installed, policy present | `io.github.asuscontrolcenter.helper` | W | helper exit code + read-back | PASS |
| Polkit authorization | `auth_admin_keep` | policy XML | - | inspected | PASS |
| Applications / games | 164 (133 desktop, 27 Flatpak, 4 Steam) | desktop entries, Flathub exports, Steam VDF | R | parsed metadata | PASS |
| NVIDIA processes | real compute list + `/dev/nvidia*` holders | nvidia-smi + `/proc` | R | driver output | PASS |
| Per-process GPU utilisation | **not exposed by the driver** | - | - | - | Unsupported (honest) |
| Per-app GPU preference | record + PRIME prefix | settings.conf + env prefix | R W? | preference file written; launch prefix generated | Partial (app does not launch entries) |

---

## 2. Security and privilege escalation audit

The boundary: GUI (user) -> host agent (user, session bus) -> `pkexec`
-> whitelist helper (root, polkit `auth_admin_keep`) or asusd (its own
policy) / logind (user session).

What is correct (verified by reading the code):

- No `sudo`, `setuid`, `pkexec` outside the fixed absolute paths, no
  `system()` and no `g_shell_parse_argv` anywhere in `src/` or `agent/`.
- Every privileged write is validated three times: app
  (`commands.cpp` whitelist), agent (`run_helper`), helper (`case` arms).
- The helper takes exactly 1-2 arguments, uses fixed values, discovers device
  paths read-only, and re-reads every written value (`set_val`). The MUX is
  the one documented exception (firmware reports the running mode until
  reboot); it returns 5 when it cannot confirm.
- The polkit action requires `auth_admin_keep`, never `yes`.
- The host agent refuses to run as root and owns no privilege.
- Password storage: PBKDF2-HMAC-SHA256, 600 000 iterations, 16-byte salt
  from `getrandom`, config file forced to 0600.
- The Flatpak manifest grants no `--filesystem=host`, no `--device=all` and
  no unrestricted system bus.

Findings:

| ID | Sev | Finding | Evidence | Recommendation |
|---|---|---|---|---|
| S1 | Medium | The Flatpak still grants `--talk-name=org.freedesktop.portal.Desktop` although the only user (the Software Center) was removed. | `flatpak/*.yml` finish-args; `src/control/portal.cpp` deleted | Remove the permission. Least privilege. |
| S2 | Low | `acc_ctl_available()` returns TRUE when the agent is merely connected, without checking that the agent advertises the `hardware` capability. The helper status can therefore read "available" while a write would fail. | `src/control/ctl.cpp`, `acc_agent_capabilities()` | Require `hardware` in the agent capabilities, or the local helper. |
| S3 | Info | The agent does not check the D-Bus sender. On a per-user session bus this is the same trust domain as the user, and pkexec still requires admin auth, so there is no privilege escalation. | `agent/main.cpp` `handle_method` ignores `sender` | Document; optionally reject foreign uids (not needed on the session bus). |
| S4 | Low | Command programs are resolved through `PATH` (`g_find_program_in_path`). Everything runs as the user and the privileged helper uses absolute paths, so this is not a privilege boundary, but a shadowed tool changes what a command means. | `src/control/commands.cpp` `resolve_program` | Consider a fixed, minimal PATH for the agent, or absolute candidates. |
| S5 | Low | `helper_local()` and the agent check `G_FILE_TEST_EXISTS` for `pkexec` and the helper instead of `IS_EXECUTABLE`. | `src/control/hostcmd.cpp`, `agent/main.cpp` | Use `G_FILE_TEST_IS_EXECUTABLE`. |
| S6 | Info | The MUX helper exits 0 when `pending_reboot=1` even without a confirmed read-back. The app treats it as queued, not applied, and verifies after restart. | `data/acc-helper` `set-gpu-mux` | Keep; the UI wording must keep saying "queued". |
| S7 | Info | Sign-in uses `pkexec /usr/bin/true` as an admin probe, which raises the generic pkexec prompt. It is an explicit user action on the login page, not a silent write. | `acc_host_check_admin` | Acceptable; document. |

No P0 security issue was found.

---

## 3. Architecture and code quality report

Strengths:

- Clear layering (probe read-only / control writes / UI), one host layer
  (`hostcmd.cpp`), one shared command table, one helper whitelist source.
- Capability gating is based on kernel/service interfaces, never model
  names; "unknown" is rendered as "—", never 0.
- Every module tear-down clears its static pointers; the window rebuilds
  cleanly (theme and language toggles verified after the grayscale fix).
- Honest states throughout (fans monitoring only, dGPU switch not offered,
  queued MUX labelled queued, KDE touchpad unsupported).

Weaknesses (ordered by impact):

| ID | Area | Observation | Suggestion |
|---|---|---|---|
| A1 | Maintainability | `pages.cpp` is ~2 000 lines: six control pages, settings, global refresh and teardown. | Split each page into its own file, or at least move the refresh into per-page functions. |
| A2 | Performance | Several probes are read more than once per 2 s tick (battery in window, pages, monitor, battery center; hwmon in several places). | Read once per tick into a small snapshot struct and pass it down. |
| A3 | UI churn | `gpu_center` destroys and rebuilds its GPU cards every 2 s (the process/tool/app lists are cached, the device list is not). | Throttle or update labels in place. Rebuilding widgets every tick also drops focus/hover state. |
| A4 | Resource use | The 2 s refresh runs for every built page even when the window is hidden or a group is not visible. | Pause when `!gtk_widget_get_mapped()`, and skip hidden groups. |
| A5 | Localization | Technical values stay English by design, but some user-facing phrases are untranslated ("AC connected", "Battery", "compute", "device open", "available"/"limited"). | Move the user-facing ones into the i18n table. |
| A6 | Accessibility | Icon-only header buttons (refresh, theme, menu) rely on tooltips; tooltips are not accessible names. | Add `gtk_accessible_update_property` names, and accessible labels on status pills. |
| A7 | Robustness | Module state is a set of file-scope statics with manual teardown - the exact pattern that produced the rebuild crash. | Long term: own state in a GObject or a small context struct with one teardown registry. |
| A8 | Fragility | `pages.cpp` builds a display row with `w_row(..., NULL)` then reaches into the last child to set the value. | Extend `mc_row` to return the value label. |
| A9 | Testability | Most scan/report logic is static inside `scans.cpp`; only the export entry is public. | Move parsing/format helpers into a testable unit. |
| A20 | Docs | Many root-level reports describe 1.2.5 (historical). The new docs are accurate. | Keep the historical ones clearly dated; they are not instructions. |

The agent and the app share `commands.cpp`, but the enum order and the
helper whitelist are only kept in sync by tests - there is no compile-time
link between `data/acc-helper` and the C++ whitelist. The `--check` suite
covers the values, not the shell file itself (`make test` adds `bash -n`).

---

## 4. Prioritized bug list

| Pri | Bug | Where | State |
|---|---|---|---|
| P0 | Segfault when rebuilding the window (theme or language toggle): the grayscale wrapper pointer was stale after destroy. | `src/ui/mcui.cpp` | **FIXED** in this branch, verified (toggle exit 0) |
| P1 | Touchpad control claimed a GNOME backend on KDE because the agent path ignored the desktop. | `src/control/touchpadctl.cpp` | **FIXED** in this branch, verified (KDE -> unavailable) |
| P1 | Unused Flatpak portal permission after the Software Center removal. | `flatpak/*.yml` | OPEN (S1) |
| P1 | GPU device cards rebuilt every 2 s. | `src/ui/gpu_center.cpp` | OPEN (A3) |
| P2 | `acc_ctl_available()` conflates agent presence with helper capability. | `src/control/ctl.cpp` | OPEN (S2) |
| P2 | Icon-only buttons have no accessible name. | `src/ui/window.cpp` | OPEN (A6) |
| P2 | Untranslated user-facing phrases in the new pages. | `device_page.cpp`, `gpu_center.cpp` | OPEN (A5) |
| P2 | Duplicate probe reads per tick. | `pages.cpp`, `monitor.cpp`, `battery_center.cpp` | OPEN (A2) |
| P2 | File-dialog filter `GListStore` ownership is not explicit (possible small leak per export). | `src/ui/scans.cpp` | OPEN, needs GTK API check |
| P3 | `EXISTS` instead of `IS_EXECUTABLE` for pkexec/helper. | `hostcmd.cpp`, `agent/main.cpp` | OPEN (S5) |
| P3 | Running-process detection is heuristic for quoted `Exec` lines and wrappers. | `src/apps/apps.cpp` | OPEN, documented |
| P3 | Refresh runs when hidden. | `src/ui/window.cpp` | OPEN (A4) |

No fake hardware value or unverified success claim was found in the
current code. No capability is enabled from file existence alone
(`dgpu_disable` is the proof: exposed as "needs verification", never used).

---

## 5. Proposed implementation plan (awaiting approval)

Each stage is small and independently reviewable. **Nothing below is
implemented yet** except the test suite (deliverable 6).

| Stage | Change | Files | Risk | Verification |
|---|---|---|---|---|
| A | Remove the unused Flatpak portal permission (S1) | `flatpak/*.yml` | Low | YAML parse; permission grep |
| B | Helper availability checks the agent's `hardware` capability (S2) and `IS_EXECUTABLE` (S5) | `ctl.cpp`, `hostcmd.cpp`, `agent/main.cpp` | Low | `--check` + manual agent status |
| C | Throttle/in-place update of GPU device cards (A3); pause refresh when hidden (A4) | `gpu_center.cpp`, `window.cpp` | Low | GUI harness: same labels, no repeated rebuild |
| D | One probe snapshot per tick (A2) | `window.cpp`, `pages.cpp`, new small `probe/snapshot` | Medium | `--check`, GUI parity |
| E | Accessibility names + translate remaining user-facing phrases (A5/A6) | `window.cpp`, `device_page.cpp`, `gpu_center.cpp`, `i18n.*` | Low | AR/EN dump, `G_STATIC_ASSERT` count |
| F | Split `pages.cpp` refresh into per-page functions (A1) and extend `mc_row` (A8) | `pages.cpp`, `mcui.*` | Medium | Build + GUI parity |
| G | Verify and fix the file-dialog filter ownership | `scans.cpp` | Low | Read GTK docs, re-export |

Recommended order: A, B, C, E, G, then D and F (the larger ones).

---

## 6. Automated test suite

`make test` now runs, in order:

1. `./asus-control-center --check` - the pure-logic assertions in
   `unit_checks()` (`src/main.cpp`). Extended by this audit with:
   - the helper whitelist for every verb and its boundary values;
   - argument validation for every argument kind (service, device, boot id,
     bool, no-argument commands);
   - argv construction for the kept commands (tolerant when a tool is not
     installed);
   - the journal boot-id dash stripping;
   - the command enum bounds and id round-trip;
   - `display_out_summary()` on a fabricated connector;
   - the MUX request lifecycle and the supergfxd detection (existing).
2. `bash -n data/acc-helper` - the shell helper parses.
3. `./asus-control-center --self-test` - the read-only hardware report and
   the sign-in crypto self test; non-zero on failure.

Separately, `make -C agent && ./agent/asuscraft-agent --check` runs the
agent's own assertions (the app and the agent share the command table).

A GUI smoke harness (GTK Broadway + widget-tree dump) is used during this
audit but lives in the ignored `build/harness/` directory; it is not shipped
because it needs a display backend.

---

## 7. Release readiness report

| Criterion | Status |
|---|---|
| Builds on Fedora 45, 0 warnings | PASS |
| App logic tests | PASS |
| Hardware self-test | PASS |
| Agent builds and passes | PASS |
| GUI boots, two primary sections, 8 nested groups, EN/AR/dark | PASS |
| Theme/language rebuild lifecycle | PASS (after the P0 fix) |
| RPM (app + agent) builds | PASS |
| AppStream/desktop/spec/changelog metadata | PASS |
| Flatpak manifest | PASS to parse; permission cleanup pending (S1) |
| Hardware write verification | NOT TESTED by design (no writes during the audit) |
| DEB / Flatpak bundles | BLOCKED (toolchain not installed on this host) |
| Accessibility names | OPEN (A6) |
| Stale/unused Flatpak permission | OPEN (S1) |

**Verdict: release-ready for a native RPM release after the P1 items
(S1 portal permission, A3 widget churn) are addressed; the P0 crash is
already fixed and verified.** The remaining P2/P3 items are quality and
hardening work, not blockers. Hardware write behaviour was deliberately not
exercised.

---

## Files touched by this audit

- `src/main.cpp` - extended `unit_checks()` (test suite).
- `AUDIT_REPORT.md` - this document.
- No shipping behaviour was changed.

---

## Addendum - efficiency batch (implemented on request after the audit)

The efficiency part of stage D was implemented after the audit commit, while
stages D (full snapshot refactor) and F (page split) were explicitly not
requested. Nothing here changes what a control does.

Changes:

- **Refresh only the visible Controls group.** `pages.cpp` guards each
  group's refresh with `group_visible()`; switching groups triggers one
  immediate refresh (`controls.cpp`).
- **Pause the refresh while the window is hidden** (`window.cpp`), keeping
  the first refresh after each window build.
- **Short-lived probe caches** (500 ms, shorter than the 2 s tick, so every
  tick still reads fresh values): `hwmon_read` and `cpuinfo_read`, plus a
  one-pass hwmon directory lookup.
- **Temperature read every 3 s** (fans stay live): the coretemp walk was the
  single most expensive sensor read.
- **Static data read once:** CPU topology, hardware max frequency.
- **`gpu_peek()`:** the System Monitor displays a fresh GPU value when one is
  known but never spawns `nvidia-smi` itself.
- **`nvidia-smi` telemetry cache 2 s -> 3 s**; the NVIDIA process list is
  cached 10 s.

Measured cost of one refresh (cold caches, ticks 700 ms apart, sum of the
call durations - a first benchmark that measured the gaps was discarded):

| Controls group | before | after |
|---|---|---|
| Battery care | ~124 ms | ~6 ms |
| Display | ~124 ms | ~1.4 ms |
| Performance | ~124 ms | ~30 ms |
| Graphics | ~124 ms | ~60 ms |

Every group used to pay the full cost on every tick because all pages were
refreshed. What remains on Graphics is live NVIDIA telemetry (`nvidia-smi`
spawn), asusd property reads and the dGPU power scan; on Performance it is
the sensor walk and asusd. Those are D-Bus/sysfs round trips, not redundant
work.

Files: `src/probe/hwmon.{h,cpp}`, `src/probe/cpuinfo.{h,cpp}`,
`src/probe/gpu.{h,cpp}`, `src/ui/pages.cpp`, `src/ui/controls.cpp`,
`src/ui/monitor.cpp`, `src/ui/window.cpp`, `src/apps/nvprocs.cpp`.

Verification: clean build, `--check` 0 failures, `--self-test` reads fans and
temperatures, EN + real AR/RTL GUI dumps, theme/language rebuild toggles all
exit 0.

---

## Addendum 2 - stages D and F (implemented on request)

**Stage D - one probe snapshot per tick.** `acc_page_refresh()` now starts
each tick by invalidating the short-lived probe caches (`battery`,
`hwmon`, `cpuinfo`), so every page and monitor in one refresh shares a
single read and no value is carried over from the previous tick. The
battery probe gained the same 500 ms cache as the other two. The deliberate
3 s temperature cache stays inside hwmon: it is a freshness trade-off, not a
duplicate read.

**Stage F - per-page refresh functions.** The ~470-line `acc_page_refresh()`
body was split into eight named functions (`refresh_battery`, `refresh_gpu`,
`refresh_display`, `refresh_perf`, `refresh_profile`, `refresh_keyboard`,
`refresh_settings`, `refresh_centers`), leaving the entry point as a short
orchestrator with the per-tick snapshot and the group visibility guards.
The Display connector rows now pass the value label out of `mc_row()`
instead of reaching into the last child of the row.

The split was verified per group on the real widget tree. It exposed one
real regression, which is fixed: the extracted functions took `buf` as a
pointer, so `sizeof buf` became 8 and labels were truncated ("19% Dis").
Each function now owns a `gchar buf[128]`, and the labels read
"15% Discharging", "2600 RPM", "0.0 / 6.0 GB" again.

Measured after both stages: Battery ~5 ms, Performance ~31 ms, Graphics
~51 ms per cold tick (only the open group). `make test`, the agent
`--check`, the English and Arabic/RTL GUI dumps and the rebuild toggles all
pass.
