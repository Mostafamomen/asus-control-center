#!/bin/bash
# tests/helper-sandbox.sh - exercise data/acc-helper against a virtual sysfs
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Nothing here touches the real /sys. The helper is copied with every /sys
# path rewritten to a fresh temporary tree, so the whitelist, discovery and
# read-back logic can be tested without root or hardware.

set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(mktemp -d "${TMPDIR:-/tmp}/acc-helper-test.XXXXXX")
trap 'rm -rf "$root"' EXIT

helper="$root/acc-helper"
sed "s#/sys#$root/sys#g" "$here/../data/acc-helper" > "$helper"
chmod 0755 "$helper"

BAT="$root/sys/class/power_supply/BAT0"
THR="$BAT/charge_control_end_threshold"
WMI="$root/sys/devices/platform/asus-nb-wmi"
POL="$WMI/charge_mode"
ARM="$root/sys/class/firmware-attributes/asus-armoury/attributes/charge_mode/current_value"

pass=0
fail=0
code=0

ok()  { pass=$((pass + 1)); printf 'ok   %s\n' "$1"; }
bad() { fail=$((fail + 1)); printf 'FAIL %s\n' "$1"; }

run_helper() {
  if "$helper" "$@" >"$root/out" 2>"$root/err"; then
    code=0
  else
    code=$?
  fi
}

expect_code() {
  if [ "$3" -eq "$2" ]; then
    ok "$1"
  else
    bad "$1 (expected $2, got $3)"
  fi
}

expect_value() {
  local got
  got=$(cat "$3" 2>/dev/null || true)
  if [ "$got" = "$2" ]; then
    ok "$1"
  else
    bad "$1 (expected '$2', got '$got')"
  fi
}

expect_contains() {
  if grep -qF -- "$2" "$3"; then
    ok "$1"
  else
    bad "$1 (reason: $(cat "$3" 2>/dev/null || true))"
  fi
}

reset() {
  rm -rf "$root/sys"
  mkdir -p "$BAT" "$WMI"
  printf 'Battery\n' > "$BAT/type"
  printf '50\n' > "$BAT/capacity"
  printf '100\n' > "$THR"
  chmod 0644 "$THR"
  printf '0\n' > "$POL"
  chmod 0644 "$POL"
}

printf 'helper sandbox: %s\n' "$helper"

# 1. the supported threshold write
reset
run_helper set-charge 80
expect_code "set-charge 80 succeeds" 0 "$code"
expect_value "set-charge 80 keeps the value" 80 "$THR"

# 2. a value outside the whitelist is refused before any write
reset
run_helper set-charge 55
expect_code "set-charge 55 is refused" 2 "$code"
expect_value "the refused value did not change the file" 100 "$THR"

# 3. a missing battery is reported as unavailable
reset
rm -rf "$BAT"
run_helper set-charge 80
expect_code "a missing battery is refused" 1 "$code"
expect_contains "the missing battery reason is named" \
                "no writable charge-limit file" "$root/err"

# 4. a 0444 charge-limit attribute is still attempted: root may be able to
#    write it (CAP_DAC_OVERRIDE, the kernel decides), so a rejected write is
#    reported honestly instead of being claimed as success
reset
chmod 0444 "$THR"
run_helper set-charge 80
expect_code "a 0444 charge limit that rejects the write fails" 4 "$code"
expect_contains "the rejected write names the file" \
                "refused the write" "$root/err"
expect_value "the rejected write is not reported as applied" 100 "$THR"

# 4a. a 0644 attribute accepts the write and is verified by read-back
#    (case 1 above) - repeated here with a value that changes the file
reset
run_helper set-charge 60
expect_code "a 0644 charge limit accepts the write" 0 "$code"
expect_value "the read-back confirms the new value" 60 "$THR"

# 4b. a read-only end_threshold must not hide a writable stop_threshold
reset
chmod 0444 "$THR"
STOP="$BAT/charge_stop_threshold"
printf '100\n' > "$STOP"
chmod 0644 "$STOP"
run_helper set-charge 60
expect_code "a writable stop_threshold is used" 0 "$code"
expect_value "the stop_threshold received the value" 60 "$STOP"
expect_value "the read-only end_threshold is untouched" 100 "$THR"

# 4c. a write that cannot be read back is not reported as success
reset
chmod 0200 "$THR"   # writable but unreadable: the verification cannot pass
run_helper set-charge 60
expect_code "a write that cannot be verified fails" 4 "$code"
expect_contains "the unverified write says what happened" \
                "did not keep the value" "$root/err"
chmod 0644 "$THR"
expect_value "the value itself was written before the check" 60 "$THR"

# 4d. a read-only gpu_mux_mode stays protected by the mode check
reset
printf '1\n' > "$WMI/gpu_mux_mode"
chmod 0444 "$WMI/gpu_mux_mode"
run_helper set-gpu-mux 0
expect_code "a read-only gpu_mux_mode is refused" 1 "$code"
expect_contains "the read-only gpu_mux_mode reason is named" \
                "no writable gpu_mux_mode file" "$root/err"
expect_value "the read-only gpu_mux_mode is untouched" 1 "$WMI/gpu_mux_mode"

# 5. both charge_mode files read-only: the helper says so instead of writing
reset
mkdir -p "$(dirname "$ARM")"
printf '0\n' > "$ARM"
chmod 0444 "$ARM"
chmod 0444 "$POL"
run_helper set-charge-mode 1
expect_code "a read-only charge_mode is refused" 1 "$code"
expect_contains "the read-only charge_mode reason is named" \
                "charge_mode read-only" "$root/err"
expect_value "the read-only armoury value is untouched" 0 "$ARM"
expect_value "the read-only legacy value is untouched" 0 "$POL"

# 6. a read-only armoury attribute must not hide a writable legacy file
reset
mkdir -p "$(dirname "$ARM")"
printf '0\n' > "$ARM"
chmod 0444 "$ARM"
run_helper set-charge-mode 1
expect_code "a writable legacy charge_mode is used" 0 "$code"
expect_value "the legacy charge_mode received the value" 1 "$POL"
expect_value "the read-only armoury value stayed untouched" 0 "$ARM"

# 7. a writable armoury attribute wins over the legacy file
reset
mkdir -p "$(dirname "$ARM")"
printf '0\n' > "$ARM"
chmod 0644 "$ARM"
run_helper set-charge-mode 2
expect_code "a writable armoury charge_mode succeeds" 0 "$code"
expect_value "the armoury charge_mode received the value" 2 "$ARM"
expect_value "the legacy charge_mode stayed untouched" 0 "$POL"

# 8. the action and value tables still refuse everything else
reset
run_helper set-nope 0
expect_code "an unknown action is refused" 1 "$code"
run_helper set-charge-mode 3
expect_code "an unknown charge mode is refused" 2 "$code"

# 9. argument count is still validated
reset
run_helper
expect_code "no arguments are refused" 1 "$code"
run_helper set-charge 80 extra
expect_code "three arguments are refused" 1 "$code"

printf '\n%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
