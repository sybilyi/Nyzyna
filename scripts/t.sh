#!/usr/bin/env bash
# Builds and runs one DSP test without CMake:  scripts/t.sh amp300 [name filter...]
# The test file names the sources it needs on its first line:  // SOURCES: Amp300.cpp
set -e
root="$(cd "$(dirname "$0")/.." && pwd)"; . "$root/scripts/env.sh"
m="$1"; shift
test="$root/tests/dsp/test_$m.cpp"; out="$root/build/t/$m"; mkdir -p "$out"
srcs=(); for s in $(head -1 "$test" | sed -n 's|^// SOURCES:||p' | tr -d '\r'); do srcs+=("$(cygpath -w "$root/src/dsp/$s")"); done
(cd "$out" && cl -nologo -std:c++20 -O2 -EHsc -W4 -permissive- -utf-8 -D_USE_MATH_DEFINES -DNOMINMAX -MP \
   "$(cygpath -w "$test")" "$(cygpath -w "$root/tests/harness/main.cpp")" "${srcs[@]}" -Fe:test.exe | grep -vE '^[A-Za-z0-9_]+\.cpp$|^Generating Code|^$' || true; exit "${PIPESTATUS[0]}")
"$out/test.exe" "$@"
