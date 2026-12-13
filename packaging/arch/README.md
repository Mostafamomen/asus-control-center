# Arch Linux packages

Two PKGBUILDs, mirroring the RPM/DEB split:

| Directory | Package | What it installs |
|---|---|---|
| `asus-control-center/` | `asus-control-center` | the app, `/usr/libexec/asus-control-center/acc-helper` and the polkit policy |
| `asuscraft-agent/` | `asuscraft-agent` | the D-Bus-activated host agent, its service file and the bundled Soft Brightness Plus extension |

## Build and install

```sh
cd packaging/arch/asus-control-center
makepkg -si

# optional: the host agent (needed by the Flatpak build)
cd ../asuscraft-agent
makepkg -si
```

`makepkg` refuses to run as root; build as your normal user and let `-i`
call `pacman` with sudo.

## Dependencies

- App: `gtk4`, `libadwaita`, `hicolor-icon-theme`, `polkit` (for `pkexec`);
  build: `gcc`, `make`, `pkgconf`.
- Agent: `glib2`, `polkit`; build: `gcc`, `make`, `pkgconf`.
- Optional: `asusctl` (`asusd`), `supergfxctl`, `iw`, `gnome-shell`.

## Source checksum

The PKGBUILDs download the GitHub tag archive and use `sha256sums=('SKIP')`
until the v1.2.8 release exists. After the tag is published, run
`updpkgsums` in each directory to pin the real checksum.

## Remove

```sh
sudo pacman -Rns asus-control-center asuscraft-agent
```
