#!/usr/bin/env bash
# Runs tests side by side, one process per test:  scripts/tests.sh app|engine [filter]
#   app     program and interface; pictures of every screen go to build/shots
#   engine  the whole sound chain
root="$(cd "$(dirname "$0")/.." && pwd)"; cd "$root"; kind="${1:-app}"; exe="${NYZ_BUILD:-build/rel}/nyz_${kind}_tests.exe"; mkdir -p build/log
names=$(grep -ho '^TEST (\w*' "tests/$kind"/*.cpp | sed 's/TEST (//' | grep -E "${2:-.}")
sound=$(awk '/^TEST/ { name = $2; gsub(/[()]/, "", name) } (/^TEST/ && FILENAME ~ /test_audio/) || /AudioHost host/ { print name }' "tests/$kind"/*.cpp | sort -u | paste -sd '|')
# One by one, after all others: these measure time, and those open the sound card and MIDI. Many at once may hang the MIDI service of Windows.
timed="^processor_load$|^instances_share_|_quickly_|^(${sound:-none})\$"
bad=0
run() # all tests named here at once
{
  local pids=() list=() n i
  for n in "$@"; do NYZ_SHOTS="$(cygpath -w "$root/${NYZ_SHOTS_DIR:-build/shots}")" timeout 100 "$exe" "$n" > "build/log/$n.txt" 2>&1 & pids+=($!); list+=("$n"); done
  for i in "${!pids[@]}"; do if wait "${pids[$i]}"; then tail -1 "build/log/${list[$i]}.txt" | sed "s/^/${list[$i]}: /"; else bad=1; echo "FAILED ${list[$i]}"; grep -E 'FAIL ' "build/log/${list[$i]}.txt" | head -"${LINES_MAX:-12}"; tail -1 "build/log/${list[$i]}.txt"; fi; done
}
run $(grep -vE "$timed" <<< "$names")
for n in $(grep -E "$timed" <<< "$names"); do run "$n"; done
exit $bad
