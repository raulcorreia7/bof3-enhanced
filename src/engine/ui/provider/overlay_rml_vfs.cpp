#include "engine/ui/provider/game_ui_texture_bridge.h"
#include "engine/ui/provider/overlay_rml_internal.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#if defined(UI_HAS_RMLUI)

namespace ui::detail
{

void RmlFileBackend::SetVirtualThemeTokensRcss(std::string rcss)
{
    m_theme_tokens_rcss = std::move(rcss);
}

void RmlFileBackend::Reset()
{
    m_loader = {};
    m_theme_tokens_rcss.clear();
    m_open_files.clear();
    m_next_handle = 1U;
}

Rml::FileHandle RmlFileBackend::Open(const Rml::String& path)
{
    std::string data;
    const std::string normalized = NormalizePath(path);
    const bool loaded =
        (m_loader.read != nullptr && m_loader.read(m_loader.ctx, normalized, data)) ||
        ReadVirtualFile(normalized, data);
    if (!loaded)
    {
        return 0;
    }
    const auto handle = static_cast<Rml::FileHandle>(m_next_handle++);
    m_open_files.emplace(handle, OpenFile{std::move(data), 0U});
    return handle;
}

void RmlFileBackend::Close(Rml::FileHandle file)
{
    m_open_files.erase(file);
}

std::size_t RmlFileBackend::Read(void* buffer, std::size_t size, Rml::FileHandle file)
{
    const auto it = m_open_files.find(file);
    if (it == m_open_files.end() || buffer == nullptr || size == 0U)
    {
        return 0U;
    }
    OpenFile& f = it->second;
    if (f.cursor >= f.bytes.size())
    {
        return 0U;
    }
    const std::size_t count = std::min(f.bytes.size() - f.cursor, size);
    std::memcpy(buffer, f.bytes.data() + f.cursor, count);
    f.cursor += count;
    return count;
}

bool RmlFileBackend::Seek(Rml::FileHandle file, long offset, int origin)
{
    const auto it = m_open_files.find(file);
    if (it == m_open_files.end())
    {
        return false;
    }
    const auto len = static_cast<long>(it->second.bytes.size());
    long target = 0;
    if (origin == SEEK_SET)
    {
        target = offset;
    }
    else if (origin == SEEK_CUR)
    {
        target = static_cast<long>(it->second.cursor) + offset;
    }
    else if (origin == SEEK_END)
    {
        target = len + offset;
    }
    else
    {
        return false;
    }
    if (target < 0 || target > len)
    {
        return false;
    }
    it->second.cursor = static_cast<std::size_t>(target);
    return true;
}

std::size_t RmlFileBackend::Tell(Rml::FileHandle file)
{
    const auto it = m_open_files.find(file);
    return it != m_open_files.end() ? it->second.cursor : 0U;
}

std::size_t RmlFileBackend::Length(Rml::FileHandle file)
{
    const auto it = m_open_files.find(file);
    return it != m_open_files.end() ? it->second.bytes.size() : 0U;
}

std::string RmlFileBackend::NormalizePath(std::string_view raw)
{
    std::vector<std::string_view> parts;
    std::size_t start = 0U;
    while (start < raw.size())
    {
        std::size_t end = start;
        while (end < raw.size() && raw[end] != '/' && raw[end] != '\\')
        {
            ++end;
        }
        const std::string_view segment = raw.substr(start, end - start);
        start = end + 1U;
        if (segment.empty() || segment == ".")
        {
            continue;
        }
        if (segment == "..")
        {
            if (!parts.empty())
            {
                parts.pop_back();
            }
            continue;
        }
        parts.push_back(segment);
    }
    std::string out;
    for (std::size_t i = 0U; i < parts.size(); ++i)
    {
        if (i > 0U)
        {
            out.push_back('/');
        }
        out.append(parts[i]);
    }
    return out;
}

bool RmlFileBackend::ReadVirtualFile(std::string_view normalized, std::string& out_bytes) const
{
    if (normalized == kThemeTokensRcssPath)
    {
        out_bytes = m_theme_tokens_rcss;
        return !out_bytes.empty();
    }
    if (normalized == kConfirmModalRcssPath)
    {
        out_bytes.assign(BuiltinConfirmModalRcss());
        return !out_bytes.empty();
    }
    if (normalized == kConfirmModalRmlPath)
    {
        out_bytes.assign(BuiltinConfirmModalRml());
        return !out_bytes.empty();
    }
    if (normalized == kNativeThemesRcssPath)
    {
        out_bytes.assign(BuiltinNativeThemesRcss());
        return !out_bytes.empty();
    }
    return false;
}

} // namespace ui::detail

#endif
