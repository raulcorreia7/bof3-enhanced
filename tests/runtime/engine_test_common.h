#pragma once

#include "engine/settings/options.h"
#include "runtime/images.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#define CHECK(expr) ::runtime::test::Check((expr), #expr, __FILE__, __LINE__)

namespace runtime::test
{

inline constexpr std::uint32_t kFunctionSize = 16;
inline constexpr std::uint32_t kTable = 0x80120000U;
inline constexpr std::uint32_t kCodeSize = 2 * kFunctionSize;
inline constexpr std::uint32_t kFirstWordA = 0x0000000AU;
inline constexpr std::uint32_t kFirstWordB = 0x0000000BU;

extern int g_failures;

void Check(bool ok, const char* what, const char* file, int line);
Options Parse(std::vector<std::string> args);
std::string ReadTestText(const std::filesystem::path& path);
runtime::ProgramImage MakeBossImage(const char* name, std::span<const runtime::ImageFunction> fns,
                                    std::uint32_t addr, std::uint32_t word);

void CheckCommandLine();
void CheckPresentLayout();
void CheckSettingsFile();
void CheckCliOverridesAndConfigPath();
void CheckFeatureBehaviors();
void CheckGameplayPresets();

} // namespace runtime::test
