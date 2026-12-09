# Removed features

This refactor removes generic PC-management UI and duplicate surfaces. No ASUS
hardware backend was deleted: every probe and every control backend used by
Controls or Scans is retained.

## Removed files

| File | What it implemented | Why removing it is safe |
|---|---|---|
| `src/ui/pcmanager.cpp/.h` | a hub over System Manager, System Diagnosis and Software Center, plus quick tools (file manager, terminal, calculator, monitor, disk usage, settings, software) | generic desktop utilities, not ASUS hardware; the diagnosis it hosted is kept in Scans |
| `src/ui/sysmgr.cpp/.h` | health overview, storage cleanup, startup list, process list, update centre | generic PC maintenance; the cleanup paths are unrelated to ASUS hardware. Its `--self-test` hook only checked that cleanup logic and was dropped with it |
| `src/ui/softcenter.cpp/.h` | app/update/driver listings and Flatpak install/remove | generic software management; nothing in Controls or Scans needs it |
| `src/ui/quickactions.cpp/.h` | a grid of shortcut buttons to other pages | duplicate navigation; the two-section sidebar replaces it |
| `src/ui/systest.cpp/.h` | 25 automatic/interactive tests (screen, keyboard, touchpad draw pad, USB, speaker, microphone, camera, network, updates, modules...) | a duplicate diagnostic interface: `sysdiag.cpp` already covers screen, keyboard, touchpad, RAM, USB, battery, thermal, storage, memory use, fans and services, and it stays in Scans |
| `src/ui/home.cpp/.h` | dashboard: hero, laptop mock, stat tiles, warranty, update card, quick links | a duplicate system-information dashboard; the live values are in Controls and the detection results in Scans |
| `src/ui/hubs.cpp/.h` | Customization / Hardware / Diagnosis / Updates hubs | Customization is now Controls, Hardware detection is now Scans, Diagnosis is the Scans diagnostics tab; the ASUS support-link hub is out of the two-section scope |
| `src/ui/spark.cpp/.h` | cairo temperature trend line | used only by the removed dashboard |
| `src/control/portal.cpp/.h` | XDG Software portal launcher | used only by the removed Software Center |

`sysdiag.cpp` and `specs.cpp` are **retained** and re-hosted inside Scans.
`pages.cpp` is retained; the generic System and Support page builders were
removed from it.

## Removed UI features

- The dashboard (`home`) and its laptop mock, stat tiles and warranty card.
- PC Manager, System Manager, Software Center, Quick Actions.
- The System Testing page (its unique interactive tests are documented above;
  the remaining diagnostics are in Scans).
- The ASUS support-links page (warranty/repair/service links). These are
  website links, not hardware functionality; the ASUS support URL is still in
  Settings/About.
- The horizontal Controls tab bar: the six groups are now a nested list in the
  left sidebar.
- The primary "Settings" navigation row: Settings is now in the header menu.

## Backend cleanup

After the pages were removed, the shared host command table still contained
commands nothing used. The following ids were pruned from
`src/control/commands.cpp` and `commands.h` (app and agent together):

`wifi-ssid`, `apt-updates`, `rpm-list`, `lspci`, `flatpak-list`,
`flatpak-uninstall`, `loaded-modules`, `bluetooth-adapters`,
`gnome-extensions-enabled`, `gnome-extensions-disabled`,
`gnome-extension-enable`, `gnome-extension-disable`.

Retained ids are the ones still called: `service-active`, `service-enabled`,
`package-updates`, `firmware-updates`, `flatpak-updates`, `smart-health`,
`journal-mux`, `nightlight-kde-get/set/reload`, `nvidia-smi`.

The privileged helper is **unchanged** in shape and keeps all five verbs
(`set-perf`, `set-charge`, `set-charge-mode`, `set-gpu-mux`, `set-kbd`), because
Controls uses all five. The polkit action id is unchanged and no privilege was
broadened.

## Deliberately kept

- All probes (`src/probe/*`), including `desktop.cpp`, `load.cpp` and `devs.cpp`.
- All control backends used by Controls or Scans: helper, asusd, GPU MUX,
  MUX request record, backlight, brightness, Soft Brightness Plus, night light,
  touchpad, host command layer, agent client.
- `ring.cpp` (battery and thermal gauges), `mcui.cpp` (component kit),
  `specs.cpp` (hardware snapshot), `sysdiag.cpp` (diagnostics tab).
- The local account/login page, i18n, themes, the host agent and the polkit
  policy.

## Legacy strings

The EN/AR string table keeps entries that the removed pages used. They are
inert data, not code; pruning them would renumber the whole table and risk
misaligned translations for no functional gain. New strings were appended at
the end instead.
