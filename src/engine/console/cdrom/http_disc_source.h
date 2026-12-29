#pragma once

#include "compat/psx/cdrom/disc.h"
#include "engine/platform/net/transport.h"

#include <expected>
#include <memory>
#include <string>
#include <string_view>

namespace runtime
{
/// Opens a server root or a direct track URL. The transport must outlive the disc.
[[nodiscard]] std::expected<std::unique_ptr<psx::IDiscSource>, std::string>
OpenHttpDiscSource(std::string_view url, const platform::net::ITransport& transport);
}
