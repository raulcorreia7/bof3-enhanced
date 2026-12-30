#pragma once

#include <string>
#include <string_view>

namespace core::i18n
{

// Compact zero-ICU UAX #15 NFC normalization (ASCII fast-path, canonical combining class
// reordering, Latin/Greek/Cyrillic/common diacritic composition, and algorithmic Hangul Jamo
// L+V(+T) composition).
[[nodiscard]] std::string NormalizeNfc(std::string_view text);

} // namespace core::i18n
