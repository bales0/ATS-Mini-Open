#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace ats {

// Each element is one bit. Padding and frame flags are removed by the caller.
std::string decompressJs8(const std::uint8_t* bits, std::size_t count);

} // namespace ats
