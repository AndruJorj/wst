#!/usr/bin/env bash
# Runs every tests/NAME.wst and compares its output with tests/NAME.out.
#   tests/NAME.in      if it exists, it is fed to the program as typed input
#   tests/NAME.args    if it exists, its words are given to the program as arguments()
#   tests/NAME.status  if it exists, the program must end with exactly this exit status
#
#   ./run_tests.sh            run all tests
#   ./run_tests.sh --update   re-record the expected output (only do this if you
#                             have checked that the new output is correct!)
cd "$(dirname "$0")"

# Tests must give the same answer in every shell, so the runner fixes the locale. (Programs that wst starts, such
# as ls or sort, order names by the locale; the C locale sorts by raw bytes, the same way list_files() does.)
export LC_ALL=C

WST=./wst
[ -x "$WST" ] || WST=./wst.exe
if [ ! -x "$WST" ]; then echo "Build first (./build.sh)."; exit 1; fi

pass=0; fail=0
for f in tests/*.wst; do
  base="${f%.wst}"
  input=/dev/null
  [ -f "$base.in" ] && input="$base.in"
  args=""
  [ -f "$base.args" ] && args="$(cat "$base.args")"
  raw="$(mktemp)"
  "$WST" "$f" $args < "$input" > "$raw" 2>&1
  code=$?
  actual="$(tr -d '\r' < "$raw")"
  rm -f "$raw"
  if [ "$1" = "--update" ]; then
    printf '%s\n' "$actual" > "$base.out"
    echo "recorded  $f"
    continue
  fi
  expected="$(tr -d '\r' < "$base.out")"
  ok=1
  [ "$actual" = "$expected" ] || ok=0
  if [ -f "$base.status" ] && [ "$code" != "$(tr -d ' \r\n' < "$base.status")" ]; then ok=0; fi
  if [ "$ok" = 1 ]; then
    echo "PASS  $f"; pass=$((pass+1))
  else
    echo "FAIL  $f   (exit status $code)"; fail=$((fail+1))
    diff <(printf '%s\n' "$expected") <(printf '%s\n' "$actual") | head -10
  fi
done

[ "$1" = "--update" ] && exit 0
echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
