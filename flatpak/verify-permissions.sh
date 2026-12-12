#!/bin/bash
# Verify that the Flatpak manifest asks for EXACTLY the permissions the
# project intends - no more. This is the guard that keeps the sandbox
# narrow: every D-Bus name and every filesystem entry is listed here.
#
# The check is a closed-world allowlist, not a blacklist:
#   - the only permission categories allowed at all are the three below
#     (session bus, system bus, filesystem), each with an exact value set;
#   - every other finish argument (socket, device, share, allow, own-name,
#     env, persist, a11y, usb, ...) is refused, whether it is on a known
#     dangerous list or not;
#   - a malformed entry, a bare flag, an empty value or the separated
#     "--name value" form is refused, because it cannot be classified
#     unambiguously.
# An unknown argument fails closed: a security review is required before it
# can be allowed.
#
# Run it locally:   flatpak/verify-permissions.sh
# Run it in CI:     the "flatpak" workflow runs it on every push.
#
# Exit 0 = the manifest matches. Exit 1 = a permission was added, removed
# or changed without the review that a security change needs.
set -u

DIR="$(cd "$(dirname "$0")" && pwd)"
MANIFEST="$DIR/io.github.asuscontrolcenter.asuscraft.yml"

# The permissions the manifest is allowed to ask for.
EXPECTED_SESSION="ca.desrt.dconf
io.github.asuscontrolcenter.Agent
org.gnome.shell.extensions.soft-brightness-plus"

EXPECTED_SYSTEM="org.freedesktop.login1
xyz.ljones.Asusd"

EXPECTED_FILESYSTEMS="xdg-run/dconf"

fail () { echo "FAIL: $*" >&2; exit 1; }

[ -f "$MANIFEST" ] || fail "the manifest is missing: $MANIFEST"

actual_session=$(sed -n 's/^[[:space:]]*-[[:space:]]*--talk-name=\(.*\)$/\1/p' "$MANIFEST" | sort)
actual_system=$(sed -n 's/^[[:space:]]*-[[:space:]]*--system-talk-name=\(.*\)$/\1/p' "$MANIFEST" | sort)
actual_files=$(sed -n 's/^[[:space:]]*-[[:space:]]*--filesystem=\(.*\)$/\1/p' "$MANIFEST" | sort)

# Every non-blank, non-comment line of the finish-args block with its
# manifest line number. A line that is neither a comment nor a list item is
# kept on purpose, so the loop below rejects it instead of dropping it.
finish_lines=$(awk '
  /^finish-args:/ { inblock = 1; next }
  inblock && /^[^[:space:]]/ { inblock = 0 }
  inblock {
    line = $0
    sub(/^[[:space:]]+/, "", line)
    sub(/[[:space:]]+$/, "", line)
    if (line == "" || substr (line, 1, 1) == "#") next
    print NR "\t" line
  }
' "$MANIFEST")

[ -n "$finish_lines" ] || fail "no finish-args entries were found in the manifest"

# Closed-world classification of every finish argument.
while IFS=$'\t' read -r lineno item; do
  case "$item" in
    "- --"*) arg="${item#- }" ;;
    *) fail "line $lineno: malformed finish argument '$item' (expected '- --name=value')" ;;
  esac

  # The separated "--name value" form is ambiguous (flag or value?).
  case "$arg" in
    *" "*)
      first="${arg%% *}"
      case "$first" in
        --socket|--nosocket|--device|--share|--allow|--disallow|--own-name|\
        --system-own-name|--talk-name|--system-talk-name|--filesystem|--env|\
        --persist|--a11y|--usb|--require-version)
          fail "line $lineno: separated form '$arg' is refused; use --name=value" ;;
      esac ;;
  esac

  case "$arg" in
    *=*) name="${arg%%=*}"; value="${arg#*=}" ;;
    *) name="$arg"; value="" ;;
  esac

  case "$name" in
    --talk-name|--system-talk-name|--filesystem)
      # approved category: the exact value set is checked below
      [ -n "$value" ] || fail "line $lineno: '$arg' needs a value (--name=value)"
      ;;
    --socket|--nosocket|--device|--share|--allow|--disallow|--own-name|\
    --system-own-name|--a11y|--usb|--env|--persist|--require-version)
      fail "line $lineno: unreviewed permission '$arg' (category ${name#--}) - a security review is required before allowing it"
      ;;
    *)
      fail "line $lineno: unknown finish argument '$arg' - a security review is required before allowing it"
      ;;
  esac
done <<< "$finish_lines"

finish_args=$(printf '%s\n' "$finish_lines" | cut -f2-)

# A permission the project never asked for (second, explicit layer).
for bad in --device=all --filesystem=host --allow=devel --talk-name=org.freedesktop.DBus \
           --system-talk-name=org.freedesktop.DBus --system-talk-name=org.freedesktop.systemd1 \
           --socket=x11 --socket=wayland --device=dri; do
  if echo "$finish_args" | grep -q -- "$bad"; then
    fail "the manifest asks for '$bad' - that needs a separate review"
  fi
done

if [ "$actual_session" != "$EXPECTED_SESSION" ]; then
  echo "the session bus permissions differ:" >&2
  diff <(echo "$EXPECTED_SESSION") <(echo "$actual_session") >&2 || true
  fail "the session bus permissions are not the reviewed set"
fi

if [ "$actual_system" != "$EXPECTED_SYSTEM" ]; then
  echo "the system bus permissions differ:" >&2
  diff <(echo "$EXPECTED_SYSTEM") <(echo "$actual_system") >&2 || true
  fail "the system bus permissions are not the reviewed set"
fi

if [ "$actual_files" != "$EXPECTED_FILESYSTEMS" ]; then
  echo "the filesystem permissions differ:" >&2
  diff <(echo "$EXPECTED_FILESYSTEMS") <(echo "$actual_files") >&2 || true
  fail "the filesystem permissions are not the reviewed set"
fi

echo "ok: the manifest asks for exactly the reviewed permissions"
echo "  session bus:  $(echo "$actual_session" | tr '\n' ' ')"
echo "  system bus:   $(echo "$actual_system" | tr '\n' ' ')"
echo "  filesystem:   $(echo "$actual_files" | tr '\n' ' ')"
exit 0
