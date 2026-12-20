#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace ivcoop::game {

std::optional<uintptr_t> ScanPattern(const uint8_t* base, size_t size, std::string_view ida_pattern);
std::optional<uintptr_t> ScanUniquePattern(const uint8_t* base, size_t size, std::string_view ida_pattern);

} // namespace ivcoop::game
