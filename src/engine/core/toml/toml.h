#pragma once

// Lightweight TOML formatting helpers with zero third-party header dependencies.

#include <span>
#include <string>
#include <string_view>

namespace core::toml
{

void AppendString(std::string& out, std::string_view text);
void AppendLiteralOrBasicString(std::string& out, std::string_view text);
void AppendKey(std::string& out, std::string_view key);
void AppendFloat(std::string& out, double value);
[[nodiscard]] std::string FormatStringList(std::span<const std::string> items);

} // namespace core::toml
