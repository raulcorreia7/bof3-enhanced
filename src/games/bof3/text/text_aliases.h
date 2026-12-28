#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace bof3
{

/// Extracts the lowercase archive stem from a canonical disc text table ID
/// (e.g. "slus-00422.bin.etc.game.emi.0.items" yields "game").
[[nodiscard]] std::string ArchiveStemFromTableID(std::string_view table_id);

/// Returns semantic alias prefixes for a canonical disc text table ID.
/// For example, "slus-00422.bin.etc.game.emi.0.items" yields {"game.item"}.
/// Dialogue and archive-scoped tables include the lowercase archive stem
/// (e.g. "game.dialogue.area001", "game.enemy.enc01").
[[nodiscard]] std::vector<std::string> SemanticTableAliases(std::string_view table_id);

/// Returns semantic key prefixes (ending in '.') that may reference tables
/// stored inside the given disc archive path (e.g. "BIN/ETC/GAME.EMI").
[[nodiscard]] std::vector<std::string> ArchiveSemanticPrefixes(std::string_view archive_path);

} // namespace bof3
