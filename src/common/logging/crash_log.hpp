#pragma once

#include "common/types.hpp"

#include <deque>
#include <string>

namespace ivcoop::common::logging {

struct CrashContext {
    std::string game_version = "unknown";
    Episode episode = Episode::Unknown;
    uint8_t player_count = 0;
    MissionFlowState mission_state = MissionFlowState::FreeRoam;
    std::deque<std::string> recent_packets;
};

void RecordPacketBreadcrumb(CrashContext& ctx, const std::string& entry);
std::string FormatCrashReport(const CrashContext& ctx, const std::string& reason);

} // namespace ivcoop::common::logging
