#include "engine/core/i18n/nfc.h"

#include "engine/core/text/utf8.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace core::i18n
{
namespace
{

constexpr char32_t kHangulSBase = 0xAC00U;
constexpr char32_t kHangulLBase = 0x1100U;
constexpr char32_t kHangulVBase = 0x1161U;
constexpr char32_t kHangulTBase = 0x11A7U;
constexpr char32_t kHangulLCount = 19U;
constexpr char32_t kHangulVCount = 21U;
constexpr char32_t kHangulTCount = 28U;
constexpr char32_t kHangulNCount = kHangulVCount * kHangulTCount; // 588
constexpr char32_t kHangulSCount = kHangulLCount * kHangulNCount; // 11172

struct CompositionEntry
{
    std::uint16_t starter;
    std::uint16_t combining;
    std::uint16_t composed;
};

// Sorted by (starter, combining) for binary search.
// Covers Latin-1 Supplement, Latin Extended-A, Romanian comma-below, Vietnamese core vowels,
// Greek/Coptic tonos+dialytika, and Cyrillic precomposed letters.
constexpr auto kCompositionTable = std::to_array<CompositionEntry>({
    // ASCII starters 'A'..'z'
    {0x0041U, 0x0300U, 0x00C0U}, // À
    {0x0041U, 0x0301U, 0x00C1U}, // Á
    {0x0041U, 0x0302U, 0x00C2U}, // Â
    {0x0041U, 0x0303U, 0x00C3U}, // Ã
    {0x0041U, 0x0304U, 0x0100U}, // Ā
    {0x0041U, 0x0306U, 0x0102U}, // Ă
    {0x0041U, 0x0308U, 0x00C4U}, // Ä
    {0x0041U, 0x0309U, 0x1EA2U}, // Ả
    {0x0041U, 0x030AU, 0x00C5U}, // Å
    {0x0041U, 0x0323U, 0x1EA0U}, // Ạ
    {0x0041U, 0x0328U, 0x0104U}, // Ą
    {0x0043U, 0x0301U, 0x0106U}, // Ć
    {0x0043U, 0x0302U, 0x0108U}, // Ĉ
    {0x0043U, 0x0307U, 0x010AU}, // Ċ
    {0x0043U, 0x030CU, 0x010CU}, // Č
    {0x0043U, 0x0327U, 0x00C7U}, // Ç
    {0x0044U, 0x030CU, 0x010EU}, // Ď
    {0x0045U, 0x0300U, 0x00C8U}, // È
    {0x0045U, 0x0301U, 0x00C9U}, // É
    {0x0045U, 0x0302U, 0x00CAU}, // Ê
    {0x0045U, 0x0303U, 0x1EBCU}, // Ẽ
    {0x0045U, 0x0304U, 0x0112U}, // Ē
    {0x0045U, 0x0306U, 0x0114U}, // Ĕ
    {0x0045U, 0x0307U, 0x0116U}, // Ė
    {0x0045U, 0x0308U, 0x00CBU}, // Ë
    {0x0045U, 0x0309U, 0x1EBAU}, // Ẻ
    {0x0045U, 0x030CU, 0x011AU}, // Ě
    {0x0045U, 0x0323U, 0x1EB8U}, // Ẹ
    {0x0045U, 0x0328U, 0x0118U}, // Ę
    {0x0047U, 0x0302U, 0x011CU}, // Ĝ
    {0x0047U, 0x0306U, 0x011EU}, // Ğ
    {0x0047U, 0x0307U, 0x0120U}, // Ġ
    {0x0047U, 0x0327U, 0x0122U}, // Ģ
    {0x0048U, 0x0302U, 0x0124U}, // Ĥ
    {0x0049U, 0x0300U, 0x00CCU}, // Ì
    {0x0049U, 0x0301U, 0x00CDU}, // Í
    {0x0049U, 0x0302U, 0x00CEU}, // Î
    {0x0049U, 0x0303U, 0x0128U}, // Ĩ
    {0x0049U, 0x0304U, 0x012AU}, // Ī
    {0x0049U, 0x0306U, 0x012CU}, // Ĭ
    {0x0049U, 0x0307U, 0x0130U}, // İ
    {0x0049U, 0x0308U, 0x00CFU}, // Ï
    {0x0049U, 0x0309U, 0x1EC8U}, // Ỉ
    {0x0049U, 0x0323U, 0x1ECAU}, // Ị
    {0x0049U, 0x0328U, 0x012EU}, // Į
    {0x004AU, 0x0302U, 0x0134U}, // Ĵ
    {0x004BU, 0x0327U, 0x0136U}, // Ķ
    {0x004CU, 0x0301U, 0x0139U}, // Ĺ
    {0x004CU, 0x030CU, 0x013DU}, // Ľ
    {0x004CU, 0x0327U, 0x013BU}, // Ļ
    {0x004EU, 0x0301U, 0x0143U}, // Ń
    {0x004EU, 0x0303U, 0x00D1U}, // Ñ
    {0x004EU, 0x030CU, 0x0147U}, // Ň
    {0x004EU, 0x0327U, 0x0145U}, // Ņ
    {0x004FU, 0x0300U, 0x00D2U}, // Ò
    {0x004FU, 0x0301U, 0x00D3U}, // Ó
    {0x004FU, 0x0302U, 0x00D4U}, // Ô
    {0x004FU, 0x0303U, 0x00D5U}, // Õ
    {0x004FU, 0x0304U, 0x014CU}, // Ō
    {0x004FU, 0x0306U, 0x014EU}, // Ŏ
    {0x004FU, 0x0308U, 0x00D6U}, // Ö
    {0x004FU, 0x0309U, 0x1ECEU}, // Ỏ
    {0x004FU, 0x030BU, 0x0150U}, // Ő
    {0x004FU, 0x031BU, 0x01A0U}, // Ơ
    {0x004FU, 0x0323U, 0x1ECCU}, // Ọ
    {0x0052U, 0x0301U, 0x0154U}, // Ŕ
    {0x0052U, 0x030CU, 0x0158U}, // Ř
    {0x0052U, 0x0327U, 0x0156U}, // Ŗ
    {0x0053U, 0x0301U, 0x015AU}, // Ś
    {0x0053U, 0x0302U, 0x015CU}, // Ŝ
    {0x0053U, 0x030CU, 0x0160U}, // Š
    {0x0053U, 0x0326U, 0x0218U}, // Ș
    {0x0053U, 0x0327U, 0x015EU}, // Ş
    {0x0054U, 0x030CU, 0x0164U}, // Ť
    {0x0054U, 0x0326U, 0x021AU}, // Ț
    {0x0054U, 0x0327U, 0x0162U}, // Ţ
    {0x0055U, 0x0300U, 0x00D9U}, // Ù
    {0x0055U, 0x0301U, 0x00DAU}, // Ú
    {0x0055U, 0x0302U, 0x00DBU}, // Û
    {0x0055U, 0x0303U, 0x0168U}, // Ũ
    {0x0055U, 0x0304U, 0x016AU}, // Ū
    {0x0055U, 0x0306U, 0x016CU}, // Ŭ
    {0x0055U, 0x0308U, 0x00DCU}, // Ü
    {0x0055U, 0x0309U, 0x1EE6U}, // Ủ
    {0x0055U, 0x030AU, 0x016EU}, // Ů
    {0x0055U, 0x030BU, 0x0170U}, // Ű
    {0x0055U, 0x031BU, 0x01AFU}, // Ư
    {0x0055U, 0x0323U, 0x1EE4U}, // Ụ
    {0x0055U, 0x0328U, 0x0172U}, // Ų
    {0x0057U, 0x0302U, 0x0174U}, // Ŵ
    {0x0059U, 0x0300U, 0x1EF2U}, // Ỳ
    {0x0059U, 0x0301U, 0x00DDU}, // Ý
    {0x0059U, 0x0302U, 0x0176U}, // Ŷ
    {0x0059U, 0x0303U, 0x1EF8U}, // Ỹ
    {0x0059U, 0x0308U, 0x0178U}, // Ÿ
    {0x0059U, 0x0309U, 0x1EF6U}, // Ỷ
    {0x0059U, 0x0323U, 0x1EF4U}, // Ỵ
    {0x005AU, 0x0301U, 0x0179U}, // Ź
    {0x005AU, 0x0307U, 0x017BU}, // Ż
    {0x005AU, 0x030CU, 0x017DU}, // Ž
    {0x0061U, 0x0300U, 0x00E0U}, // à
    {0x0061U, 0x0301U, 0x00E1U}, // á
    {0x0061U, 0x0302U, 0x00E2U}, // â
    {0x0061U, 0x0303U, 0x00E3U}, // ã
    {0x0061U, 0x0304U, 0x0101U}, // ā
    {0x0061U, 0x0306U, 0x0103U}, // ă
    {0x0061U, 0x0308U, 0x00E4U}, // ä
    {0x0061U, 0x0309U, 0x1EA3U}, // ả
    {0x0061U, 0x030AU, 0x00E5U}, // å
    {0x0061U, 0x0323U, 0x1EA1U}, // ạ
    {0x0061U, 0x0328U, 0x0105U}, // ą
    {0x0063U, 0x0301U, 0x0107U}, // ć
    {0x0063U, 0x0302U, 0x0109U}, // ĉ
    {0x0063U, 0x0307U, 0x010BU}, // ċ
    {0x0063U, 0x030CU, 0x010DU}, // č
    {0x0063U, 0x0327U, 0x00E7U}, // ç
    {0x0064U, 0x030CU, 0x010FU}, // ď
    {0x0065U, 0x0300U, 0x00E8U}, // è
    {0x0065U, 0x0301U, 0x00E9U}, // é
    {0x0065U, 0x0302U, 0x00EAU}, // ê
    {0x0065U, 0x0303U, 0x1EBDU}, // ẽ
    {0x0065U, 0x0304U, 0x0113U}, // ē
    {0x0065U, 0x0306U, 0x0115U}, // ĕ
    {0x0065U, 0x0307U, 0x0117U}, // ė
    {0x0065U, 0x0308U, 0x00EBU}, // ë
    {0x0065U, 0x0309U, 0x1EBBU}, // ẻ
    {0x0065U, 0x030CU, 0x011BU}, // ě
    {0x0065U, 0x0323U, 0x1EB9U}, // ẹ
    {0x0065U, 0x0328U, 0x0119U}, // ę
    {0x0067U, 0x0302U, 0x011DU}, // ĝ
    {0x0067U, 0x0306U, 0x011FU}, // ğ
    {0x0067U, 0x0307U, 0x0121U}, // ġ
    {0x0067U, 0x0327U, 0x0123U}, // ģ
    {0x0068U, 0x0302U, 0x0125U}, // ĥ
    {0x0069U, 0x0300U, 0x00ECU}, // ì
    {0x0069U, 0x0301U, 0x00EDU}, // í
    {0x0069U, 0x0302U, 0x00EEU}, // î
    {0x0069U, 0x0303U, 0x0129U}, // ĩ
    {0x0069U, 0x0304U, 0x012BU}, // ī
    {0x0069U, 0x0306U, 0x012DU}, // ĭ
    {0x0069U, 0x0308U, 0x00EFU}, // ï
    {0x0069U, 0x0309U, 0x1EC9U}, // ỉ
    {0x0069U, 0x0323U, 0x1ECBU}, // ị
    {0x0069U, 0x0328U, 0x012FU}, // į
    {0x006AU, 0x0302U, 0x0135U}, // ĵ
    {0x006BU, 0x0327U, 0x0137U}, // ķ
    {0x006CU, 0x0301U, 0x013AU}, // ĺ
    {0x006CU, 0x030CU, 0x013EU}, // ľ
    {0x006CU, 0x0327U, 0x013CU}, // ļ
    {0x006EU, 0x0301U, 0x0144U}, // ń
    {0x006EU, 0x0303U, 0x00F1U}, // ñ
    {0x006EU, 0x030CU, 0x0148U}, // ň
    {0x006EU, 0x0327U, 0x0146U}, // ņ
    {0x006FU, 0x0300U, 0x00F2U}, // ò
    {0x006FU, 0x0301U, 0x00F3U}, // ó
    {0x006FU, 0x0302U, 0x00F4U}, // ô
    {0x006FU, 0x0303U, 0x00F5U}, // õ
    {0x006FU, 0x0304U, 0x014DU}, // ō
    {0x006FU, 0x0306U, 0x014FU}, // ŏ
    {0x006FU, 0x0308U, 0x00F6U}, // ö
    {0x006FU, 0x0309U, 0x1ECFU}, // ỏ
    {0x006FU, 0x030BU, 0x0151U}, // ő
    {0x006FU, 0x031BU, 0x01A1U}, // ơ
    {0x006FU, 0x0323U, 0x1ECDU}, // ọ
    {0x0072U, 0x0301U, 0x0155U}, // ŕ
    {0x0072U, 0x030CU, 0x0159U}, // ř
    {0x0072U, 0x0327U, 0x0157U}, // ŗ
    {0x0073U, 0x0301U, 0x015BU}, // ś
    {0x0073U, 0x0302U, 0x015DU}, // ŝ
    {0x0073U, 0x030CU, 0x0161U}, // š
    {0x0073U, 0x0326U, 0x0219U}, // ș
    {0x0073U, 0x0327U, 0x015FU}, // ş
    {0x0074U, 0x030CU, 0x0165U}, // ť
    {0x0074U, 0x0326U, 0x021BU}, // ț
    {0x0074U, 0x0327U, 0x0163U}, // ţ
    {0x0075U, 0x0300U, 0x00F9U}, // ù
    {0x0075U, 0x0301U, 0x00FAU}, // ú
    {0x0075U, 0x0302U, 0x00FBU}, // û
    {0x0075U, 0x0303U, 0x0169U}, // ũ
    {0x0075U, 0x0304U, 0x016BU}, // ū
    {0x0075U, 0x0306U, 0x016DU}, // ŭ
    {0x0075U, 0x0308U, 0x00FCU}, // ü
    {0x0075U, 0x0309U, 0x1EE7U}, // ủ
    {0x0075U, 0x030AU, 0x016FU}, // ů
    {0x0075U, 0x030BU, 0x0171U}, // ű
    {0x0075U, 0x031BU, 0x01B0U}, // ư
    {0x0075U, 0x0323U, 0x1EE5U}, // ụ
    {0x0075U, 0x0328U, 0x0173U}, // ų
    {0x0077U, 0x0302U, 0x0175U}, // ŵ
    {0x0079U, 0x0300U, 0x1EF3U}, // ỳ
    {0x0079U, 0x0301U, 0x00FDU}, // ý
    {0x0079U, 0x0302U, 0x0177U}, // ŷ
    {0x0079U, 0x0303U, 0x1EF9U}, // ỹ
    {0x0079U, 0x0308U, 0x00FFU}, // ÿ
    {0x0079U, 0x0309U, 0x1EF7U}, // ỷ
    {0x0079U, 0x0323U, 0x1EF5U}, // ỵ
    {0x007AU, 0x0301U, 0x017AU}, // ź
    {0x007AU, 0x0307U, 0x017CU}, // ż
    {0x007AU, 0x030CU, 0x017EU}, // ž
    // Stacked Vietnamese precomposed starters (Â/Ê/Ô/Ă/Ơ/Ư + tone marks)
    {0x00C2U, 0x0300U, 0x1EA6U},
    {0x00C2U, 0x0301U, 0x1EA4U},
    {0x00C2U, 0x0303U, 0x1EAAU},
    {0x00C2U, 0x0309U, 0x1EA8U},
    {0x00C2U, 0x0323U, 0x1EACU},
    {0x00CAU, 0x0300U, 0x1EC0U},
    {0x00CAU, 0x0301U, 0x1EBEU},
    {0x00CAU, 0x0303U, 0x1EC4U},
    {0x00CAU, 0x0309U, 0x1EC2U},
    {0x00CAU, 0x0323U, 0x1EC6U},
    {0x00D4U, 0x0300U, 0x1ED2U},
    {0x00D4U, 0x0301U, 0x1ED0U},
    {0x00D4U, 0x0303U, 0x1ED6U},
    {0x00D4U, 0x0309U, 0x1ED4U},
    {0x00D4U, 0x0323U, 0x1ED8U},
    {0x00E2U, 0x0300U, 0x1EA7U},
    {0x00E2U, 0x0301U, 0x1EA5U},
    {0x00E2U, 0x0303U, 0x1EABU},
    {0x00E2U, 0x0309U, 0x1EA9U},
    {0x00E2U, 0x0323U, 0x1EADU},
    {0x00EAU, 0x0300U, 0x1EC1U},
    {0x00EAU, 0x0301U, 0x1EBFU},
    {0x00EAU, 0x0303U, 0x1EC5U},
    {0x00EAU, 0x0309U, 0x1EC3U},
    {0x00EAU, 0x0323U, 0x1EC7U},
    {0x00F4U, 0x0300U, 0x1ED3U},
    {0x00F4U, 0x0301U, 0x1ED1U},
    {0x00F4U, 0x0303U, 0x1ED7U},
    {0x00F4U, 0x0309U, 0x1ED5U},
    {0x00F4U, 0x0323U, 0x1ED9U},
    {0x0102U, 0x0300U, 0x1EB0U},
    {0x0102U, 0x0301U, 0x1EAEU},
    {0x0102U, 0x0303U, 0x1EB4U},
    {0x0102U, 0x0309U, 0x1EB2U},
    {0x0102U, 0x0323U, 0x1EB6U},
    {0x0103U, 0x0300U, 0x1EB1U},
    {0x0103U, 0x0301U, 0x1EAFU},
    {0x0103U, 0x0303U, 0x1EB5U},
    {0x0103U, 0x0309U, 0x1EB3U},
    {0x0103U, 0x0323U, 0x1EB7U},
    {0x01A0U, 0x0300U, 0x1EDCU},
    {0x01A0U, 0x0301U, 0x1EDAU},
    {0x01A0U, 0x0303U, 0x1EE0U},
    {0x01A0U, 0x0309U, 0x1EDEU},
    {0x01A0U, 0x0323U, 0x1EE2U},
    {0x01A1U, 0x0300U, 0x1EDDU},
    {0x01A1U, 0x0301U, 0x1EDBU},
    {0x01A1U, 0x0303U, 0x1EE1U},
    {0x01A1U, 0x0309U, 0x1EDFU},
    {0x01A1U, 0x0323U, 0x1EE3U},
    {0x01AFU, 0x0300U, 0x1EEAU},
    {0x01AFU, 0x0301U, 0x1EE8U},
    {0x01AFU, 0x0303U, 0x1EEEU},
    {0x01AFU, 0x0309U, 0x1EECU},
    {0x01AFU, 0x0323U, 0x1EF0U},
    {0x01B0U, 0x0300U, 0x1EEBU},
    {0x01B0U, 0x0301U, 0x1EE9U},
    {0x01B0U, 0x0303U, 0x1EEFU},
    {0x01B0U, 0x0309U, 0x1EEDU},
    {0x01B0U, 0x0323U, 0x1EF1U},
    // Greek & Coptic
    {0x0391U, 0x0301U, 0x0386U}, // Ά
    {0x0395U, 0x0301U, 0x0388U}, // Έ
    {0x0397U, 0x0301U, 0x0389U}, // Ή
    {0x0399U, 0x0301U, 0x038AU}, // Ί
    {0x0399U, 0x0308U, 0x03AAU}, // Ϊ
    {0x039FU, 0x0301U, 0x038CU}, // Ό
    {0x03A5U, 0x0301U, 0x038EU}, // Ύ
    {0x03A5U, 0x0308U, 0x03ABU}, // Ϋ
    {0x03A9U, 0x0301U, 0x038FU}, // Ώ
    {0x03B1U, 0x0301U, 0x03ACU}, // ά
    {0x03B5U, 0x0301U, 0x03ADU}, // έ
    {0x03B7U, 0x0301U, 0x03AEU}, // ή
    {0x03B9U, 0x0301U, 0x03AFU}, // ί
    {0x03B9U, 0x0308U, 0x03CAU}, // ϊ
    {0x03BFU, 0x0301U, 0x03CCU}, // ό
    {0x03C5U, 0x0301U, 0x03CDU}, // ύ
    {0x03C5U, 0x0308U, 0x03CBU}, // ϋ
    {0x03C9U, 0x0301U, 0x03CEU}, // ώ
    {0x03CAU, 0x0301U, 0x0390U}, // ΐ
    {0x03CBU, 0x0301U, 0x03B0U}, // ΰ
    // Cyrillic
    {0x0406U, 0x0308U, 0x0407U}, // Ї
    {0x0413U, 0x0301U, 0x0403U}, // Ѓ
    {0x0415U, 0x0300U, 0x0400U}, // Ѐ
    {0x0415U, 0x0308U, 0x0401U}, // Ё
    {0x0418U, 0x0300U, 0x040DU}, // Ѝ
    {0x0418U, 0x0306U, 0x0419U}, // Й
    {0x041AU, 0x0301U, 0x040CU}, // Ќ
    {0x0423U, 0x0306U, 0x040EU}, // Ў
    {0x0433U, 0x0301U, 0x0453U}, // ѓ
    {0x0435U, 0x0300U, 0x0450U}, // ѐ
    {0x0435U, 0x0308U, 0x0451U}, // ё
    {0x0438U, 0x0300U, 0x045DU}, // ѝ
    {0x0438U, 0x0306U, 0x0439U}, // й
    {0x043AU, 0x0301U, 0x045CU}, // ќ
    {0x0443U, 0x0306U, 0x045EU}, // ў
    {0x0456U, 0x0308U, 0x0457U}, // ї
});

[[nodiscard]] constexpr std::uint8_t CanonicalCombiningClass(char32_t cp) noexcept
{
    if (cp < 0x0300U)
    {
        return 0U;
    }
    if (cp <= 0x036FU)
    {
        if (cp <= 0x0314U)
        {
            return 230U;
        }
        if (cp == 0x0315U || cp == 0x031AU || cp == 0x0358U)
        {
            return 232U;
        }
        if (cp == 0x031BU)
        {
            return 216U;
        }
        if (cp == 0x0321U || cp == 0x0322U || cp == 0x0327U || cp == 0x0328U)
        {
            return 202U;
        }
        if (cp >= 0x0334U && cp <= 0x0338U)
        {
            return 1U;
        }
        if (cp == 0x0345U)
        {
            return 240U;
        }
        if (cp == 0x035CU || cp == 0x035FU || cp == 0x0362U)
        {
            return 233U;
        }
        if (cp == 0x035DU || cp == 0x035EU || cp == 0x0360U || cp == 0x0361U)
        {
            return 234U;
        }
        if ((cp >= 0x0316U && cp <= 0x0320U) || (cp >= 0x0323U && cp <= 0x0326U) ||
            (cp >= 0x0329U && cp <= 0x0333U) || (cp >= 0x0339U && cp <= 0x033CU) ||
            (cp >= 0x0347U && cp <= 0x0349U) || cp == 0x034DU || cp == 0x034EU ||
            (cp >= 0x0353U && cp <= 0x0356U) || cp == 0x0359U || cp == 0x035AU)
        {
            return 220U;
        }
        return 230U;
    }
    if (cp >= 0x0483U && cp <= 0x0487U)
    {
        return 230U;
    }
    if (cp == 0x3099U || cp == 0x309AU)
    {
        return 8U;
    }
    return 0U;
}

[[nodiscard]] char32_t ComposePair(char32_t starter, char32_t combining) noexcept
{
    // Algorithmic Hangul Jamo L + V -> LV
    if (starter >= kHangulLBase && starter < kHangulLBase + kHangulLCount &&
        combining >= kHangulVBase && combining < kHangulVBase + kHangulVCount)
    {
        const char32_t l_idx = starter - kHangulLBase;
        const char32_t v_idx = combining - kHangulVBase;
        return kHangulSBase + (l_idx * kHangulNCount) + (v_idx * kHangulTCount);
    }
    // Algorithmic Hangul LV + T -> LVT
    if (starter >= kHangulSBase && starter < kHangulSBase + kHangulSCount &&
        ((starter - kHangulSBase) % kHangulTCount) == 0U && combining > kHangulTBase &&
        combining < kHangulTBase + kHangulTCount)
    {
        return starter + (combining - kHangulTBase);
    }
    if (starter > 0xFFFFU || combining > 0xFFFFU)
    {
        return 0U;
    }
    const std::uint32_t target =
        (static_cast<std::uint32_t>(starter) << 16U) | static_cast<std::uint32_t>(combining);
    const auto it = std::ranges::lower_bound(
        kCompositionTable, target, {},
        [](const CompositionEntry& e) noexcept
        { return (static_cast<std::uint32_t>(e.starter) << 16U) | e.combining; });
    if (it != kCompositionTable.end() && it->starter == starter && it->combining == combining)
    {
        return it->composed;
    }
    return 0U;
}

void DecomposeCanonical(char32_t cp, std::vector<char32_t>& out)
{
    if (cp >= kHangulSBase && cp < kHangulSBase + kHangulSCount)
    {
        const char32_t s_idx = cp - kHangulSBase;
        out.push_back(kHangulLBase + (s_idx / kHangulNCount));
        out.push_back(kHangulVBase + ((s_idx % kHangulNCount) / kHangulTCount));
        if (const char32_t t_idx = s_idx % kHangulTCount; t_idx != 0U)
        {
            out.push_back(kHangulTBase + t_idx);
        }
        return;
    }
    if (cp >= 0x00C0U && cp <= 0x1FFFU)
    {
        for (const CompositionEntry& entry : kCompositionTable)
        {
            if (entry.composed == cp)
            {
                DecomposeCanonical(entry.starter, out);
                out.push_back(entry.combining);
                return;
            }
        }
    }
    out.push_back(cp);
}

void CanonicalOrder(std::vector<char32_t>& cps) noexcept
{
    std::size_t i = 0U;
    while (i < cps.size())
    {
        if (CanonicalCombiningClass(cps[i]) == 0U)
        {
            ++i;
            continue;
        }
        std::size_t end = i + 1U;
        while (end < cps.size() && CanonicalCombiningClass(cps[end]) != 0U)
        {
            ++end;
        }
        // Stable insertion sort by ascending canonical combining class.
        for (std::size_t j = i + 1U; j < end; ++j)
        {
            const char32_t key = cps[j];
            const std::uint8_t key_ccc = CanonicalCombiningClass(key);
            std::size_t k = j;
            while (k > i && CanonicalCombiningClass(cps[k - 1U]) > key_ccc)
            {
                cps[k] = cps[k - 1U];
                --k;
            }
            cps[k] = key;
        }
        i = end;
    }
}

void AppendUtf8(std::string& out, char32_t cp)
{
    if (cp <= 0x7FU)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp <= 0x7FFU)
    {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
    else if (cp <= 0xFFFFU)
    {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
    else if (cp <= 0x10FFFFU)
    {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

[[nodiscard]] bool IsPureAscii(std::string_view text) noexcept
{
    return std::ranges::all_of(text,
                               [](char ch) noexcept { return static_cast<unsigned char>(ch) < 0x80U; });
}

[[nodiscard]] bool NeedsNfcWork(const std::vector<char32_t>& cps) noexcept
{
    for (const char32_t cp : cps)
    {
        if (CanonicalCombiningClass(cp) != 0U)
        {
            return true;
        }
        if (cp >= 0x1100U && cp <= 0x11FFU)
        {
            return true;
        }
    }
    return false;
}

} // namespace

std::string NormalizeNfc(std::string_view text)
{
    if (text.empty() || IsPureAscii(text))
    {
        return std::string(text);
    }

    std::vector<char32_t> decoded;
    decoded.reserve(text.size());
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        decoded.push_back(core::string::NextUTF8Codepoint(text, pos));
    }
    if (!NeedsNfcWork(decoded))
    {
        return std::string(text);
    }

    std::vector<char32_t> work;
    work.reserve(decoded.size() + 8U);
    for (const char32_t cp : decoded)
    {
        DecomposeCanonical(cp, work);
    }

    CanonicalOrder(work);

    // UAX #15 Canonical Composition pass.
    std::vector<char32_t> composed;
    composed.reserve(work.size());
    std::size_t starter_idx = std::string::npos;
    std::uint8_t last_ccc = 0U;
    for (const char32_t ch : work)
    {
        const std::uint8_t ch_ccc = CanonicalCombiningClass(ch);
        if (starter_idx != std::string::npos && (last_ccc == 0U || last_ccc < ch_ccc))
        {
            if (const char32_t merged = ComposePair(composed[starter_idx], ch); merged != 0U)
            {
                composed[starter_idx] = merged;
                continue;
            }
        }
        if (ch_ccc == 0U)
        {
            starter_idx = composed.size();
            last_ccc = 0U;
        }
        else
        {
            last_ccc = ch_ccc;
        }
        composed.push_back(ch);
    }

    std::string out;
    out.reserve(text.size());
    for (const char32_t cp : composed)
    {
        AppendUtf8(out, cp);
    }
    return out;
}

} // namespace core::i18n
