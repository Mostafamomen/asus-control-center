#!/bin/bash
# tests/install-staging.sh - install and uninstall into a throwaway root
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Nothing is written outside a temporary directory. It checks that every
# file the packages promise is installed, that the bundled extension lands
# in the right place (the install recipe changes directory), and that
# uninstall leaves no file behind.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo="$here/.."
root=$(mktemp -d "${TMPDIR:-/tmp}/acc-install-test.XXXXXX")
trap 'rm -rf "$root"' EXIT

pass=0
fail=0
ok  () { pass=$((pass + 1)); printf 'ok   %s\n' "$1"; }
bad () { fail=$((fail + 1)); printf 'FAIL %s\n' "$1"; }
have () { [ -e "$1" ] && ok "$2" || bad "$2 ($1 missing)"; }

app="$root/app"
agent="$root/agent"

make -C "$repo" install DESTDIR="$app" >/dev/null
make -C "$repo/agent" install DESTDIR="$agent" >/dev/null

have "$app/usr/bin/asus-control-center"            "the app binary is installed"
have "$app/usr/libexec/asus-control-center/acc-helper" "the helper is installed"
have "$app/usr/share/polkit-1/actions/io.github.asuscontrolcenter.AsusControlCenter.policy" "the polkit policy is installed"
have "$app/usr/share/applications/io.github.asuscontrolcenter.AsusControlCenter.desktop" "the desktop entry is installed"
have "$app/usr/share/metainfo/io.github.asuscontrolcenter.AsusControlCenter.metainfo.xml" "the metainfo is installed"
have "$app/usr/share/asus-control-center/theme.css" "the theme is installed"
have "$app/usr/share/asus-control-center/soft-brightness-plus/metadata.json" "the bundled extension is installed in the right tree"

have "$agent/usr/libexec/asuscraft-agent/asuscraft-agent" "the agent binary is installed"
have "$agent/usr/share/dbus-1/services/io.github.asuscontrolcenter.Agent.service" "the agent D-Bus service is installed"
have "$agent/usr/share/asuscraft-agent/soft-brightness-plus/metadata.json" "the agent's bundled extension is installed"

make -C "$repo" uninstall DESTDIR="$app" >/dev/null
make -C "$repo/agent" uninstall DESTDIR="$agent" >/dev/null

left_app=$(find "$app" -type f 2>/dev/null | wc -l)
left_agent=$(find "$agent" -type f 2>/dev/null | wc -l)
[ "$left_app" -eq 0 ] && ok "app uninstall leaves no file" \
                      || bad "app uninstall left $left_app file(s)"
[ "$left_agent" -eq 0 ] && ok "agent uninstall leaves no file" \
                        || bad "agent uninstall left $left_agent file(s)"

printf '\n%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
