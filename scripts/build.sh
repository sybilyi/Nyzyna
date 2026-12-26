#!/usr/bin/env bash
# Configures once and builds:  scripts/build.sh [target...]     default: everything   NYZ_BUILD=<dir>: another build folder
set -e
root="$(cd "$(dirname "$0")/.." && pwd)"; . "$root/scripts/env.sh"
python "$root/scripts/patch_juce.py" "$root/third_party/JUCE"
python "$root/scripts/patch_nam.py" "$root/third_party/nam"
[ -f "$root/${NYZ_BUILD:-build/rel}/build.ninja" ] || cmake -S "$root" -B "$root/${NYZ_BUILD:-build/rel}" -G Ninja -DCMAKE_BUILD_TYPE=Release > "$root/${NYZ_BUILD:-build/rel}.log" || { tail -30 "$root/${NYZ_BUILD:-build/rel}.log"; exit 1; }
cmake --build "$root/${NYZ_BUILD:-build/rel}" ${1:+--target "$@"} 2>&1 | grep -vE '^\[[0-9]+/[0-9]+\] (Building|Linking|Generating|Running)' ; exit "${PIPESTATUS[0]}"
