#!/bin/sh
# Builds the weather preview: packs weather.hlsl into the game's header, checks the shader with glslang's HLSL front end
# (when it is installed), translates it to C++ and compiles the preview (needs python3, g++ and the repo's glm).
# usage: build.sh [out dir, default /tmp/weather_preview]
set -e
here="$(cd "$(dirname "$0")" && pwd)"
repo="$here/../.."
out="${1:-/tmp/weather_preview}"
mkdir -p "$out"
python3 "$here/pack.py"
if command -v glslangValidator >/dev/null 2>&1; then
    glslangValidator -D -S frag -e weather -V "$here/weather.hlsl" -o "$out/weather.spv" >"$out/glslang.log" 2>&1 || {
        cat "$out/glslang.log"
        echo "glslang found errors in weather.hlsl" >&2
        exit 1
    }
fi
if command -v glslangValidator >/dev/null 2>&1; then
    glslangValidator -D -S frag -e lensRain -V "$here/lensrain.hlsl" -o "$out/lensrain.spv" >"$out/glslang_lens.log" 2>&1 || {
        cat "$out/glslang_lens.log"
        echo "glslang found errors in lensrain.hlsl" >&2
        exit 1
    }
fi
python3 "$here/translate.py" "$here/weather.hlsl" "$out/shader_gen.inc"
python3 "$here/translate.py" "$here/lensrain.hlsl" "$out/lensrain_gen.inc" --namespace lr
g++ -std=c++20 -O2 -fopenmp -DGLM_FORCE_SILENT_WARNINGS -w \
    -I"$here/stubs" -I"$repo/core/src" -I"$repo/core/third-party/glm" -I"$here" -I"$out" \
    "$here/preview.cpp" "$repo/core/src/Graphics/WeatherMath.cpp" -o "$out/preview"
echo "built $out/preview"
