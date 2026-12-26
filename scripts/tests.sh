#!/usr/bin/env bash
# Runs tests side by side, one process per test:  scripts/tests.sh app|engine [filter]
#   app     program and interface; pictures of every screen go to build/shots
#   engine  the whole sound chain
root="$(cd "$(dirname "$0")/.." && pwd)"; cd "$root"; kind="${1:-app}"; exe="${NYZ_BUILD:-build/rel}/nyz_${kind}_tests.exe"; mkdir -p build/log
names=$(grep -ho '^TEST (\w*' "tests/$kind"/*.cpp | sed 's/TEST (//' | grep -E "${2:-.}")
pids=(); list=()
for n in $names; do NYZ_SHOTS="$(cygpath -w "$root/${NYZ_SHOTS_DIR:-build/shots}")" timeout 100 "$exe" "$n" > "build/log/$n.txt" 2>&1 & pids+=($!); list+=("$n"); done
bad=0; for i in "${!pids[@]}"; do if wait "${pids[$i]}"; then tail -1 "build/log/${list[$i]}.txt" | sed "s/^/${list[$i]}: /"; else bad=1; echo "FAILED ${list[$i]}"; grep -E 'FAIL ' "build/log/${list[$i]}.txt" | head -"${LINES_MAX:-12}"; tail -1 "build/log/${list[$i]}.txt"; fi; done
exit $bad
