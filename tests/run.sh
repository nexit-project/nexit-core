#!/bin/sh
# Runs the tests inside nexit, from the directory this script is in: every
# program in its subdirectories, each for at most a minute. A program passes
# when it exits 0. The last line is the summary that build/qemu.sh looks for.
dir=$(cd "$(dirname "$0")" && pwd)
passed=0
failed=0
failed_names=

for t in "$dir"/*/*; do
	[ -f "$t" ] && [ -x "$t" ] || continue
	name=${t#"$dir"/}
	echo "--- $name"
	if timeout 60 "$t"; then
		echo "PASS $name"
		passed=$((passed + 1))
	else
		echo "FAIL $name (exit status $?)"
		failed=$((failed + 1))
		failed_names="$failed_names $name"
	fi
done

[ "$failed" -eq 0 ] || echo "failed:$failed_names"
echo "nexit-tests: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
