#pragma once

#include "ui/toolkit/ui_node.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ui
{

struct UIDocument
{
    int schema = 1;
    std::string id;
    std::string title;
    UINode root;
};

struct UIDocumentResult
{
    std::optional<UIDocument> document;
    std::string error;

    [[nodiscard]] bool Ok() const noexcept { return document.has_value(); }
};

[[nodiscard]] UIDocumentResult LoadUIDocumentTOML(std::string_view toml_text);
[[nodiscard]] UIDocumentResult LoadUIDocumentFile(const std::filesystem::path& path);

} // namespace ui
