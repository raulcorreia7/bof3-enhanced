#pragma once

#include <bof3/abi/material.h>
#include <bof3/abi/vfx.h>

namespace runtime
{
// Keep the C wire types and limits at the SDK boundary. Recipes are never simulation inputs.
static_assert(BOF3_SDK_ABI_VERSION_MAJOR == 1 && BOF3_SDK_ABI_VERSION_MINOR >= 1);

struct MaterialAbi
{
    using ChannelState = bof3_material_channel_state_t;
    using ChannelHint = bof3_material_channel_hint_t;

    static constexpr auto kAlbedo = BOF3_MAT_SLOT_ALBEDO;
    static constexpr auto kNormal = BOF3_MAT_SLOT_NORMAL;
    static constexpr auto kOrm = BOF3_MAT_SLOT_ORM;
    static constexpr auto kEmissive = BOF3_MAT_SLOT_EMISSIVE;
    static constexpr auto kHeight = BOF3_MAT_SLOT_HEIGHT;
    static constexpr auto kPaletteLut = BOF3_MAT_SLOT_PALETTE_LUT;
    static constexpr auto kMaterialChannels = BOF3_MAT_SLOT_COUNT;

    static constexpr auto kNoHint = BOF3_MAT_HINT_NONE;
    static constexpr auto kNormalXy = BOF3_MAT_HINT_NORMAL_XY;
    static constexpr auto kNormalXyz = BOF3_MAT_HINT_NORMAL_XYZ;
    static constexpr auto kEmissionMask = BOF3_MAT_HINT_EMISSIVE_MASK;
    static constexpr auto kIndex8 = BOF3_MAT_HINT_INDEX8;
    static constexpr auto kUnset = BOF3_MAT_CHANNEL_UNSET;
    static constexpr auto kSet = BOF3_MAT_CHANNEL_SET;
    static constexpr auto kClear = BOF3_MAT_CHANNEL_CLEAR;
};

struct SpellAbi
{
    using Parameters = bof3_vfx_phase_t;
    using Trigger = bof3_vfx_trigger_t;
    static constexpr auto kFlashesPerSecond = BOF3_VFX_DEFAULT_MAX_FLASHES_PER_SEC;
    static constexpr auto kMaxHitstopMs = BOF3_VFX_DEFAULT_MAX_HITSTOP_MS;
    static constexpr auto kMaxParticles = BOF3_VFX_DEFAULT_MAX_PARTICLES;
    static constexpr auto kMaxSpellAccent = BOF3_VFX_DEFAULT_MAX_ACCENT_INTENSITY;

    static constexpr auto kCastStart = BOF3_VFX_TRIGGER_CAST_START;
    static constexpr auto kCharge = BOF3_VFX_TRIGGER_CHARGE;
    static constexpr auto kImpact = BOF3_VFX_TRIGGER_IMPACT;
    static constexpr auto kProjectile = BOF3_VFX_TRIGGER_PROJECTILE;
    static constexpr auto kAftermath = BOF3_VFX_TRIGGER_AFTERMATH;
    static constexpr auto kAura = BOF3_VFX_TRIGGER_AURA;
    static constexpr auto kNoEmitter = BOF3_VFX_EMITTER_NONE;
    static constexpr auto kSdf = BOF3_VFX_EMITTER_SDF;
};
} // namespace runtime
