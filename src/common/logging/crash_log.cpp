#include "common/logging/crash_log.hpp"

#include <sstream>

namespace ivcoop::common::logging {
namespace {
constexpr size_t kMaxBreadcrumbs = 50;
}

void RecordPacketBreadcrumb(CrashContext& ctx, const std::string& entry) {
    ctx.recent_packets.push_back(entry);
    while (ctx.recent_packets.size() > kMaxBreadcrumbs) {
        ctx.recent_packets.pop_front();
    }
}

std::string FormatCrashReport(const CrashContext& ctx, const std::string& reason) {
    std::ostringstream oss;
    oss << "=== IV-COOP Crash Report ===\n";
    oss << "Reason: " << reason << "\n";
    oss << "Game Version: " << ctx.game_version << "\n";
    oss << "Episode: " << EpisodeCode(ctx.episode) << " (" << static_cast<int>(ctx.episode) << ")\n";
    oss << "Connected Players: " << static_cast<int>(ctx.player_count) << "\n";
    oss << "Mission State: " << static_cast<int>(ctx.mission_state) << "\n";
    oss << "Recent Protocol Breadcrumbs (" << ctx.recent_packets.size() << "):\n";
    for (const auto& line : ctx.recent_packets) {
        oss << "  - " << line << "\n";
    }
    return oss.str();
}

} // namespace ivcoop::common::logging
