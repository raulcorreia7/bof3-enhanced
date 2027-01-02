#pragma once

#include "sdk/runtime/presentation.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace platform::gfx
{
enum class ParticleKind : std::uint8_t;
}

namespace runtime
{

struct SpellKey
{
    std::uint16_t id{};
    bool ability{};

    bool operator==(const SpellKey&) const = default;
};

struct SpellPhase
{
    std::string id;
    // RGB channels are normalized. The radius is in logical pixels. A preset
    // and count select the built-in SDF emitter, otherwise the emitter is NONE.
    SpellAbi::Parameters params{};
    platform::gfx::ParticleKind particle_kind{};
};

struct SpellRecipe
{
    std::uint32_t duration_ms{};
    bool cancel_on_next_cast = true;
    bool replace_base = false;
    std::vector<SpellPhase> phases;
};

[[nodiscard]] std::optional<SpellKey> ParseSpellKey(std::string_view id) noexcept;

// Each layer patches phases by id. Invalid layers leave the previous recipe intact.
[[nodiscard]] bool MergeSpellRecipe(std::string_view id, std::string_view text, SpellRecipe& out);

} // namespace runtime
