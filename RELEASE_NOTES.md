# ASUSCraft 1.2.9

ASUSCraft is a native GTK 4 / libadwaita laptop manager for ASUS laptops on
Linux, in the spirit of MyASUS. 1.2.9 adds a PC Health dashboard with a real
diagnostics engine, offline PDF reports, local diagnostic history, advanced
GPU management and packages for four distribution formats.

## Highlights since 1.2.5

- **1.2.7** fixed the battery controls (read-only firmware interfaces are no
  longer written, every write is read back), removed the OLED dimming slider
  from Display, fixed a host-agent client deadlock and enforced one agent per
  session bus with an interface-version handshake.
- **1.2.8** rebuilt the interface around one restrained palette (soft neutral
  canvas, white rounded cards, hairline borders, ASUS blue `#006CE1`), with
  matching light and dark skins generated from one rule set.
- **1.2.9** adds PC Health, the diagnostics engine, PDF reports, history, GPU
  management and the multi-distribution packaging.

## PC Health and diagnostics

- New **PC Health** section: an overview of the four honest states and a card
  per area (System, CPU, Graphics, Storage, Battery, Cooling, Display,
  Security).
- Every check explains **what was checked**, **what was detected** (with
  units) and **what to do**.
- Unsupported checks are **Not Tested** with the reason. They never count as
  Healthy, and there is no invented health score.
- Six scopes: quick, full, battery, graphics, storage, security. They are on
  the PC Health page and in the Scans section.
- The engine is also available headlessly:

  ```sh
  asus-control-center --diag                # text report
  asus-control-center --diag-pdf report.pdf # text + PDF
  ```

## PDF report and history

- The PDF is generated **offline** with Cairo/Pango, uses no new dependency,
  and includes the measured values, units, warnings, recommendations and the
  failed / unsupported / skipped tests. Serial numbers are omitted.
- You choose the destination in the save dialog.
- Every scan is also kept locally (newest first) with **Open**, **Compare**
  and **Delete**. Files live in
  `~/.local/share/asus-control-center/diagnostics` (0700 directory, 0600
  files) and are never uploaded anywhere.

## GPU management

Under **Graphics → GPU management**:

- supergfxctl modes when both the tool and `supergfxd` are present, with the
  current mode, supported modes, vendor, power status and pending change.
- switcheroo-control detection for per-application GPU selection.
- **Driver state is shown separately from the PCI power state.** A suspended
  GPU is not the same as an unloaded driver, and neither proves the GPU is
  powered off.
- Switching is enabled only for a daemon-supported mode and only after an
  explicit confirmation dialog that warns about the screen going off and a
  logout/reboot. ASUSCraft never switches automatically.

On battery the diagnostics recommend Hybrid (or warn when the dGPU is awake
or the MUX is in Ultimate); on AC they confirm that Hybrid or Ultimate is
allowed. The recommendation never changes anything.

## Packages

| Format | Artifact |
|---|---|
| Fedora / RHEL | `asus-control-center-1.2.9-1.fc45.x86_64.rpm`, `asuscraft-agent-1.2.9-1.fc45.x86_64.rpm` (+ source RPMs) |
| Debian / Ubuntu / Mint | `asus-control-center_1.2.9_amd64.deb`, `asuscraft-agent_1.2.9_amd64.deb` |
| Arch Linux | `packaging/arch/*/PKGBUILD` |
| AppImage | `ASUSCraft-1.2.9-x86_64.AppImage` (GTK4/libadwaita are system libraries) |
| Flatpak | `flatpak/io.github.asuscontrolcenter.asuscraft.yml` |

## Installation

```sh
# Fedora
sudo dnf install ./asus-control-center-1.2.9-1.fc45.x86_64.rpm
sudo dnf install ./asuscraft-agent-1.2.9-1.fc45.x86_64.rpm   # optional

# Debian / Ubuntu / Mint
sudo apt install ./asus-control-center_1.2.9_amd64.deb
sudo apt install ./asuscraft-agent_1.2.9_amd64.deb           # optional

# Arch Linux
cd packaging/arch/asus-control-center && makepkg -si
cd ../asuscraft-agent && makepkg -si                        # optional

# AppImage
chmod +x ASUSCraft-1.2.9-x86_64.AppImage
./ASUSCraft-1.2.9-x86_64.AppImage
```

Dependencies: GTK 4 and libadwaita 1.5+ (system libraries), polkit/pkexec for
hardware writes, hicolor icons. `asusctl`, `supergfxctl` and `iw` are optional
and are discovered at runtime.

## Tests and honesty

Verified on an ASUS Vivobook Pro 15 N6506CU (Intel Core Ultra 9 285H,
RTX 4050, 2880x1620 120 Hz OLED) with Fedora 45 / KDE Plasma:

- clean builds of the app and the agent, the full `--check` and `--check`
  agent suites, the helper sandbox, theme parity, AppStream and desktop
  validation, and the version/permission verifiers;
- the diagnostics engine and PDF generation run headlessly on this hardware;
- RPM and DEB packages were built and inspected, and the AppImage was
  extracted and executed with `--version`.

Not verified here: hardware write operations (they need an interactive
polkit prompt), installation on a real Debian or Arch system, and a Flatpak
build (the builder is not available in this environment).

## Known limitations

- Fan control is monitoring only where the firmware exposes no PWM.
- Integrated (iGPU-only) mode is offered only where the firmware exposes a
  verified dGPU power switch.
- The GPU MUX change is applied at shutdown and verified after the next
  boot; it is never applied automatically in-session.
- SMART data needs read access to the raw device; without it the check is
  Not Tested with the reason.
- Linux does not report whether a panel is OLED, so that check is Not Tested
  rather than guessed.
- The AppImage does not bundle GTK4/libadwaita.
