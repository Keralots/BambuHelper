#!/usr/bin/env bash
# Renders the LVGL screens to PNG on Linux: run.sh <lvgl source dir> <build dir> [800x480]
# The LVGL library is built once per build dir and kept.
set -euo pipefail
lvgl="$(cd "$1" && pwd)"; mkdir -p "$2/out" "$2/obj"; b="$(cd "$2" && pwd)"
root="$(cd "$(dirname "$0")/../.." && pwd)"
flags=(-O1 -g -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE -DLV_KCONFIG_IGNORE
       -I"$root/tools/ui_sim" -I"$root/src" -I"$lvgl" -I"$root/include")
[[ "${3:-}" == 800x480 ]] && flags+=(-DUI_SIM_800x480)
export b lvgl
if ! cmp -s "$root/include/lv_conf.h" "$b/lv_conf.used"; then
  find "$lvgl/src" -name '*.c' -print0 | xargs -0 -P 6 -n 12 bash -c '
    for f in "${@}"; do [[ $f == *.c ]] || continue
      o="$b/obj/$(echo "${f#$lvgl/}" | tr / _).o"; gcc '"$(printf '%q ' "${flags[@]}")"' -w -c "$f" -o "$o"; done' _
  cp "$root/include/lv_conf.h" "$b/lv_conf.used"
fi
rm -f "$b"/out/*
for f in "$root"/src/ui_lvgl/fonts/*.c; do
  o="$b/font_$(basename "$f").o"; [[ "$o" -nt "$f" ]] || gcc "${flags[@]}" -w -c "$f" -o "$o" &
done; wait
g++ -std=c++17 -Wall -fsanitize=address,undefined "${flags[@]}" "$root/tools/ui_sim/main.cpp" \
  "$root"/src/ui_lvgl/{screen_*,clock_face,glow_band,ring}.cpp "$b"/font_*.o "$b"/obj/*.o -lm -o "$b/ui_sim"
"$b/ui_sim" "$b/out"
python3 "$root/tools/ui_sim/ppm2png.py" "$b/out"
ls "$b/out"
