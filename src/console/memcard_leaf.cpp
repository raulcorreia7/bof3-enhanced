#include "console/memcard.h"

#include "core/abi.h"
#include "formats/memcard/abi.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace psx
{
namespace
{
const formats_memcard_api_t* MemCardApi() noexcept
{
    return formats_memcard_api();
}
} // namespace

std::uint8_t MemCardFrameChecksum(std::span<const std::uint8_t, kMemCardFrameSize> frame)
{
    const formats_memcard_api_t* api = MemCardApi();
    if (api == nullptr)
    {
        return 0;
    }
    formats_memcard_checksum_request_t request{};
    request.header.abi_version = FORMATS_MEMCARD_API_VERSION;
    request.header.struct_size = static_cast<std::uint32_t>(sizeof(request));
    request.frame = frame.data();
    request.frame_size = frame.size();
    formats_memcard_checksum_result_t result{};
    if (api->frame_checksum(&request, &result) != ABI_STATUS_OK)
    {
        return 0;
    }
    return result.checksum;
}

bool IsMemCardImage(std::span<const std::uint8_t> card) noexcept
{
    const formats_memcard_api_t* api = MemCardApi();
    if (api == nullptr)
    {
        return false;
    }
    formats_memcard_validate_request_t request{};
    request.header.abi_version = FORMATS_MEMCARD_API_VERSION;
    request.header.struct_size = static_cast<std::uint32_t>(sizeof(request));
    request.card = card.data();
    request.card_size = card.size();
    formats_memcard_validate_result_t result{};
    return api->validate_image(&request, &result) == ABI_STATUS_OK && result.valid != 0U;
}

void FormatBlankMemCard(std::vector<std::uint8_t>& card)
{
    card.assign(kMemCardSize, 0U);
    const formats_memcard_api_t* api = MemCardApi();
    if (api == nullptr)
    {
        return;
    }
    formats_memcard_format_request_t request{};
    request.header.abi_version = FORMATS_MEMCARD_API_VERSION;
    request.header.struct_size = static_cast<std::uint32_t>(sizeof(request));
    request.card = card.data();
    request.card_size = card.size();
    (void)api->format_blank(&request);
}

bool IsMemCardSlotOccupied(std::span<const std::uint8_t> card, int slot) noexcept
{
    const formats_memcard_api_t* api = MemCardApi();
    if (api == nullptr)
    {
        return false;
    }
    formats_memcard_slot_request_t request{};
    request.header.abi_version = FORMATS_MEMCARD_API_VERSION;
    request.header.struct_size = static_cast<std::uint32_t>(sizeof(request));
    request.card = card.data();
    request.card_size = card.size();
    request.slot = static_cast<std::uint32_t>(slot);
    formats_memcard_slot_result_t result{};
    return api->read_slot(&request, &result) == ABI_STATUS_OK && result.occupied != 0U;
}

bool CanWriteSingleBlockSlot(std::span<const std::uint8_t> card, int slot) noexcept
{
    const formats_memcard_api_t* api = MemCardApi();
    if (api == nullptr)
    {
        return false;
    }
    formats_memcard_slot_request_t request{};
    request.header.abi_version = FORMATS_MEMCARD_API_VERSION;
    request.header.struct_size = static_cast<std::uint32_t>(sizeof(request));
    request.card = card.data();
    request.card_size = card.size();
    request.slot = static_cast<std::uint32_t>(slot);
    formats_memcard_slot_result_t result{};
    return api->read_slot(&request, &result) == ABI_STATUS_OK && result.writable_single_block != 0U;
}

std::string ReadMemCardSlotFilename(std::span<const std::uint8_t> card, int slot)
{
    const formats_memcard_api_t* api = MemCardApi();
    if (api == nullptr)
    {
        return {};
    }
    formats_memcard_slot_request_t request{};
    request.header.abi_version = FORMATS_MEMCARD_API_VERSION;
    request.header.struct_size = static_cast<std::uint32_t>(sizeof(request));
    request.card = card.data();
    request.card_size = card.size();
    request.slot = static_cast<std::uint32_t>(slot);
    formats_memcard_slot_result_t result{};
    if (api->read_slot(&request, &result) != ABI_STATUS_OK)
    {
        return {};
    }
    return {result.filename, static_cast<std::size_t>(result.name_length)};
}

void WriteMemCardSlotEntry(std::span<std::uint8_t> card, int slot, std::string_view filename)
{
    const formats_memcard_api_t* api = MemCardApi();
    if (api == nullptr)
    {
        return;
    }
    formats_memcard_write_slot_request_t request{};
    request.header.abi_version = FORMATS_MEMCARD_API_VERSION;
    request.header.struct_size = static_cast<std::uint32_t>(sizeof(request));
    request.card = card.data();
    request.card_size = card.size();
    request.slot = static_cast<std::uint32_t>(slot);
    request.filename = filename.data();
    request.filename_size = filename.size();
    (void)api->write_slot_entry(&request);
}
} // namespace psx
