#!/bin/sh
# Each program returns its failure count in T. Check the RTL too when local simulators are available.
set -eu
cd "$(dirname "$0")"
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
failed=0
runs=0
for program in control data arith library asmfn volatile; do
  # The volatile test writes three UART bytes without a trailing newline.
  prefix=''
  if [ "$program" = volatile ]; then prefix=abb; fi
  for options in -O0 -O1 -O2 "-O1 --mul" "-O2 --mul" "-O1 --compact" "-O2 --no-a"; do
    runs=$((runs + 1))
    # Split the fixed options into separate arguments.
    if ! ../../miser16cc "$program.c" -o "$temp/test" --pw 12 --aw 12 $options --run > "$temp/log" 2>&1 ||
       ! tail -n 1 "$temp/log" | grep -Eq "^${prefix}halted after [0-9]+ cycles, T = 0$"; then
      echo "FAIL $program $options"
      cat "$temp/log"
      failed=$((failed + 1))
      continue
    fi

    case "$options" in
      *--mul) sim=../rtl/sim1 ;;
      *)      sim=../rtl/sim0 ;;
    esac
    if [ -x "$sim" ]; then
      if ! "$sim" "$temp/test.hex" "$temp/test.data.hex" 1000000 c > /dev/null 2> "$temp/log" ||
         ! grep -Eq '^halted cycles [0-9]+ T 0$' "$temp/log"; then
        echo "FAIL on the RTL $program $options"
        cat "$temp/log"
        failed=$((failed + 1))
      fi
    fi
  done
done
echo "$runs feature test runs, $failed failed"
[ "$failed" -eq 0 ]
