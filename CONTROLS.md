# Controls

Controls is the first of the two primary sections. It holds every laptop
setting the app can actually change on the detected hardware.

Navigation is the nested list in the left sidebar:

```
Controls
  Battery care
  Performance
  Graphics
  Display
  Keyboard backlight
  Touchpad
Scans
```

The Controls row expands or collapses the six categories. Selecting a
category only switches the visible child of the Controls stack - the pages
are built once, so switching never resets unrelated hardware state. The
selected category is the selected sidebar row. When the sidebar is
collapsed to the icon rail the categories are hidden; clicking Controls
re-opens the sidebar.

There is no second, horizontal tab bar.

## Battery care

Shows the live battery state (status, current charge, design capacity,
cycles, health, active limit, charging policy).

- **Charge limit** - 60 / 80 / 100 %, written through the whitelist helper
  (`set-charge`). The helper writes the value and re-reads it; a refused
  value is reported as a failure, never as success. Gated on a real charge
  limit file (`charge_control_end_threshold` or `charge_stop_threshold`).
- **Charging policy** - Standard / Balanced care / Max lifespan care
  (`set-charge-mode` 0/1/2), same helper and same verification. Gated on the
  `charge_mode` firmware attribute.
- **Battery health** - full-charge capacity divided by design capacity. The
  current charge is never used for it.

When the limit is unreadable or an unknown value, every limit radio is
cleared and the value shows "—".

## Performance

Shows live fan RPM, CPU/board temperature and the active power profile.

- **Profile** - Quiet / Balanced / Performance. Written through asusd when
  it exposes the platform interface (asusd re-reads the property before the
  app reports success), otherwise through the ACPI interface via the helper.
  A profile the firmware does not advertise is disabled.
- **Active / on AC / on battery** - read from asusd; the automatic AC/battery
  behaviour is reported, not assumed.

Fan speed is **monitoring only**: this hardware exposes sensors but no manual
fan control, and the page says so.

## Graphics

Shows the NVIDIA GPU, driver state, utilisation, VRAM, temperature, power and
display output, plus the CPU priority selector (the same firmware profile as
Performance, one shared state).

- **Hybrid / Ultimate** - the display MUX. The write is requested through the
  helper; when the EC refuses an in-session write, asusd queues it and
  `asus-shutdown.service` applies it at shutdown. The UI says "queued" until
  a restart and verifies the result after it. Ultimate asks for confirmation.
- **Integrated (iGPU only)** - shown disabled with the reason unless a real,
  verified `dgpu_disable` firmware switch exists. A file's existence alone is
  not enough, and the NVIDIA driver is not unloaded as a substitute.
- A pending switch can be cancelled from the page.

## Display

- **Hardware backlight** - through systemd-logind `Session.SetBrightness`
  (user session, no polkit), gated on a backlight device.
- **OLED software dimming** - the Soft Brightness Plus GSettings key,
  clamped 10-100 %. If the bundled extension is missing or disabled, the page
  offers to install/enable it for the current user (never silently).
- **Eye care / night light** - GNOME's colour schema or KDE's Night Color,
  whichever desktop is running; the temperature slider appears only where the
  desktop exposes it.
- **E-Reading** - renders the whole app in grayscale, persisted.

## Keyboard backlight

Four levels (off, 1-3) through the helper (`set-kbd`). The current level is read
back from the LED class device; the cards are disabled when the laptop exposes
no keyboard LED.

## Touchpad

On/off through the desktop's own setting (GNOME's periphls schema). The
desktop decides in both the local and the host-agent path: on KDE, which has
its own touchpad panel, the control reports that it is unavailable instead of
duplicating it.

## Secondary page: Settings

Not a primary section - it is opened from the header menu. It holds the
language switch, the theme switch, start-at-login, notifications, and the
control-helper / host-agent status with a re-check button.

## Read and write states

Each control keeps them separate:

| State | Meaning |
|---|---|
| Read | the value came from the kernel, asusd or the desktop setting |
| Gated | the control exists only where the interface exists |
| Write | the provider verifies it (helper re-read, asusd read-back) or the write is reported as failed |

A control is never enabled from a file's existence alone when the write path
is unproven (`dgpu_disable` is the example), and no write is ever attempted
by a background refresh.
