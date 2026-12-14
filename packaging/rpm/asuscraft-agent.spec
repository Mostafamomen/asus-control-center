Name:           asuscraft-agent
Version:        1.3.0
Release:        1%{?dist}
Summary:        The ASUSCraft host agent: lets a sandboxed ASUSCraft reach the hardware

License:        GPL-3.0-or-later
URL:            https://github.com/Mostafamomen/asus-control-center
Source0:        %{url}/archive/v%{version}/asus-control-center-%{version}.tar.gz

BuildRequires:  gcc-c++
BuildRequires:  make
BuildRequires:  pkgconfig(glib-2.0)

# The agent talks to polkit (through pkexec) and, for the bundled GNOME
# Shell extension, to the desktop session.
Requires:       glib2
Requires:       polkit
# the privileged helper and its polkit policy ship with the app package;
# the agent is useless for hardware writes without them
Recommends:     asus-control-center
Recommends:     gnome-shell
Suggests:       polkit-gnome

%description
ASUSCraft can be run as a Flatpak, but a sandbox cannot write to the
laptop's firmware, cannot run pkexec and cannot start gnome-extensions.

This package installs the ASUSCraft host agent: a small, unprivileged,
D-Bus-activated service that runs on the session bus as the ordinary user
and does exactly those things on behalf of the sandboxed app.

The agent holds no privilege of its own. Every privileged change still goes
through the same whitelist-only helper (/usr/libexec/asus-control-center/
acc-helper) under the same polkit action
(io.github.asuscontrolcenter.helper), so the authentication prompt and the
list of allowed changes are unchanged.

The agent is optional: ASUSCraft works without it, and the controls that
need the host say so instead of failing quietly.

%prep
# the source tarball is the app's: both packages are released together
%autosetup -n asus-control-center-%{version}

%build
%set_build_flags
make -C agent

%install
%make_install -C agent

%check
./agent/asuscraft-agent --check

%files
%license LICENSE
%doc README.md
%{_libexecdir}/asuscraft-agent/asuscraft-agent
%{_datadir}/dbus-1/services/io.github.asuscontrolcenter.Agent.service
%{_datadir}/asuscraft-agent/

%changelog
* Mon Dec 14 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.3.0-1
- The host agent for ASUSCraft 1.3.0, released together with the app.
  No new verb and no widened permission: the command table and the
  whitelist helper are unchanged.
* Sun Dec 13 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.2.9-1
- The host agent for ASUSCraft 1.2.9, released together with the app.
- The shared command table gained the read-only SMART data query and the
  supergfxctl queries used by PC Health and GPU management. The D-Bus
  interface version stays 1.0.
* Sun Dec 13 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.2.8-1
- The host agent for ASUSCraft 1.2.8, released together with the app
  (RPM, DEB and Arch packages).
- The D-Bus interface version stays 1.0; the app checks it before
  calling an agent and only one agent runs per session bus.
* Sun Dec 13 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.2.7-1
- The host agent for ASUSCraft 1.2.7, released together with the app.
- One agent per session bus: a second instance refuses to take the name
  from the running agent and exits.
- The idle timer is only touched from the main thread, and SIGTERM/SIGINT
  shut the service down cleanly.
- The D-Bus interface version is unchanged (1.0); the app now checks it
  before calling an agent.
- It holds no privilege of its own: every privileged change goes through
  the whitelist-only helper under the unchanged polkit action.
* Thu Nov 12 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 1.2.5-1
- The host agent for ASUSCraft 1.2.5: a thin, unprivileged, D-Bus
  activated session service that lets the Flatpak reach the machine.
- It holds no privilege of its own: every privileged change still goes
  through the whitelist-only helper under the unchanged polkit action
  io.github.asuscontrolcenter.helper.
- The agent's own D-Bus interface version (1.0) is independent of the
  ASUSCraft release version and is only changed when the interface itself
  changes incompatibly.

* Wed Nov 11 2026 Mostafa Momen <mostafamomen6521@gmail.com> - 10.2-1
- The ASUSCraft host agent: a D-Bus activated session service that lets
  the Flatpak build reach the hardware helper, the host commands and the
  desktop session. It holds no privilege of its own: the whitelist-only
  helper and its polkit action are unchanged.
