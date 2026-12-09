# Controls

Controls is the first of the two primary sections. It holds every laptop
setting the app can actually change, plus the read-only views that belong
with them.

Navigation is the nested list in the left sidebar:

```
Controls
  Battery care
  Performance
  Graphics
  Display
  Keyboard backlight
  Touchpad
  Applications
  Device
Scans
```

The Controls row expands or collapses the categories. Selecting a category
only switches the visible child of the Controls stack - every page is built
once, so switching never resets unrelated hardware state. The selected
category is the selected sidebar row. When the sidebar is collapsed to the
icon rail the categories are hidden; clicking Controls re-opens the sidebar.

There is no second, horizontal tab bar.

## Battery care

Live state (status, current charge, design capacity, cycles, health, active
limit, charging policy) plus:

- **Charge limit** - 60 / 80 / 100 %, through the whitelist helper
  (`set-charge`). The helper writes and re-reads the value; a refusal is a
  failure, never a success. Gated on a real charge-limit file.
- **Charging policy** - Standard / Balanced care / Max lifespan care
  (`set-charge-mode` 0/1/2), same helper and verification. Gated on the
  `charge_mode` firmware attribute.
- **Battery health report** - health = full-charge / design capacity, wear,
  capacity comparison, data availability, last scan, warnings and a
  recommended action. Measured values and calculated values are labelled.
- **Battery history** - samples this app stores locally (one per hour at
  most, newest 720 kept), with a trend once two samples exist. No history is
  invented for time before collection started.

Unreadable values show "—"; an unknown limit clears every limit radio.

## Performance

- Fan RPM, CPU/board temperature, active profile.
- **Profile** - Quiet / Balanced / Performance. asusd owns the write when it
  exposes the platform interface (it re-reads before success is reported);
  otherwise the ACPI interface is written through the helper. Profiles the
  firmware does not advertise are disabled.
- **System monitor** - cores/threads, live and max frequency, CPU load,
  temperature, RAM, GPU, storage, battery/AC and the active profile, all from
  the same 2-second refresh (no extra polling timer).

Fan speed is monitoring only; this hardware exposes no manual fan control.

## Graphics

- NVIDIA telemetry (utilisation, VRAM, temperature, power, display output).
- **GPU mode** - Hybrid / Ultimate MUX, requested through the helper and
  queued through asusd when the EC refuses an in-session write; applied at
  shutdown and verified after restart. Ultimate asks for confirmation, and a
  pending switch can be cancelled.
- **Integrated (iGPU only)** - disabled with the reason unless a verified
  `dgpu_disable` firmware switch exists. A file's existence is not support.
- **Graphics devices** - one card per detected GPU (Intel integrated and
  NVIDIA discrete are listed independently), with vendor, driver, PCI id,
  slot and live NVIDIA values.
- **Processes using the NVIDIA GPU** - real process list from the driver's
  compute-app query plus processes holding `/dev/nvidia*` open. Per-process
  GPU utilisation is not exposed by the driver and is not shown.
- **NVIDIA tools** - installed tools with version, purpose and whether they
  are usable in this environment (e.g. glxinfo is not on Wayland).
- **Installed GPU applications** - installed graphics/game/AV applications,
  separate from running processes, with a link to the full library.

## Display

- Resolution and refresh rate from the panel EDID, plus the EDID model name
  when the panel exposes one ("—" when it does not).
- Connected display connectors: status, enabled, mode count and the
  preferred mode.
- Hardware backlight through systemd-logind (user session, no polkit).
- OLED software dimming (Soft Brightness Plus GSettings, 10-100 %), with an
  offer to install/enable the bundled extension when it is missing.
- Eye care / night light (GNOME colour schema or KDE Night Color) and the
  colour temperature where the desktop exposes it.
- E-Reading grayscale mode.

## Keyboard backlight

Four levels (off, 1-3) through the helper (`set-kbd`). The current level is
read from the LED class device; the cards are disabled when no keyboard LED
is exposed.

## Touchpad

On/off through the desktop's own setting (GNOME periphls schema). The desktop
decides in both the local and the agent path: on KDE, which has its own
touchpad panel, the control reports that it is unavailable instead of
duplicating it.

## Applications

The installed application and game library discovered from desktop entries,
Flatpak exports and Steam libraries. It shows name, source, category and
whether a matching process was seen, with filters (category, "using NVIDIA")
and a search entry.

Each app has a **GPU preference** button (Auto / NVIDIA / Integrated). The
choice is stored per application. Linux applies it at launch through PRIME
render offload, so selecting a non-Auto preference shows the exact launch
command (`__NV_PRIME_RENDER_OFFLOAD=1 ...`) with a copy action. It never
changes the global GPU mode, and it does not claim that an application
supports switching. Nothing is launched, installed or removed from this page.

## Device

An organized read-only view of the detected hardware: CPU (model, cores,
frequency, governor, temperature, load), GPUs (name, vendor, driver, PCI),
memory and storage, battery (identity, charge, AC, voltage), display (panel,
backlight, connectors), input devices (keyboard LED, touchpad), network
interfaces (Wi-Fi/Ethernet, driver, state) and ALSA sound cards. Devices that
are only detected get information, never a control.

## Secondary page: Settings

Not a primary section - opened from the header menu. Language, theme,
start-at-login, notifications and the control-helper / host-agent status with
a re-check button.

## Read and write states

| State | Meaning |
|---|---|
| Read | the value came from the kernel, asusd or the desktop setting |
| Gated | the control exists only where the interface exists |
| Write | the provider verifies it (helper re-read, asusd read-back) or the write is reported as failed |

No control is enabled from a file's existence alone when the write path is
unproven (`dgpu_disable` is the example), and no write is attempted by a
background refresh.
