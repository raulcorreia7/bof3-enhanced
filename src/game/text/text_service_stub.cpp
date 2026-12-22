#include "game/text/text_service.h"

namespace game
{
bool HasText(const machine::TextOutput& /*output*/)
{
    return false;
}

void ConnectText(psx::IDiscSource* /*disc*/, psx::DiscCatalog /*catalog*/,
                 machine::TextOutput* /*output*/)
{
}

void TextTransfer(std::uint32_t /*base*/, std::uint32_t /*size*/, std::size_t /*file*/,
                  std::size_t /*entry*/)
{
}

bool TryDispatchTextValue(TextPresentation* /*presentation*/, int /*id*/, std::int64_t /*fallback*/,
                          std::va_list /*args*/, std::int64_t& /*out*/)
{
    return false;
}

bool TryDispatchTextEvent(TextPresentation* /*presentation*/, int /*id*/, std::va_list /*args*/,
                          int& /*out*/)
{
    return false;
}
} // namespace game
