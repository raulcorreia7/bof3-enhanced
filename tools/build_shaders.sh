#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.." || exit 1

out="src/platform/video/shaders/psx_spv.h"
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
        *)
            echo "usage: $0 [--check] [--out PATH]" >&2
            exit 2
            ;;
    esac
done

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

gen="$tmp/psx_spv.h"
{
    echo "// clang-format off"
    echo "#pragma once"
    echo "#include <cstddef>"
    echo "#include <cstdint>"
    echo ""
    echo "namespace frontend"
    echo "{"
    for entry in \
        "psx.vert:kPsxVertSpv" \
        "psx.frag:kPsxFragSpv" \
        "psx.frag:kLightMaskSpv:-DPSX_LIGHT_MASK=1" \
        "field_effects.frag:kFieldEffectsSpv" \
        "light_scene.frag:kLightSceneSpv" \
        "light_cascade.frag:kLightCascadeSpv" \
        "light_composite.frag:kLightCompositeSpv" \
        "psx.frag:kPsxMsaaBlendFragSpv:-DPSX_MSAA_DST=1" \
        "clear.vert:kClearVertSpv" \
        "clear.frag:kClearFragSpv" \
        "present.vert:kPresentVertSpv" \
        "present.frag:kPresentFragSpv" \
        "post_fxaa.frag:kPostFxaaFragSpv" \
        "post_crt.frag:kPostCrtFragSpv" \
        "post_crt_heavy.frag:kPostCrtHeavyFragSpv" \
        "post_ntsc.frag:kPostNtscFragSpv" \
        "post_lcd.frag:kPostLcdFragSpv" \
        "post_selective_glow.frag:kPostSelectiveGlowFragSpv" \
        "post_cool_shadows.frag:kPostCoolShadowsFragSpv" \
        "post_deband.frag:kPostDebandFragSpv" \
        "post_chroma.frag:kPostChromaFragSpv" \
        "post_downsample.frag:kPostDownsampleFragSpv" \
        "post_fsr_easu.frag:kPostFsrEasuFragSpv" \
        "post_fsr_rcas.frag:kPostFsrRcasFragSpv" \
        "post_smaa_edge.frag:kPostSmaaEdgeFragSpv" \
        "post_smaa_weight.frag:kPostSmaaWeightFragSpv" \
        "post_smaa_blend.frag:kPostSmaaBlendFragSpv" \
        "ui2d.vert:kUi2dVertSpv" \
        "ui2d.frag:kUi2dFragSpv" \
        "upscale_mmpx.comp:kUpscaleMmpxCompSpv" \
        "upscale_scalefx.comp:kUpscaleScaleFxCompSpv" \
        "upscale_omniscale.comp:kUpscaleOmniScaleCompSpv"; do
        IFS=: read -r shader sym extra_flags <<< "$entry"
        stage=${shader##*.}
        # shellcheck disable=SC2086
        glslangValidator -V --target-env vulkan1.0 -S "$stage" ${extra_flags:-} \
            "src/platform/video/shaders/${shader}.glsl" -o "$tmp/${sym}.spv" >/dev/null
        if command -v spirv-opt >/dev/null 2>&1; then
            spirv-opt -Os --strip-debug "$tmp/${sym}.spv" -o "$tmp/${sym}.opt.spv"
            mv "$tmp/${sym}.opt.spv" "$tmp/${sym}.spv"
        fi
        if [ "$sym" = "kPostFsrEasuFragSpv" ] || [ "$sym" = "kPostFsrRcasFragSpv" ]; then
            echo "#if BOF3_FEATURE_FSR1"
        fi
        echo "inline constexpr std::uint8_t ${sym}[] = {"
        xxd -i -c 32 < "$tmp/${sym}.spv"
        echo "};"
        echo "inline constexpr std::size_t ${sym}Len = sizeof(${sym});"
        if [ "$sym" = "kPostFsrEasuFragSpv" ] || [ "$sym" = "kPostFsrRcasFragSpv" ]; then
            echo "#endif"
        fi
        echo ""
    done
    echo "}"
} > "$gen"

if [ "$check_only" -eq 1 ]; then
    if ! cmp -s "$out" "$gen"; then
        echo "error: $out is stale; run 'bash tools/build_shaders.sh' to regenerate from .glsl sources" >&2
        exit 1
    fi
    exit 0
fi

mkdir -p "$(dirname "$out")"
mv "$gen" "$out"
