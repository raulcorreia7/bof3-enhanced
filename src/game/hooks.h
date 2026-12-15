#pragma once

#include "runtime/game_module.h"

#include <cstdarg>
#include <cstdint>

namespace game
{

enum class HookSlot : std::uint8_t
{
    Gameplay = 0,
    Observer = 1,
    Mod = 2,
    Count = 3,
};

inline constexpr int kMaxHookFixId = 64;
inline constexpr int kMaxHookFeatureId = 64;
inline constexpr int kMaxHookFuncId = 32;

void SetItemRollbackFix(bool enabled) noexcept;
void SetHookFix(int fix_id, bool enabled) noexcept;
void SetModHookFix(int fix_id, bool enabled) noexcept;
void ClearAllHookFixes() noexcept;
void SetHookFeature(int feature_id, bool enabled) noexcept;
void SetModHookFeature(int feature_id, bool enabled) noexcept;
void ClearAllHookFeatures() noexcept;
void ClearModHookOverrides() noexcept;

using HookValueFn = std::int64_t (*)(int id, std::int64_t value, std::va_list context);
using HookEventFn = int (*)(int id, std::va_list context);
using HookFuncFn = int (*)(int id, std::int32_t* out_ret, std::va_list args);

void SetHookHandlers(HookValueFn value, HookEventFn event) noexcept;
void SetFieldCameraHost(machine::FieldCameraHost host) noexcept;
void SetHookSlot(HookSlot slot, HookValueFn value, HookEventFn event) noexcept;
void SetHookFuncHandler(int func_id, HookFuncFn fn) noexcept;
void ClearAllHookFuncs() noexcept;

struct TextCell;

struct TextRequest
{
    int family;
    int group;
    int slot;
    int area;
};

struct TextPosition
{
    int x;
    int y;
    int glyph;
    int style;
    int palette;
    int layer;
};

class TextPresentation
{
public:
    virtual ~TextPresentation() = default;
    virtual void Observe(const std::uint8_t* source, TextRequest request) = 0;
    [[nodiscard]] virtual const TextCell* Find(const std::uint8_t* source, int style) const = 0;
    [[nodiscard]] virtual int Right(int y, int style) const = 0;
    virtual bool Draw(const TextCell& cell, TextPosition position) = 0;
};

void SetTextPresentation(TextPresentation* presentation) noexcept;
}
