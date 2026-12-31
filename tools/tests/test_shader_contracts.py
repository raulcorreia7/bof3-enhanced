"""Verification harness for cooperative generic Slang modules and C++23 UBO contracts."""

from __future__ import annotations

import json
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
VIDEO_DIR = ROOT / "src" / "engine" / "platform" / "video"
SHADER_DIR = VIDEO_DIR / "shaders"
CONTRACTS_HEADER = VIDEO_DIR / "shader_contracts.h"

COOPERATIVE_MODULES: tuple[str, ...] = (
    "scene_surface.slang",
    "lighting_budget.slang",
    "frame_context.slang",
    "water_surface.slang",
    "stylized_shading.slang",
    "combat_aura_fx.slang",
    "depth_normals.slang",
    "radiance_gi.slang",
    "ao_gtao.slang",
    "shadow_trace.slang",
)

FORBIDDEN_GAME_RE = re.compile(
    r"bof3|yoshikawa|chrysm|dauna|wyndia|rhapala|ps1|psx|clut|vram|tpage",
    re.IGNORECASE,
)

FORBIDDEN_GAME_BRAND_RE = re.compile(
    r"bof3|yoshikawa|chrysm|dauna|wyndia|rhapala",
    re.IGNORECASE,
)

INTEGRATION_SHADER = """\
import color_space;
import scene_surface;
import lighting_budget;
import frame_context;
import water_surface;
import stylized_shading;
import combat_aura_fx;

[[vk::binding(0, 2)]] Sampler2D texScene;
[[vk::binding(2, 2)]] Sampler2D texMask;

[[vk::binding(0, 3)]] ConstantBuffer<FrameRenderContext> frameCtx;
[[vk::binding(1, 3)]] ConstantBuffer<StylizedShadingParams> styleUbo;

struct CombatBundleUbo
{
    AuraStyle style;
    CombatantAnchor combatants[kMaxCombatantAnchors];
    float4 focusPos;
    float4 impactPos;
    float4 impactColor;
};

[[vk::binding(2, 3)]] ConstantBuffer<CombatBundleUbo> combatUbo;

struct OutColor
{
    float4 displayColor : SV_Target0;
    float4 bloomColor : SV_Target1;
};

[shader("fragment")]
OutColor main([[vk::location(0)]] float2 vUv : TEXCOORD0)
{
    float4 sceneSample = texScene.SampleLevel(vUv, 0.0);
    float4 maskSample = texMask.SampleLevel(vUv, 0.0);

    float4 g0 = gatherChannel(texMask, vUv, 0);
    float4 g1 = gatherChannel(texMask, vUv, 1);
    float4 g2 = gatherChannel(texMask, vUv, 2);
    float4 g3 = gatherChannel(texMask, vUv, 3);
    float gatherBias = (g0.x + g1.y + g2.z + g3.w) * 0.0001;

    SurfaceSample sLegacy = decodeLegacyMaskSample(maskSample, kDrawFlagDetails | kDrawFlagModernShadows);
    float4 packed = packSurfaceAux(sLegacy);
    SurfaceSample sNative = decodeSurfaceAux(packed, maskSample.rgb);
    SurfaceSample surf = (vUv.x > 0.5) ? sNative : decodeLegacyMaskCoverage(maskSample.a, 0u);

    float3 albedo = sceneLinear(sceneSample.rgb);
    float3 N = safeNormalize(float3(vUv * 2.0 - 1.0, 1.0), float3(0.0, 0.0, 1.0));
    float3 L = safeNormalize(float3(0.3, 0.5, 0.8), float3(0.0, 0.0, 1.0));
    float3 V = float3(0.0, 0.0, 1.0);
    float ink = stylizedInkGate(luma709(sceneSample.rgb));

    StylizedLobeOut lobe = evalAnisoCelAndVelvet(
        N, L, V, float3(0.04, 0.04, 0.04), float3(1.0, 0.96, 0.90), 0.25, 0.05, surf, ink, styleUbo);
    float3 tinted = albedo * stylizedPbrDiffuseTint(0.65, 0.8, 1.0, styleUbo);
    tinted = gouachePigmentBoost(tinted, max3(sceneSample.rgb), ink, 0.7, styleUbo);
    float3 mineral = mineralInterferenceTint(dot(N, V), max3(sceneSample.rgb), styleUbo);
    float2 prismOff = stylizedPrismOffset(kFxElemFire, vUv * 320.0, frameCtx.animTime);
    float brush = brushBeamMask(vUv * 2.0 - 1.0);
    float star = celStarGlimmerMask(vUv * 2.0 - 1.0);
    float3 glaze = stylizedShadowGlaze(styleUbo);

    float2 maskPos = vUv * frameCtx.viewportSize.xy;
    int idx = nearestCombatant(combatUbo.combatants, 4, maskPos, surf, 120.0);
    float footShadow = idx >= 0 ? evalCombatantFootShadow(
        maskPos, combatUbo.combatants[idx].footXY_viewZ_teamSign.xyz, 120.0, 1.0, 0.8, true) : 0.0;
    float3 presence = evalCombatantPresence(N, L, 1.0, 1.0, ink, 0.5, combatUbo.style);
    float impactWave = evalCombatImpactWave(maskPos, combatUbo.impactPos, combatUbo.impactColor, combatUbo.style);
    float3 aura = evalOrganicAura(
        maskPos, float4(3.0, 0.0, 12.0, 1.0), float4(30.0, 0.0, 0.0, 1.0),
        combatUbo.combatants[0], surf, frameCtx.lightingBudget, combatUbo.style,
        float3(0.0, 0.0, 0.0), 1.0, 1.0, 0.5);

    float shadowVis = saturate(1.0 - footShadow);
    float3 spellAccent = aura + presence + mineral * (0.01 * (brush + star + impactWave));
    WaterLobesOut waterLobes = evalWaterLightingLobes(
        tinted * lobe.diffuseScale, surf, frameCtx, maskPos + prismOff, frameCtx.boatScrollUV.xy,
        shadowVis, 0.25);
    CooperativeLightOut lit = composeCooperativeLighting(
        tinted * lobe.diffuseScale, surf, float3(0.4, 0.38, 0.34) + waterLobes.directKey,
        float3(0.1, 0.08, 0.06), lobe.specularLobe + waterLobes.specular,
        float3(0.08, 0.09, 0.11) + waterLobes.giDiffuse, 0.85, shadowVis, spellAccent,
        max(0.04, waterLobes.fresnel), 0.15, frameCtx.lightingBudget);

    // Exercise signed below-anchor height round-trip [-100..155] (e.g. -85 boss stance).
    SurfaceSample negActor = decodeSurfaceAux(
        packSurfaceAux(makeSurfaceSample(kSurfaceFlagCaster, -85.0, 0.0)), float3(0.0));
    float heightCheck = (negActor.actorHeight < -80.0) ? 0.0001 : 0.0;

    float3 graded = applyFrameOklabGrade(lit.displayLinear * glaze, frameCtx) +
                    gatherBias + heightCheck;

    OutColor o;
    o.displayColor = float4(graded, 1.0);
    o.bloomColor = float4(lit.bloomExcess, 1.0);
    return o;
}
"""

CPP_CONTRACT_HARNESS = r"""
#include "engine/platform/video/shader_contracts.h"

#include <cmath>
#include <cstdio>

using namespace platform::gfx;

int main()
{
    constexpr auto budget = DefaultLightingBudget();
    constexpr auto frame = DefaultFrameRenderContext();
    constexpr auto style = DefaultStylizedShading();
    constexpr auto aura = DefaultAuraStyle();

    if (!(budget.hdrHeadroom >= 1.0F && budget.shadowMaxOpacity > 0.0F &&
          budget.shadowMaxOpacity < 1.0F && budget.bloomThreshold > 0.0F &&
          budget.spellAccentCap > 0.0F))
    {
        std::fprintf(stderr, "invalid default LightingBudgetUbo\n");
        return 1;
    }

    if (!(frame.maxShadowReach > 0.0F && frame.lightingBudget.hdrHeadroom == budget.hdrHeadroom &&
          frame.viewportSize.x > 0.0F && frame.viewportSize.y > 0.0F))
    {
        std::fprintf(stderr, "invalid default FrameRenderContextUbo\n");
        return 2;
    }

    if (!(std::fabs(style.mineralStopB.w - 18.0F) < 1e-5F &&
          std::fabs(style.mineralStopC.w - 6.0F) < 1e-5F))
    {
        std::fprintf(stderr, "invalid Toksvig exponents in DefaultStylizedShading\n");
        return 3;
    }

    if (!(aura.combinedAuraCap > 0.0F && aura.combinedAuraCap <= budget.spellAccentCap))
    {
        std::fprintf(stderr, "invalid default AuraStyleUbo\n");
        return 4;
    }

    std::printf(
        "{"
        "\"LightingBudget\":%zu,"
        "\"FrameRenderContext\":%zu,"
        "\"StylizedShadingParams\":%zu,"
        "\"EmitterRuleEntry\":%zu,"
        "\"CombatantAnchor\":%zu,"
        "\"AuraStyle\":%zu,"
        "\"frameOffsets\":{"
        "\"cameraWorldPos\":%zu,"
        "\"cameraDelta\":%zu,"
        "\"boatScrollUV\":%zu,"
        "\"viewportSize\":%zu,"
        "\"animTime\":%zu,"
        "\"sceneFlags\":%zu,"
        "\"maxShadowReach\":%zu,"
        "\"solarHeight\":%zu,"
        "\"waterMaskRange\":%zu,"
        "\"oklabGradeShadow\":%zu,"
        "\"oklabGradeMid\":%zu,"
        "\"oklabGradeHigh\":%zu,"
        "\"skyGradeParams\":%zu,"
        "\"indoorDefaultDir\":%zu,"
        "\"lightingBudget\":%zu"
        "}"
        "}\n",
        sizeof(LightingBudgetUbo),
        sizeof(FrameRenderContextUbo),
        sizeof(StylizedShadingUbo),
        sizeof(EmitterRuleEntry),
        sizeof(CombatantAnchorUbo),
        sizeof(AuraStyleUbo),
        offsetof(FrameRenderContextUbo, cameraWorldPos),
        offsetof(FrameRenderContextUbo, cameraDelta),
        offsetof(FrameRenderContextUbo, boatScrollUV),
        offsetof(FrameRenderContextUbo, viewportSize),
        offsetof(FrameRenderContextUbo, animTime),
        offsetof(FrameRenderContextUbo, sceneFlags),
        offsetof(FrameRenderContextUbo, maxShadowReach),
        offsetof(FrameRenderContextUbo, solarHeight),
        offsetof(FrameRenderContextUbo, waterMaskRange),
        offsetof(FrameRenderContextUbo, oklabGradeShadow),
        offsetof(FrameRenderContextUbo, oklabGradeMid),
        offsetof(FrameRenderContextUbo, oklabGradeHigh),
        offsetof(FrameRenderContextUbo, skyGradeParams),
        offsetof(FrameRenderContextUbo, indoorDefaultDir),
        offsetof(FrameRenderContextUbo, lightingBudget));
    return 0;
}
"""


def _find_cxx() -> str:
    for candidate in ("clang++", "g++"):
        path = shutil.which(candidate)
        if path is not None:
            return path
    raise AssertionError("no C++23 compiler (clang++ or g++) found on PATH")


def _find_slangc() -> str:
    path = shutil.which("slangc")
    if path is None:
        raise AssertionError("slangc not found on PATH")
    return path


def _collect_struct_offsets(reflection: dict[str, object], param_name: str) -> dict[str, int]:
    for param in reflection.get("parameters", []):
        if param.get("name") != param_name:
            continue
        element_type = param["type"]["elementType"]
        fields = element_type.get("fields", [])
        return {field["name"]: int(field["binding"]["offset"]) for field in fields}
    raise KeyError(f"parameter {param_name!r} not found in Slang reflection")


class ShaderContractsTest(unittest.TestCase):
    def test_generic_modules_have_zero_game_leaks_or_includes(self) -> None:
        targets = [SHADER_DIR / name for name in COOPERATIVE_MODULES] + [CONTRACTS_HEADER]
        for path in targets:
            self.assertTrue(path.is_file(), f"missing contract file: {path}")
            text = path.read_text(encoding="utf-8")
            leak = FORBIDDEN_GAME_RE.search(text)
            self.assertIsNone(
                leak, f"forbidden game identifier {leak.group(0) if leak else ''!r} in {path.name}"
            )
            self.assertNotIn("\u2014", text, f"em dash found in {path.name}")
            self.assertNotIn("\u2013", text, f"en dash found in {path.name}")

        for name in COOPERATIVE_MODULES:
            text = (SHADER_DIR / name).read_text(encoding="utf-8")
            expected_decl = f"module {name.removesuffix('.slang')};"
            self.assertIn(expected_decl, text, f"{name} must declare `{expected_decl}`")
            self.assertNotIn("#include", text, f"{name} must be a pure Slang module")

        for shader_path in sorted(SHADER_DIR.glob("*.slang")):
            text = shader_path.read_text(encoding="utf-8")
            brand_leak = FORBIDDEN_GAME_BRAND_RE.search(text)
            self.assertIsNone(
                brand_leak,
                f"forbidden game token {brand_leak.group(0) if brand_leak else ''!r} in {shader_path.name}",
            )

    def test_slang_modules_compile_cleanly(self) -> None:
        slangc = _find_slangc()
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            for module_name in COOPERATIVE_MODULES:
                with self.subTest(module=module_name):
                    src = SHADER_DIR / module_name
                    out_mod = tmp_path / f"{module_name}.slang-module"
                    cmd = [
                        slangc,
                        "-std",
                        "2026",
                        "-O3",
                        "-warnings-as-errors",
                        "all",
                        "-emit-ir",
                        "-I",
                        str(SHADER_DIR),
                        str(src),
                        "-o",
                        str(out_mod),
                    ]
                    res = subprocess.run(cmd, capture_output=True, text=True, check=False)
                    self.assertEqual(
                        res.returncode,
                        0,
                        f"slangc failed for {module_name}:\n{res.stdout}\n{res.stderr}",
                    )
                    non_notes = [
                        line
                        for line in res.stderr.splitlines()
                        if line.strip() and not line.startswith("note[E00088]:")
                    ]
                    self.assertEqual(
                        non_notes, [], f"unexpected diagnostics for {module_name}:\n{res.stderr}"
                    )
                    self.assertTrue(out_mod.is_file() and out_mod.stat().st_size > 0)

    def test_cooperative_pipeline_spirv_wgsl_and_cpp23_layout_parity(self) -> None:
        slangc = _find_slangc()
        spirv_val = shutil.which("spirv-val")
        cxx = _find_cxx()

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            shader_src = tmp_path / "cooperative_probe.frag.slang"
            shader_src.write_text(INTEGRATION_SHADER, encoding="utf-8")
            spv_out = tmp_path / "cooperative_probe.spv"
            refl_out = tmp_path / "cooperative_probe.refl.json"
            wgsl_out = tmp_path / "cooperative_probe.wgsl"

            spv_cmd = [
                slangc,
                "-std",
                "2026",
                "-O3",
                "-warnings-as-errors",
                "all",
                "-target",
                "spirv",
                "-profile",
                "spirv_1_3",
                "-emit-spirv-directly",
                "-fvk-use-entrypoint-name",
                "-entry",
                "main",
                "-stage",
                "fragment",
                "-I",
                str(SHADER_DIR),
                "-reflection-json",
                str(refl_out),
                str(shader_src),
                "-o",
                str(spv_out),
            ]
            spv_res = subprocess.run(spv_cmd, capture_output=True, text=True, check=False)
            self.assertEqual(
                spv_res.returncode,
                0,
                f"SPIR-V compile failed:\n{spv_res.stdout}\n{spv_res.stderr}",
            )
            self.assertEqual(
                spv_res.stderr.strip(), "", f"unexpected SPIR-V warnings:\n{spv_res.stderr}"
            )

            if spirv_val is not None:
                val_res = subprocess.run(
                    [spirv_val, "--target-env", "vulkan1.1", str(spv_out)],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(
                    val_res.returncode, 0, f"spirv-val failed:\n{val_res.stdout}\n{val_res.stderr}"
                )

            wgsl_cmd = [
                slangc,
                "-std",
                "2026",
                "-O3",
                "-warnings-as-errors",
                "all",
                "-target",
                "wgsl",
                "-entry",
                "main",
                "-stage",
                "fragment",
                "-I",
                str(SHADER_DIR),
                str(shader_src),
                "-o",
                str(wgsl_out),
            ]
            wgsl_res = subprocess.run(wgsl_cmd, capture_output=True, text=True, check=False)
            self.assertEqual(
                wgsl_res.returncode,
                0,
                f"WGSL compile failed:\n{wgsl_res.stdout}\n{wgsl_res.stderr}",
            )
            self.assertEqual(
                wgsl_res.stderr.strip(), "", f"unexpected WGSL warnings:\n{wgsl_res.stderr}"
            )

            cpp_src = tmp_path / "shader_contracts_check.cpp"
            cpp_bin = tmp_path / "shader_contracts_check"
            cpp_src.write_text(CPP_CONTRACT_HARNESS, encoding="utf-8")
            cpp_cmd = [
                cxx,
                "-std=c++23",
                "-fno-rtti",
                "-fno-exceptions",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I",
                str(ROOT / "src"),
                str(cpp_src),
                "-o",
                str(cpp_bin),
            ]
            cpp_build = subprocess.run(cpp_cmd, capture_output=True, text=True, check=False)
            self.assertEqual(
                cpp_build.returncode,
                0,
                f"C++23 build failed:\n{cpp_build.stdout}\n{cpp_build.stderr}",
            )

            cpp_run = subprocess.run([str(cpp_bin)], capture_output=True, text=True, check=False)
            self.assertEqual(
                cpp_run.returncode, 0, f"C++23 contract check failed:\n{cpp_run.stderr}"
            )
            cpp_layout = json.loads(cpp_run.stdout)

            reflection = json.loads(refl_out.read_text(encoding="utf-8"))
            slang_frame_offsets = _collect_struct_offsets(reflection, "frameCtx")
            self.assertEqual(slang_frame_offsets, cpp_layout["frameOffsets"])


if __name__ == "__main__":
    unittest.main()
