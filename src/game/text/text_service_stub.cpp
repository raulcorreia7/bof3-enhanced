#include "game/text/text_service.h"

namespace bof3
{
bool HasText(const runtime::TextOutputApi* /*output*/) noexcept
{
    return false;
}

void ConnectText(psx::IDiscSource* /*disc*/, psx::DiscCatalog /*catalog*/,
                 const runtime::TextOutputApi* /*output*/, TextFrameDecoder /*frames*/) noexcept
{
}

void RefreshTextRevision(std::uint64_t /*content_revision*/,
                         const runtime::TextOutputApi* /*output*/) noexcept
{
}

std::uint64_t ActiveTextContentRevision() noexcept
{
    return 0U;
}

void TextTransfer(std::uint32_t /*base*/, std::uint32_t /*size*/, std::size_t /*file*/,
                  std::size_t /*entry*/, TextNameSource /*names*/)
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
} // namespace bof3
