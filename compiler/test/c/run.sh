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
for program in control data arith library asmfn volatile; do
  # The volatile test writes three UART bytes without a trailing newline.
  prefix=''
  if [ "$program" = volatile ]; then prefix=abb; fi
  printf '%s' "$prefix" > "$temp/expected"
  if [ "$program" = library ]; then
    printf '%s\n' '-32768 65535 beef z str -2147483647 4294967295 deadbeef%ok' > "$temp/expected"
  fi
  for options in -O0 -O1 -O2 "-O1 --mul" "-O2 --mul" "-O1 --compact" "-O2 --no-a"; do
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
