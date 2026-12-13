# ASUSCraft 1.2.8

ASUSCraft is a native GTK 4 / libadwaita laptop manager for ASUS laptops on
Linux, in the spirit of MyASUS. 1.2.8 is a design and packaging release: the
hardware controls and the 1.2.7 fixes stay, the interface is rebuilt around a
calmer visual language, and the app is packaged for Fedora, Debian-based
systems and Arch Linux.

## Highlights

- **Apple-inspired interface.** A white navigation rail, a soft neutral
  canvas, a floating rounded content panel, white cards with hairline
  borders and restrained shadows. ASUS blue (`#006CE1`) is the only
  saturated colour; secondary text is muted grey. This is a design
  direction, not a copy of Apple assets or branding.
- **One theme, two skins.** Light and dark are generated from the same rule
  set with a token palette, so a control cannot be styled in one skin and
  forgotten in the other. The dark skin uses deep charcoal surfaces and a
  lighter blue for readable text.
- **Refined spacing and typography** across Home, Controls, Scans,
  Settings and the sign-in page, with short, restrained transitions.
- **Three packaging formats.** Fedora RPM (app and agent), Debian DEB
  (app and agent) and Arch Linux PKGBUILDs. The Flatpak manifest is kept
  and verified.
- **Display stays hardware-focused.** Panel model, resolution, refresh rate,
  outputs, hardware backlight, eye-care and e-reading. There is no OLED
  dimming slider.
- **All 1.2.7 fixes retained:** the host-agent client no longer deadlocks,
  only one agent runs per session bus, the client checks the agent's
  interface version, and battery limits are read back and verified.

## Packages

| Distribution | Package |
|---|---|
| Fedora / RHEL family | `asus-control-center-1.2.8-1.fc45.x86_64.rpm`, `asuscraft-agent-1.2.8-1.fc45.x86_64.rpm` |
| Debian / Ubuntu / Mint | `asus-control-center_1.2.8_amd64.deb`, `asuscraft-agent_1.2.8_amd64.deb` |
| Arch Linux | `packaging/arch/*/PKGBUILD` |
| Flatpak | `flatpak/io.github.asuscontrolcenter.asuscraft.yml` |

## Installation

Fedora:

```sh
sudo dnf install ./asus-control-center-1.2.8-1.fc45.x86_64.rpm
sudo dnf install ./asuscraft-agent-1.2.8-1.fc45.x86_64.rpm   # optional
```

Debian-based:

```sh
sudo apt install ./asus-control-center_1.2.8_amd64.deb
sudo apt install ./asuscraft-agent_1.2.8_amd64.deb           # optional
```

Arch Linux:

```sh
cd packaging/arch/asus-control-center && makepkg -si
cd ../asuscraft-agent && makepkg -si                        # optional
```

The host agent is optional. It is needed by the Flatpak build and by the
controls that must reach the desktop session; the app works without it and
says which controls are unavailable.

## Known limitations

- Fan control is monitoring only where the firmware exposes no PWM.
- Integrated (iGPU-only) mode is offered only where the firmware exposes a
  verified dGPU power switch.
- The GPU MUX change is applied at shutdown and verified after the next
  boot; it is never applied automatically in-session.
- Hardware writes need the polkit helper and an administrator password.
- The 1.2.8 packages were built on Fedora 45; the DEB and PKGBUILD metadata
  were validated, but they were not installed on Debian or Arch in this
  environment.
- Hardware writes were not exercised in this release build; the helper is
  covered by its sandbox test suite.

ASUSCraft was developed and checked on an ASUS Vivobook Pro 15 N6506CU
(Intel Core Ultra 9 285H, RTX 4050, 2880x1620 120 Hz OLED) with Fedora 45
and KDE Plasma on Wayland.
