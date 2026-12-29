#pragma once

#include "engine/assets/asset_source.h"
#include "engine/platform/net/transport.h"

#include <expected>
#include <memory>
#include <string>
#include <string_view>

namespace runtime
{
/// Reads only the index at mount time. The transport must outlive the mount.
[[nodiscard]] std::expected<std::unique_ptr<IAssetSource>, std::string>
OpenHttpVfsBackend(std::string_view root, const platform::net::ITransport& transport);
}
