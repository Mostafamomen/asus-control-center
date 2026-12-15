Name:           asus-control-center
Version:        1.3.0
Release:        2%{?dist}
Summary:        Battery, performance, GPU and display controls for ASUS laptops

License:        GPL-3.0-or-later
URL:            https://github.com/Mostafamomen/asus-control-center
Source0:        %{url}/archive/v%{version}/%{name}-%{version}.tar.gz

BuildRequires:  gcc-c++
BuildRequires:  make
BuildRequires:  pkgconfig(gtk4)
BuildRequires:  pkgconfig(libadwaita-1) >= 1.5
BuildRequires:  desktop-file-utils
BuildRequires:  appstream

Requires:       polkit
Requires:       hicolor-icon-theme
# Optional ASUS services (asus-linux COPR: lukenukem/asus-linux). The app
# works without them and greys out the controls they provide.
Recommends:     asusctl
Recommends:     iw
Suggests:       gnome-shell

%description
ASUSCraft is a community-built GTK 4 / libadwaita app that brings
the hardware information and controls of an ASUS laptop into one window:
battery charge limits, performance profiles, GPU MUX switching (Hybrid/Ultimate),
keyboard lighting, fan and temperature monitoring, and OLED-friendly
display dimming. It is not affiliated with or endorsed by ASUS.

Privileged changes go through a small whitelist-only helper run with
pkexec, so no part of the app runs as root.

%prep
%autosetup

%build
%set_build_flags
%make_build VERSION=%{version}

%install
%make_install VERSION=%{version}

%check
desktop-file-validate %{buildroot}%{_datadir}/applications/io.github.asuscontrolcenter.AsusControlCenter.desktop
appstreamcli validate --no-net %{buildroot}%{_datadir}/metainfo/io.github.asuscontrolcenter.AsusControlCenter.metainfo.xml

%files
%license LICENSE
%doc README.md
%{_bindir}/asus-control-center
%dir %{_libexecdir}/asus-control-center
%{_libexecdir}/asus-control-center/acc-helper
%{_datadir}/polkit-1/actions/io.github.asuscontrolcenter.AsusControlCenter.policy
%{_datadir}/applications/io.github.asuscontrolcenter.AsusControlCenter.desktop
%{_datadir}/icons/hicolor/scalable/apps/io.github.asuscontrolcenter.AsusControlCenter.svg
%{_datadir}/icons/hicolor/*/apps/io.github.asuscontrolcenter.AsusControlCenter.png
%{_datadir}/metainfo/io.github.asuscontrolcenter.AsusControlCenter.metainfo.xml
%{_mandir}/man1/asus-control-center.1*
%{_datadir}/asus-control-center/

%changelog
* Mon Dec 14 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.3.0-1
- Every PC Health diagnostic audited and rewritten around one registry:
  each test now answers what was checked, what was detected, why it has
  this status and what the user can do.
- Graphics mode detection for integrated, dedicated, hybrid and unknown
  wiring, cross-checked between the firmware MUX, supergfxctl and the DRM
  connector. The presence of an NVIDIA GPU never implies the dedicated
  mode, and a disagreement between sources is reported.
- The Testing section is rebuilt from the same registry: run one test, a
  whole category, or everything, with progress, five outcome counts
  (passed, warning, failed, not tested, skipped), timestamps and the
  previous result kept for comparison.
- Interactive screen and keyboard tests are kept separate and labelled as
  user-judged, and nothing in the section writes to hardware.
- New mocked-hardware unit tests for the diagnostics and the graphics
  verdict, so CI needs no ASUS machine.
* Sun Dec 13 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.2.9-1
- PC Health dashboard: system, CPU, GPU, storage, battery, cooling,
  display and security checks with four honest states (Healthy,
  Attention, Problem, Not Tested) and an explanation for every result.
- Offline PDF PC Health report and a local diagnostic history
  (open, compare, delete; 0700/0600, never uploaded).
- GPU management under Graphics: supergfxctl modes, switcheroo-control,
  driver state kept separate from PCI power state, and mode switching
  only after explicit confirmation.
- Battery/AC graphics advice that recommends but never switches.
- Six diagnostic scopes reachable from Scans.
- Packages for Fedora (RPM), Debian/Ubuntu (DEB), Arch Linux (PKGBUILD)
  and AppImage.
* Sun Dec 13 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.2.8-1
- ASUSCraft 1.2.8: a calmer, Apple-inspired interface (one token palette,
  white rounded cards, hairline borders, restrained shadows, ASUS blue as
  the only saturated colour) with matching light and dark skins.
- The Display section keeps the panel information, hardware backlight,
  eye-care and e-reading; the OLED dimming slider stays removed.
- Packaging for three formats: Fedora RPM, Debian DEB (app and agent)
  and Arch Linux PKGBUILDs.
- The 1.2.7 host-agent fixes stay: no client deadlock, one agent per
  session bus, interface-version handshake, read-back-verified battery
  writes.
* Sun Dec 13 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.2.7-1
- The two-section interface: Controls and Scans. The Display section no
  longer carries an OLED dimming slider; it keeps the hardware backlight,
  panel information, eye-care and e-reading.
- Fix a deadlock in the host-agent client that could hang the app as soon
  as an installed agent was probed.
- One agent per session bus, and the client refuses an agent whose
  interface version it does not understand.
- Battery: an unreadable charge limit no longer shows the 100 % preset as
  active, and charge-limit discovery prefers the writable file.
- The helper names read-only interfaces and firmware refusals; every
  battery write is verified by read-back.
- Removed the generic PC Manager, System Manager, Software Center, Quick
  Actions and the duplicate System Testing page.
- The whitelist helper and its polkit action are unchanged.
* Thu Nov 12 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.2.5-1
- ASUSCraft 1.2.5: the Flatpak distribution and the separately packaged
  host agent (asuscraft-agent).
- The GUI, the read-only hardware probes and the app's own settings run in
  a Flatpak; everything that needs the machine itself goes through the
  host agent.
- The host agent is a thin, unprivileged, D-Bus-activated session service.
  It holds no privilege of its own: the whitelist-only helper and the
  polkit action io.github.asuscontrolcenter.helper are unchanged.
- The night light now reads and writes the GNOME settings-daemon colour
  schema (enabled, colour temperature, schedule) and keeps the KDE path.
- The touchpad uses the desktop's own setting; the obsolete xinput path
  is gone.
- The Flatpak asks for six named D-Bus services and one runtime directory:
  no host filesystem, no device access, no unrestricted bus.
- Fix a double free in the System Diagnosis SMART check (it aborted the
  application on start) and one in the night light's error path.

* Tue Nov 03 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.0.0-1
- System Manager: Smart Recommendations, CPU/RAM monitoring, health history
- System Manager: Quick Actions, improved proc_timer lifecycle
- Software Center: installed apps, update, driver and diagnostics overview
- Fix memory leak in health-history directory creation
- Fix stale s_last_exit on helper spawn failure

* Mon Nov 02 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 0.9.0-1
- System Manager and Software Center pages
- System Diagnosis: Hardware and Software check groups expanded

* Mon Nov 02 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 0.6.0-1
- GPU: fix MUX double-write, verify switch after reboot
- Integrated (Intel Arc) shown unavailable with the reason

* Thu Oct 29 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 0.4.0-1
- First packaged release: RPM and Debian packages
- Separate hardware backlight slider next to OLED dimming
- Bundled Soft Brightness Plus GNOME extension for OLED dimming
- MyASUS-style layout, colours and fonts
