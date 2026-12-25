#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace platform::net
{

[[nodiscard]] std::vector<std::string> CurlCandidates();
[[nodiscard]] void* SpawnCurlProcessRaw(std::span<const char* const> argv);
[[nodiscard]] bool ReadProcessPipeRaw(void* stream, std::size_t max_bytes,
                                      std::vector<std::byte>& body, std::string& error_out);

} // namespace platform::net
