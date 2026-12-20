#include "features/vehicle_sync/vehicle_sync_service.hpp"

#include <algorithm>

namespace ivcoop::features::vehicle_sync {
namespace {

void ReleaseDriver(VehicleState& vehicle) {
    vehicle.has_driver = false;
    vehicle.driver_id = 0;
    // Keep the last rendered pose for passengers until they leave the replica.
    vehicle.buffer.Clear();
    vehicle.last_rx_ms = 0;
    vehicle.clock.Reset();
    vehicle.velocity = {};
    vehicle.angular_velocity = {};
    vehicle.airborne = false;
}

void SetVehiclePose(VehicleState& vehicle, const common::Vec3& position, const common::Quat& rotation) {
    vehicle.has_pose = true;
    vehicle.position = position;
    vehicle.rotation = rotation;
}

bool IsParkedWithPassengers(const VehicleState& vehicle) {
    return !vehicle.has_driver && std::ranges::any_of(vehicle.seats, [](const auto& seat) { return seat.has_value(); });
}

} // namespace

void VehicleSyncService::Tick(float /*dt_sec*/) {}

void VehicleSyncService::UpdateInterpolation(uint64_t now_ms, uint64_t interp_delay_ms) {
    const uint64_t render_time_ms = now_ms > interp_delay_ms ? (now_ms - interp_delay_ms) : 0;
    for (auto& [veh_id, veh] : vehicles_) {
        const auto sample = veh.buffer.Sample(render_time_ms);
        if (!sample.has_value()) continue;
        veh.position = sample->position;
        veh.rotation = sample->rotation;
        veh.velocity = sample->velocity;
        veh.angular_velocity = sample->angular_velocity;
        veh.airborne = sample->airborne;
    }
}

void VehicleSyncService::SetDriverAuthority(common::EntityNetId veh_id, common::PlayerId driver_id) {
    if (veh_id == 0) return;
    VehicleState& veh = vehicles_[veh_id];
    if (veh.has_driver && veh.driver_id != driver_id) ReleaseDriver(veh);
    veh.vehicle_net_id = veh_id;
    veh.has_driver = true;
    veh.driver_id = driver_id;
    veh.seats[0] = driver_id;
}

bool VehicleSyncService::ApplyOccupancyEvent(
    const common::protocol::VehicleOccupancyEventMsg& msg,
    std::string& out_reason
) {
    if (msg.vehicle_net_id == 0) {
        out_reason = "invalid_vehicle";
        return false;
    }
    if (msg.seat_index < 0 || msg.seat_index >= static_cast<int8_t>(common::kMaxVehicleSeats)) {
        out_reason = "invalid_seat";
        return false;
    }

    const size_t seat = static_cast<size_t>(msg.seat_index);
    auto found = vehicles_.find(msg.vehicle_net_id);
    using Action = common::protocol::VehicleOccupancyAction;

    switch (msg.action) {
        case Action::Entering:
        case Action::Entered: {
            if (found != vehicles_.end() && found->second.seats[seat].has_value() &&
                *found->second.seats[seat] != msg.player_id) {
                out_reason = "seat_occupied";
                return false;
            }
            // Duplicate occupancy messages must not reset the active driver's motion.
            if (found == vehicles_.end() || found->second.seats[seat] != msg.player_id) {
                RemovePlayerFromAllVehicles(msg.player_id);
            }
            VehicleState& target = vehicles_[msg.vehicle_net_id];
            target.vehicle_net_id = msg.vehicle_net_id;
            if (!msg.model_name.empty() && (target.model_name.empty() || seat == 0)) target.model_name = msg.model_name;
            target.seats[seat] = msg.player_id;
            if (seat == 0) {
                target.has_driver = true;
                target.driver_id = msg.player_id;
            }
            return true;
        }
        case Action::Exiting:
        case Action::Exited:
        case Action::ForceEject: {
            if (found == vehicles_.end()) return false;
            VehicleState& veh = found->second;
            if (veh.seats[seat] != msg.player_id) return false;
            veh.seats[seat].reset();
            if (seat == 0) ReleaseDriver(veh);
            return true;
        }
        default:
            out_reason = "invalid_action";
            return false;
    }
}

bool VehicleSyncService::ApplyRemoteSnapshot(
    const common::protocol::VehicleSnapshotMsg& msg,
    common::PlayerId local_player_id,
    uint64_t receive_time_ms
) {
    const auto it = vehicles_.find(msg.vehicle_net_id);
    // An unreliable snapshot cannot establish driver authority or revive a departed driver.
    if (it == vehicles_.end() || msg.driver_id == local_player_id || it->second.seats[0] != msg.driver_id) return false;

    VehicleState& veh = it->second;
    if (!msg.model_name.empty()) {
        veh.model_name = msg.model_name;
    }
    veh.engine_health = msg.engine_health;
    veh.body_health = msg.body_health;
    veh.steering_angle = msg.steering_angle;
    veh.throttle = msg.throttle;
    veh.brake = msg.brake;
    veh.siren_on = msg.siren_on;
    veh.lights = msg.lights;
    veh.horn_on = msg.horn_on;
    veh.radio_station = msg.radio_station;
    veh.doors_open = msg.doors_open;
    veh.doors_damaged = msg.doors_damaged;
    veh.windows_broken = msg.windows_broken;
    if (veh.buffer.Size() == 0) veh.clock.Reset();
    veh.last_rx_ms = veh.clock.ToLocal(msg.timestamp_ms, receive_time_ms);

    net::VehicleMotionSnapshot sample;
    sample.timestamp_ms = veh.last_rx_ms;
    sample.position = msg.position;
    sample.rotation = msg.rotation;
    sample.velocity = msg.velocity;
    sample.angular_velocity = msg.angular_velocity;
    sample.airborne = msg.airborne;
    veh.buffer.Push(sample);

    if (veh.buffer.Size() == 1) {
        SetVehiclePose(veh, msg.position, msg.rotation);
        veh.velocity = msg.velocity;
        veh.angular_velocity = msg.angular_velocity;
        veh.airborne = msg.airborne;
    }
    return true;
}

void VehicleSyncService::RememberLocalDriverPose(const common::protocol::VehicleSnapshotMsg& msg) {
    const auto it = vehicles_.find(msg.vehicle_net_id);
    if (it != vehicles_.end() && it->second.seats[0] == msg.driver_id) {
        SetVehiclePose(it->second, msg.position, msg.rotation);
    }
}

std::optional<common::protocol::VehicleParkedPoseMsg> VehicleSyncService::GetParkedPose(common::EntityNetId id) const {
    const auto it = vehicles_.find(id);
    if (it == vehicles_.end() || !it->second.has_pose || !IsParkedWithPassengers(it->second)) return std::nullopt;
    return common::protocol::VehicleParkedPoseMsg{id, it->second.position, it->second.rotation};
}

bool VehicleSyncService::ApplyParkedPose(const common::protocol::VehicleParkedPoseMsg& msg) {
    const auto it = vehicles_.find(msg.vehicle_net_id);
    if (it == vehicles_.end() || !IsParkedWithPassengers(it->second)) return false;
    SetVehiclePose(it->second, msg.position, msg.rotation);
    return true;
}

void VehicleSyncService::RemovePlayerFromAllVehicles(common::PlayerId player_id) {
    for (auto& [veh_id, veh] : vehicles_) {
        for (size_t s = 0; s < veh.seats.size(); ++s) {
            if (veh.seats[s].has_value() && *veh.seats[s] == player_id) {
                veh.seats[s].reset();
                if (s == 0) ReleaseDriver(veh);
            }
        }
    }
}

void VehicleSyncService::ClearAll() {
    vehicles_.clear();
}

std::optional<VehicleState> VehicleSyncService::GetVehicle(common::EntityNetId veh_id) const {
    if (const auto* state = FindVehicle(veh_id)) return *state;
    return std::nullopt;
}

const VehicleState* VehicleSyncService::FindVehicle(common::EntityNetId veh_id) const noexcept {
    const auto it = vehicles_.find(veh_id);
    return it == vehicles_.end() ? nullptr : &it->second;
}

std::optional<std::pair<common::EntityNetId, int8_t>> VehicleSyncService::FindPlayerSeat(common::PlayerId player_id) const {
    for (const auto& [veh_id, veh] : vehicles_) {
        for (size_t s = 0; s < veh.seats.size(); ++s) {
            if (veh.seats[s].has_value() && *veh.seats[s] == player_id) {
                return std::make_pair(veh_id, static_cast<int8_t>(s));
            }
        }
    }
    return std::nullopt;
}

std::vector<common::EntityNetId> VehicleSyncService::VehicleIds() const {
    std::vector<common::EntityNetId> ids;
    ids.reserve(vehicles_.size());
    for (const auto& [veh_id, veh] : vehicles_) {
        ids.push_back(veh_id);
    }
    return ids;
}

} // namespace ivcoop::features::vehicle_sync
