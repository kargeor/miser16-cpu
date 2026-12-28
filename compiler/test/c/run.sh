#!/bin/sh
# Each program returns its failure count in T. Use --rtl to run on the UART SoC.
set -eu
cd "$(dirname "$0")"
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
mode=${1:---model}
case "$mode" in
  --model|--rtl) ;;
  *) echo "usage: sh run.sh [--model|--rtl]" >&2; exit 2 ;;
esac

run_program() {
  if [ "$mode" = --rtl ]; then
    python3 ../../../tools/run_c.py "$@" > "$temp/uart" 2> "$temp/log" &&
      grep -Eq '^halted after [0-9]+ cycles, T = 0$' "$temp/log" &&
      cmp "$temp/expected" "$temp/uart"
  else
    ../../miser16cc "$@" -o "$temp/test" --run > "$temp/log" 2>&1 &&
      tail -n 1 "$temp/log" | grep -Eq "^${prefix}halted after [0-9]+ cycles, T = 0$"
  fi
}

failed=0
runs=0
for program in control data arith library asmfn volatile compact; do
  # The volatile test writes three UART bytes without a trailing newline.
  prefix=''
  if [ "$program" = volatile ]; then prefix=abb; fi
  printf '%s' "$prefix" > "$temp/expected"
  if [ "$program" = library ]; then
    printf '%s\n' '-32768 65535 beef z str -2147483647 4294967295 deadbeef%ok' > "$temp/expected"
  fi
  for options in -O0 -O1 -O2 "-O1 --mul" "-O2 --mul" "-O1 --compact" "-O1 --compact --mul" "-O2 --no-a"; do
    runs=$((runs + 1))
    # Split the fixed options into separate arguments.
    if ! run_program "$program.c" --pw 12 --aw 12 $options; then
      echo "FAIL $program $options"
      cat "$temp/log"
      failed=$((failed + 1))
    fi
  done
done
echo "$runs feature test runs, $failed failed"
[ "$failed" -eq 0 ]

# The same counts must work on an exact fit and a slightly larger image.
# An odd byte at the limit is never enough for another instruction.
profile="$temp/train.prof"
prefix=''
: > "$temp/expected"
set -- asmfn.c --pw 12 --aw 12 -O1 --compact
../../miser16cc "$@" --write-profile "$profile" --run -o "$temp/train" > "$temp/train.log"
bytes=$((2 * $(wc -l < "$temp/train.hex")))
set -- "$@" --profile "$profile"
../../miser16cc "$@" --max-bytes "$bytes" -o "$temp/exact" > "$temp/log"
cmp "$temp/train.hex" "$temp/exact.hex"
run_program "$@" --max-bytes "$((bytes + 25))" || { cat "$temp/log"; exit 1; }
if [ "$mode" = --model ]; then
  size=$((2 * $(wc -l < "$temp/test.hex")))
  [ "$size" -gt "$bytes" ] && [ "$size" -le "$((bytes + 24))" ] || exit 1
  if ../../miser16cc "$@" --max-bytes "$((bytes - 1))" -o "$temp/small" > "$temp/log" 2>&1; then
    echo "FAIL accepted a budget smaller than the compact image"
    exit 1
  fi
  grep -q 'exceeding --max-bytes' "$temp/log"
  # Corrupt the first instruction word while keeping all counts intact.
  sed '/^#miser16-sites-v1/{n;s/^[0-9]*/65536/;}' "$profile" > "$temp/stale.prof"
  if ../../miser16cc "$@" --profile "$temp/stale.prof" --max-bytes 8192 -o "$temp/bad" > "$temp/log" 2>&1; then
    echo "FAIL accepted a mismatched instruction profile"
    exit 1
  fi
  grep -q 'invalid or stale profile' "$temp/log"
fi
echo "Profile-guided inlining passed"
