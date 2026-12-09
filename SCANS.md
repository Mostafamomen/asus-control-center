# Scans

Scans is the second primary section. It is **read-only**: no scan changes a
hardware setting. It has two tabs.

## Tab 1: Overview

A structured scan with an explicit result for every check. It runs on demand
(the **Run scan** button), never on a timer and never in the background, so it
cannot poll hardware while the app is idle. **Export report** saves the
results as **Text, JSON or HTML** (the format follows the file extension:
`.txt`, `.json`, `.html`).

Each result is one card:

- a title,
- an explicit status,
- a one-line summary,
- an expandable **Details** block with the raw evidence (paths, values,
  versions).

### Statuses

| Status | Meaning |
|---|---|
| Supported | a provider exists **and** a read (or the integration) was verified |
| Detected | hardware or an interface was found, nothing was exercised |
| Needs verification | an interface exists but there is no safe proof of support |
| Warning | something is present but conflicting or degraded |
| Failed | a check ran and failed |
| Not available | the kernel or desktop exposes nothing |

### Groups and checks

**Device & hardware** - laptop model (DMI product/vendor/board/BIOS/serial),
processor, GPU (name, driver, VRAM, temperature, power, display output),
memory and storage (RAM, disk use, NVMe model), battery (charge, full/design
capacity, health, cycles, limit), **battery health** (a separate check with a
warning below 80 %), display (resolution, refresh, backlight) and cooling
(temperatures, fan RPM).

**ASUS compatibility** - whether DMI identifies an ASUS machine, and which
ASUS providers the kernel exposes (`asus-wmi`, `asus-armoury`, `gpu_mux_mode`,
charge limit, keyboard LED, asusd). Model names are never compared; the list
is assembled from the interfaces that really exist.

**Linux integration** - asusd (bus name and platform-profile interface), the
host agent (state and version), the control helper (path, executable, stale
flag), the polkit policy (visible or not), **integrated graphics** (Intel GPU
and driver, listed independently of the NVIDIA one), **the NVIDIA driver**
(module loaded or failed), **graphics offload** (PRIME render offload and the
env prefix it uses) and **storage health** (SMART is run explicitly in the
Diagnostics tab, never silently). A sandbox may not see the host's polkit
file, so that case is reported as "Needs verification", not as missing.

**Hardware interfaces** - per feature: performance profile, charge limit,
charging policy, GPU MUX, dGPU power switch, keyboard backlight, panel
backlight, OLED software dimming, night light, touchpad and fan monitoring.
Each detail states, separately:

- what was **read** (and its value),
- whether the read was verified,
- what the **write** path is,

and writes are always reported as **not tested** by a scan. The only writes the
app performs are explicit user actions in Controls, where the provider
verifies them (the helper re-reads the value, asusd re-reads its property).
The GPU MUX is a special case: it is queued and verified after a restart.

The dGPU power switch is the example of the rule "a file is not proof": if
`dgpu_disable` exists it is reported as **Needs verification** and is never
used to enable a control.

**Environment** - desktop environment (GNOME / KDE / other), kernel release
and architecture, pending firmware reboot, and whether the app runs in a
Flatpak sandbox.

### Laptop specifications

The **Laptop specifications** button opens the read-only snapshot dialog:
device, CPU, memory/storage, GPU, display, battery, OS/kernel and a per-control
support list. It is the long-form "Hardware identification" view.

## Tab 2: System Diagnosis

The detailed diagnostic page retained from 1.2.5:

- **PC health check** with individual statuses and explanations,
- **Hardware checks** - screen and keyboard (interactive), touchpad, RAM, USB,
- **Software checks** - battery health, thermal, storage SMART, memory use,
  fans, service status,
- a text report that can be copied.

It reads kernel and tool data and reports "Unavailable" when a value cannot be
read. It is built lazily: opening the Scans section costs nothing until this
tab is selected.

## What a scan never does

- It never writes to sysfs, the firmware, GSettings or D-Bus settings.
- It never runs a write test to "see if it works".
- It never claims a feature is supported because a file, service or D-Bus
  name exists.
- It never hides a failed check; failures and environment limitations are
  their own statuses.
