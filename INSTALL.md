# Installation

## Fedora (RPM)

Build the packages with `packaging/build-rpm.sh` (it builds both the app and
the host agent), then install them:

```sh
sudo dnf install ./dist/asus-control-center-1.2.7-*.rpm
# optional: the host agent, needed by the Flatpak build
sudo dnf install ./dist/asuscraft-agent-1.2.7-*.rpm
```

## From source

Dependencies: `g++`, `make`, `pkg-config`, `gtk4-devel`, `libadwaita-devel`.

```sh
make
sudo make install
```

`make install` puts the binary in `/usr/bin`, the whitelist helper in
`/usr/libexec/asus-control-center`, the polkit policy in
`/usr/share/polkit-1/actions`, and the desktop entry, icons, metainfo and
man page under `/usr/share`.

## Uninstall

```sh
sudo dnf remove asus-control-center asuscraft-agent
# or, for a source install:
sudo make uninstall
```
