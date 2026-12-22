#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace game
{

/// Returns semantic alias prefixes for a canonical disc text table ID.
/// For example, "slus-00422.bin.etc.game.emi.0.items" yields {"game.item"}.
/// Dialogue and archive-scoped tables include the lowercase archive stem
/// (e.g. "game.dialogue.area001", "game.enemy.enc01").
[[nodiscard]] std::vector<std::string> SemanticTableAliases(std::string_view table_id);

/// Returns semantic key prefixes (ending in '.') that may reference tables
/// stored inside the given disc archive path (e.g. "BIN/ETC/GAME.EMI").
[[nodiscard]] std::vector<std::string> ArchiveSemanticPrefixes(std::string_view archive_path);

} // namespace game
