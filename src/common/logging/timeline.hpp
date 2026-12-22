#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace ivcoop::common::logging {

// Second-by-second record of the game (ivcoop-timeline.log, next to ivcoop.log): what the player pressed,
// what every character did and where partners were shown against where they said they were, one block per
// second, so a play session can be told back second by second. Opened (truncated) at startup; the previous
// file is kept as "<stem>.previous<ext>". Thread-safe.
bool OpenTimelineFile(const std::filesystem::path& path);
void CloseTimelineFile();
bool TimelineOpen();
std::filesystem::path TimelinePath();

// Writes one block (one or more lines, each ending in '\n'). Past kTimelineMaxBytes a last line says the
// timeline is full and nothing more is written until the next game start.
void WriteTimeline(std::string_view block);
inline constexpr uintmax_t kTimelineMaxBytes = 64ull * 1024 * 1024;

// "2026-12-22 21:04:05" (local time) for block headers.
std::string TimelineClock();

} // namespace ivcoop::common::logging
