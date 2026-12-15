#pragma once

#include "features/mods/v1/manifest.h"
#include "features/mods/v1/records.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace modding::v1
{

inline constexpr std::string_view kInternalsCapability = "internals";
inline constexpr int kApiVersion = 1;

struct Limits
{
    std::size_t heap_bytes = 16UZ * 1024 * 1024;
    std::uint32_t interrupts = 10000;
};

struct Grants
{
    std::span<const std::string_view> capabilities{};
    bool internals_consent = false;
    std::span<const std::string_view> internals{};
};

enum class HookKind : std::uint8_t
{
    Value,
    Event,
    Fix,
    Feature,
    Func,
    Table,
};

struct HookSpec
{
    std::string_view api{};
    HookKind kind = HookKind::Value;
    bool cancel = false;
    std::size_t row_size = 0;
    std::uint32_t row_count = 0;
};

struct VictoryFacts
{
    int fallen = 0;
    int wounded = 0;
    int turns = 0;
    int battle_count = 0;
    int enemy_count = 0;
    int party_count = 0;
};

using SettingValue = std::variant<bool, std::int64_t, std::string>;
using SettingEntry = std::pair<std::string_view, SettingValue>;

struct DrawCommand
{
    int x;
    int y;
    int width;
    int height;
    std::uint32_t color;
    std::string text;
};

enum class LogSeverity : std::uint8_t
{
    Error,
    Warn,
    Info,
    Debug,
    Trace,
};

struct RegisteredHookSummary
{
    std::vector<std::string_view> filters;
    std::vector<std::string_view> events;
    std::vector<std::string_view> func_pre;
    std::vector<std::string_view> func_replace;
    std::vector<std::string_view> func_post;
    std::vector<int> script_opcodes;
};

class IModActions
{
public:
    virtual ~IModActions() = default;
    [[nodiscard]] virtual bool LevelLocked(int character) const = 0;
    virtual void SetLevelLocked(int character, bool locked) = 0;
    virtual void RestoreParty(int hp_percent, int ap_percent) = 0;
    virtual void GrantItem(int category, int item, int count) = 0;
    virtual void Message(std::string_view text) = 0;
    virtual void Cue(std::string_view id) = 0;
    virtual void SetFlag(int flag, bool value) = 0;
    [[nodiscard]] virtual VictoryFacts Victory() const = 0;

    virtual void Draw(const DrawCommand&) {}

    virtual void Rumble(float /*low*/, float /*high*/, std::uint32_t /*ms*/) {}

    virtual void PlaySe(int /*id*/) {}

    virtual void Toast(std::string_view text, std::string_view /*style*/) { Message(text); }

    [[nodiscard]] virtual bool AssistsLocked() const { return false; }

    virtual void Log(LogSeverity severity, std::string_view message) = 0;
};

struct RowOverride
{
    std::uint16_t index = 0;
    std::vector<std::uint8_t> bytes;
};

struct FuncCallResult
{
    bool handled = false;
    std::int32_t value = 0;
};

using OriginalFunc = std::function<std::int32_t(std::span<const std::int64_t>)>;

struct MenuBindings
{
    std::function<std::span<const Setting>()> rows;
    std::function<int(std::size_t)> get;
    std::function<void(std::size_t, int)> set;
    std::function<bool(std::string_view)> append;
};

struct VmConfig
{
    Limits limits{};
    Grants grants{};
    std::span<const HookSpec> specs{};
    IModActions* actions = nullptr;
    std::uint64_t rng_seed = 1U;
    std::span<const SettingEntry> settings{};
    const ModRecords* records = nullptr;
    const std::map<std::string, std::string>* scripts = nullptr;
    std::string_view storage{};
    std::string_view id{};
    MenuBindings menu{};
    std::function<std::string_view(std::string_view)> lookup{};
    bool (*valid_text)(std::string_view, std::string_view) = nullptr;
};

class Vm final
{
public:
    static constexpr int kMaxFailures = 3;

    [[nodiscard]] static std::expected<std::unique_ptr<Vm>, std::string>
    Create(const VmConfig& config);
    ~Vm();

    Vm(const Vm&) = delete;
    Vm& operator=(const Vm&) = delete;

    std::expected<void, std::string> Load(std::string_view chunk, std::string_view source);
    std::expected<void, std::string> LoadPack(const std::string& id, std::string_view data,
                                              std::string_view control);
    std::expected<void, std::string> LoadData(std::string_view chunk, std::string_view source);

    std::expected<std::int64_t, std::string> Filter(std::string_view api, std::int64_t value,
                                                    std::span<const std::int64_t> args,
                                                    std::int64_t min, std::int64_t max);
    std::expected<std::int64_t, std::string> Filter(std::string_view function, std::int64_t value,
                                                    std::int64_t min, std::int64_t max);

    std::expected<bool, std::string> Notify(std::string_view api,
                                            std::span<const std::int64_t> args, bool allow_cancel);

    std::expected<FuncCallResult, std::string> CallFuncPre(std::string_view api,
                                                           std::span<const std::int64_t> args);
    std::expected<FuncCallResult, std::string> CallFuncReplace(std::string_view api,
                                                               std::span<const std::int64_t> args,
                                                               const OriginalFunc& original);
    std::expected<std::int32_t, std::string> CallFuncPost(std::string_view api, std::int32_t result,
                                                          std::span<const std::int64_t> args);

    [[nodiscard]] bool HasFilter(std::string_view api) const;
    [[nodiscard]] bool HasEvent(std::string_view api) const;
    [[nodiscard]] bool HasFuncPre(std::string_view api) const;
    [[nodiscard]] bool HasFuncReplace(std::string_view api) const;
    [[nodiscard]] bool HasFuncPost(std::string_view api) const;
    [[nodiscard]] RegisteredHookSummary RegisteredHooks() const;
    [[nodiscard]] std::optional<bool> Toggle(std::string_view api) const;
    [[nodiscard]] std::optional<std::int64_t> Cap(std::string_view name) const;
    std::expected<bool, std::string> CallScriptOpcode(int op, std::uint32_t ctx_addr);
    [[nodiscard]] std::span<const RowOverride> DataOverrides(std::string_view table_api) const;

    [[nodiscard]] std::uint64_t RngState() const;
    void SetRngState(std::uint64_t state);
    [[nodiscard]] std::string SerializeStorage() const;
    bool RestoreStorage(std::string_view encoded);

    using CustomEventCallback = std::function<void(std::string_view, std::string_view)>;
    void SetCustomEventCallback(CustomEventCallback callback);
    void DeliverCustom(std::string_view event, std::string_view payload);

    using Catalog = std::map<std::string, std::string, std::less<>>;
    [[nodiscard]] const Catalog& Translations() const;
    [[nodiscard]] bool Disabled() const;
    [[nodiscard]] int Failures() const;

private:
    struct Impl;
    explicit Vm(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

}
