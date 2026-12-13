#!/bin/bash
# tests/theme-parity.sh - the light and dark skins must stay in step
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The two skins are separate files (the app loads exactly one), so nothing
# but this test prevents a selector from being styled in one skin only.
# It checks: the same selectors in the same order, the same palette token
# names, every referenced @token defined, and balanced braces.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
light="$here/../src/ui/theme.css"
dark="$here/../src/ui/theme-dark.css"
fail=0

bad () { printf 'FAIL %s\n' "$*"; fail=1; }
ok  () { printf 'ok   %s\n' "$*"; }

selectors () { grep -oE '^[^ /][^{]*\{' "$1" | sed 's/[[:space:]]*{$//' | tr -s ' '; }
tokens    () { grep -oE '^@define-color[[:space:]]+[A-Za-z0-9_-]+' "$1" | awk '{print $2}' | sort; }
used      () { grep -oE '@[A-Za-z0-9_-]+' "$1" | tr -d '@' | grep -v '^define-color$' | sort -u; }
count     () { grep -o "$2" "$1" | wc -l; }

[ -f "$light" ] && [ -f "$dark" ] || { echo "FAIL: a theme file is missing"; exit 1; }

if diff <(selectors "$light") <(selectors "$dark") >/dev/null; then
  ok "light and dark style the same selectors in the same order"
else
  bad "the selector lists differ:"
  diff <(selectors "$light") <(selectors "$dark") || true
fi

if diff <(tokens "$light") <(tokens "$dark") >/dev/null; then
  ok "light and dark define the same palette token names"
else
  bad "the palette token names differ:"
  diff <(tokens "$light") <(tokens "$dark") || true
fi

for f in "$light" "$dark"; do
  missing=$(comm -23 <(used "$f") <(tokens "$f"))
  if [ -z "$missing" ]; then
    ok "$(basename "$f"): every @token it references is defined"
  else
    bad "$(basename "$f"): undefined token(s): $(echo "$missing" | tr '\n' ' ')"
  fi
  open=$(count "$f" '{'); close=$(count "$f" '}')
  if [ "$open" -eq "$close" ]; then
    ok "$(basename "$f"): braces are balanced ($open rules)"
  else
    bad "$(basename "$f"): unbalanced braces (open=$open close=$close)"
  fi
done

[ "$fail" -eq 0 ] && echo "theme parity: ok" || echo "theme parity: FAILED"
exit "$fail"
