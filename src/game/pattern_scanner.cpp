#include "game/pattern_scanner.hpp"

#include <charconv>
#include <vector>

namespace ivcoop::game {
namespace {

struct PatternByte {
    uint8_t value = 0;
    bool wildcard = false;
};

std::vector<PatternByte> ParseIdaPattern(std::string_view pattern) {
    std::vector<PatternByte> out;
    constexpr std::string_view spaces = " \t\r\n";
    while (!pattern.empty()) {
        const size_t start = pattern.find_first_not_of(spaces);
        if (start == std::string_view::npos) break;
        pattern.remove_prefix(start);
        const auto token = pattern.substr(0, pattern.find_first_of(spaces));
        pattern.remove_prefix(token.size());
        if (token == "?" || token == "??") {
            out.push_back({0, true});
        } else {
            uint8_t byte = 0;
            const auto end = token.data() + token.size();
            const auto parsed = std::from_chars(token.data(), end, byte, 16);
            if (token.size() != 2 || parsed.ec != std::errc{} || parsed.ptr != end) return {};
            out.push_back({byte, false});
        }
    }
    return out;
}

std::optional<uintptr_t> FindPattern(
    const uint8_t* base, size_t size, std::string_view ida_pattern, bool unique
) {
    if (!base || size == 0) return std::nullopt;
    const auto pat = ParseIdaPattern(ida_pattern);
    if (pat.empty() || pat.size() > size) return std::nullopt;

    std::optional<uintptr_t> match;
    for (size_t i = 0; i <= size - pat.size(); ++i) {
        bool matched = true;
        for (size_t j = 0; j < pat.size(); ++j) {
            if (!pat[j].wildcard && base[i + j] != pat[j].value) {
                matched = false;
                break;
            }
        }
        if (matched) {
            if (match) return std::nullopt;
            match = reinterpret_cast<uintptr_t>(base + i);
            if (!unique) break;
        }
    }
    return match;
}

} // namespace

std::optional<uintptr_t> ScanPattern(const uint8_t* base, size_t size, std::string_view ida_pattern) {
    return FindPattern(base, size, ida_pattern, false);
}

std::optional<uintptr_t> ScanUniquePattern(const uint8_t* base, size_t size, std::string_view ida_pattern) {
    return FindPattern(base, size, ida_pattern, true);
}

} // namespace ivcoop::game
