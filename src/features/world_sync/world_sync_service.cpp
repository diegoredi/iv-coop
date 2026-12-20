#include "features/world_sync/world_sync_service.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace ivcoop::features::world_sync {

using common::protocol::WorldEntityKind;
using common::protocol::WorldEntityState;

void WorldSyncService::ApplyBatch(const common::protocol::WorldEntityBatchMsg& batch, uint64_t receive_time_ms) {
    if (!roster_timestamp_ms_ || batch.timestamp_ms < *roster_timestamp_ms_) return;
    if (entities_.empty()) clock_.Reset();
    const uint64_t sample_time = clock_.ToLocal(batch.timestamp_ms, receive_time_ms);
    for (const auto& incoming : batch.entities) {
        if (!std::ranges::binary_search(roster_ids_, incoming.id)) continue;
        auto [it, created] = entities_.try_emplace(incoming.id);
        Entity& e = it->second;
        if (!created && (e.state.kind != incoming.kind || e.state.model != incoming.model)) {
            e = Entity{}; // id reused by the host for a different entity
            created = true;
        }
        const auto previous = e.state;
        e.state = incoming;
        if (incoming.kind == WorldEntityKind::Vehicle) {
            e.vehicle_buffer.Push({sample_time, incoming.position, incoming.rotation, incoming.velocity, {},
                                   (incoming.flags & common::protocol::WorldEntityFlag::Airborne) != 0});
        } else {
            e.ped_buffer.Push({sample_time, incoming.position, incoming.velocity, incoming.heading_rad, 0, false});
        }
        if (!created) {
            // Keep the interpolated pose until UpdateInterpolation runs; the batch sets the rest.
            e.state.position = previous.position;
            e.state.velocity = previous.velocity;
            e.state.heading_rad = previous.heading_rad;
            e.state.rotation = previous.rotation;
        }
    }
}

void WorldSyncService::UpdateInterpolation(uint64_t now_ms, uint64_t interp_delay_ms) {
    const uint64_t render_time = now_ms > interp_delay_ms ? now_ms - interp_delay_ms : 0;
    for (auto& [id, e] : entities_) {
        if (e.state.kind == WorldEntityKind::Vehicle) {
            if (const auto s = e.vehicle_buffer.Sample(render_time)) {
                e.state.position = s->position;
                e.state.rotation = s->rotation;
                e.state.velocity = s->velocity;
                if (s->airborne) e.state.flags |= common::protocol::WorldEntityFlag::Airborne;
                else e.state.flags &= ~common::protocol::WorldEntityFlag::Airborne;
            }
        } else if (const auto s = e.ped_buffer.Sample(render_time)) {
            e.state.position = s->position;
            e.state.velocity = s->velocity;
            e.state.heading_rad = s->heading_rad;
        }
    }
}

std::vector<uint16_t> WorldSyncService::ApplyRoster(const common::protocol::WorldRosterMsg& roster) {
    std::vector<uint16_t> expired;
    if (roster_timestamp_ms_ && roster.timestamp_ms <= *roster_timestamp_ms_) return expired;
    roster_timestamp_ms_ = roster.timestamp_ms;
    roster_ids_ = roster.ids;
    for (auto it = entities_.begin(); it != entities_.end();) {
        if (!std::ranges::binary_search(roster_ids_, it->first)) {
            expired.push_back(it->first);
            it = entities_.erase(it);
        } else {
            ++it;
        }
    }
    return expired;
}

void WorldSyncService::Clear() {
    entities_.clear();
    clock_.Reset();
    roster_timestamp_ms_.reset();
    roster_ids_.clear();
}

std::vector<WorldEntityState> WorldSyncService::Current() const {
    std::vector<WorldEntityState> out;
    out.reserve(entities_.size());
    for (const auto& [id, e] : entities_) if (e.state.kind == WorldEntityKind::Vehicle) out.push_back(e.state);
    for (const auto& [id, e] : entities_) if (e.state.kind != WorldEntityKind::Vehicle) out.push_back(e.state);
    return out;
}

std::vector<WorldEntityState> WorldSyncService::SelectFor(const std::vector<WorldEntityState>& all,
                                                          const common::Vec3& focus, float radius, size_t max) {
    if (radius < 0.0f) return {};
    const float radius_squared = radius * radius;
    std::vector<std::pair<float, const WorldEntityState*>> near;
    for (const auto& s : all) {
        const float x = s.position.x - focus.x, y = s.position.y - focus.y, z = s.position.z - focus.z;
        const float distance_squared = x * x + y * y + z * z;
        if (distance_squared <= radius_squared) near.emplace_back(distance_squared, &s);
    }
    std::ranges::sort(near, {}, &decltype(near)::value_type::first);
    if (near.size() > max) near.resize(max);

    std::unordered_set<uint16_t> chosen;
    std::vector<WorldEntityState> out;
    for (const auto& [distance, s] : near) {
        chosen.insert(s->id);
        out.push_back(*s);
    }
    // A ped inside a vehicle needs that vehicle mirrored too.
    for (const auto& [distance, s] : near) {
        if (s->kind != WorldEntityKind::Ped || s->vehicle_id == 0 || chosen.contains(s->vehicle_id)) continue;
        const auto car = std::find_if(all.begin(), all.end(), [&](const auto& v) {
            return v.id == s->vehicle_id && v.kind == WorldEntityKind::Vehicle;
        });
        if (car != all.end()) {
            chosen.insert(car->id);
            out.push_back(*car);
        }
    }
    return out;
}

} // namespace ivcoop::features::world_sync
