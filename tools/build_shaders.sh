#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.." || exit 1

out="src/platform/video/shaders/psx_spv.h"
stamp=""
check_only=0

while [ $# -gt 0 ]; do
    case "$1" in
        --check)
            check_only=1
            shift
            ;;
        --out)
            out="$2"
            shift 2
            ;;
        --stamp)
            stamp="$2"
            shift 2
            ;;
        *)
            echo "usage: $0 [--check] [--out PATH] [--stamp PATH]" >&2
            exit 2
            ;;
    esac
done

if [[ "$out" == *.h ]]; then
    cpp="${out%.h}.cpp"
else
    cpp="${out}.cpp"
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# shader:symbol[:preprocessor flags]
entries=(
    "psx.vert:kPsxVertSpv"
    "psx.frag:kPsxFragSpv"
    "light_mask.frag:kLightMaskSpv"
    "material_normal.frag:kMaterialNormalSpv"
    "field_effects.frag:kFieldEffectsSpv"
    "light_scene.frag:kLightSceneSpv"
    "light_cascade.frag:kLightCascadeSpv"
    "light_ao.frag:kLightAoSpv"
    "light_composite.frag:kLightCompositeSpv"
    "psx.frag:kPsxMsaaBlendFragSpv:-DPSX_MSAA_DST=1"
    "clear.vert:kClearVertSpv"
    "clear.frag:kClearFragSpv"
    "present.vert:kPresentVertSpv"
    "present.frag:kPresentFragSpv"
    "post_fxaa.frag:kPostFxaaFragSpv"
    "post_crt.frag:kPostCrtFragSpv"
    "post_crt_heavy.frag:kPostCrtHeavyFragSpv"
    "post_ntsc.frag:kPostNtscFragSpv"
    "post_lcd.frag:kPostLcdFragSpv"
    "post_selective_glow.frag:kPostSelectiveGlowFragSpv"
    "post_cool_shadows.frag:kPostCoolShadowsFragSpv"
    "post_deband.frag:kPostDebandFragSpv"
    "post_chroma.frag:kPostChromaFragSpv"
    "post_downsample.frag:kPostDownsampleFragSpv"
    "post_fsr_easu.frag:kPostFsrEasuFragSpv"
    "post_fsr_rcas.frag:kPostFsrRcasFragSpv"
    "post_smaa_edge.frag:kPostSmaaEdgeFragSpv"
    "post_smaa_weight.frag:kPostSmaaWeightFragSpv"
    "post_smaa_blend.frag:kPostSmaaBlendFragSpv"
    "ui2d.vert:kUI2dVertSpv"
    "ui2d.frag:kUI2dFragSpv"
    "upscale_mmpx.comp:kUpscaleMmpxCompSpv"
)

# Compile and optimise shaders in parallel. Each worker owns one output file, so
# the joined output stays identical to the old serial order.
pids=()
for entry in "${entries[@]}"; do
    (
        IFS=: read -r shader sym extra_flags <<< "$entry"
        stage=${shader##*.}
        # shellcheck disable=SC2086
        if ! glslangValidator -V --target-env vulkan1.0 -S "$stage" ${extra_flags:-} \
            "src/platform/video/shaders/${shader}.glsl" -o "$tmp/${sym}.spv" \
            >"$tmp/${sym}.log" 2>&1; then
            cat "$tmp/${sym}.log" >&2
            exit 1
        fi
        if command -v spirv-opt >/dev/null 2>&1; then
            if ! spirv-opt --target-env=vulkan1.0 -Os --strip-debug "$tmp/${sym}.spv" -o "$tmp/${sym}.opt.spv" \
                >>"$tmp/${sym}.log" 2>&1; then
                cat "$tmp/${sym}.log" >&2
                exit 1
            fi
            mv "$tmp/${sym}.opt.spv" "$tmp/${sym}.spv"
        fi
        wc -c < "$tmp/${sym}.spv" | tr -d ' ' > "$tmp/${sym}.len"
    ) &
    pids+=("$!")
done
for pid in "${pids[@]}"; do
    wait "$pid"
done

gen_h="$tmp/psx_spv.h"
{
    echo "// clang-format off"
    echo "#pragma once"
    echo "#include <cstddef>"
    echo "#include <cstdint>"
    echo ""
    echo "namespace frontend"
    echo "{"
    for entry in "${entries[@]}"; do
        IFS=: read -r _shader sym _extra_flags <<< "$entry"
        echo "extern const std::uint8_t ${sym}[];"
        echo "extern const std::size_t ${sym}Len;"
    done
    echo "}"
} > "$gen_h"

gen_cpp="$tmp/psx_spv.cpp"
{
    echo "// clang-format off"
    echo "#include \"platform/video/shaders/psx_spv.h\""
    echo "#include <cstddef>"
    echo "#include <cstdint>"
    echo ""
    echo "namespace frontend"
    echo "{"
    for entry in "${entries[@]}"; do
        IFS=: read -r _shader sym _extra_flags <<< "$entry"
        echo "extern const std::uint8_t ${sym}[] = {"
        xxd -i -c 32 < "$tmp/${sym}.spv"
        echo "};"
        echo "extern const std::size_t ${sym}Len = $(cat "$tmp/${sym}.len")U;"
        echo ""
    done
    echo "}"
} > "$gen_cpp"

if [ "$check_only" -eq 1 ]; then
    stale=0
    if ! cmp -s "$out" "$gen_h"; then
        echo "error: $out is stale; run 'bash tools/build_shaders.sh' to regenerate from .glsl sources" >&2
        stale=1
    fi
    if ! cmp -s "$cpp" "$gen_cpp"; then
        echo "error: $cpp is stale; run 'bash tools/build_shaders.sh' to regenerate from .glsl sources" >&2
        stale=1
    fi
    exit "$stale"
fi

install_if_changed() {
    if [ -f "$2" ] && cmp -s "$1" "$2"; then
        rm -f "$1"
    else
        mv "$1" "$2"
    fi
}

mkdir -p "$(dirname "$out")" "$(dirname "$cpp")"
install_if_changed "$gen_h" "$out"
install_if_changed "$gen_cpp" "$cpp"
if [ -n "$stamp" ]; then
    mkdir -p "$(dirname "$stamp")"
    touch "$stamp"
fi
