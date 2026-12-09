# Architecture

ASUS Control Center 2.0 is a C++20 GTK4 / libadwaita desktop application.
It keeps the 1.2.5 backend layers and replaces the UI shell with two primary
sections, **Controls** and **Scans**. The host agent stays a separate package.

## Layers

```
+---------------------------------------------------------------+
| UI        window.cpp  controls.cpp  scans.cpp  pages.cpp       |
|           monitor.cpp  battery_center.cpp  gpu_center.cpp       |
|           apps_page.cpp  device_page.cpp  sysdiag.cpp           |
|           specs.cpp  mcui.cpp  ring.cpp  login.cpp              |
+---------------------------------------------------------------+
| Apps      apps.cpp (desktop/Flatpak/Steam discovery)            |
| (read)    nvprocs.cpp (NVIDIA processes, tools, offload)        |
+---------------------------------------------------------------+
| Control   ctl.cpp  asusd.cpp  gfx.cpp  muxreq.cpp  backlight   |
|           brightness.cpp  softdim.cpp  sbp_local.cpp           |
|           nightlight.cpp  nlsettings.cpp  touchpadctl.cpp      |
|           hostcmd.cpp  agent.cpp  commands.cpp                 |
+---------------------------------------------------------------+
| Probe     battery  dmi  hwmon  gpu  display  sysinfo  load     |
| (read-only) cpuinfo  gpudev  history  devs.cpp  desktop.cpp     |
|           probe.cpp                                            |
+---------------------------------------------------------------+
| Platform  sysfs  /proc  EDID  DMI  GSettings  D-Bus  logind    |
+---------------------------------------------------------------+
```

- **Probe** never writes. Every reader returns an "unknown" value when the
  kernel exposes nothing, and the UI renders "—".
- **Control** owns every write. It validates against the shared whitelist
  and reaches the machine through exactly one of: the whitelist-only helper
  under polkit, the `xyz.ljones.Asusd` system-bus service, logind, or the
  user's own GSettings. `hostcmd.cpp` is the single host layer, so a native
  install and the Flatpak+agent build run the same code.
- **UI** never performs a privileged operation itself. It calls the control
  layer and reacts to the result.

## Process and privilege model

- The GUI runs as the ordinary user and owns no bus name.
- `data/acc-helper` is installed at
  `/usr/libexec/asus-control-center/acc-helper` and is the only privileged
  program. Five verbs, fixed values, no `eval`, no shell interpolation.
- The polkit action is `io.github.asuscontrolcenter.AsusControlCenter`.
- `agent/` is the only session-bus service
  (`io.github.asuscontrolcenter.Agent`). It is unprivileged and runs the
  shared command table on the host for the Flatpak build.
- asusd is a system-bus service owned by asusctl; the app is a client.

## UI composition and lifecycle

`acc_ui_boot()` (`src/ui/window.cpp`) builds one `AdwApplicationWindow`:

```
AdwApplicationWindow
  AdwToolbarView
    header bar: brand · collapse · model · language · refresh · theme · menu
    content: GtkBox
      sidebar (GtkListBox)  -> exactly two rows: Controls, Scans
      GtkStack ("pagepanel")
        controls  -> ui/controls.cpp: tab bar + GtkStack of six groups
        scans     -> ui/scans.cpp: tab bar + GtkStack (overview, diagnostics)
        settings  -> ui/pages.cpp (secondary, only from the header menu)
      user chip
  AdwToastOverlay
  McGray wrapper (E-Reading mode)
```

- The Controls groups are the page builders in `pages.cpp`, extended by
`monitor.cpp` (system monitor), `battery_center.cpp`, `gpu_center.cpp`,
`apps_page.cpp` and `device_page.cpp`. They are built
  once and kept in a `GtkStack`; switching a tab only changes visibility, so
  live values keep refreshing.
- The Scans diagnostics tab is built lazily on first open, so a large
  diagnostic page costs nothing at startup.
- A 2-second `g_timeout` in `main.cpp` calls `acc_ui_refresh()`, which calls
  `acc_page_refresh()`. It no-ops until the window exists and is removed on
  shutdown.
- Theme or language changes destroy and rebuild the window. Every module's
  `*_teardown()` clears its static widget pointers first, so no stale pointer
  survives the rebuild.

## Capability model

Support is decided from what the kernel or service exposes, never from a
model-name list:

1. **Hardware detected** - the probe found the device.
2. **Provider detected** - a service or interface exists.
3. **Capability declared** - a file or property advertises it.
4. **Read verified** - a value was actually read.
5. **Write verified** - the provider re-read the value after a write.
6. **Feature supported** - the app only offers it when the applicable steps
   above hold.

`devs.cpp` discovers nodes; `gfx.cpp`, `asusd.cpp` and the `pages.cpp` refresh
keep read state and write state separate. The Scans page reports these states
independently.

## Host agent

The agent is a separate package and a separate binary. It shares
`src/control/commands.cpp` with the app, so both agree on every command id,
fixed argument and validation rule. The 2.0 command table was pruned to the
commands the remaining features use; the five privileged helper verbs are all
still used by Controls.

See `docs/host-agent.md`, `docs/polkit.md` and `docs/security.md` for the
security details.
