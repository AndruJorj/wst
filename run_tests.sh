#!/usr/bin/env bash
# Runs every smoke test under tests/ against ./wst and compares its output to the
# matching .expected file. Used by `./build.sh test`, and safe to run on its own
# once wst has been built:
#
#   ./build.sh          (builds ./wst)
#   ./run_tests.sh
#
set -u
cd "$(dirname "$0")"

WST_BIN="./wst"
if [ ! -x "$WST_BIN" ]; then
  echo "Could not find $WST_BIN — run ./build.sh first." >&2
  exit 1
fi

pass=0
fail=0
for script in tests/*.wst; do
  name="$(basename "$script" .wst)"
  expected="tests/$name.expected"
  if [ ! -f "$expected" ]; then
    echo "SKIP  $name (no .expected file)"
    continue
  fi
  actual="$("$WST_BIN" "$script" 2>&1)"
  if [ "$actual" == "$(cat "$expected")" ]; then
    echo "PASS  $name"
    pass=$((pass + 1))
  else
    echo "FAIL  $name"
    echo "  --- expected ---"
    sed 's/^/  /' "$expected"
    echo "  --- actual ---"
    echo "$actual" | sed 's/^/  /'
    fail=$((fail + 1))
  fi
done

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
