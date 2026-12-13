# Installation

The app and the optional host agent are separate packages, in every format.

## Fedora / RHEL family (RPM)

Build the packages with `packaging/build-rpm.sh`, then install:

```sh
sudo dnf install ./dist/asus-control-center-1.2.9-*.rpm
sudo dnf install ./dist/asuscraft-agent-1.2.9-*.rpm    # optional
```

## Debian / Ubuntu / Mint (DEB)

Build the packages with `packaging/build-deb.sh` on a Debian-based system,
then install:

```sh
sudo apt install ./dist/asus-control-center_1.2.9_amd64.deb
sudo apt install ./dist/asuscraft-agent_1.2.9_amd64.deb  # optional
```

## Arch Linux

The PKGBUILDs live in `packaging/arch` (see its README):

```sh
cd packaging/arch/asus-control-center && makepkg -si
cd ../asuscraft-agent && makepkg -si                     # optional
```

## AppImage

Build with `packaging/build-appimage.sh` (needs `squashfs-tools`), then:

```sh
chmod +x dist/ASUSCraft-1.2.9-x86_64.AppImage
./dist/ASUSCraft-1.2.9-x86_64.AppImage
```

The AppImage does not bundle GTK4/libadwaita. Hardware writes still need the
whitelist helper and polkit policy from the RPM/DEB (or `./install.sh`).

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

The host agent (optional) installs separately:

```sh
make -C agent
sudo make -C agent install
```

## Flatpak

See [docs/flatpak-install.md](docs/flatpak-install.md).

## Uninstall

```sh
sudo dnf remove asus-control-center asuscraft-agent   # Fedora
sudo apt remove asus-control-center asuscraft-agent   # Debian-based
sudo pacman -Rns asus-control-center asuscraft-agent  # Arch
# or, for a source install:
sudo make uninstall
```
