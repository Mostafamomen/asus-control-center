# ASUSCraft 1.2.7

ASUSCraft is a native GTK 4 / libadwaita laptop manager for ASUS laptops on
Linux, in the spirit of MyASUS. This release completes the 1.2.7 snapshot:
it fixes the host-agent hang and the battery-state bugs, removes the OLED
dimming slider from the Display section, and ships the Fedora packaging.

## Highlights

- **Display:** the OLED software-dimming slider and its callbacks are gone.
  The section shows the panel model, resolution, refresh rate and outputs,
  the hardware backlight, eye-care (night light) and e-reading.
- **Battery:** unreadable charge limits no longer display a false 100 %
  preset; the writable charge-limit interface is preferred; every write is
  read back and a refusal is reported with its reason.
- **Host agent:** fixed a deadlock that could freeze the app whenever an
  installed agent was probed. Only one agent runs per session bus, and the
  app refuses an agent whose interface version it does not understand.
- **Graphics:** integrated and dedicated GPU information, NVIDIA telemetry,
  the GPU MUX mode where the firmware supports it, driver information and
  per-application profiles stay in one section.

## Installation

Fedora (the RPMs are built by `packaging/build-rpm.sh`):

```sh
sudo dnf install ./asus-control-center-1.2.7-1.fc*.x86_64.rpm
# optional, for the Flatpak build or the sandboxed session integration:
sudo dnf install ./asuscraft-agent-1.2.7-1.fc*.x86_64.rpm
```

From source:

```sh
make
sudo make install
```

Uninstall with `sudo dnf remove asus-control-center` (and
`asuscraft-agent`), or `sudo make uninstall` for a source install.

## Known limitations

- Fan control is monitoring only where the firmware exposes no PWM.
- Integrated (iGPU-only) mode is offered only where the firmware exposes a
  verified dGPU power switch.
- The GPU MUX change is applied at shutdown and verified after the next
  boot; it is never applied automatically in-session.
- Hardware writes need the polkit helper and an administrator password.
  1.2.7 was verified on an ASUS Vivobook Pro 15 N6506CU (Intel Core Ultra 9
  285H, RTX 4050, 2880x1620 120 Hz OLED) on Fedora 45 / KDE Plasma.
