#include "game/rage_game_bridge.hpp"

#include "common/logging/log.hpp"

#include "game/player_peds.hpp"
#include "game/rage_runtime.hpp"
#include "game/replica_motion.hpp"
#include "game/skin_voices.hpp"
#include "game/signatures/native_ids.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <numbers>
#include <string>
#include <unordered_map>

namespace ivcoop::game {
namespace {

using rage::Invoke;
using common::Vec3;
using namespace common::protocol;

// GTA IV native IDs from the SC-CL / IV-Network catalogs (see signatures/native_ids.hpp).
bool PedExists(int32_t ped) { return ped != 0 && Invoke<bool>(native::DOES_CHAR_EXIST, ped).value_or(false); }
bool CarExists(int32_t car) { return car != 0 && Invoke<bool>(native::DOES_VEHICLE_EXIST, car).value_or(false); }

int32_t CurrentCar(int32_t ped) {
    if (!ped || !Invoke<bool>(native::IS_CHAR_IN_ANY_CAR, ped).value_or(false)) return 0;
    int32_t car = 0;
    Invoke<void>(native::STORE_CAR_CHAR_IS_IN_NO_SAVE, ped, &car);
    return CarExists(car) ? car : 0;
}

float HeadingDegrees(float rad) {
    constexpr float degrees_per_radian = 180.0f / std::numbers::pi_v<float>;
    const float degrees = std::fmod(rad, 2.0f * std::numbers::pi_v<float>) * degrees_per_radian;
    return degrees < 0 ? degrees + 360.0f : degrees;
}

bool StreamModel(uint32_t model, uint32_t type_check) {
    if (!model || !Invoke<bool>(native::IS_MODEL_IN_CDIMAGE, model).value_or(false) ||
        !Invoke<bool>(type_check, model).value_or(false)) return false;
    Invoke<void>(native::REQUEST_MODEL, model);
    return Invoke<bool>(native::HAS_MODEL_LOADED, model).value_or(false);
}

// Aim input for the camera pitch while the player aims: right mouse (game window focused) or the pad's LT/L2.
constexpr uint32_t kPadAim = 5; // BUTTON_LT (SC-CL consts)
// How long an entry stays "in progress" after the last sign of it (the entry task does not report every frame).
constexpr uint32_t kVehicleEntryGraceMs = 850;

bool IsRightMouseHeldInGame() {
    DWORD foreground_process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground_process);
    return foreground_process == GetCurrentProcessId() && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
}

// Cinematic camera active (the player's own cinematic mode or one we switched on for a shared car).
bool IsCinematicCameraActive() {
    int32_t cinematic = 0;
    if (!Invoke<void>(native::GET_CINEMATIC_CAM, &cinematic) || !cinematic) return false;
    int32_t gameplay_child = 0;
    return (Invoke<void>(native::GET_GAME_CAM_CHILD, &gameplay_child) && gameplay_child == cinematic) ||
           Invoke<bool>(native::IS_CAM_ACTIVE, cinematic).value_or(false);
}

// eWeapon guns (SC-CL consts32.h) and the time between two visual shots of a partner's replica.
// Melee, thrown and explosive weapons are left out (explosions have their own sync).
uint32_t ShotIntervalMs(uint32_t weapon) {
    switch (weapon) {
    case 7: case 9: return 220;              // pistol, desert eagle
    case 10: case 11: return 800;            // pump and combat shotgun
    case 12: case 13: return 90;             // micro SMG, SMG
    case 14: case 15: return 110;            // AK-47, M4
    case 16: case 17: return 1200;           // sniper rifles
    case 22: case 26: case 31: return 600;   // episodic shotguns (sweeper, sawn-off, AA12)
    case 27: case 32: case 33: case 34: return 90; // auto 9mm, P90, golden uzi, M249
    case 29: return 300;                     // .44 pistol
    default: return 0;
    }
}

// Blip colour index per player slot, matching the roster colours (blue, green, amber, red).
// GTA IV blip palette: 1 = red, 2 = green, 3 = blue, 5 = yellow (not verified in-game for every index).
uint32_t BlipColourForSlot(common::PlayerId slot) {
    constexpr uint32_t colours[] = {3, 2, 5, 1};
    return slot < std::size(colours) ? colours[slot] : 0;
}

constexpr uint32_t kMaxWeatherType = 9; // eWeather: EXTRA_SUNNY .. SUNNY_WINDY_2
constexpr uint32_t kRespawnTimeoutMs = 30000;

// "#1A2B3C4D" -> 0x1A2B3C4D, any other text -> GET_HASH_KEY(name).
uint32_t VehicleModelHash(const std::string& model) {
    if (EpisodeGuard::IsVehicleHashIdentifier(model)) {
        return static_cast<uint32_t>(std::strtoul(model.c_str() + 1, nullptr, 16));
    }
    return Invoke<uint32_t>(native::GET_HASH_KEY, model.c_str()).value_or(0);
}

std::string VehicleHashIdentifier(uint32_t hash) {
    char text[16]{};
    std::snprintf(text, sizeof(text), "#%08X", hash);
    return text;
}

float HorizontalDistance(const Vec3& a, const Vec3& b) { return std::hypot(a.x - b.x, a.y - b.y); }

float HeadingDifference(float a_deg, float b_deg) {
    const float diff = std::fmod(std::fabs(a_deg - b_deg), 360.0f);
    return diff > 180.0f ? 360.0f - diff : diff;
}

bool ReadCarWorldVelocity(int32_t handle, Vec3& velocity) {
    // The script native takes one vector output and the coordinate-space selector.
    return Invoke<void>(native::GET_CAR_SPEED_VECTOR, handle, &velocity, false);
}

// GTA IV-style blending through the physics engine (no per-frame teleports, which reset the
// suspension and leave replicas sitting low). Returns false when engine physics is unavailable.
// Boats and helicopters by model (cached per model hash; a handle can be reused by another vehicle).
VehicleClass ClassOfVehicle(int32_t handle) {
    uint32_t model = 0;
    if (!Invoke<void>(native::GET_CAR_MODEL, handle, &model) || !model) return VehicleClass::Ground;
    static std::unordered_map<uint32_t, VehicleClass> classes;
    if (const auto found = classes.find(model); found != classes.end()) return found->second;
    VehicleClass kind = VehicleClass::Ground;
    if (Invoke<bool>(native::IS_THIS_MODEL_A_HELI, model).value_or(false)) {
        kind = VehicleClass::Heli;
    } else if (Invoke<bool>(native::IS_THIS_MODEL_A_BIKE, model).value_or(false)) {
        kind = VehicleClass::Bike;
    } else if (Invoke<bool>(native::IS_THIS_MODEL_A_BOAT, model).value_or(false)) {
        kind = VehicleClass::Boat;
    }
    if (classes.size() > 512) classes.clear();
    classes.emplace(model, kind);
    return kind;
}

// "In the air" as sent to the others: a hovering helicopter may not count as in the air for the game
// (IS_CAR_IN_AIR_PROPER), so for helicopters any wheel off the ground counts.
bool IsVehicleAirborne(int32_t car) {
    if (Invoke<bool>(native::IS_CAR_IN_AIR_PROPER, car).value_or(false)) return true;
    return ClassOfVehicle(car) == VehicleClass::Heli &&
           !Invoke<bool>(native::IS_VEHICLE_ON_ALL_WHEELS, car).value_or(true);
}

// Helicopter rotors and boat anchor for a replica (the replica has no real pilot input).
void UpdateReplicaVehicleExtras(int32_t handle, VehicleClass kind, const Vec3& speed, bool airborne) {
    static std::unordered_map<int32_t, bool> state; // heli: engine forced; boat: anchored
    if (state.size() > 256) state.clear();
    if (kind == VehicleClass::Heli) {
        auto& forced = state[handle];
        if (airborne) {
            // Keep the rotors at full speed while it flies here, so it does not look (or sound) dead.
            if (!forced) Invoke<void>(native::SET_HELI_FORCE_ENGINE_ON, handle, true);
            Invoke<void>(native::SET_HELI_BLADES_FULL_SPEED, handle);
            forced = true;
        } else if (forced) {
            Invoke<void>(native::SET_HELI_FORCE_ENGINE_ON, handle, false);
            forced = false;
        }
    } else if (kind == VehicleClass::Boat) {
        auto& anchored = state[handle];
        const bool anchor = AnchorReplicaBoat(std::hypot(speed.x, speed.y), anchored);
        if (anchor != anchored && Invoke<void>(native::ANCHOR_BOAT, handle, anchor)) anchored = anchor;
    }
}

// Partner vehicles over the current second, for the timeline (BlendReplicaCar records, TakeTimelineSecond reports).
struct CarSecond {
    uint32_t frames = 0;
    uint32_t teleports = 0;
    float gap = 0.0f;
    float max_gap = 0.0f;
    Vec3 said{};
    float said_speed = 0.0f;
    float pitch = 0.0f, said_pitch = 0.0f; // degrees, nose up
    float max_tilt_gap = 0.0f;             // orientation, degrees
    bool driven = false;                   // by a partner's real player; what the game had left in the car's controls:
    rage::VehicleControls found{};
    uint32_t held = 0;                     // frames braked although the partner was not braking
};
std::unordered_map<int32_t, CarSecond> g_car_seconds;

bool BlendReplicaCar(int32_t handle, const Vec3& pos, const common::Quat& rot, const Vec3& speed, bool airborne,
                     bool place_on_ground, bool full_orientation) {
    if (!rage::HasEnginePhysics()) return false;
    Vec3 current, actual;
    common::Quat current_rot{};
    if (!Invoke<void>(native::GET_CAR_COORDINATES, handle, &current.x, &current.y, &current.z) ||
        !Invoke<void>(native::GET_VEHICLE_QUATERNION, handle, &current_rot.x, &current_rot.y, &current_rot.z, &current_rot.w) ||
        !ReadCarWorldVelocity(handle, actual)) {
        return false;
    }
    auto blend = BlendVehicleMotion(current, actual, current_rot, pos, speed, rot, airborne);
    uint32_t now = 0;
    Invoke<void>(native::GET_GAME_TIMER, &now);
    // A copy held by an obstacle the driver missed (it went wide into a wall in a curve) keeps pushing into it
    // until the 15 m teleport, dragging its passengers through the crash: place it as soon as it stops closing in.
    static std::unordered_map<int32_t, ReplicaGap> gaps;
    if (gaps.size() > 256) gaps.clear();
    const float gap = std::sqrt((pos.x - current.x) * (pos.x - current.x) + (pos.y - current.y) * (pos.y - current.y) +
                                (pos.z - current.z) * (pos.z - current.z));
    if (!blend.teleport && ReplicaStuck(gaps[handle], gap, now)) {
        blend.teleport = true;
        gaps[handle] = {};
    }
    if (g_car_seconds.size() > 256) g_car_seconds.clear();
    auto& second = g_car_seconds[handle];
    ++second.frames;
    second.gap = gap;
    second.max_gap = std::max(second.max_gap, gap);
    second.said = pos;
    second.said_speed = std::hypot(speed.x, speed.y);
    second.pitch = VehiclePitchDegrees(current_rot);
    second.said_pitch = VehiclePitchDegrees(rot);
    second.max_tilt_gap = std::max(second.max_tilt_gap, QuatAngleDegrees(current_rot, rot));
    if (blend.teleport) ++second.teleports;
    static std::unordered_map<int32_t, uint32_t> last_rotation_ms; // small orientation fixes at most 4x/s
    auto& last = last_rotation_ms[handle];

    // Target turn rate from consecutive targets (feed-forward, so steady turns do not lag).
    struct YawSample { float yaw = 0.0f; uint32_t ms = 0; float rate = 0.0f; };
    static std::unordered_map<int32_t, YawSample> yaw_samples;
    auto& sample = yaw_samples[handle];
    const float target_yaw = VehicleYaw(rot);
    // Measured over at least 40 ms, whatever the frame rate: at 240 FPS a frame is 4 ms on a whole-ms timer,
    // and a turn rate taken frame to frame was mostly timer noise (or never updated below 5 ms), so the copy
    // turned in jerks on a high-refresh screen.
    constexpr uint32_t kRateWindowMs = 40;
    if (sample.ms != 0 && now >= sample.ms && now - sample.ms < 500) {
        if (now - sample.ms >= kRateWindowMs) {
            const float dt = static_cast<float>(now - sample.ms) / 1000.0f;
            sample.rate = std::clamp(WrapRadians(target_yaw - sample.yaw) / dt, -3.0f, 3.0f);
            sample.yaw = target_yaw;
            sample.ms = now;
        }
    } else {
        sample.rate = 0.0f;
        sample.yaw = target_yaw;
        sample.ms = now;
    }
    if (yaw_samples.size() > 256) yaw_samples.clear();

    if (!blend.teleport) {
        // Turn through the physics engine (no orientation teleports) when SetTurnSpeed is available.
        const auto spin = BlendVehicleRotation(current_rot, rot, sample.rate, full_orientation);
        if (spin.snap) {
            Invoke<void>(native::SET_VEHICLE_QUATERNION, handle, rot.x, rot.y, rot.z, rot.w);
            last = now;
        }
        if (rage::SetVehicleTurnSpeed(handle, spin.angular.x, spin.angular.y, spin.angular.z)) {
            if (last_rotation_ms.size() > 256) last_rotation_ms.clear();
            return rage::SetVehicleMoveSpeed(handle, blend.velocity.x, blend.velocity.y, blend.velocity.z);
        }
    }
    if (blend.teleport) {
        // Large gap: place it (wheels on the ground unless it is in the air) and keep going.
        if (place_on_ground) {
            Invoke<void>(native::SET_CAR_COORDINATES, handle, pos.x, pos.y, pos.z);
        } else {
            Invoke<void>(native::SET_CAR_COORDINATES_NO_OFFSET, handle, pos.x, pos.y, pos.z);
        }
        Invoke<void>(native::SET_VEHICLE_QUATERNION, handle, rot.x, rot.y, rot.z, rot.w);
        last = now;
    } else if (blend.rotate && (QuatAngleDegrees(current_rot, rot) > 25.0f || now - last >= 250)) {
        Invoke<void>(native::SET_VEHICLE_QUATERNION, handle, rot.x, rot.y, rot.z, rot.w);
        last = now;
    }
    if (last_rotation_ms.size() > 256) last_rotation_ms.clear();
    return rage::SetVehicleMoveSpeed(handle, blend.velocity.x, blend.velocity.y, blend.velocity.z);
}

// Let the replica's wheels and suspension (or the water) simulate contact with the road. Boats keep
// buoyancy in charge of height and tilt; a flying helicopter follows the pilot in full.
void DriveReplicaCar(int32_t handle, const Vec3& pos, const common::Quat& rot, const Vec3& speed,
                     bool sender_airborne, float frame_seconds) {
    const auto kind = ClassOfVehicle(handle);
    UpdateReplicaVehicleExtras(handle, kind, speed, sender_airborne);
    const bool airborne = FollowsDriverHeight(kind, sender_airborne);
    if (BlendReplicaCar(handle, pos, rot, speed, airborne, PlaceOnGround(kind, airborne),
                        FollowsDriverTilt(kind, sender_airborne))) return;
    Vec3 current;
    const bool have_pos = Invoke<void>(native::GET_CAR_COORDINATES, handle, &current.x, &current.y, &current.z);
    if (!have_pos) return;
    common::Quat current_rot{};
    const bool have_rot = Invoke<void>(native::GET_VEHICLE_QUATERNION, handle,
                                       &current_rot.x, &current_rot.y, &current_rot.z, &current_rot.w);
    const auto forward = VehicleForward(rot);
    const auto project = [&](const Vec3& v) { return v.x * forward.x + v.y * forward.y + v.z * forward.z; };
    const float desired = project(speed);
    const float forward_error = project({pos.x - current.x, pos.y - current.y, pos.z - current.z});
    Vec3 target = pos;
    if (std::fabs(desired) > 1.0f) {
        const float speed_correction_distance = std::clamp(forward_error, -2.5f, 2.5f);
        target.x -= forward.x * speed_correction_distance;
        target.y -= forward.y * speed_correction_distance;
        target.z -= forward.z * speed_correction_distance;
    }
    const bool large_gap = HorizontalDistance(current, pos) > 12.0f || std::fabs(pos.z - current.z) > 5.0f;
    const auto goal_rotation = airborne || large_gap || !have_rot ? rot : MatchGroundVehicleHeading(current_rot, rot);
    if (!airborne && !large_gap) target.z = current.z;
    const auto correction = CorrectReplicaMotion(current, have_rot ? current_rot : rot, large_gap ? pos : target,
                                                 goal_rotation, frame_seconds);
    const bool reposition = correction.snap || (correction.move && (HorizontalDistance(current, target) > 0.8f ||
                            (airborne && std::fabs(target.z - current.z) > 0.6f)));
    Vec3 actual;
    const bool have_speed = ReadCarWorldVelocity(handle, actual);
    if (reposition) {
        const auto& p = correction.position;
        Invoke<void>(native::SET_CAR_COORDINATES_NO_OFFSET, handle, p.x, p.y, p.z);
    }
    if (correction.rotate || !have_rot) {
        const auto& q = correction.rotation;
        Invoke<void>(native::SET_VEHICLE_QUATERNION, handle, q.x, q.y, q.z, q.w);
    }

    if (have_speed || reposition) {
        const auto current_forward = VehicleForward(have_rot ? current_rot : rot);
        const float speed_now = have_speed ? actual.x * current_forward.x + actual.y * current_forward.y + actual.z * current_forward.z : desired;
        const float corrected = CorrectReplicaSpeed(speed_now, desired, forward_error, frame_seconds, correction.snap);
        if (reposition || std::fabs(corrected - speed_now) > 0.035f) {
            Invoke<void>(native::SET_CAR_FORWARD_SPEED, handle, corrected);
        }
    }
}

// A replica pushed by the physics blend while its driver sits idle has its brakes on: the wheels lock and
// screech (tyre skid sound and smoke). Give the AI driver a "go to" mission at the sender's speed so the
// wheels roll and the engine pulls; the blend above still decides where the car really is.
void UpdateReplicaDriver(int32_t car, const Vec3& pos, const Vec3& speed, bool airborne, uint32_t now) {
    struct DriverState { int32_t driver = 0; uint32_t task_ms = 0; Vec3 target{}; bool driving = false; };
    static std::unordered_map<int32_t, DriverState> states;
    if (states.size() > 256) states.clear();
    if (!DrivesReplicaWithAi(ClassOfVehicle(car))) return;
    int32_t driver = 0;
    if (!Invoke<void>(native::GET_DRIVER_OF_CAR, car, &driver) || !PedExists(driver)) {
        states.erase(car);
        return;
    }
    auto& state = states[car];
    if (state.driver != driver) state = DriverState{driver};
    const float ground_speed = std::hypot(speed.x, speed.y);
    if (airborne) return;
    if (ground_speed < 1.0f) {
        if (state.driving) Invoke<void>(native::CLEAR_CHAR_TASKS, driver); // stopped: back to sitting
        state.driving = false;
        return;
    }
    constexpr float lookahead_s = 2.0f;
    const Vec3 target{pos.x + speed.x * lookahead_s, pos.y + speed.y * lookahead_s, pos.z + speed.z * lookahead_s};
    if (!state.driving || now - state.task_ms >= 1000 || HorizontalDistance(target, state.target) > 6.0f) {
        // TASK_CAR_MISSION_COORS_TARGET(ped, car, x, y, z, mission 4 = go to, speed, 1, 5, 10): the catalog's
        // defaults, as in the police chase (TASK_CAR_MISSION_PED_TARGET).
        Invoke<void>(native::TASK_CAR_MISSION_COORS_TARGET, driver, car, target.x, target.y, target.z, uint32_t{4},
                     std::max(ground_speed, 2.0f), uint32_t{1}, uint32_t{5}, uint32_t{10});
        state.task_ms = now;
        state.target = target;
        state.driving = true;
    }
}

int8_t GetSeat(int32_t car, int32_t ped) {
    int32_t occupant = 0;
    Invoke<void>(native::GET_DRIVER_OF_CAR, car, &occupant);
    if (occupant == ped) return 0;

    uint32_t count = 0;
    Invoke<void>(native::GET_MAXIMUM_NUMBER_OF_PASSENGERS, car, &count);
    count = std::min<uint32_t>(count, common::kMaxVehicleSeats - 1);
    for (uint32_t seat = 0; seat < count; ++seat) {
        // The passenger getter assumes an occupied seat.
        if (Invoke<bool>(native::IS_CAR_PASSENGER_SEAT_FREE, car, seat).value_or(true)) continue;
        occupant = 0;
        Invoke<void>(native::GET_CHAR_IN_CAR_PASSENGER_SEAT, car, seat, &occupant);
        if (occupant == ped) return static_cast<int8_t>(seat + 1);
    }
    return -1;
}

} // namespace

// Beyond this from the local player a partner's real player is held in place (and followed by position only).
constexpr float kPartnerFreezeDistance = 120.0f;
constexpr float kPartnerThawDistance = 100.0f;
constexpr uint32_t kLastMeleeWeapon = 3; // 0 unarmed, 1 bat, 2 pool cue, 3 knife; from 4 on grenades and firearms

RageGameBridge::RageGameBridge() : version_(rage::ExecutableVersion()) {}

bool RageGameBridge::IsRespawning() const noexcept {
    return respawn_death_ms_ && game_time_ms_ - *respawn_death_ms_ <= kRespawnTimeoutMs;
}

bool RageGameBridge::Refresh() {
    NoteTimelineFrame();
    uint32_t now = game_time_ms_;
    if (Invoke<void>(native::GET_GAME_TIMER, &now)) {
        // The game timer starts again from zero when another episode or a save is loaded in the same game.
        // Deadlines kept on the old clock then lay minutes ahead: a host who played TLAD for ten minutes and
        // then loaded GTA IV never got the skin chosen in F4 (it waited for its next try for ten minutes).
        if (game_time_ms_ != 0 && now + 1000 < game_time_ms_) RestartGameClock(now);
        if (game_time_ms_ != 0) frame_seconds_ = static_cast<float>(std::min(now - game_time_ms_, 50u)) / 1000.0f;
        game_time_ms_ = now;
    }
    const uint32_t episode = Invoke<uint32_t>(native::GET_CURRENT_EPISODE).value_or(255);
    const auto active = episode <= 2 ? static_cast<common::Episode>(episode) : common::Episode::Unknown;
    const auto player = Invoke<int32_t>(native::GET_PLAYER_ID);
    int32_t ped = 0;
    if (player && Invoke<bool>(native::IS_PLAYER_PLAYING, *player).value_or(false)) {
        Invoke<void>(native::GET_PLAYER_CHAR, *player, &ped);
    }
    player_index_ = player ? *player : -1;
    const auto new_ped = PedExists(ped) ? ped : 0;
    const auto previous_episode = episode_guard_.ActiveEpisode();
    const auto previous_ped = local_ped_;
    local_ped_ = new_ped;
    episode_guard_.SetActiveEpisode(active);
    UpdateRespawnInventory(active);
    if (previous_ped && ((!new_ped && !IsRespawning()) || active != previous_episode)) {
        SetSharedVehicleCinematic(0);
        if (test_player_.handle) EndTestPlayer("the world changed");
        if (test_player_.remove_ms) DeleteTestPlayer(); // the game's clock may restart: no waiting
        DropPartnerPlayers();
        // Handles from the previous world are no longer owned by this bridge.
        remote_peds_ = {};
        remote_seats_ = {};
        mirror_.clear(); // handles of the old world are gone
        mirror_on_ = false;
        local_population_cleared_ = false;
        world_cars_.clear();
        world_peds_.clear();
        police_targets_.clear();
        mission_extras_.clear(); // handles of the old world are gone
        mission_extra_sources_.clear();
        vehicles_.clear();
        retired_vehicles_.clear();
        local_car_ = 0;
        local_entry_car_ = 0;
        last_vehicle_entry_ms_.reset();
    }
    if (!local_ped_ && !IsRespawning()) episode_guard_.SetActiveEpisode(common::Episode::Unknown);
    if (!local_ped_ || active == common::Episode::Unknown) return false;
    local_car_ = CurrentCar(local_ped_);
    TickLocalSkin();
    KeepLocalRoom();
    ProtectLocalPassenger();
    TickTestPlayer(game_time_ms_);
    TickPartnerPlayers(game_time_ms_);
    RecordTimelineFrame();
    if (!local_car_ && Invoke<bool>(native::IS_CHAR_GETTING_IN_TO_A_CAR, local_ped_).value_or(false)) {
        ReserveLocalVehicleEntry(true);
    }
    if (!local_car_ && last_vehicle_entry_ms_ && local_entry_as_driver_ && CarExists(local_entry_car_)) {
        Vec3 me, car, speed;
        if (Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &me.x, &me.y, &me.z) &&
            Invoke<void>(native::GET_CAR_COORDINATES, local_entry_car_, &car.x, &car.y, &car.z) &&
            Invoke<void>(native::GET_CHAR_VELOCITY, local_ped_, &speed.x, &speed.y, &speed.z) &&
            entry_approach_.StillComing(HorizontalDistance(me, car), std::hypot(speed.x, speed.y), game_time_ms_)) {
            last_vehicle_entry_ms_ = game_time_ms_;
        }
    }
    local_entering_car_ = !local_car_ && last_vehicle_entry_ms_ && game_time_ms_ - *last_vehicle_entry_ms_ < kVehicleEntryGraceMs;
    if (!local_entering_car_) {
        local_entry_car_ = 0;
        local_entry_as_driver_ = false;
        last_vehicle_entry_ms_.reset();
    }
    // Puppet cars handed back to the host's traffic: delete them once nobody local is using them.
    for (auto it = mirror_.begin(); it != mirror_.end();) {
        auto& entity = it->second;
        if (!entity.pending_removal || (entity.handle && entity.handle == local_car_) || IsLocalEnteringCar(entity.handle) ||
            (entity.removal_started_ms && game_time_ms_ - *entity.removal_started_ms < 1500)) {
            ++it;
            continue;
        }
        DeleteMirrorEntity(entity);
        it = mirror_.erase(it);
    }
    CollectRetiredVehicles();
    return true;
}

bool RageGameBridge::ReserveLocalVehicleEntry(bool entering) {
    if (player_index_ < 0 || !local_ped_ || local_car_) return false;
    int32_t target = 0;
    if (entering && Invoke<void>(native::GET_CAR_CHAR_IS_USING, local_ped_, &target) && CarExists(target)) {
        local_entry_car_ = target;
    } else if (!local_entry_car_ &&
               Invoke<void>(native::GET_VEHICLE_PLAYER_WOULD_ENTER, player_index_, &target) && CarExists(target)) {
        local_entry_car_ = target;
    }
    if (!entering) {
        local_entry_as_driver_ = true; // the enter key: the driver's door
        entry_approach_.Start(game_time_ms_);
    }
    last_vehicle_entry_ms_ = game_time_ms_;
    local_entering_car_ = true;
    return local_entry_car_ && std::ranges::none_of(vehicles_, [this](const auto& entry) {
        return entry.second.handle == local_entry_car_;
    });
}

bool RageGameBridge::IsLocalReloading(uint32_t weapon) const {
    // No "is reloading" native: an empty clip with ammo left is an automatic reload in progress, and a clip that
    // grew on the same weapon means a (manual) reload just finished, reported for 600 ms (late, but visible).
    uint32_t clip = 0, total = 0;
    if (weapon == 0 || !Invoke<bool>(native::GET_AMMO_IN_CLIP, local_ped_, weapon, &clip).value_or(false)) {
        reload_weapon_ = 0;
        return false;
    }
    Invoke<void>(native::GET_AMMO_IN_CHAR_WEAPON, local_ped_, weapon, &total);
    if (weapon == reload_weapon_ && clip > reload_clip_) reload_until_ms_ = game_time_ms_ + 600;
    reload_weapon_ = weapon;
    reload_clip_ = clip;
    return (clip == 0 && total > 0) || static_cast<int32_t>(reload_until_ms_ - game_time_ms_) > 0;
}

bool RageGameBridge::ReadLocalPlayerSnapshot(PlayerSnapshotMsg& out) const {
    if (!local_ped_) return false;
    float degrees = 0.0f;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &out.position.x, &out.position.y, &out.position.z) ||
        !Invoke<void>(native::GET_CHAR_VELOCITY, local_ped_, &out.velocity.x, &out.velocity.y, &out.velocity.z) ||
        !Invoke<void>(native::GET_CHAR_HEADING, local_ped_, &degrees)) return false;
    out.heading_rad = degrees * (std::numbers::pi_v<float> / 180.0f);
    uint32_t weapon = 0;
    if (Invoke<bool>(native::GET_CURRENT_CHAR_WEAPON, local_ped_, &weapon).value_or(false)) out.weapon_id = weapon;
    uint32_t health = 0, armour = 0;
    if (Invoke<void>(native::GET_CHAR_HEALTH, local_ped_, &health)) out.health = static_cast<float>(health);
    if (Invoke<void>(native::GET_CHAR_ARMOUR, local_ped_, &armour)) out.armor = static_cast<float>(armour);
    const float speed = std::hypot(out.velocity.x, out.velocity.y);
    if (speed > 0.25f) out.anim_flags |= PlayerAnimFlag::Moving;
    if (speed > 4.5f) out.anim_flags |= PlayerAnimFlag::Sprinting;
    if (local_car_) {
        out.anim_flags |= PlayerAnimFlag::InVehicle;
    } else {
        if (Invoke<bool>(native::IS_CHAR_DUCKING, local_ped_).value_or(false)) out.anim_flags |= PlayerAnimFlag::Crouching;
        if (Invoke<bool>(native::IS_CHAR_IN_AIR, local_ped_).value_or(false)) out.anim_flags |= PlayerAnimFlag::Jumping;
        if (Invoke<bool>(native::IS_CHAR_SWIMMING, local_ped_).value_or(false)) out.anim_flags |= PlayerAnimFlag::Swimming;
        if (Invoke<bool>(native::IS_PED_RAGDOLL, local_ped_).value_or(false)) out.anim_flags |= PlayerAnimFlag::Ragdoll;
        if (Invoke<bool>(native::IS_PED_IN_COVER, local_ped_).value_or(false)) out.anim_flags |= PlayerAnimFlag::InCover;
    }
    // A pistol shot lasts a frame or two; keep it for 150 ms so the next snapshot still carries it.
    if (Invoke<bool>(native::IS_CHAR_SHOOTING, local_ped_).value_or(false)) last_shot_ms_ = game_time_ms_ ? game_time_ms_ : 1;
    if (last_shot_ms_ != 0 && game_time_ms_ - last_shot_ms_ < 150) out.anim_flags |= PlayerAnimFlag::Shooting;
    if (!local_car_ && out.weapon_id && player_index_ >= 0 &&
        (Invoke<bool>(native::IS_PLAYER_TARGETTING_ANYTHING, player_index_).value_or(false) ||
         (Invoke<bool>(native::IS_PLAYER_CONTROL_ON, player_index_).value_or(false) &&
          (IsRightMouseHeldInGame() || Invoke<bool>(native::IS_BUTTON_PRESSED, uint32_t{0}, kPadAim).value_or(false))))) {
        out.anim_flags |= PlayerAnimFlag::Aiming;
    }
    if (!local_car_ && IsLocalReloading(out.weapon_id)) out.anim_flags |= PlayerAnimFlag::Reloading;
    if (local_car_ && out.weapon_id && player_index_ >= 0 &&
        (Invoke<bool>(native::IS_PED_DOING_DRIVEBY, local_ped_).value_or(false) ||
         (out.anim_flags & PlayerAnimFlag::Shooting) != 0 ||
         Invoke<bool>(native::IS_PLAYER_TARGETTING_ANYTHING, player_index_).value_or(false) ||
         (Invoke<bool>(native::IS_PLAYER_CONTROL_ON, player_index_).value_or(false) &&
          (IsRightMouseHeldInGame() || Invoke<bool>(native::IS_BUTTON_PRESSED, uint32_t{0}, kPadAim).value_or(false))))) {
        out.anim_flags |= PlayerAnimFlag::DriveBy;
    }
    if (out.anim_flags & (PlayerAnimFlag::Aiming | PlayerAnimFlag::Shooting | PlayerAnimFlag::DriveBy)) {
        // Aim pitch from the game camera (degrees; x = pitch).
        int32_t cam = 0;
        Invoke<void>(native::GET_GAME_CAM, &cam);
        float pitch = 0.0f, roll = 0.0f, yaw = 0.0f;
        if (cam && Invoke<void>(native::GET_CAM_ROT, cam, &pitch, &roll, &yaw)) {
            out.pitch_rad = std::clamp(pitch, -80.0f, 80.0f) * (std::numbers::pi_v<float> / 180.0f);
            out.heading_rad = yaw * (std::numbers::pi_v<float> / 180.0f);
        }
    }
    return true;
}

bool RageGameBridge::SpawnRemotePed(common::PlayerId id, const std::string& model, const Vec3& pos, float heading) {
    if (id >= remote_peds_.size() || model.empty() || model != episode_guard_.SelectSkin(model)) return false;
    const auto hash = Invoke<uint32_t>(native::GET_HASH_KEY, model.c_str()).value_or(0);
    if (!StreamModel(hash, native::IS_THIS_MODEL_A_PED)) return false;
    auto& ped = remote_peds_[id];
    const bool real = WantsRealPlayer(id);
    if (ped.slot || (real && ped.handle)) DespawnRemotePed(id); // a dead one
    if (real) {
        const int slot = FreePlayerSlot();
        if (!slot) return false; // the old one is still being removed
        const int32_t handle = player_peds::Create(slot, pos, model.c_str());
        if (PedExists(handle)) {
            ped = {};
            ped.handle = handle;
            ped.slot = slot;
            ped.police_ignore = true;
            Invoke<void>(native::SET_POLICE_IGNORE_PLAYER, slot, true);
            if (hash != Invoke<uint32_t>(native::GET_HASH_KEY, "player").value_or(0)) {
                Invoke<void>(native::SET_CHAR_DEFAULT_COMPONENT_VARIATION, handle);
            }
            common::logging::LogInfo("Partner " + std::to_string(id + 1) + " is game player " + std::to_string(slot) +
                                     ", driven by their own controls.");
        } else {
            if (handle) player_peds::Remove(slot);
            partner_controls_[id].failed = true;
            common::logging::LogWarn("Partner " + std::to_string(id + 1) + " stays a pedestrian copy: " + player_peds::LastError());
        }
    }
    if (!ped.slot) {
        constexpr int32_t civilian_male = 4;
        Invoke<void>(native::CREATE_CHAR, civilian_male, hash, pos.x, pos.y, pos.z, &ped.handle, true);
    }
    Invoke<void>(native::MARK_MODEL_AS_NO_LONGER_NEEDED, hash);
    if (!PedExists(ped.handle)) return false;
    Invoke<void>(native::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS, ped.handle, true); // Block unsolicited AI events.
    Invoke<void>(native::SET_CHAR_CANT_BE_DRAGGED_OUT, ped.handle, true); // F next to a partner's car = ride along, not jack
    ped.damage_mode = -1;
    ApplyDamageMode(ped);
    Invoke<void>(native::SET_CHAR_HEADING, ped.handle, HeadingDegrees(heading));
    ApplySeat(id);
    if (partner_hidden_[id]) ApplyPartnerVisibility(id); // respawned during a cutscene
    return true;
}

void RageGameBridge::LockRagdoll(RemotePed& ped, bool locked) {
    if (!ped.slot) return;
    // Locking also stands up one that is falling.
    if (locked && ped.ragdoll_locked && !Invoke<bool>(native::IS_PED_RAGDOLL, ped.handle).value_or(false)) return;
    if (!locked && !ped.ragdoll_locked) return;
    Invoke<void>(native::UNLOCK_RAGDOLL, ped.handle, !locked);
    ped.ragdoll_locked = locked;
}

void RageGameBridge::UpdateRemotePed(common::PlayerId id, const Vec3& pos, const Vec3& speed,
                                    float heading, float pitch, uint16_t flags) {
    auto& ped = remote_peds_[id];
    auto& heard = timeline_.partners[id];
    heard.said = pos;
    heard.said_flags = flags;
    heard.heard = true;
    if (!PedExists(ped.handle)) return;
    if ((flags & PlayerAnimFlag::Ragdoll) == 0) LockRagdoll(ped, true);
    if (const int32_t car = CurrentCar(ped.handle)) {
        FreezePartner(ped, false);
        if (!remote_seats_[id].vehicle && (flags & PlayerAnimFlag::InVehicle) == 0) { // the partner is out already
            if (ped.slot) SteerPartner(id, PartnerRole::Idle);
            if (ped.seat_exit.PutOutside((flags & PlayerAnimFlag::Ragdoll) != 0, game_time_ms_)) {
                Invoke<void>(native::WARP_CHAR_FROM_CAR_TO_COORD, ped.handle, pos.x, pos.y, pos.z);
                Invoke<void>(native::SET_CHAR_COORDINATES_NO_OFFSET, ped.handle, pos.x, pos.y, pos.z);
                ped.seat_exit.Reset();
            }
            return;
        }
        if (ped.slot) SteerPartner(id, GetSeat(car, ped.handle) == 0 ? PartnerRole::Driver : PartnerRole::Idle);
        UpdateRemoteDriveBy(ped, heading, pitch, flags);
        return;
    }
    ped.seat_exit.Reset();
    if (!ped.slot && WantsRealPlayer(id) && !remote_seats_[id].vehicle && FreePlayerSlot()) {
        DespawnRemotePed(id); // their controls arrive now: spawned again as a real player
        return;
    }
    if (ped.slot && !remote_seats_[id].vehicle) {
        // The ground is loaded only around the local player: far away a real player would fall through it.
        Vec3 me{};
        Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &me.x, &me.y, &me.z);
        const bool far_away = HorizontalDistance(pos, me) > (ped.frozen ? kPartnerThawDistance : kPartnerFreezeDistance);
        FreezePartner(ped, far_away || partner_hidden_[id]);
        if (ped.frozen) {
            SteerPartner(id, PartnerRole::Idle);
            if (game_time_ms_ - ped.last_frozen_move_ms >= 250) {
                ped.last_frozen_move_ms = game_time_ms_;
                Invoke<void>(native::SET_CHAR_COORDINATES_NO_OFFSET, ped.handle, pos.x, pos.y, pos.z);
            }
            return;
        }
    } else {
        FreezePartner(ped, false);
    }
    // Reload: empty the replica's clip on the rising edge; its AI reloads (it has plenty of reserve ammo).
    const bool reloading = (flags & PlayerAnimFlag::Reloading) != 0 && (flags & PlayerAnimFlag::InVehicle) == 0;
    if (reloading && !ped.reloading && ped.weapon != 0 && ped.weapon != UINT32_MAX && ped.emptied_weapon == 0) {
        Invoke<void>(native::SET_AMMO_IN_CLIP, ped.handle, ped.weapon, uint32_t{0});
    }
    ped.reloading = reloading;
    ped.driveby = false;
    if (ped.emptied_weapon != 0) { // back on foot: refill the weapon the drive-by emptied
        Invoke<void>(native::SET_CHAR_AMMO, ped.handle, ped.emptied_weapon, uint32_t{9999});
        ped.emptied_weapon = 0;
    }
    if (remote_seats_[id].vehicle) {
        ApplySeat(id);
        if (ped.slot) SteerPartner(id, PartnerRole::Idle); // walking would cancel getting in
        // Seated, or walking up to the door with the enter-car animation: leave the ped alone.
        if (CurrentCar(ped.handle) || ped.entering_since_ms != 0) return;
    }

    Vec3 current;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, ped.handle, &current.x, &current.y, &current.z)) return;
    heard.max_gap = std::max(heard.max_gap, std::sqrt((pos.x - current.x) * (pos.x - current.x) +
                                                      (pos.y - current.y) * (pos.y - current.y) +
                                                      (pos.z - current.z) * (pos.z - current.z)));
    const bool in_vehicle = (flags & PlayerAnimFlag::InVehicle) != 0;
    const bool moving = (flags & PlayerAnimFlag::Moving) != 0 && !in_vehicle;
    const bool jumping = (flags & PlayerAnimFlag::Jumping) != 0 && !in_vehicle;
    const bool crouching = (flags & PlayerAnimFlag::Crouching) != 0 && !in_vehicle;
    const bool swimming = (flags & PlayerAnimFlag::Swimming) != 0;
    const bool gun_out = ped.weapon != UINT32_MAX && ped.weapon > kLastMeleeWeapon;
    // A real player walks, climbs and fights by its own controls. What aims with the camera, or takes cover, is done
    // with tasks as for a pedestrian.
    const bool by_controls = ped.slot != 0 && !in_vehicle && (flags & PlayerAnimFlag::InCover) == 0 &&
        !(gun_out && (flags & (PlayerAnimFlag::Aiming | PlayerAnimFlag::Shooting)) != 0) &&
        partner_controls_[id].playback.Started() &&
        (!partner_controls_[id].playback.Stale() || HorizontalDistance(pos, current) < 2.0f); // moving, but no controls
    const float horizontal = HorizontalDistance(pos, current);
    const float vertical = std::fabs(pos.z - current.z);
    const auto degrees = HeadingDegrees(heading);
    const auto game_ms = game_time_ms_;

    // Teleport only on real divergence: re-placing a ped every frame freezes its animation.
    // In a vehicle we have no replica of yet, keep the ped glued to the position until it appears.
    const float snap_distance = in_vehicle ? 1.5f : (moving || (flags & PlayerAnimFlag::Ragdoll)) ? 6.0f : 1.0f;
    const bool falling = (flags & PlayerAnimFlag::Ragdoll) != 0;
    const float snap_height = jumping || falling ? 5.0f : swimming ? 3.0f : 2.0f; // airborne/bobbing peds differ in Z
    bool snapped = false;
    if ((!by_controls || falling) && (horizontal > snap_distance || vertical > snap_height)) {
        snapped = Invoke<void>(native::SET_CHAR_COORDINATES_NO_OFFSET, ped.handle, pos.x, pos.y, pos.z);
        if (snapped && falling) ped.ragdoll = false; // falls again from there, at the partner's speed
    }

    // Ragdoll (Euphoria): fall when the player falls, get up when they do; physics moves the body.
    const bool ragdoll = (flags & PlayerAnimFlag::Ragdoll) != 0 && !in_vehicle;
    if (ragdoll) {
        if (!ped.ragdoll) LockRagdoll(ped, false);
        if (!ped.ragdoll) {
            Invoke<void>(native::SET_CHAR_VELOCITY, ped.handle, speed.x, speed.y, speed.z);
            Invoke<bool>(native::SWITCH_PED_TO_RAGDOLL, ped.handle, int32_t{1000}, int32_t{3000}, false, false, false, false);
        }
        ped.ragdoll = true;
        ped.moving = false;
        ped.aiming = false;
        if (ped.slot) SteerPartner(id, PartnerRole::Idle);
        return;
    }
    if (ped.ragdoll) {
        Invoke<void>(native::SWITCH_PED_TO_ANIMATED, ped.handle, true);
        ped.ragdoll = false;
    }

    // Cover: take cover where the player did and hold it (no walk/aim tasks) until they leave it.
    // TASK_PUT_CHAR_DIRECTLY_INTO_COVER(int ped, float x, float y, float z, int time): checked in the CE handler.
    // Firing from it, they lean out: the copy stands up to aim and fire (below), then goes back.
    const bool in_cover = ped.cover.StayDown((flags & PlayerAnimFlag::InCover) != 0 && !in_vehicle,
                                             ped.weapon != 0 && ped.weapon != UINT32_MAX &&
                                                 (flags & (PlayerAnimFlag::Aiming | PlayerAnimFlag::Shooting)) != 0, game_ms);
    if (in_cover) {
        if (!ped.in_cover || snapped) {
            Invoke<void>(native::TASK_PUT_CHAR_DIRECTLY_INTO_COVER, ped.handle, pos.x, pos.y, pos.z, int32_t{600000});
        }
        ped.in_cover = true;
        ped.moving = false;
        ped.aiming = false;
        if (ped.slot) SteerPartner(id, PartnerRole::Idle);
        return;
    }
    if (ped.in_cover) {
        Invoke<void>(native::CLEAR_CHAR_TASKS, ped.handle);
        ped.in_cover = false;
    }

    // Crouch: refresh a timed duck while the player stays crouched; cancel it when they stand up.
    if (crouching && (!ped.crouching || game_ms - ped.last_duck_ms >= 1000)) {
        Invoke<void>(native::SET_CHAR_DUCKING_TIMED, ped.handle, int32_t{1500});
        ped.last_duck_ms = game_ms;
    } else if (!crouching && ped.crouching) {
        Invoke<void>(native::SET_CHAR_DUCKING_TIMED, ped.handle, int32_t{0});
    }
    ped.crouching = crouching;

    if (by_controls) {
        if (ped.moving || ped.aiming) Invoke<void>(native::CLEAR_CHAR_TASKS, ped.handle); // back to its controls
        ped.moving = ped.aiming = ped.jumping = false;
        SteerPartner(id, gun_out ? PartnerRole::OnFootWithGun : PartnerRole::OnFoot);
        return;
    }
    if (ped.slot) SteerPartner(id, PartnerRole::Idle);

    // Jump: start the jump on the rising edge, then let physics carry the ped until it lands.
    if (jumping) {
        if (!ped.jumping && !Invoke<bool>(native::IS_CHAR_IN_AIR, ped.handle).value_or(false)) {
            Invoke<void>(native::TASK_JUMP, ped.handle, true);
        }
        ped.jumping = true;
        ped.moving = false;
        ped.aiming = false;
        return;
    }
    ped.jumping = false;

    const bool aiming = !in_vehicle && !swimming && ped.weapon != 0 && ped.weapon != UINT32_MAX &&
        (flags & (PlayerAnimFlag::Aiming | PlayerAnimFlag::Shooting)) != 0;
    if (aiming && (flags & PlayerAnimFlag::Shooting)) ShowRemoteShot(ped, current, heading, pitch);
    constexpr float aim_range = 20.0f;
    const float horizontal_range = std::cos(pitch) * aim_range;
    const Vec3 aim_target{pos.x - std::sin(heading) * horizontal_range, pos.y + std::cos(heading) * horizontal_range,
                          pos.z + std::sin(pitch) * aim_range + 0.9f};
    const auto aim_age = game_ms - ped.last_aim_ms;
    const bool aim_changed = aiming && (aim_age >= 220 && (HorizontalDistance(aim_target, ped.last_aim_target) > 1.2f ||
        std::fabs(aim_target.z - ped.last_aim_target.z) > 0.8f));

    if (!moving) {
        if (aiming) {
            if (!ped.aiming || ped.moving || aim_changed || aim_age >= 550) {
                Invoke<void>(native::TASK_AIM_GUN_AT_COORD, ped.handle, aim_target.x, aim_target.y, aim_target.z, uint32_t{850});
                ped.last_aim_ms = game_ms;
                ped.last_aim_target = aim_target;
            }
        } else if (ped.moving || ped.aiming) {
            Invoke<void>(native::CLEAR_CHAR_TASKS, ped.handle);
        }
        // Turn in place only when it is noticeable, so the idle animation keeps playing.
        float current_heading = degrees;
        Invoke<void>(native::GET_CHAR_HEADING, ped.handle, &current_heading);
        if (!aiming && (snapped || HeadingDifference(current_heading, degrees) > 8.0f)) { // aim task turns it
            Invoke<void>(native::SET_CHAR_HEADING, ped.handle, degrees);
        }
        ped.moving = false;
        ped.aiming = aiming;
        return;
    }

    // Walk/run/sprint towards where the player will be shortly; the task turns the ped itself.
    // Re-issue the task only when the target really moved, so the locomotion animation is not restarted.
    const float ground_speed = std::hypot(speed.x, speed.y);
    const bool sprinting = (flags & PlayerAnimFlag::Sprinting) || (ped.moving && ped.gait == 4 && ground_speed > 4.15f);
    const bool running = ground_speed > (ped.gait == 3 ? 1.8f : 2.2f);
    const int32_t gait = sprinting ? 4 : running ? 3 : 2;
    constexpr float lookahead_s = 1.0f;
    const Vec3 target{pos.x + speed.x * lookahead_s, pos.y + speed.y * lookahead_s, pos.z};
    const auto task_age = game_ms - ped.last_task_ms;
    if (snapped || !ped.moving || aiming != ped.aiming || aim_changed || (task_age >= 160 && (gait != ped.gait ||
        NeedsNewPedTarget(current, ped.last_target, target, speed))) || task_age >= 1650) {
        if (aiming) {
            Invoke<void>(native::TASK_GO_TO_COORD_WHILE_AIMING, ped.handle, target.x, target.y, target.z,
                         std::min(gait, 3), 0.35f, 0.8f, int32_t{0}, aim_target.x, aim_target.y, aim_target.z, false);
            ped.last_aim_ms = game_ms;
            ped.last_aim_target = aim_target;
        } else {
            Invoke<void>(native::TASK_GO_STRAIGHT_TO_COORD, ped.handle, target.x, target.y, target.z, gait, uint32_t{2000});
        }
        ped.last_task_ms = game_ms;
        ped.last_target = target;
        ped.gait = gait;
    }
    ped.moving = true;
    ped.aiming = aiming;
}

void RageGameBridge::UpdateRemoteDriveBy(RemotePed& ped, float heading, float pitch, uint16_t flags) {
    const uint32_t weapon = ped.wanted_weapon;
    const bool driveby = (flags & PlayerAnimFlag::DriveBy) != 0 && weapon != 0;
    const auto game_ms = game_time_ms_;
    if (!driveby) {
        if (ped.driveby) {
            Invoke<void>(native::CLEAR_CHAR_TASKS, ped.handle); // back to sitting; ApplySeat re-seats if needed
            ped.driveby = false;
        }
        return;
    }
    // Visual only: the replica leans out and aims where the partner aims. The game's AI refuses a drive-by
    // with an empty gun (rev. 38 test: nothing showed), so the weapon keeps its ammo and the task's shot
    // rate is 0: it aims without firing. The partner's own hits arrive through the damage events (rule 7),
    // and the tracer below shows their shots.
    if (!ped.driveby) {
        Invoke<void>(native::SET_CHAR_WILL_DO_DRIVEBYS, ped.handle, true);
        if (!Invoke<bool>(native::HAS_CHAR_GOT_WEAPON, ped.handle, weapon).value_or(false)) {
            Invoke<void>(native::GIVE_WEAPON_TO_CHAR, ped.handle, weapon, uint32_t{9999}, false);
        }
        if (ped.emptied_weapon != 0) { // a weapon emptied by an older drive-by: refill it
            Invoke<void>(native::SET_CHAR_AMMO, ped.handle, ped.emptied_weapon, uint32_t{9999});
            ped.emptied_weapon = 0;
        }
        Invoke<void>(native::SET_CURRENT_CHAR_WEAPON, ped.handle, weapon, true);
        ped.weapon = weapon;
    }
    constexpr float aim_range = 25.0f;
    Vec3 pos;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, ped.handle, &pos.x, &pos.y, &pos.z)) return;
    const float horizontal_range = std::cos(pitch) * aim_range;
    const Vec3 target{pos.x - std::sin(heading) * horizontal_range, pos.y + std::cos(heading) * horizontal_range,
                      pos.z + std::sin(pitch) * aim_range + 0.5f};
    const auto age = game_ms - ped.last_driveby_ms;
    const bool moved = HorizontalDistance(target, ped.last_driveby_target) > 2.0f ||
        std::fabs(target.z - ped.last_driveby_target.z) > 1.0f;
    if (!ped.driveby || (moved && age >= 250) || age >= 1500) {
        // TASK_DRIVE_BY(ped, target ped, target vehicle, x, y, z, angle, ..., shot rate): coordinate target,
        // full arc, shot rate 0 (aim only).
        Invoke<void>(native::TASK_DRIVE_BY, ped.handle, int32_t{0}, int32_t{0}, target.x, target.y, target.z,
                     360.0f, int32_t{0}, false, int32_t{0});
        ped.last_driveby_ms = game_ms;
        ped.last_driveby_target = target;
    }
    ped.driveby = true;
    if (flags & PlayerAnimFlag::Shooting) ShowRemoteShot(ped, pos, heading, pitch);
}

void RageGameBridge::ShowRemoteShot(RemotePed& ped, const Vec3& from, float heading, float pitch) {
    // Visual only: a tracer + impact with zero damage. The partner's real hits arrive through the damage
    // events, so firing real bullets here would count every hit twice.
    const uint32_t interval = ShotIntervalMs(ped.wanted_weapon);
    if (interval == 0 || game_time_ms_ - ped.last_tracer_ms < interval) return;
    ped.last_tracer_ms = game_time_ms_;
    const Vec3 dir{-std::sin(heading) * std::cos(pitch), std::cos(heading) * std::cos(pitch), std::sin(pitch)};
    const Vec3 muzzle{from.x + dir.x * 0.9f, from.y + dir.y * 0.9f, from.z + 0.55f + dir.z * 0.9f}; // clear of the body
    constexpr float range = 60.0f;
    Invoke<void>(native::FIRE_SINGLE_BULLET, muzzle.x, muzzle.y, muzzle.z, muzzle.x + dir.x * range,
                 muzzle.y + dir.y * range, muzzle.z + dir.z * range, uint32_t{0});
    // The shot's sound and muzzle flash (and the people around reacting to gunfire): FIRE_SINGLE_BULLET has
    // none. As in sa-coop the copy fires its own gun, but up into the sky along its aim, so the round hits
    // nothing here: the partner's hits already arrive through the damage events and must not count twice.
    if (!PedExists(ped.handle) || ped.weapon != ped.wanted_weapon || ped.weapon == 0) return;
    uint32_t ammo = 0;
    Invoke<void>(native::GET_AMMO_IN_CHAR_WEAPON, ped.handle, ped.weapon, &ammo);
    if (ammo < 100) Invoke<void>(native::SET_CHAR_AMMO, ped.handle, ped.weapon, uint32_t{9999});
    constexpr float kSkyPitch = 1.2f; // ~70 degrees up
    constexpr float kSkyRange = 200.0f;
    const Vec3 sky{from.x - std::sin(heading) * std::cos(kSkyPitch) * kSkyRange,
                   from.y + std::cos(heading) * std::cos(kSkyPitch) * kSkyRange, from.z + std::sin(kSkyPitch) * kSkyRange};
    Invoke<void>(native::FIRE_PED_WEAPON, ped.handle, sky.x, sky.y, sky.z);
}

namespace {
constexpr int kTestPlayerSlot = 1;
constexpr uint32_t kTestPlayerLifetimeMs = 120000;
constexpr uint32_t kTestPlayerRemoveDelayMs = 500;
constexpr uint32_t kRoomCheckMs = 100;
// The game keeps the ground solid only around the local player: at ~268 m the test player fell through it.
constexpr float kTestPlayerMaxDistance = 150.0f;
} // namespace

bool RageGameBridge::SetTestPlayer(bool enabled) {
    if (!enabled) {
        if (test_player_.handle) EndTestPlayer("switched off");
        return true;
    }
    if (test_player_.remove_ms) DeleteTestPlayer(); // pressed again before the old one was gone
    if (test_player_.handle) return true;
    if (std::ranges::any_of(remote_peds_, [](const auto& ped) { return ped.slot == kTestPlayerSlot; }) ||
        std::ranges::any_of(leaving_players_, [](const auto& player) { return player.slot == kTestPlayerSlot; })) {
        common::logging::LogWarn("Test player: a partner is using its place.");
        return false;
    }
    if (!local_ped_ || local_car_ || IsRespawning()) {
        common::logging::LogWarn("Test player: needs the local player on foot.");
        return false;
    }
    if (!player_peds::Available()) {
        common::logging::LogWarn("Test player: " + (player_peds::LastError().empty() ? std::string("engine not ready yet.")
                                                                                     : player_peds::LastError()));
        return false;
    }
    Vec3 here{};
    float degrees = 0.0f;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &here.x, &here.y, &here.z) ||
        !Invoke<void>(native::GET_CHAR_HEADING, local_ped_, &degrees)) {
        return false;
    }
    // Two metres to the local player's right (GTA IV heading: 0 = north, counter-clockwise).
    const float heading = degrees * std::numbers::pi_v<float> / 180.0f;
    const Vec3 at{here.x + std::cos(heading) * 2.0f, here.y + std::sin(heading) * 2.0f, here.z};
    const int32_t handle = player_peds::Create(kTestPlayerSlot, at);
    if (!handle || !PedExists(handle)) {
        common::logging::LogWarn("Test player: could not be created. " + player_peds::LastError());
        if (handle) player_peds::Remove(kTestPlayerSlot);
        return false;
    }
    test_player_.handle = handle;
    test_player_.until_ms = game_time_ms_ + kTestPlayerLifetimeMs;
    test_player_.next_report_ms = game_time_ms_ + 5000;
    test_player_.controls.Clear();
    Invoke<void>(native::SET_CHAR_HEADING, handle, degrees);
    // Created beside a player who is indoors: same room, or the game would not draw him.
    if (const auto mine = ReadRoom(local_ped_); mine.room_key && ReadRoom(handle).interior_at == mine.interior_at) {
        Invoke<void>(native::SET_ROOM_FOR_CHAR_BY_KEY, handle, mine.room_key);
    }
    common::logging::LogInfo("Test player: game player " + std::to_string(kTestPlayerSlot) +
                             " repeats your controls 1 s later for 2 minutes. Do not save the game while it exists.");
    return true;
}

void RageGameBridge::EndTestPlayer(const char* why) {
    common::logging::LogInfo(std::string("Test player: removed (") + why + "); " +
                             std::to_string(player_peds::InputCalls(kTestPlayerSlot)) + " input frames played.");
    // Hidden now, deleted a moment later: the game may still be drawing him (deleting him at once after the
    // fault in the rev. 55 test crashed the drawing code).
    if (PedExists(test_player_.handle)) Invoke<void>(native::SET_CHAR_VISIBLE, test_player_.handle, false);
    player_peds::ClearPad(kTestPlayerSlot);
    test_player_.leaving = test_player_.handle;
    test_player_.handle = 0;
    test_player_.remove_ms = std::max<uint32_t>(1, game_time_ms_ + kTestPlayerRemoveDelayMs);
}

void RageGameBridge::DeleteTestPlayer() {
    player_peds::Remove(kTestPlayerSlot);
    test_player_ = {};
}

RageGameBridge::RoomInfo RageGameBridge::ReadRoom(int32_t ped) const {
    RoomInfo out;
    if (!PedExists(ped)) return out;
    Invoke<void>(native::GET_INTERIOR_FROM_CHAR, ped, &out.interior);
    Invoke<void>(native::GET_KEY_FOR_CHAR_IN_ROOM, ped, &out.room_key);
    Vec3 at{};
    if (Invoke<void>(native::GET_CHAR_COORDINATES, ped, &at.x, &at.y, &at.z)) {
        Invoke<void>(native::GET_INTERIOR_AT_COORDS, at.x, at.y, at.z, &out.interior_at);
    }
    return out;
}

// Only logs. The game moves him between rooms itself. Never force a room from the interior at his position: that is
// the building's bounding box, pavement included (rev. 57 marked him indoors while he stood in the street).
void RageGameBridge::LogTestPlayerRoom(uint32_t now) {
    if (now < test_player_.next_room_check_ms) return;
    test_player_.next_room_check_ms = now + kRoomCheckMs;
    const auto his = ReadRoom(test_player_.handle);
    const auto mine = ReadRoom(local_ped_);
    if (his.interior != test_player_.room.interior || his.room_key != test_player_.room.room_key ||
        his.interior_at != test_player_.room.interior_at) {
        test_player_.room = his;
        char text[200]{};
        std::snprintf(text, sizeof(text), "Test player: room 0x%08X of interior %d, interior at his position %d; me: room 0x%08X of %d.",
                      his.room_key, his.interior, his.interior_at, mine.room_key, mine.interior);
        common::logging::LogInfo(text);
    }
}

bool RageGameBridge::ReadCameraYaw(float& degrees) const {
    int32_t cam = 0;
    float pitch = 0.0f, roll = 0.0f;
    Invoke<void>(native::GET_GAME_CAM, &cam);
    return cam && Invoke<void>(native::GET_CAM_ROT, cam, &pitch, &roll, &degrees) && std::isfinite(degrees);
}

bool RageGameBridge::ReadWalkCamera(int slot, float& degrees) const {
    return player_peds::ReadWalkCamera(slot, degrees) || ReadCameraYaw(degrees);
}

bool RageGameBridge::ReadLocalControls(common::protocol::PlayerControlFrame& out) {
    PadFrame pad{};
    if (!local_ped_ || !player_peds::ReadLocalPad(pad) ||
        !Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &out.position.x, &out.position.y, &out.position.z)) return false;
    // Scenes and menus that take the controls away: the player stands there whatever is pressed.
    const bool in_control = player_index_ >= 0 && Invoke<bool>(native::IS_PLAYER_CONTROL_ON, player_index_).value_or(false);
    PackControls(in_control ? pad : NeutralPad(), out);
    Invoke<void>(native::GET_CHAR_HEADING, local_ped_, &out.heading_deg);
    out.states = static_cast<uint16_t>(ReadPedStates(local_ped_, out.speed));
    out.has_camera = ReadWalkCamera(0, out.camera_deg);
    Invoke<void>(native::GET_KEY_FOR_CHAR_IN_ROOM, local_ped_, &out.room_key);
    return true;
}

void RageGameBridge::EnterRoom(int32_t handle, uint32_t room_key) {
    uint32_t room = 0;
    Invoke<void>(native::GET_KEY_FOR_CHAR_IN_ROOM, handle, &room);
    if (room == room_key) return;
    if (room_key) Invoke<void>(native::SET_ROOM_FOR_CHAR_BY_KEY, handle, room_key);
    else Invoke<void>(native::CLEAR_ROOM_FOR_CHAR, handle);
}

void RageGameBridge::PlaceOnPath(int32_t handle, const PathSample& to) {
    Invoke<void>(native::SET_CHAR_COORDINATES_NO_OFFSET, handle, to.position.x, to.position.y, to.position.z);
    Invoke<void>(native::SET_CHAR_HEADING, handle, to.heading_deg);
    EnterRoom(handle, to.room_key); // the one the leader was in at that very spot
}

// The same path as a partner's controls (packed, played back, steered), a second late: what works here works there.
void RageGameBridge::SteerTestPlayer(uint32_t now) {
    common::protocol::PlayerControlFrame mine;
    if (ReadLocalControls(mine)) {
        mine.time_ms = now;
        test_player_.controls.Push({mine}, now);
    } else {
        mine.position = {1e6f, 1e6f, 0.0f}; // no local character: nobody to bump into
    }
    const int32_t handle = test_player_.handle;
    PathFollower::Self self;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, handle, &self.position.x, &self.position.y, &self.position.z)) return;
    self.states = ReadPedStates(handle, self.speed);
    self.has_camera = ReadWalkCamera(kTestPlayerSlot, self.camera_deg);
    self.leader_now = mine.position;
    const auto due = test_player_.controls.Step(now, self.position, self.states);
    if (!due) return;
    const auto step = test_player_.follower.Step(*due, self, now);
    test_player_.gap = step.gap;
    test_player_.max_gap = std::max(test_player_.max_gap, step.gap);
    if (step.place != PathFollower::Place::No) {
        const auto& to = due->path;
        PlaceOnPath(handle, to);
        ++test_player_.placed;
        char text[200]{};
        std::snprintf(text, sizeof(text), "Test player: put back on my path (%s), %.1f m away, from (%.1f, %.1f, %.1f) to (%.1f, %.1f, %.1f).",
                      step.place == PathFollower::Place::Stuck ? "stuck" : "too far", step.gap, self.position.x,
                      self.position.y, self.position.z, to.position.x, to.position.y, to.position.z);
        common::logging::LogInfo(text);
    }
    player_peds::SetPad(kTestPlayerSlot, step.pad);
    timeline_.test_pad.Add(step.pad);
}

void RageGameBridge::TickTestPlayer(uint32_t now) {
    if (test_player_.remove_ms && now >= test_player_.remove_ms) DeleteTestPlayer();
    if (!test_player_.handle) return;
    if (player_peds::Broken()) return EndTestPlayer("engine fault, see above");
    if (!player_peds::Exists(kTestPlayerSlot) || !PedExists(test_player_.handle)) return EndTestPlayer("gone from the game");
    if (now >= test_player_.until_ms) return EndTestPlayer("2 minutes are up");
    Vec3 here{};
    Vec3 there{};
    if (local_ped_ && Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &here.x, &here.y, &here.z) &&
        Invoke<void>(native::GET_CHAR_COORDINATES, test_player_.handle, &there.x, &there.y, &there.z) &&
        std::hypot(here.x - there.x, here.y - there.y) > kTestPlayerMaxDistance) {
        return EndTestPlayer("too far from you: the ground is not loaded there");
    }
    if (local_ped_) LogTestPlayerRoom(now);
    SteerTestPlayer(now);
    if (now >= test_player_.next_report_ms) {
        test_player_.next_report_ms = now + 5000;
        Vec3 at{};
        Invoke<void>(native::GET_CHAR_COORDINATES, test_player_.handle, &at.x, &at.y, &at.z);
        char text[200]{};
        std::snprintf(text, sizeof(text), "Test player: %u input frames played so far, at (%.1f, %.1f, %.1f).",
                      static_cast<unsigned>(player_peds::InputCalls(kTestPlayerSlot)), at.x, at.y, at.z);
        common::logging::LogInfo(text);
    }
}

// ---- Partners as real game players ------------------------------------------------------------
namespace {
constexpr int kPartnerSlots = common::kMaxPlayers - 1; // game slots 1..3; 0 is the local player
constexpr uint32_t kPartnerRemoveDelayMs = 500;
constexpr uint64_t kControlsAliveMs = 3000; // no packet for this long: the partner's build or relay does not send them
uint64_t SteadyMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
} // namespace

void RageGameBridge::ApplyRemoteControls(common::PlayerId id, const std::vector<common::protocol::PlayerControlFrame>& frames,
                                         uint64_t receive_ms) {
    if (id >= partner_controls_.size()) return;
    auto& controls = partner_controls_[id];
    controls.playback.Push(frames, static_cast<uint32_t>(receive_ms));
    controls.last_ms = receive_ms;
}

bool RageGameBridge::WantsRealPlayer(common::PlayerId id) const {
    const auto& controls = partner_controls_[id];
    return !controls.failed && controls.last_ms != 0 && SteadyMs() < controls.last_ms + kControlsAliveMs && player_peds::Available();
}

int RageGameBridge::FreePlayerSlot() const {
    for (int slot = 1; slot <= kPartnerSlots; ++slot) {
        const bool test = slot == kTestPlayerSlot && (test_player_.handle || test_player_.remove_ms);
        const bool partner = std::ranges::any_of(remote_peds_, [slot](const auto& ped) { return ped.slot == slot; });
        const bool leaving = std::ranges::any_of(leaving_players_, [slot](const auto& p) { return p.slot == slot; });
        if (!test && !partner && !leaving) return slot;
    }
    return 0;
}

void RageGameBridge::FreezePartner(RemotePed& ped, bool freeze) {
    if (!ped.slot || ped.frozen == freeze) return;
    ped.frozen = freeze;
    Invoke<void>(native::FREEZE_CHAR_POSITION, ped.handle, freeze);
    ped.last_frozen_move_ms = 0;
    ped.start_on_path = true;
    ped.follower = {};
}

bool RageGameBridge::SteerPartner(common::PlayerId id, PartnerRole role) {
    auto& ped = remote_peds_[id];
    PathFollower::Self self;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, ped.handle, &self.position.x, &self.position.y, &self.position.z)) return false;
    self.states = ReadPedStates(ped.handle, self.speed);
    // Always played, so the time line goes on while a task or a seat has the character.
    const auto due = partner_controls_[id].playback.Step(static_cast<uint32_t>(SteadyMs()), self.position, self.states);
    if (!due || role == PartnerRole::Idle || role == PartnerRole::Driver) {
        ped.last_wanted = false;
        ped.driving = due ? PartnerPad(due->pad, role) : NeutralPad();
        player_peds::SetPad(ped.slot, ped.driving);
        return due.has_value();
    }
    if (ped.start_on_path) {
        ped.start_on_path = false;
        PlaceOnPath(ped.handle, due->path);
        self.position = due->path.position;
    }
    // The game moves players between rooms itself, but draws nobody indoors without one. The partner's own game says
    // whether that very spot is indoors.
    uint32_t room = 0;
    Invoke<void>(native::GET_KEY_FOR_CHAR_IN_ROOM, ped.handle, &room);
    if ((room == 0) == (due->path.room_key == 0) || HorizontalDistance(self.position, due->path.position) > 1.0f) {
        ped.wrong_room_since_ms = 0;
    } else if (ped.wrong_room_since_ms == 0) {
        ped.wrong_room_since_ms = std::max(1u, game_time_ms_);
    } else if (game_time_ms_ - ped.wrong_room_since_ms >= 1000) {
        ped.wrong_room_since_ms = 0;
        EnterRoom(ped.handle, due->path.room_key);
        common::logging::LogInfo("Partner " + std::to_string(id + 1) + (due->path.room_key ? ": put in the room they are in." : ": taken out of a room they left."));
    }
    self.has_camera = ReadWalkCamera(ped.slot, self.camera_deg);
    if (float script = 0.0f; self.has_camera && ReadCameraYaw(script)) ped.steering.Cameras(self.camera_deg, script);
    const float dx = self.position.x - ped.last_position.x, dy = self.position.y - ped.last_position.y;
    const float moved = std::hypot(dx, dy);
    if (ped.last_wanted && moved > 0.01f && moved < 1.0f) ped.steering.Moved(ped.last_wanted_deg, dx, dy);
    ped.last_position = self.position;
    self.leader_now = {1e6f, 1e6f, 0.0f}; // the partner's own body is not in this world
    ControlFrame frame = *due;
    frame.pad = PartnerPad(due->pad, role);
    const auto step = ped.follower.Step(frame, self, game_time_ms_);
    ped.gap = step.gap;
    ped.max_gap = std::max(ped.max_gap, step.gap);
    ped.last_wanted = step.wanted_speed > 1.0f && step.place == PathFollower::Place::No;
    ped.last_wanted_deg = step.wanted_deg;
    if (step.place != PathFollower::Place::No) {
        if (self.states & (timeline::Ragdoll | timeline::GettingUp)) { // up at once: the partner is
            Invoke<void>(native::SWITCH_PED_TO_ANIMATED, ped.handle, true);
            Invoke<void>(native::CLEAR_CHAR_TASKS_IMMEDIATELY, ped.handle);
        }
        PlaceOnPath(ped.handle, frame.path);
        ++ped.placed;
        char text[200]{};
        std::snprintf(text, sizeof(text), "Partner %d: put back on their path (%s), %.1f m away, at (%.1f, %.1f, %.1f).", id + 1,
                      step.place == PathFollower::Place::Stuck ? "stuck" : "too far", step.gap, frame.path.position.x,
                      frame.path.position.y, frame.path.position.z);
        common::logging::LogInfo(text);
    }
    player_peds::SetPad(ped.slot, step.pad);
    return true;
}

void RageGameBridge::TickPartnerPlayers(uint32_t now) {
    std::erase_if(leaving_players_, [now](const LeavingPlayer& player) {
        if (static_cast<int32_t>(now - player.remove_ms) < 0) return false;
        player_peds::Remove(player.slot);
        return true;
    });
    for (common::PlayerId id = 0; id < remote_peds_.size(); ++id) {
        if (!remote_peds_[id].slot) continue;
        // An engine fault, a loaded game: back to a pedestrian copy (spawned by the runtime).
        if (player_peds::Broken() || !player_peds::Exists(remote_peds_[id].slot) || !PedExists(remote_peds_[id].handle)) {
            common::logging::LogWarn("Partner " + std::to_string(id + 1) + "'s game player is gone; making a new copy.");
            DespawnRemotePed(id);
        }
    }
    UndoPartnerHits();
}

void RageGameBridge::DropPartnerPlayers() {
    for (const auto& player : leaving_players_) player_peds::Remove(player.slot);
    leaving_players_.clear();
    for (auto& ped : remote_peds_) {
        if (ped.slot) player_peds::Remove(ped.slot);
        ped.slot = 0;
    }
    guarded_health_ = 0;
}

// A car about to be deleted must not take a game player with it: the game's player table would keep a dead pointer.
void RageGameBridge::TakePlayersOutOf(int32_t car) {
    Vec3 at{};
    if (!CarExists(car) || !Invoke<void>(native::GET_CAR_COORDINATES, car, &at.x, &at.y, &at.z)) return;
    const auto take_out = [&](int32_t ped) {
        if (PedExists(ped) && CurrentCar(ped) == car) Invoke<void>(native::WARP_CHAR_FROM_CAR_TO_COORD, ped, at.x, at.y, at.z + 1.0f);
    };
    for (auto& ped : remote_peds_) {
        if (!ped.slot || !PedExists(ped.handle) || CurrentCar(ped.handle) != car) continue;
        take_out(ped.handle);
        ped.start_on_path = true; // beside the car, not on its roof
    }
    for (const auto& player : leaving_players_) take_out(player.handle);
    take_out(test_player_.handle);
    take_out(test_player_.leaving);
}

// A partner's character fights here too, but its hits count only through the damage events (friendly fire rule,
// and never twice).
void RageGameBridge::UndoPartnerHits() {
    uint32_t health = 0;
    if (!local_ped_ || !Invoke<void>(native::GET_CHAR_HEALTH, local_ped_, &health)) return;
    const auto now = static_cast<int32_t>(health);
    if (now > 0 && now < guarded_health_) {
        for (const auto& ped : remote_peds_) {
            if (!ped.slot || !Invoke<bool>(native::HAS_CHAR_BEEN_DAMAGED_BY_CHAR, local_ped_, ped.handle, false).value_or(false)) continue;
            Invoke<void>(native::SET_CHAR_HEALTH, local_ped_, static_cast<uint32_t>(guarded_health_));
            Invoke<void>(native::CLEAR_CHAR_LAST_DAMAGE_ENTITY, local_ped_);
            return;
        }
    }
    guarded_health_ = now;
}

// ---- Second-by-second timeline ----------------------------------------------------------------

namespace {
float Distance(const Vec3& a, const Vec3& b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}
} // namespace

void RageGameBridge::NoteTimelineFrame() {
    const uint64_t now = SteadyMs();
    if (timeline_.last_frame_ms != 0 && now >= timeline_.last_frame_ms) {
        const auto ms = static_cast<uint32_t>(std::min<uint64_t>(now - timeline_.last_frame_ms, 600000));
        timeline_.fastest_ms = std::min(timeline_.fastest_ms, ms);
        timeline_.slowest_ms = std::max(timeline_.slowest_ms, ms);
    }
    timeline_.last_frame_ms = now;
    ++timeline_.frames;
}

uint32_t RageGameBridge::ReadPedStates(int32_t ped, float& speed) const {
    using namespace timeline;
    speed = 0.0f;
    Vec3 velocity{};
    if (Invoke<void>(native::GET_CHAR_VELOCITY, ped, &velocity.x, &velocity.y, &velocity.z)) {
        speed = std::hypot(velocity.x, velocity.y);
    }
    if (Invoke<bool>(native::IS_CHAR_DEAD, ped).value_or(false)) return Dead;
    uint32_t states = 0;
    if (Invoke<bool>(native::IS_CHAR_INJURED, ped).value_or(false)) states |= Injured;
    if (Invoke<bool>(native::IS_CHAR_SHOOTING, ped).value_or(false)) states |= Shooting;
    if (CurrentCar(ped)) return states | InCar;
    if (speed > 0.25f) states |= Moving;
    if (speed > 4.5f) states |= Running;
    const auto check = [&](uint32_t hash, uint32_t bit) {
        if (Invoke<bool>(hash, ped).value_or(false)) states |= bit;
    };
    check(native::IS_CHAR_GETTING_IN_TO_A_CAR, GettingIn);
    check(native::IS_CHAR_IN_AIR, InAir);
    check(native::IS_PED_CLIMBING, Climbing);
    check(native::IS_PED_RAGDOLL, Ragdoll);
    check(native::IS_CHAR_GETTING_UP, GettingUp);
    check(native::IS_PED_IN_COVER, Cover);
    check(native::IS_CHAR_DUCKING, Ducking);
    check(native::IS_CHAR_SWIMMING, Swimming);
    check(native::IS_CHAR_IN_MELEE_COMBAT, Melee);
    check(native::IS_PED_JACKING, Jacking);
    return states;
}

void RageGameBridge::RecordTimelineFrame() {
    PadFrame pad{};
    if (player_peds::Available() && player_peds::ReadLocalPad(pad)) timeline_.local_pad.Add(pad);
    const auto note = [this](PedSecond& second, int32_t ped) {
        if (!PedExists(ped)) return;
        float speed = 0.0f;
        second.states |= ReadPedStates(ped, speed);
        second.max_speed = std::max(second.max_speed, speed);
        ++second.frames;
    };
    note(timeline_.local, local_ped_);
    if (test_player_.handle) note(timeline_.test, test_player_.handle);
    for (size_t id = 0; id < remote_peds_.size(); ++id) {
        if (remote_peds_[id].handle) note(timeline_.partners[id], remote_peds_[id].handle);
    }
}

std::string RageGameBridge::DescribePed(const char* label, int32_t ped, const PedSecond& second) const {
    Vec3 at{};
    float heading = 0.0f;
    if (!PedExists(ped) || !Invoke<void>(native::GET_CHAR_COORDINATES, ped, &at.x, &at.y, &at.z)) {
        return std::string("  ") + label + ": no character\n";
    }
    Invoke<void>(native::GET_CHAR_HEADING, ped, &heading);
    Vec3 velocity{};
    Invoke<void>(native::GET_CHAR_VELOCITY, ped, &velocity.x, &velocity.y, &velocity.z);
    uint32_t health = 0, armour = 0, weapon = 0;
    Invoke<void>(native::GET_CHAR_HEALTH, ped, &health);
    Invoke<void>(native::GET_CHAR_ARMOUR, ped, &armour);
    Invoke<bool>(native::GET_CURRENT_CHAR_WEAPON, ped, &weapon);
    char text[512]{};
    std::snprintf(text, sizeof(text),
                  "  %-8s at (%.1f, %.1f, %.1f) facing %s (%.0f deg) | speed %.1f m/s, max %.1f | seen: %s | "
                  "health %u, armour %u, weapon %u\n",
                  label, at.x, at.y, at.z, timeline::Compass(heading), heading, std::hypot(velocity.x, velocity.y),
                  second.max_speed, timeline::DescribeStates(second.states).c_str(), health, armour, weapon);
    const auto room = ReadRoom(ped);
    char place[200]{};
    std::snprintf(place, sizeof(place), "           place: %s (room 0x%08X of interior %d, interior at position %d) | %s, %s\n",
                  room.room_key ? "indoors" : "outside", room.room_key, room.interior, room.interior_at,
                  Invoke<bool>(native::IS_CHAR_VISIBLE, ped).value_or(false) ? "visible" : "HIDDEN",
                  Invoke<bool>(native::IS_CHAR_ON_SCREEN, ped).value_or(false) ? "on screen" : "off screen");
    return std::string(text) + place;
}

std::string RageGameBridge::TakeTimelineSecond() {
    std::string out;
    char line[640]{};
    if (timeline_.frames == 0) {
        out += "  no game frames this second\n";
    } else if (timeline_.fastest_ms == UINT32_MAX) {
        std::snprintf(line, sizeof(line), "  frames %u\n", timeline_.frames);
        out += line;
    } else {
        std::snprintf(line, sizeof(line), "  frames %u (fastest %u ms, slowest %u ms)\n", timeline_.frames,
                      timeline_.fastest_ms, timeline_.slowest_ms);
        out += line;
    }
    if (!local_ped_) {
        out += "  no local player (loading, respawning, a cutscene starting or between episodes)\n";
    } else {
        const bool paused = Invoke<bool>(native::IS_PAUSE_MENU_ACTIVE).value_or(false);
        const bool faded = Invoke<bool>(native::IS_SCREEN_FADED_OUT).value_or(false);
        const bool mission = Invoke<bool>(native::GET_MISSION_FLAG).value_or(false);
        const bool control = player_index_ >= 0 && Invoke<bool>(native::IS_PLAYER_CONTROL_ON, player_index_).value_or(false);
        uint32_t wanted = 0;
        if (player_index_ >= 0) Invoke<void>(native::STORE_WANTED_LEVEL, player_index_, &wanted);
        int32_t cam = 0;
        float pitch = 0.0f, roll = 0.0f, yaw = 0.0f;
        Invoke<void>(native::GET_GAME_CAM, &cam);
        const bool have_cam = cam && Invoke<void>(native::GET_CAM_ROT, cam, &pitch, &roll, &yaw);
        const std::string script = mission ? rage::NewestScriptName() : std::string();
        std::snprintf(line, sizeof(line),
                      "  game: episode %s | mission %s%s%s | player control %s | wanted %u | camera facing %s%s%s\n",
                      std::string(common::EpisodeCode(episode_guard_.ActiveEpisode())).c_str(), mission ? "on" : "off",
                      script.empty() ? "" : ", newest script ", script.c_str(), control ? "on" : "OFF", wanted,
                      have_cam ? timeline::Compass(yaw) : "?", paused ? " | PAUSE MENU" : "",
                      faded ? " | screen faded out" : "");
        out += line;
        out += DescribePed("me", local_ped_, timeline_.local);
        if (local_car_) {
            uint32_t model = 0;
            Invoke<void>(native::GET_CAR_MODEL, local_car_, &model);
            Vec3 velocity{};
            ReadCarWorldVelocity(local_car_, velocity);
            std::snprintf(line, sizeof(line), "           my vehicle: model 0x%08X, %.1f m/s\n", model,
                          std::hypot(velocity.x, velocity.y));
            out += line;
        }
        out += "           pressed: " + timeline::DescribePad(timeline_.local_pad) + "\n";
        if (test_player_.handle) {
            out += DescribePed("test", test_player_.handle, timeline_.test);
            Vec3 me{}, test{};
            Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &me.x, &me.y, &me.z);
            Invoke<void>(native::GET_CHAR_COORDINATES, test_player_.handle, &test.x, &test.y, &test.z);
            const uint32_t inputs = player_peds::InputCalls(kTestPlayerSlot);
            std::snprintf(line, sizeof(line), "           %.1f m from me | the game read its input %u times | played to it: ",
                          Distance(me, test), inputs >= timeline_.test_inputs_seen ? inputs - timeline_.test_inputs_seen : inputs);
            out += line;
            out += timeline::DescribePad(timeline_.test_pad) + "\n";
            std::snprintf(line, sizeof(line), "           path: %.1f m from where I was 1 s before, max %.1f this second | put back %u times\n",
                          test_player_.gap, test_player_.max_gap, test_player_.placed);
            out += line;
            test_player_.max_gap = test_player_.gap;
        }
        for (size_t id = 0; id < remote_peds_.size(); ++id) {
            const auto& heard = timeline_.partners[id];
            const int32_t handle = remote_peds_[id].handle;
            if (!handle && !heard.heard) continue;
            char label[16]{};
            std::snprintf(label, sizeof(label), "p%zu copy", id + 1);
            out += DescribePed(label, handle, heard);
            if (heard.heard) {
                Vec3 shown{};
                char gap_now[32] = "-";
                if (PedExists(handle) && Invoke<void>(native::GET_CHAR_COORDINATES, handle, &shown.x, &shown.y, &shown.z)) {
                    std::snprintf(gap_now, sizeof(gap_now), "%.1f m", Distance(shown, heard.said));
                }
                if (remote_peds_[id].slot) {
                    auto& real = remote_peds_[id];
                    const auto& playback = partner_controls_[id].playback;
                    std::snprintf(line, sizeof(line), "           real player %d by their controls: path %.1f m, max %.1f | put back %u times | waiting %u ms%s%s\n",
                                  real.slot, real.gap, real.max_gap, real.placed, playback.ExtraDelayMs(),
                                  playback.Stale() ? " | no controls arriving" : "", real.frozen ? " | held: far or hidden" : "");
                    out += line;
                    std::snprintf(line, sizeof(line), "           steering: went %.0f deg off its aim on average (%u frames), script camera up to %.0f deg off | back in its seat %u times\n",
                                  real.steering.AverageOff(), real.steering.off_count, real.steering.camera_gap, real.reseated);
                    out += line;
                    real.steering = {};
                    real.max_gap = real.gap;
                } else {
                    out += "           pedestrian copy moved by snapshots\n";
                }
                std::snprintf(line, sizeof(line), "           partner said: at (%.1f, %.1f, %.1f), %s | gap now %s, max %.1f m\n",
                              heard.said.x, heard.said.y, heard.said.z, timeline::DescribeSentFlags(heard.said_flags).c_str(),
                              gap_now, heard.max_gap);
                out += line;
            }
        }
        for (const auto& [net_id, vehicle] : vehicles_) {
            if (!vehicle.replica || !CarExists(vehicle.handle)) continue;
            Vec3 at{}, velocity{};
            Invoke<void>(native::GET_CAR_COORDINATES, vehicle.handle, &at.x, &at.y, &at.z);
            ReadCarWorldVelocity(vehicle.handle, velocity);
            const auto it = g_car_seconds.find(vehicle.handle);
            if (it == g_car_seconds.end()) {
                std::snprintf(line, sizeof(line), "  car %u copy at (%.1f, %.1f, %.1f), %.1f m/s | no driver input this second\n",
                              static_cast<unsigned>(net_id), at.x, at.y, at.z, std::hypot(velocity.x, velocity.y));
            } else {
                const auto& car = it->second;
                std::snprintf(line, sizeof(line),
                              "  car %u copy at (%.1f, %.1f, %.1f), %.1f m/s | driver said (%.1f, %.1f, %.1f), %.1f m/s | "
                              "gap now %.1f m, max %.1f m | %u teleports\n",
                              static_cast<unsigned>(net_id), at.x, at.y, at.z, std::hypot(velocity.x, velocity.y), car.said.x,
                              car.said.y, car.said.z, car.said_speed, Distance(at, car.said), car.max_gap, car.teleports);
                out += line;
                std::snprintf(line, sizeof(line), "           slope: copy %+.0f deg, driver %+.0f deg | orientation off by up to %.0f deg\n",
                              car.pitch, car.said_pitch, car.max_tilt_gap);
                if (car.driven) {
                    out += line;
                    std::snprintf(line, sizeof(line), "           controls the game had left in it: gas %.2f, brake %.2f, steer %.2f%s, engine %s, status %d | "
                                  "braked without the driver braking in %u of %u frames\n",
                                  car.found.gas, car.found.brake, car.found.steer, car.found.handbrake ? ", HANDBRAKE" : "",
                                  car.found.engine_on ? "on" : "off", car.found.status, car.held, car.frames);
                }
            }
            out += line;
        }
    }
    g_car_seconds.clear();
    const uint64_t last_frame = timeline_.last_frame_ms;
    const uint32_t inputs = player_peds::InputCalls(kTestPlayerSlot);
    timeline_ = {};
    timeline_.last_frame_ms = last_frame;
    timeline_.test_inputs_seen = inputs;
    return out;
}

void RageGameBridge::DespawnRemotePed(common::PlayerId id) {
    auto& ped = remote_peds_[id];
    if (ped.blip && Invoke<bool>(native::DOES_BLIP_EXIST, ped.blip).value_or(false)) {
        Invoke<void>(native::REMOVE_BLIP, ped.blip);
    }
    if (ped.slot) {
        if (PedExists(ped.handle)) {
            FreezePartner(ped, false);
            Vec3 at{};
            if (CurrentCar(ped.handle) && Invoke<void>(native::GET_CHAR_COORDINATES, ped.handle, &at.x, &at.y, &at.z)) {
                Invoke<void>(native::WARP_CHAR_FROM_CAR_TO_COORD, ped.handle, at.x, at.y, at.z + 1.0f);
            }
            Invoke<void>(native::SET_CHAR_VISIBLE, ped.handle, false);
        }
        player_peds::ClearPad(ped.slot);
        leaving_players_.push_back({ped.slot, ped.handle, game_time_ms_ + kPartnerRemoveDelayMs});
    } else if (PedExists(ped.handle)) {
        Invoke<void>(native::DELETE_CHAR, &ped.handle);
    }
    ped = {};
    remote_seats_[id] = {};
}

bool RageGameBridge::HasRemotePed(common::PlayerId id) const {
    return id < remote_peds_.size() && PedExists(remote_peds_[id].handle) &&
           !Invoke<bool>(native::IS_CHAR_DEAD, remote_peds_[id].handle).value_or(false); // a dead replica is respawned
}

// Replica peds never die locally: with friendly fire they get a large health pool that is
// topped up after every hit (the hit is reported to its owner instead); otherwise invincible.
constexpr uint32_t kReplicaHealth = 1000;

void RageGameBridge::ApplyDamageMode(RemotePed& ped) {
    const int8_t wanted = friendly_fire_ ? 1 : 0;
    if (!PedExists(ped.handle) || ped.damage_mode == wanted) return;
    if (friendly_fire_) {
        Invoke<void>(native::SET_CHAR_INVINCIBLE, ped.handle, false);
        Invoke<void>(native::SET_CHAR_SUFFERS_CRITICAL_HITS, ped.handle, false); // no one-shot headshots
        Invoke<void>(native::SET_CHAR_MAX_HEALTH, ped.handle, kReplicaHealth);
        Invoke<void>(native::SET_CHAR_HEALTH, ped.handle, kReplicaHealth);
        Invoke<void>(native::CLEAR_CHAR_LAST_DAMAGE_ENTITY, ped.handle);
    } else {
        Invoke<void>(native::SET_CHAR_INVINCIBLE, ped.handle, true);
    }
    ped.damage_mode = wanted;
}

void RageGameBridge::SetFriendlyFire(bool enabled) {
    friendly_fire_ = enabled;
    for (auto& ped : remote_peds_) ApplyDamageMode(ped);
}

uint32_t RageGameBridge::TakeDamageDealtTo(common::PlayerId id, uint32_t& weapon_id) {
    if (!friendly_fire_ || id >= remote_peds_.size() || !local_ped_) return 0;
    auto& ped = remote_peds_[id];
    if (!PedExists(ped.handle)) return 0;
    ApplyDamageMode(ped);
    uint32_t health = kReplicaHealth;
    if (!Invoke<void>(native::GET_CHAR_HEALTH, ped.handle, &health) || health >= kReplicaHealth) return 0;
    const uint32_t lost = kReplicaHealth - health;
    const bool by_local_player = Invoke<bool>(native::HAS_CHAR_BEEN_DAMAGED_BY_CHAR, ped.handle, local_ped_, false).value_or(false);
    Invoke<void>(native::CLEAR_CHAR_LAST_DAMAGE_ENTITY, ped.handle);
    if (Invoke<bool>(native::IS_CHAR_DEAD, ped.handle).value_or(false)) {
        DespawnRemotePed(id); // respawned by the runtime on the next tick
    } else {
        Invoke<void>(native::SET_CHAR_HEALTH, ped.handle, kReplicaHealth);
    }
    if (!by_local_player) return 0; // traffic, explosions, police: not ours to report
    weapon_id = 0;
    Invoke<bool>(native::GET_CURRENT_CHAR_WEAPON, local_ped_, &weapon_id);
    return std::min<uint32_t>(lost, 1000);
}

void RageGameBridge::ApplyDamageToLocalPlayer(uint32_t amount) {
    if (!local_ped_ || amount == 0) return;
    uint32_t health = 0;
    if (!Invoke<void>(native::GET_CHAR_HEALTH, local_ped_, &health)) return;
    Invoke<void>(native::SET_CHAR_HEALTH, local_ped_, health > amount ? health - amount : uint32_t{0});
    guarded_health_ = static_cast<int32_t>(health > amount ? health - amount : 0); // this one counts
}

bool RageGameBridge::BoardNearbyTaxi() {
    if (!local_ped_ || CurrentCar(local_ped_)) return false;
    Vec3 pos;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &pos.x, &pos.y, &pos.z)) return false;
    int32_t nearest_car = 0;
    uint32_t free_seat = 0;
    float nearest_distance = 4.0f;
    for (const auto& [id, car] : vehicles_) {
        if (!car.replica || !CarExists(car.handle)) continue;
        Vec3 car_pos;
        if (!Invoke<void>(native::GET_CAR_COORDINATES, car.handle, &car_pos.x, &car_pos.y, &car_pos.z)) continue;
        const float distance = std::hypot(car_pos.x - pos.x, car_pos.y - pos.y, car_pos.z - pos.z);
        if (distance >= nearest_distance) continue;
        uint32_t count = 0;
        Invoke<void>(native::GET_MAXIMUM_NUMBER_OF_PASSENGERS, car.handle, &count);
        for (uint32_t seat = 0; seat < std::min<uint32_t>(count, common::kMaxVehicleSeats - 1); ++seat) {
            if (!Invoke<bool>(native::IS_CAR_PASSENGER_SEAT_FREE, car.handle, seat).value_or(false)) continue;
            nearest_car = car.handle;
            nearest_distance = distance;
            free_seat = seat;
            break;
        }
    }
    if (!nearest_car || !Invoke<void>(native::WARP_CHAR_INTO_CAR_AS_PASSENGER, local_ped_, nearest_car, free_seat)) {
        return false;
    }
    return CurrentCar(local_ped_) == nearest_car && GetSeat(nearest_car, local_ped_) == static_cast<int8_t>(free_seat + 1);
}

void RageGameBridge::LeaveLocalVehicleSeat(common::EntityNetId vehicle, int8_t seat) {
    // The host refused this seat (taken, or a traffic car it could not hand over): get out, or stop getting in.
    if (seat < 0 || !local_ped_) return;
    int32_t handle = 0;
    if (const auto car = vehicles_.find(vehicle); car != vehicles_.end()) {
        handle = car->second.handle;
    } else if (const auto world_id = common::WorldVehicleId(vehicle)) {
        if (const auto ambient = mirror_.find(world_id);
            ambient != mirror_.end() && ambient->second.kind == WorldEntityKind::Vehicle) {
            handle = ambient->second.handle;
        }
    }
    if (!CarExists(handle)) return;
    if (CurrentCar(local_ped_) == handle) {
        if (GetSeat(handle, local_ped_) == seat) Invoke<void>(native::TASK_LEAVE_CAR_IMMEDIATELY, local_ped_, handle);
    } else if (IsLocalEnteringCar(handle)) {
        Invoke<void>(native::CLEAR_CHAR_TASKS, local_ped_); // cancel the enter animation
        local_entering_car_ = false;
        local_entry_car_ = 0;
        local_entry_as_driver_ = false;
        last_vehicle_entry_ms_.reset();
    }
}

std::optional<std::pair<common::EntityNetId, std::string>> RageGameBridge::LocalWorldVehicleEntry() {
    if (!mirror_on_ || !local_ped_ || local_car_ || !local_entering_car_ || !local_entry_as_driver_) return std::nullopt;
    int32_t target = local_entry_car_;
    if (!CarExists(target)) {
        target = 0;
        Invoke<void>(native::GET_CAR_CHAR_IS_USING, local_ped_, &target);
    }
    if (!CarExists(target) ||
        std::ranges::any_of(vehicles_, [target](const auto& entry) { return entry.second.handle == target; })) {
        return std::nullopt;
    }
    const auto ambient = std::ranges::find_if(mirror_, [target](const auto& entry) {
        // A car already dropped from the host's roster stays while the player gets in (Refresh keeps it).
        return entry.second.kind == WorldEntityKind::Vehicle && entry.second.handle == target;
    });
    if (ambient == mirror_.end()) return std::nullopt;
    return std::make_pair(common::WorldVehicleNetId(ambient->first), VehicleModelName(target));
}

std::string RageGameBridge::VehicleModelName(int32_t car) const {
    uint32_t model_hash = 0;
    Invoke<void>(native::GET_CAR_MODEL, car, &model_hash);
    if (!model_hash) return {};
    // Manifest models (taxis) keep their names; every other vehicle is sent by model hash.
    const auto models = episode_guard_.VehicleModels();
    const auto found_model = std::ranges::find_if(models, [model_hash](auto name) {
        return Invoke<uint32_t>(native::GET_HASH_KEY, name.data()).value_or(0) == model_hash;
    });
    return found_model != models.end() ? std::string(*found_model) : VehicleHashIdentifier(model_hash);
}

std::optional<int8_t> RageGameBridge::ReadLocalVehicle(common::PlayerId player_id, VehicleSnapshotMsg& out) {
    constexpr int8_t on_foot = -1;
    const int32_t car = local_ped_ ? local_car_ : 0;
    if (!car) return on_foot;
    const int8_t seat = GetSeat(car, local_ped_);
    if (seat < 0) return on_foot;

    out.model_name = VehicleModelName(car);
    if (out.model_name.empty()) return on_foot;

    auto tracked = std::ranges::find_if(vehicles_, [car](const auto& entry) { return entry.second.handle == car; });
    if (tracked == vehicles_.end()) {
        if (seat != 0) return on_foot;
        // A car of the host's traffic keeps its world id, so the host can hand that exact car over.
        const auto ambient = std::ranges::find_if(mirror_, [car](const auto& entry) {
            return entry.second.kind == WorldEntityKind::Vehicle && entry.second.handle == car;
        });
        const auto host_car = world_cars_.find(car);
        if (ambient != mirror_.end()) {
            tracked = vehicles_.emplace(common::WorldVehicleNetId(ambient->first), Vehicle{car, false}).first;
            mirror_.erase(ambient);
        } else if (host_car != world_cars_.end()) {
            tracked = vehicles_.emplace(common::WorldVehicleNetId(host_car->second), Vehicle{car, false}).first;
            tracked->second.host_world_vehicle = true;
        } else {
            // Cars originating outside the host's traffic use the driver's slot range.
            constexpr uint32_t counter_mask = (1u << 24) - 1;
            if (next_vehicle_id_ == counter_mask) return on_foot;
            const auto id = (static_cast<uint32_t>(player_id) << 24) | ++next_vehicle_id_;
            tracked = vehicles_.emplace(id, Vehicle{car, false}).first;
        }
    }
    if (tracked->second.replica && seat == 0) {
        if (common::WorldVehicleId(tracked->first)) LeaveLocalVehicleSeat(tracked->first, seat);
        return on_foot;
    }
    out.vehicle_net_id = tracked->first;
    if (seat == 0 && (!Invoke<void>(native::GET_CAR_COORDINATES, car, &out.position.x, &out.position.y, &out.position.z) ||
        !Invoke<void>(native::GET_VEHICLE_QUATERNION, car, &out.rotation.x, &out.rotation.y, &out.rotation.z, &out.rotation.w) ||
        !ReadCarWorldVelocity(car, out.velocity))) return std::nullopt;
    if (seat == 0) {
        out.airborne = IsVehicleAirborne(car);
        uint32_t body = 1000;
        if (Invoke<void>(native::GET_CAR_HEALTH, car, &body)) out.body_health = static_cast<float>(body);
        out.engine_health = Invoke<float>(native::GET_ENGINE_HEALTH, car).value_or(1000.0f);
        out.siren_on = Invoke<bool>(native::IS_CAR_SIREN_ON, car).value_or(false);
        out.horn_on = player_index_ >= 0 && Invoke<bool>(native::IS_PLAYER_PRESSING_HORN, player_index_).value_or(false);
        const uint32_t radio = Invoke<uint32_t>(native::GET_PLAYER_RADIO_STATION_INDEX).value_or(255);
        out.radio_station = static_cast<uint8_t>(std::min<uint32_t>(radio, 255)); // 255 = off/unknown
        ReadLocalBodywork(car, out);
        // No headlight getter in the script API: report the automatic night lights (20h-6h) of the driver's clock.
        uint32_t hour = 12, minute = 0;
        if (Invoke<void>(native::GET_TIME_OF_DAY, &hour, &minute) && (hour >= 20 || hour < 6)) {
            out.lights |= VehicleLight::Headlights;
        }
        if (Invoke<bool>(native::ARE_TAXI_LIGHTS_ON, car).value_or(false)) out.lights |= VehicleLight::TaxiLight;
    }
    return seat;
}

void RageGameBridge::ReadLocalBodywork(int32_t car, VehicleSnapshotMsg& out) {
    // 18 natives per read: refresh 4x/s and reuse the cached masks in between.
    if (car != bodywork_car_ || game_time_ms_ - bodywork_read_ms_ >= 250) {
        uint8_t open = 0, damaged = 0, broken = 0;
        for (uint32_t door = 0; door < common::protocol::kVehicleDoorCount; ++door) {
            float ratio = 0.0f;
            Invoke<void>(native::GET_DOOR_ANGLE_RATIO, car, door, &ratio);
            if (ratio > 0.3f) open |= static_cast<uint8_t>(1u << door);
            if (Invoke<bool>(native::IS_CAR_DOOR_DAMAGED, car, door).value_or(false)) damaged |= static_cast<uint8_t>(1u << door);
        }
        // Bikes (and boats/helicopters) have no such windows: IS_VEH_WINDOW_INTACT faulted on one in a test.
        uint32_t model = 0;
        const bool has_windows = Invoke<void>(native::GET_CAR_MODEL, car, &model) && model &&
            !Invoke<bool>(native::IS_THIS_MODEL_A_BIKE, model).value_or(true) && ClassOfVehicle(car) == VehicleClass::Ground;
        for (uint32_t window = 0; has_windows && window < common::protocol::kVehicleWindowCount; ++window) {
            if (!Invoke<bool>(native::IS_VEH_WINDOW_INTACT, car, window).value_or(true)) broken |= static_cast<uint8_t>(1u << window);
        }
        bodywork_car_ = car;
        bodywork_read_ms_ = game_time_ms_;
        bodywork_open_ = open;
        bodywork_damaged_ = damaged;
        bodywork_broken_ = broken;
    }
    out.doors_open = bodywork_open_;
    out.doors_damaged = bodywork_damaged_;
    out.windows_broken = bodywork_broken_;
}

void RageGameBridge::ApplyRemoteVehicleBodywork(common::EntityNetId id, uint8_t doors_open, uint8_t doors_damaged,
                                                uint8_t windows_broken) {
    const auto it = vehicles_.find(id);
    if (it == vehicles_.end() || !it->second.replica || !CarExists(it->second.handle)) return;
    auto& car = it->second;
    const int32_t handle = car.handle;
    doors_open &= common::protocol::kVehicleDoorMask;
    doors_damaged &= common::protocol::kVehicleDoorMask;
    windows_broken &= common::protocol::kVehicleWindowMask;
    // Damage only accumulates on a replica (a repair shows up as a new, clean car on respawn).
    if (const uint8_t newly = doors_damaged & ~car.doors_damaged) {
        for (uint32_t door = 0; door < common::protocol::kVehicleDoorCount; ++door) {
            if (newly & (1u << door)) Invoke<void>(native::BREAK_CAR_DOOR, handle, door, false);
        }
        car.doors_damaged |= newly;
    }
    if (const uint8_t newly = windows_broken & ~car.windows_broken) {
        for (uint32_t window = 0; window < common::protocol::kVehicleWindowCount; ++window) {
            if (newly & (1u << window)) Invoke<void>(native::SMASH_CAR_WINDOW, handle, static_cast<int32_t>(window));
        }
        car.windows_broken |= newly;
    }
    // Open/shut on a change, and re-check twice a second (a replica ped entering/leaving moves doors too).
    const bool changed = car.doors_open != doors_open;
    if (!changed && game_time_ms_ < car.next_door_check_ms) return;
    car.next_door_check_ms = game_time_ms_ + 500;
    car.doors_open = doors_open;
    for (uint32_t door = 0; door < common::protocol::kVehicleDoorCount; ++door) {
        if (car.doors_damaged & (1u << door)) continue; // broken off: nothing to move
        float ratio = 0.0f;
        Invoke<void>(native::GET_DOOR_ANGLE_RATIO, handle, door, &ratio);
        const bool want_open = (doors_open & (1u << door)) != 0;
        if (want_open && ratio < 0.3f) Invoke<void>(native::OPEN_CAR_DOOR, handle, door);
        else if (!want_open && ratio > 0.3f) Invoke<void>(native::SHUT_CAR_DOOR, handle, door);
    }
}

void RageGameBridge::ApplyRemoteVehicleLights(common::EntityNetId id, uint8_t lights) {
    const auto it = vehicles_.find(id);
    if (it == vehicles_.end() || !it->second.replica || !CarExists(it->second.handle)) return;
    auto& car = it->second;
    lights &= VehicleLight::Mask;
    if (car.lights == lights) return;
    const uint8_t previous = car.lights < 0 ? static_cast<uint8_t>(~lights) : static_cast<uint8_t>(car.lights);
    if ((previous ^ lights) & VehicleLight::Headlights) {
        // FORCE_CAR_LIGHTS: 2 = on; 0 = back to the game's own logic.
        Invoke<void>(native::FORCE_CAR_LIGHTS, car.handle, (lights & VehicleLight::Headlights) ? int32_t{2} : int32_t{0});
    }
    if ((previous ^ lights) & VehicleLight::TaxiLight) {
        Invoke<void>(native::SET_TAXI_LIGHTS, car.handle, (lights & VehicleLight::TaxiLight) != 0);
    }
    car.lights = lights;
}

bool RageGameBridge::BindWorldVehicle(common::EntityNetId id, const std::string& model, int8_t seat,
                                     const Vec3* host_claim_position) {
    const auto world_id = common::WorldVehicleId(id);
    if (!world_id || !episode_guard_.IsVehicleModelSyncable(model)) return false;
    if (host_claim_position) {
        // Host: hand over the exact traffic car the guest got into, if it is really there.
        const auto refuse = [world_id](const char* why) {
            common::logging::LogWarn("Hand-over of traffic car " + std::to_string(world_id) + " refused: " + why + ".");
            return false;
        };
        const auto original = std::ranges::find_if(world_cars_, [world_id](const auto& entry) {
            return entry.second == world_id;
        });
        if (original == world_cars_.end() || !CarExists(original->first)) return refuse("no longer tracked here");
        const auto handle = original->first;
        Vec3 position;
        uint32_t hash = 0;
        if (!Invoke<void>(native::GET_CAR_MODEL, handle, &hash) || hash != VehicleModelHash(model)) {
            return refuse("different model");
        }
        // The claim arrives while the guest is getting in; allow for the car rolling on before it stops.
        if (!Invoke<void>(native::GET_CAR_COORDINATES, handle, &position.x, &position.y, &position.z) ||
            HorizontalDistance(position, *host_claim_position) > 30.0f ||
            std::fabs(position.z - host_claim_position->z) > 8.0f) return refuse("too far from the guest");
        auto existing = vehicles_.find(id);
        if (existing == vehicles_.end()) {
            // A passenger may join an existing shared car, but cannot claim ambient authority.
            if (seat != 0) return refuse("passenger seat");
            if (local_car_ == handle || IsLocalEnteringCar(handle)) return refuse("the host is using it");
            const bool spare = IsMissionExtra(handle); // spawned by IV-COOP for the partners: already ours
            if (!spare && Invoke<bool>(native::IS_CAR_A_MISSION_CAR, handle).value_or(true)) return refuse("mission car");
            if (!spare && !Invoke<void>(native::SET_CAR_AS_MISSION_CAR, handle)) return refuse("could not take ownership");
            existing = vehicles_.emplace(id, Vehicle{handle, true}).first;
            existing->second.host_world_vehicle = true;
            existing->second.release_host_vehicle = true;
        }
    } else {
        // Guest: the puppet of that car becomes the shared vehicle (no second copy is created).
        auto [tracked, inserted] = vehicles_.try_emplace(id);
        if (inserted) {
            const auto ambient = mirror_.find(world_id);
            if (ambient != mirror_.end() && ambient->second.kind == WorldEntityKind::Vehicle) {
                tracked->second.handle = ambient->second.handle;
                mirror_.erase(ambient);
            }
        }
    }

    if (seat == 0) {
        auto& tracked = vehicles_.at(id);
        tracked.replica = true;
        int32_t driver = 0;
        if (CarExists(tracked.handle) && Invoke<void>(native::GET_DRIVER_OF_CAR, tracked.handle, &driver) &&
            PedExists(driver) && !IsPlayerPed(driver)) {
            Invoke<void>(native::TASK_LEAVE_CAR_IMMEDIATELY, driver, tracked.handle);
        }
    }
    return true;
}

// The game does not always hand a partner's pad to their car (part of that check is not known), and then the pedals
// keep whatever was last in them: a parked car's full brake locks the wheels while the blend drags it along (seen in
// the first two-player test). Written every frame, the wheels do what the partner's do either way.
void RageGameBridge::ApplyDriverInputs(int32_t car, const RemotePed& driver) {
    const auto kind = ClassOfVehicle(car);
    if (kind != VehicleClass::Ground && kind != VehicleClass::Bike) return;
    rage::VehicleControls now;
    common::Quat rot{};
    Vec3 speed;
    if (!rage::ReadVehicleControls(car, now) || !ReadCarWorldVelocity(car, speed) ||
        !Invoke<void>(native::GET_VEHICLE_QUATERNION, car, &rot.x, &rot.y, &rot.z, &rot.w)) return;
    const auto forward = VehicleForward(rot);
    const auto wanted = InputsFromPad(driver.driving, speed.x * forward.x + speed.y * forward.y + speed.z * forward.z);
    auto& second = g_car_seconds[car];
    second.driven = true;
    second.found = now;
    if ((now.handbrake && !wanted.handbrake) || now.brake > wanted.brake + 0.2f) ++second.held;
    rage::VehicleControls next;
    next.gas = wanted.gas;
    next.brake = wanted.brake;
    next.handbrake = wanted.handbrake;
    next.steer = now.steer + (wanted.steer - now.steer) * std::min(1.0f, frame_seconds_ * 5.0f); // the wheel takes ~0.2 s
    rage::WriteVehicleControls(car, next, kind == VehicleClass::Ground);
}

void RageGameBridge::ApplyRemoteVehicle(common::EntityNetId id, const std::string& model, const Vec3& pos,
                                      const common::Quat& rot, const Vec3& speed, bool airborne) {
    if (!episode_guard_.IsVehicleModelSyncable(model)) return;
    auto& car = vehicles_[id];
    if (CarExists(car.handle) && !car.replica) return;
    if (!CarExists(car.handle)) {
        const auto hash = VehicleModelHash(model);
        if (!StreamModel(hash, native::IS_THIS_MODEL_A_VEHICLE)) return;
        car = Vehicle{};
        car.replica = true;
        Invoke<void>(native::CREATE_CAR, hash, pos.x, pos.y, pos.z, &car.handle, true);
        Invoke<void>(native::MARK_MODEL_AS_NO_LONGER_NEEDED, hash);
        if (!CarExists(car.handle)) return;
        Invoke<void>(native::SET_CAR_ENGINE_ON, car.handle, true, true);
    }
    DriveReplicaCar(car.handle, pos, rot, speed, airborne, frame_seconds_);
    // The partner's drive-by task owns the ped while they lean out of the window.
    // A real player steers and accelerates with the partner's own controls.
    const bool driver_busy = std::ranges::any_of(remote_peds_, [&car](const RemotePed& remote) {
        return (remote.driveby || remote.slot) && PedExists(remote.handle) && CurrentCar(remote.handle) == car.handle;
    });
    if (!driver_busy) UpdateReplicaDriver(car.handle, pos, speed, airborne, game_time_ms_);
    for (const auto& remote : remote_peds_) {
        if (remote.slot && PedExists(remote.handle) && CurrentCar(remote.handle) == car.handle &&
            GetSeat(car.handle, remote.handle) == 0) {
            ApplyDriverInputs(car.handle, remote);
        }
    }
    for (common::PlayerId player = 0; player < common::kMaxPlayers; ++player) {
        if (remote_seats_[player].vehicle == id) ApplySeat(player);
    }
}

void RageGameBridge::ApplySeat(common::PlayerId id) {
    const auto seat = remote_seats_[id];
    auto& remote = remote_peds_[id];
    const int32_t ped = remote.handle;
    const auto car = vehicles_.find(seat.vehicle);
    if (!PedExists(ped) || car == vehicles_.end() || !CarExists(car->second.handle)) return;
    const int32_t handle = car->second.handle;
    if (CurrentCar(ped) == handle && GetSeat(handle, ped) == seat.seat) {
        remote.entering_since_ms = 0;
        remote.seated_in = seat.vehicle;
        return;
    }
    const uint32_t now = game_time_ms_;
    constexpr uint32_t enter_timeout_ms = 5000;
    if (remote.entering_since_ms != 0 && now - remote.entering_since_ms < enter_timeout_ms) return; // animation running

    uint32_t passengers = 0;
    Invoke<void>(native::GET_MAXIMUM_NUMBER_OF_PASSENGERS, handle, &passengers);
    const auto passenger = static_cast<uint32_t>(seat.seat - 1);
    bool seat_free = false;
    if (seat.seat == 0) {
        int32_t driver = 0;
        Invoke<void>(native::GET_DRIVER_OF_CAR, handle, &driver);
        seat_free = !driver && car->second.replica;
    } else if (seat.seat > 0) {
        seat_free = passenger < passengers &&
                    Invoke<bool>(native::IS_CAR_PASSENGER_SEAT_FREE, handle, passenger).value_or(false);
    }
    if (!seat_free) return;

    // Close by and on foot: walk to the door and play the enter animation, like the real player did.
    // Otherwise (far away, or the animation timed out) warp straight into the seat.
    Vec3 ped_pos, car_pos;
    const bool timed_out = remote.entering_since_ms != 0;
    // It sat there and the partner still does (first two-player test: the driver's copy got out whenever the other player
    // got in or out), or the car is already leaving: no walk to the door.
    const bool was_seated = remote.slot && remote.seated_in == seat.vehicle;
    Vec3 rolling;
    const bool leaving = ReadCarWorldVelocity(handle, rolling) && std::hypot(rolling.x, rolling.y) > 2.0f;
    if (was_seated) {
        if (CurrentCar(ped)) return; // on its way out: put back once it is
        if (++remote.reseated <= 5) {
            common::logging::LogInfo("Partner " + std::to_string(id + 1) + ": its character left seat " + std::to_string(seat.seat) +
                                     " by itself; put back.");
        }
    }
    const bool close = !timed_out && !was_seated && !leaving && !CurrentCar(ped) &&
        Invoke<void>(native::GET_CHAR_COORDINATES, ped, &ped_pos.x, &ped_pos.y, &ped_pos.z) &&
        Invoke<void>(native::GET_CAR_COORDINATES, handle, &car_pos.x, &car_pos.y, &car_pos.z) &&
        HorizontalDistance(ped_pos, car_pos) < 8.0f && std::fabs(ped_pos.z - car_pos.z) < 3.0f;
    if (close) {
        if (seat.seat == 0) {
            Invoke<void>(native::TASK_ENTER_CAR_AS_DRIVER, ped, handle, enter_timeout_ms);
        } else {
            Invoke<void>(native::TASK_ENTER_CAR_AS_PASSENGER, ped, handle, enter_timeout_ms, passenger);
        }
        remote.entering_since_ms = now ? now : 1;
        return;
    }
    remote.entering_since_ms = 0;
    if (seat.seat == 0) {
        Invoke<void>(native::WARP_CHAR_INTO_CAR, ped, handle);
    } else {
        Invoke<void>(native::WARP_CHAR_INTO_CAR_AS_PASSENGER, ped, handle, passenger);
    }
}

void RageGameBridge::SetPedVehicleSeat(common::PlayerId id, common::EntityNetId vehicle, int8_t seat,
                                      VehicleOccupancyAction action) {
    if (id >= remote_seats_.size()) return;
    if (action == VehicleOccupancyAction::Entering || action == VehicleOccupancyAction::Entered) {
        if (remote_seats_[id].vehicle != vehicle || remote_seats_[id].seat != seat) {
            remote_peds_[id].entering_since_ms = 0;
            remote_peds_[id].seated_in = 0;
        }
        remote_seats_[id] = {vehicle, seat};
        ApplySeat(id);
    } else if (remote_seats_[id].vehicle == vehicle) {
        remote_seats_[id] = {};
        remote_peds_[id].entering_since_ms = 0;
        remote_peds_[id].seated_in = 0;
        const int32_t ped = remote_peds_[id].handle;
        const auto car = vehicles_.find(vehicle);
        if (car != vehicles_.end() && PedExists(ped)) {
            if (CurrentCar(ped) == car->second.handle) {
                if (remote_peds_[id].driveby) { // ending it later would cancel getting out
                    Invoke<void>(native::CLEAR_CHAR_TASKS, ped);
                    remote_peds_[id].driveby = false;
                }
                // Normal exits play the get-out animation; ejections are immediate.
                if (action == VehicleOccupancyAction::ForceEject) {
                    Invoke<void>(native::TASK_LEAVE_CAR_IMMEDIATELY, ped, car->second.handle);
                } else {
                    Invoke<void>(native::TASK_LEAVE_CAR, ped, car->second.handle);
                }
            } else {
                Invoke<void>(native::CLEAR_CHAR_TASKS, ped); // cancel an enter animation still running
            }
        }
    }
}

void RageGameBridge::ForgetVehicle(common::EntityNetId id) {
    ReleaseVehicle(id, true);
}

void RageGameBridge::ReleaseVehicle(common::EntityNetId id, bool return_to_traffic) {
    const auto it = vehicles_.find(id);
    if (it == vehicles_.end()) return;
    auto& car = it->second;
    const auto world_id = common::WorldVehicleId(id);
    // A car that goes back to traffic stays: whoever is getting out finishes that by themselves.
    const bool stays = world_id && return_to_traffic && (car.host_world_vehicle || local_ped_);
    if (!stays) TakePlayersOutOf(car.handle);
    if (world_id && CarExists(car.handle)) {
        if (car.host_world_vehicle) {
            // Host: the traffic car goes back to the game (and to the world mirror).
            if (car.release_host_vehicle && !IsMissionExtra(car.handle)) {
                Invoke<void>(native::MARK_CAR_AS_NO_LONGER_NEEDED, &car.handle);
            }
        } else if (return_to_traffic && local_ped_) {
            // Guest: hand the car back to the host's mirror; it is deleted once nobody local uses it.
            auto& ambient = mirror_[world_id];
            ambient = {};
            ambient.handle = car.handle;
            ambient.kind = WorldEntityKind::Vehicle;
            ambient.pending_removal = true;
            ambient.removal_started_ms = game_time_ms_;
            Invoke<void>(native::GET_CAR_MODEL, car.handle, &ambient.model);
        } else if (local_ped_ && CurrentCar(local_ped_) == car.handle) {
            retired_vehicles_.push_back(car.handle);
            Invoke<void>(native::TASK_LEAVE_CAR_IMMEDIATELY, local_ped_, car.handle);
        } else {
            Invoke<void>(native::DELETE_CAR, &car.handle);
        }
    } else if (car.replica && CarExists(car.handle)) {
        if (local_ped_ && CurrentCar(local_ped_) == car.handle) {
            // A leave task may finish on a later game tick, outside the session.
            retired_vehicles_.push_back(car.handle);
            Invoke<void>(native::TASK_LEAVE_CAR_IMMEDIATELY, local_ped_, car.handle);
        } else {
            Invoke<void>(native::DELETE_CAR, &car.handle);
        }
    }
    if (cinematic_car_ && cinematic_car_ == car.handle) SetSharedVehicleCinematic(0);
    vehicles_.erase(it);
}

void RageGameBridge::CollectRetiredVehicles() {
    if (retired_vehicles_.empty()) return;
    const auto occupied = CurrentCar(local_ped_);
    std::erase_if(retired_vehicles_, [occupied](int32_t handle) {
        if (handle == occupied) return false;
        return !CarExists(handle) || Invoke<void>(native::DELETE_CAR, &handle);
    });
}

void RageGameBridge::SetRemotePedIdentity(common::PlayerId id, const std::string& name, common::PlayerId color_slot) {
    if (id >= remote_peds_.size()) return;
    auto& ped = remote_peds_[id];
    if (!PedExists(ped.handle)) return;
    if (!ped.blip || !Invoke<bool>(native::DOES_BLIP_EXIST, ped.blip).value_or(false)) {
        ped.blip = 0;
        Invoke<void>(native::ADD_BLIP_FOR_CHAR, ped.handle, &ped.blip);
        if (!ped.blip) return;
        Invoke<void>(native::SET_BLIP_AS_FRIENDLY, ped.blip, true);
        ped.blip_slot = -1;
        ped.blip_name.clear();
    }
    if (ped.blip_slot != color_slot) {
        Invoke<void>(native::CHANGE_BLIP_COLOUR, ped.blip, BlipColourForSlot(color_slot));
        ped.blip_slot = color_slot;
    }
    if (ped.blip_name != name && !name.empty()) {
        Invoke<void>(native::CHANGE_BLIP_NAME_FROM_ASCII, ped.blip, name.c_str());
        ped.blip_name = name;
    }
}

void RageGameBridge::SetRemotePedWeapon(common::PlayerId id, uint32_t weapon_id) {
    if (id >= remote_peds_.size()) return;
    auto& ped = remote_peds_[id];
    if (!episode_guard_.IsWeaponAllowed(weapon_id)) weapon_id = 0; // never stream another episode's weapon
    ped.wanted_weapon = weapon_id;
    if (!PedExists(ped.handle) || CurrentCar(ped.handle)) return;
    if (ped.weapon == weapon_id) return;
    if (weapon_id != 0 && !Invoke<bool>(native::HAS_CHAR_GOT_WEAPON, ped.handle, weapon_id).value_or(false)) {
        Invoke<void>(native::GIVE_WEAPON_TO_CHAR, ped.handle, weapon_id, uint32_t{9999}, false);
    }
    if (Invoke<void>(native::SET_CURRENT_CHAR_WEAPON, ped.handle, weapon_id, true)) ped.weapon = weapon_id;
}

bool RageGameBridge::ReadEnvironment(WorldEnvironmentMsg& out) const {
    if (!local_ped_) return false;
    uint32_t hour = 0, minute = 0, weather = 0;
    if (!Invoke<void>(native::GET_TIME_OF_DAY, &hour, &minute) ||
        !Invoke<void>(native::GET_CURRENT_WEATHER, &weather)) return false;
    if (hour > 23 || minute > 59 || weather > kMaxWeatherType) return false;
    out.hour = static_cast<uint8_t>(hour);
    out.minute = static_cast<uint8_t>(minute);
    out.weather = weather;
    return true;
}

void RageGameBridge::ApplyEnvironment(const WorldEnvironmentMsg& env) {
    if (!local_ped_ || env.hour > 23 || env.minute > 59 || env.weather > kMaxWeatherType) return;
    uint32_t weather = UINT32_MAX;
    Invoke<void>(native::GET_CURRENT_WEATHER, &weather);
    if (weather != env.weather || !environment_forced_) {
        Invoke<void>(native::FORCE_WEATHER_NOW, env.weather);
        environment_forced_ = true;
    }
    uint32_t hour = 0, minute = 0;
    if (!Invoke<void>(native::GET_TIME_OF_DAY, &hour, &minute)) return;
    const int local = static_cast<int>(hour * 60 + minute);
    const int host = env.hour * 60 + env.minute;
    const int drift = std::abs(local - host);
    if (std::min(drift, 24 * 60 - drift) > 2) { // the clocks tick on their own; only correct real drift
        Invoke<void>(native::SET_TIME_OF_DAY, uint32_t{env.hour}, uint32_t{env.minute});
    }
}

void RageGameBridge::ReleaseEnvironment() {
    if (environment_forced_) Invoke<void>(native::RELEASE_WEATHER);
    environment_forced_ = false;
}

bool RageGameBridge::ReadSpawnPointNearLocalPlayer(SpawnPointMsg& out) const {
    if (!local_ped_) return false;
    Vec3 host;
    float heading_deg = 0.0f;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &host.x, &host.y, &host.z) ||
        !Invoke<void>(native::GET_CHAR_HEADING, local_ped_, &heading_deg)) return false;
    int32_t interior = 0;
    uint32_t room_key = 0;
    Invoke<void>(native::GET_INTERIOR_FROM_CHAR, local_ped_, &interior);
    Invoke<void>(native::GET_KEY_FOR_CHAR_IN_ROOM, local_ped_, &room_key);

    // Beside the host (right-hand side); further out when the host is in a vehicle.
    const float side = CurrentCar(local_ped_) ? 3.0f : 1.5f;
    Vec3 wanted = host;
    Invoke<void>(native::GET_OFFSET_FROM_CHAR_IN_WORLD_COORDS, local_ped_, side, 0.0f, 0.0f,
                 &wanted.x, &wanted.y, &wanted.z);
    const auto near_host = [&](const Vec3& p, float radius) {
        return std::hypot(p.x - host.x, p.y - host.y) <= radius && std::fabs(p.z - host.z) <= 3.0f;
    };

    Vec3 chosen = host; // last resort: the host's own position (peds can overlap briefly)
    Vec3 safe;
    if (interior == 0 &&
        Invoke<bool>(native::GET_SAFE_POSITION_FOR_CHAR, wanted.x, wanted.y, wanted.z, true,
                     &safe.x, &safe.y, &safe.z).value_or(false) && near_host(safe, 8.0f)) {
        chosen = safe; // navmesh point a ped can stand on
    } else {
        float ground = 0.0f;
        Invoke<uint32_t>(native::GET_GROUND_Z_FOR_3D_COORD, wanted.x, wanted.y, wanted.z + 1.0f, &ground);
        if (ground != 0.0f && std::fabs(ground - host.z) <= 2.0f) chosen = {wanted.x, wanted.y, ground};
    }
    out.position = chosen;
    out.heading_rad = heading_deg * (std::numbers::pi_v<float> / 180.0f);
    out.interior = interior;
    out.room_key = room_key;
    return true;
}

IGameBridge::TeleportResult RageGameBridge::TeleportLocalPlayer(const SpawnPointMsg& spawn) {
    if (!local_ped_) return TeleportResult::InProgress; // wait until the player is in the world
    uint32_t now = 0;
    Invoke<void>(native::GET_GAME_TIMER, &now);
    if (teleport_stage_ == 0) {
        Vec3 pos;
        if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &pos.x, &pos.y, &pos.z)) return TeleportResult::Failed;
        if (std::hypot(pos.x - spawn.position.x, pos.y - spawn.position.y, pos.z - spawn.position.z) < 25.0f) {
            return TeleportResult::AlreadyNear;
        }
        if (const int32_t car = CurrentCar(local_ped_)) Invoke<void>(native::TASK_LEAVE_CAR_IMMEDIATELY, local_ped_, car);
        Invoke<void>(native::DO_SCREEN_FADE_OUT, uint32_t{400});
        teleport_stage_ = 1;
        teleport_started_ms_ = now;
        return TeleportResult::InProgress;
    }
    const uint32_t elapsed = now - teleport_started_ms_;
    const bool faded = Invoke<bool>(native::IS_SCREEN_FADED_OUT).value_or(true);
    if ((!faded && elapsed < 1500) || (CurrentCar(local_ped_) && elapsed < 3000)) return TeleportResult::InProgress;

    const auto& p = spawn.position;
    Invoke<void>(native::REQUEST_COLLISION_AT_POSN, p.x, p.y, p.z);
    Invoke<void>(native::LOAD_SCENE, p.x, p.y, p.z); // blocking stream-in while the screen is black
    if (spawn.room_key != 0 && spawn.interior != 0) {
        Invoke<void>(native::LOAD_SCENE_FOR_ROOM_BY_KEY, spawn.interior, spawn.room_key);
    }
    Invoke<void>(native::SET_CHAR_COORDINATES, local_ped_, p.x, p.y, p.z);
    Invoke<void>(native::SET_CHAR_HEADING, local_ped_, HeadingDegrees(spawn.heading_rad));
    if (spawn.room_key != 0) Invoke<void>(native::SET_ROOM_FOR_CHAR_BY_KEY, local_ped_, spawn.room_key);
    Invoke<void>(native::DO_SCREEN_FADE_IN, uint32_t{600});
    teleport_stage_ = 0;
    return TeleportResult::Done;
}

void RageGameBridge::ApplyRemoteVehicleState(common::EntityNetId id, float engine_health, float body_health,
                                             bool siren_on, bool horn_on, uint8_t radio_station) {
    const auto it = vehicles_.find(id);
    if (it == vehicles_.end() || !it->second.replica || !CarExists(it->second.handle)) return;
    auto& car = it->second;
    const int32_t handle = car.handle;
    if (car.siren != static_cast<int8_t>(siren_on)) {
        Invoke<void>(native::SET_SIREN_WITH_NO_DRIVER, handle, true); // a replica may have no local driver
        Invoke<void>(native::SWITCH_CAR_SIREN, handle, siren_on);
        car.siren = static_cast<int8_t>(siren_on);
    }
    uint32_t now = 0;
    Invoke<void>(native::GET_GAME_TIMER, &now);
    if (horn_on && now - car.last_horn_ms >= 150) {
        Invoke<void>(native::SOUND_CAR_HORN, handle, uint32_t{250}); // refreshed while the driver holds it
        car.last_horn_ms = now;
    }
    // Visual damage follows the driver; never below 1, so the replica cannot catch fire/explode on its own.
    uint32_t body = 1000;
    if (Invoke<void>(native::GET_CAR_HEALTH, handle, &body) && std::fabs(static_cast<float>(body) - body_health) > 25.0f) {
        Invoke<void>(native::SET_CAR_HEALTH, handle, static_cast<uint32_t>(std::clamp(body_health, 1.0f, 1000.0f)));
    }
    const float engine = Invoke<float>(native::GET_ENGINE_HEALTH, handle).value_or(engine_health);
    if (std::fabs(engine - engine_health) > 25.0f) {
        Invoke<void>(native::SET_ENGINE_HEALTH, handle, std::clamp(engine_health, 1.0f, 1000.0f));
    }
    // Riding along: hear the driver's station.
    if (radio_station != 255 && local_ped_ && CurrentCar(local_ped_) == handle && car.radio != radio_station) {
        Invoke<void>(native::RETUNE_RADIO_TO_STATION_INDEX, uint32_t{radio_station});
        car.radio = radio_station;
    }
}

std::optional<uint8_t> RageGameBridge::ReadWantedLevel() const {
    if (!local_ped_ || player_index_ < 0) return std::nullopt;
    uint32_t level = 0;
    if (!Invoke<void>(native::STORE_WANTED_LEVEL, player_index_, &level)) return std::nullopt;
    return static_cast<uint8_t>(std::min<uint32_t>(level, 6));
}

void RageGameBridge::ApplyWantedLevel(uint8_t level) {
    if (!local_ped_ || player_index_ < 0) return;
    const auto current = ReadWantedLevel();
    if (current && *current == level) return;
    if (level == 0) {
        Invoke<void>(native::CLEAR_WANTED_LEVEL, player_index_);
    } else {
        Invoke<void>(native::ALTER_WANTED_LEVEL, player_index_, uint32_t{level});
        Invoke<void>(native::APPLY_WANTED_LEVEL_CHANGE_NOW, player_index_);
    }
}

// ---- Host world mirror --------------------------------------------------------------------
// Tracked on the host; each guest then gets the nearest kMaxWorldRosterEntities (64) of them.
constexpr size_t kMaxWorldCars = 32;
constexpr size_t kMaxWorldPeds = 48;
constexpr float kWorldTrackRadius = 160.0f;

bool RageGameBridge::IsPlayerOwnedCar(int32_t car) const {
    if (local_ped_ && CurrentCar(local_ped_) == car) return true; // the host's own car syncs separately
    return std::ranges::any_of(vehicles_, [car](const auto& entry) { return entry.second.handle == car; });
}

bool RageGameBridge::IsPlayerPed(int32_t ped) const {
    if (ped == local_ped_) return true;
    if (ped && (ped == test_player_.handle || ped == test_player_.leaving)) return true;
    if (std::ranges::any_of(leaving_players_, [ped](const auto& player) { return player.handle == ped; })) return true;
    return std::ranges::any_of(remote_peds_, [ped](const auto& remote) { return remote.handle == ped; });
}

void RageGameBridge::TrackWorldCar(int32_t car) {
    if (!CarExists(car) || world_cars_.contains(car) || world_cars_.size() >= kMaxWorldCars || IsPlayerOwnedCar(car)) return;
    if (++next_world_id_ == 0) next_world_id_ = 1;
    world_cars_.emplace(car, next_world_id_);
}

void RageGameBridge::TrackWorldPed(int32_t ped) {
    if (!PedExists(ped) || world_peds_.contains(ped) || world_peds_.size() >= kMaxWorldPeds || IsPlayerPed(ped)) return;
    if (++next_world_id_ == 0) next_world_id_ = 1;
    world_peds_.emplace(ped, next_world_id_);
}

void RageGameBridge::ProbeWorldEntities(const std::vector<Vec3>& focus, bool cars, bool peds) {
    // Fallback when the engine pools cannot be listed: cover the centre, near sidewalks and an outer ring
    // in a predictable cycle with the area-search natives.
    const auto phase = world_probe_phase_++ % 8u;
    for (size_t f = 0; f < std::min<size_t>(focus.size(), 4); ++f) {
        for (unsigned probe = 0; probe < 4; ++probe) {
            const float angle = static_cast<float>((phase + 3u * probe) % 8u) * std::numbers::pi_v<float> / 4.0f;
            constexpr float rings[]{0.0f, 24.0f, 48.0f, 72.0f};
            const Vec3 p{focus[f].x + std::cos(angle) * rings[probe], focus[f].y + std::sin(angle) * rings[probe], focus[f].z};
            if (cars) {
                TrackWorldCar(Invoke<int32_t>(native::GET_CLOSEST_CAR, p.x, p.y, p.z, 30.0f, false, uint32_t{70}).value_or(0));
                int32_t car = 0;
                Invoke<void>(native::GET_RANDOM_CAR_IN_SPHERE_NO_SAVE, p.x, p.y, p.z, 40.0f, uint32_t{0}, false, &car);
                TrackWorldCar(car);
            }
            if (peds) {
                int32_t ped = 0;
                Invoke<bool>(native::GET_CLOSEST_CHAR, p.x, p.y, p.z, 25.0f, true, true, &ped);
                TrackWorldPed(ped);
                ped = 0;
                Invoke<void>(native::GET_RANDOM_CHAR_IN_AREA_OFFSET_NO_SAVE, p.x - 25.0f, p.y - 25.0f, p.z - 10.0f,
                             50.0f, 50.0f, 20.0f, &ped);
                TrackWorldPed(ped);
            }
        }
    }
}

void RageGameBridge::DiscoverWorldEntities(const std::vector<Vec3>& focus) {
    // Every ped and car the host's game has near a player, nearest first (the host's world is the truth).
    // Entities already tracked keep their id and get a small bonus, so the set does not flicker at the edge;
    // police come before civilians.
    const auto distance_to_players = [&](const Vec3& p) {
        float best = FLT_MAX;
        for (const auto& f : focus) best = std::min(best, std::hypot(p.x - f.x, p.y - f.y, p.z - f.z));
        return best;
    };
    const auto rebuild = [this](std::unordered_map<int32_t, uint16_t>& tracked,
                                std::vector<std::pair<float, int32_t>>& ranked, size_t cap, auto keep) {
        std::ranges::sort(ranked, {}, &std::pair<float, int32_t>::first);
        std::unordered_map<int32_t, uint16_t> next;
        for (const auto& [score, handle] : ranked) {
            if (next.size() >= cap) break;
            if (const auto found = tracked.find(handle); found != tracked.end()) {
                next.emplace(handle, found->second);
            } else {
                if (++next_world_id_ == 0) next_world_id_ = 1;
                next.emplace(handle, next_world_id_);
            }
        }
        for (const auto& [handle, id] : tracked) {
            if (keep(handle, id)) next.try_emplace(handle, id);
        }
        tracked.swap(next);
    };
    constexpr float kTrackedBonus = 15.0f;
    constexpr float kPoliceBonus = 40.0f;

    // Vehicles: the pool layout is checked against a car this bridge already knows.
    int32_t known_car = 0;
    for (const auto& [handle, id] : world_cars_) {
        if (CarExists(handle)) { known_car = handle; break; }
    }
    if (!known_car) {
        known_car = Invoke<int32_t>(native::GET_CLOSEST_CAR, focus[0].x, focus[0].y, focus[0].z, 80.0f, false,
                                    uint32_t{70}).value_or(0);
    }
    const bool listed_cars = CarExists(known_car) && rage::ListPoolHandles(true, known_car, pool_scratch_);
    if (listed_cars) {
        std::vector<std::pair<float, int32_t>> ranked;
        for (const int32_t car : pool_scratch_) {
            Vec3 p;
            if (!CarExists(car) || IsPlayerOwnedCar(car) ||
                !Invoke<void>(native::GET_CAR_COORDINATES, car, &p.x, &p.y, &p.z)) continue;
            float score = distance_to_players(p);
            if (score > kWorldTrackRadius) continue;
            if (world_cars_.contains(car)) score -= kTrackedBonus;
            if (Invoke<bool>(native::IS_CAR_SIREN_ON, car).value_or(false)) score -= kPoliceBonus;
            ranked.emplace_back(score, car);
        }
        rebuild(world_cars_, ranked, kMaxWorldCars, [this](int32_t handle, uint16_t id) {
            // Handed to a guest, or the host is getting into it: a new id would be a second car for the guests.
            return CarExists(handle) && (vehicles_.contains(common::WorldVehicleNetId(id)) || handle == CurrentCar(local_ped_));
        });
    }

    const bool listed_peds = rage::ListPoolHandles(false, local_ped_, pool_scratch_);
    if (listed_peds) {
        std::vector<std::pair<float, int32_t>> ranked;
        for (const int32_t ped : pool_scratch_) {
            Vec3 p;
            if (!PedExists(ped) || IsPlayerPed(ped) ||
                !Invoke<void>(native::GET_CHAR_COORDINATES, ped, &p.x, &p.y, &p.z)) continue;
            float score = distance_to_players(p);
            if (score > kWorldTrackRadius) continue;
            if (world_peds_.contains(ped)) score -= kTrackedBonus;
            if (IsCop(ped)) score -= kPoliceBonus;
            // Occupants of a tracked car come with it (an empty mirrored car looks wrong).
            if (const int32_t car = CurrentCar(ped); car && world_cars_.contains(car)) score -= kTrackedBonus;
            ranked.emplace_back(score, ped);
        }
        rebuild(world_peds_, ranked, kMaxWorldPeds, [this](int32_t handle, uint16_t) {
            return PedExists(handle) && police_targets_.contains(handle); // directed at a partner right now
        });
    }
    if (!listed_cars || !listed_peds) ProbeWorldEntities(focus, !listed_cars, !listed_peds);
}

std::vector<WorldEntityState> RageGameBridge::CollectWorldEntities(const std::vector<Vec3>& focus) {
    std::vector<WorldEntityState> out;
    if (!local_ped_ || focus.empty()) return out;
    // Discovery a few times a second; positions of the tracked set every call (10 Hz).
    if (game_time_ms_ >= next_world_discovery_ms_ || next_world_discovery_ms_ - game_time_ms_ > 2000) {
        next_world_discovery_ms_ = game_time_ms_ + 400;
        DiscoverWorldEntities(focus);
    }
    const auto phase = world_probe_phase_++ % 8u; // which passenger seat is sampled this call
    const auto near_any_player = [&](const Vec3& p) {
        return std::ranges::any_of(focus, [&](const Vec3& f) {
            return std::hypot(p.x - f.x, p.y - f.y, p.z - f.z) <= kWorldTrackRadius;
        });
    };
    for (const auto& [car, id] : world_cars_) {
        if (!CarExists(car)) continue;
        int32_t driver = 0;
        if (Invoke<void>(native::GET_DRIVER_OF_CAR, car, &driver)) TrackWorldPed(driver);
        if (world_peds_.size() >= kMaxWorldPeds) continue;
        uint32_t seats = 0;
        if (!Invoke<void>(native::GET_MAXIMUM_NUMBER_OF_PASSENGERS, car, &seats) || seats == 0) continue;
        const auto seat = phase % std::min<uint32_t>(seats, common::kMaxVehicleSeats - 1);
        if (Invoke<bool>(native::IS_CAR_PASSENGER_SEAT_FREE, car, seat).value_or(true)) continue;
        int32_t passenger = 0;
        if (Invoke<void>(native::GET_CHAR_IN_CAR_PASSENGER_SEAT, car, seat, &passenger)) TrackWorldPed(passenger);
    }
    // A ped in a car pulls that car into the tracked set.
    for (auto it = world_peds_.begin(); it != world_peds_.end();) {
        const int32_t ped = it->first;
        WorldEntityState s;
        s.id = it->second;
        s.kind = WorldEntityKind::Ped;
        float heading = 0.0f;
        if (!PedExists(ped) || IsPlayerPed(ped) ||
            !Invoke<void>(native::GET_CHAR_COORDINATES, ped, &s.position.x, &s.position.y, &s.position.z) ||
            !near_any_player(s.position)) {
            it = world_peds_.erase(it);
            continue;
        }
        Invoke<void>(native::GET_CHAR_MODEL, ped, &s.model);
        Invoke<void>(native::GET_CHAR_VELOCITY, ped, &s.velocity.x, &s.velocity.y, &s.velocity.z);
        Invoke<void>(native::GET_CHAR_HEADING, ped, &heading);
        s.heading_rad = heading * (std::numbers::pi_v<float> / 180.0f);
        uint32_t type = 4;
        Invoke<void>(native::GET_PED_TYPE, ped, &type);
        s.ped_type = static_cast<uint8_t>(std::min<uint32_t>(type, 255));
        if (Invoke<bool>(native::IS_CHAR_DEAD, ped).value_or(false)) s.flags |= WorldEntityFlag::Dead;
        uint32_t weapon = 0;
        if (Invoke<bool>(native::GET_CURRENT_CHAR_WEAPON, ped, &weapon).value_or(false)) s.weapon = weapon;
        if (const auto target = police_targets_.find(ped); target != police_targets_.end()) {
            s.flags |= WorldEntityFlag::Attacking;
            s.target_player = target->second.player;
        }
        if (const int32_t car = CurrentCar(ped)) {
            TrackWorldCar(car);
            if (const auto found = world_cars_.find(car); found != world_cars_.end()) {
                s.vehicle_id = found->second;
                s.seat = GetSeat(car, ped);
            }
        }
        if (s.model) out.push_back(s);
        ++it;
    }
    for (auto it = world_cars_.begin(); it != world_cars_.end();) {
        const int32_t car = it->first;
        WorldEntityState s;
        s.id = it->second;
        s.kind = WorldEntityKind::Vehicle;
        if (vehicles_.contains(common::WorldVehicleNetId(s.id)) && CarExists(car)) {
            ++it;
            continue;
        }
        // The host's own car keeps its id and is sent until it is announced as theirs. Dropped while they were still
        // sitting down, it came back under a new id: a second car on top of the guest's (rev. 63 test).
        if (!CarExists(car) || (IsPlayerOwnedCar(car) && car != CurrentCar(local_ped_)) ||
            !Invoke<void>(native::GET_CAR_COORDINATES, car, &s.position.x, &s.position.y, &s.position.z) ||
            !near_any_player(s.position)) {
            it = world_cars_.erase(it);
            continue;
        }
        Invoke<void>(native::GET_CAR_MODEL, car, &s.model);
        Invoke<void>(native::GET_VEHICLE_QUATERNION, car, &s.rotation.x, &s.rotation.y, &s.rotation.z, &s.rotation.w);
        ReadCarWorldVelocity(car, s.velocity);
        if (IsVehicleAirborne(car)) s.flags |= WorldEntityFlag::Airborne;
        if (Invoke<bool>(native::IS_CAR_SIREN_ON, car).value_or(false)) s.flags |= WorldEntityFlag::Siren;
        if (s.model) out.push_back(s);
        ++it;
    }
    return out;
}
bool RageGameBridge::IsWorldSimulationPaused() const {
    return Invoke<bool>(native::IS_PAUSE_MENU_ACTIVE).value_or(false);
}

bool RageGameBridge::IsLocalVehicleJumpCinematic() const {
    // Jumps only: a helicopter is always "in the air" and must not drag passengers into the jump camera.
    return local_car_ && cinematic_car_ == 0 &&
           (ClassOfVehicle(local_car_) == VehicleClass::Ground || ClassOfVehicle(local_car_) == VehicleClass::Bike) &&
           Invoke<bool>(native::IS_CAR_IN_AIR_PROPER, local_car_).value_or(false) &&
           IsCinematicCameraActive();
}

void RageGameBridge::SetSharedVehicleCinematic(common::EntityNetId vehicle) {
    int32_t target = 0;
    if (vehicle && local_ped_ && local_car_ && !IsWorldSimulationPaused()) {
        const auto tracked = vehicles_.find(vehicle);
        if (tracked != vehicles_.end() && tracked->second.replica && tracked->second.handle == local_car_ &&
            GetSeat(local_car_, local_ped_) > 0) target = local_car_;
    }
    if (target == cinematic_car_) return;
    if (CarExists(cinematic_car_)) Invoke<void>(native::CAM_SET_CINEMATIC, cinematic_car_, false);
    cinematic_car_ = 0;
    // Leave the player's own cinematic mode in place if it was already active.
    if (target && !IsCinematicCameraActive() && Invoke<void>(native::CAM_SET_CINEMATIC, target, true)) {
        cinematic_car_ = target;
    }
}

bool RageGameBridge::IsLocalEnteringCar(int32_t car) const {
    if (!local_entering_car_ || !car) return false;
    if (local_entry_car_ != 0) return car == local_entry_car_;
    // During the animation the engine may stop returning a prospective vehicle.
    Vec3 player_pos, car_pos;
    return Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &player_pos.x, &player_pos.y, &player_pos.z) &&
           Invoke<void>(native::GET_CAR_COORDINATES, car, &car_pos.x, &car_pos.y, &car_pos.z) &&
           HorizontalDistance(player_pos, car_pos) < 4.5f && std::fabs(player_pos.z - car_pos.z) < 2.5f;
}

void RageGameBridge::DeleteMirrorEntity(MirrorEntity& entity) {
    if (entity.kind == WorldEntityKind::Vehicle) {
        if (CarExists(entity.handle)) {
            TakePlayersOutOf(entity.handle);
            Invoke<void>(native::DELETE_CAR, &entity.handle);
        }
    } else if (PedExists(entity.handle)) {
        Invoke<void>(native::DELETE_CHAR, &entity.handle);
    }
    entity.handle = 0;
}

void RageGameBridge::SetWorldMirror(bool enabled) {
    if (!local_ped_) return;
    if (enabled) {
        // Density multipliers only hold for the current frame: keep them at zero while mirroring.
        Invoke<void>(native::SET_PED_DENSITY_MULTIPLIER, 0.0f);
        Invoke<void>(native::SET_CAR_DENSITY_MULTIPLIER, 0.0f);
        Invoke<void>(native::SET_RANDOM_CAR_DENSITY_MULTIPLIER, 0.0f);
        Invoke<void>(native::SET_PARKED_CAR_DENSITY_MULTIPLIER, 0.0f);
        Invoke<void>(native::SET_SCENARIO_PED_DENSITY_MULTIPLIER, 0.0f, 0.0f);
        if (!mirror_on_) {
            Invoke<void>(native::SET_CREATE_RANDOM_COPS, false);
            if (player_index_ >= 0) Invoke<void>(native::DONT_DISPATCH_COPS_FOR_PLAYER, player_index_, true);
            mirror_on_ = true;
        }
        // Clear pre-join ambient traffic once, only when no local entry or ride is in progress
        // (a broad clear can destroy a car before the entry task reports it).
        if (!local_population_cleared_ && !local_car_ && !local_entering_car_) {
            Vec3 pos;
            if (Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &pos.x, &pos.y, &pos.z)) {
                Invoke<void>(native::CLEAR_AREA_OF_CARS, pos.x, pos.y, pos.z, 150.0f);
                Invoke<void>(native::CLEAR_AREA_OF_CHARS, pos.x, pos.y, pos.z, 150.0f);
                local_population_cleared_ = true;
            }
        }
        return;
    }
    if (!mirror_on_) return;
    Invoke<void>(native::SET_PED_DENSITY_MULTIPLIER, 1.0f);
    Invoke<void>(native::SET_CAR_DENSITY_MULTIPLIER, 1.0f);
    Invoke<void>(native::SET_RANDOM_CAR_DENSITY_MULTIPLIER, 1.0f);
    Invoke<void>(native::SET_PARKED_CAR_DENSITY_MULTIPLIER, 1.0f);
    Invoke<void>(native::SET_SCENARIO_PED_DENSITY_MULTIPLIER, 1.0f, 1.0f);
    Invoke<void>(native::SET_CREATE_RANDOM_COPS, true);
    if (player_index_ >= 0) Invoke<void>(native::DONT_DISPATCH_COPS_FOR_PLAYER, player_index_, false);
    for (auto& [id, entity] : mirror_) {
        if (entity.kind == WorldEntityKind::Vehicle && entity.handle && entity.handle == local_car_) {
            Invoke<void>(native::MARK_CAR_AS_NO_LONGER_NEEDED, &entity.handle); // the player keeps the car they are in
            entity.handle = 0;
        } else {
            DeleteMirrorEntity(entity);
        }
    }
    mirror_.clear();
    mirror_on_ = false;
    local_population_cleared_ = false;
}

void RageGameBridge::ApplyWorldEntity(const WorldEntityState& s) {
    if (!mirror_on_ || !local_ped_ || s.id == 0 || episode_guard_.SelectPartnerModel("player").empty()) return;
    if (s.kind == WorldEntityKind::Vehicle && vehicles_.contains(common::WorldVehicleNetId(s.id))) return;
    auto& e = mirror_[s.id];
    if (e.kind != s.kind || e.model != s.model) {
        if (e.handle && e.kind == WorldEntityKind::Vehicle &&
            (e.handle == local_car_ || IsLocalEnteringCar(e.handle))) {
            e.pending_removal = true;
            return;
        }
        DeleteMirrorEntity(e);
        e = {};
    }
    e.kind = s.kind;
    e.model = s.model;
    e.pending_removal = false;
    e.removal_started_ms.reset();

    if (s.kind == WorldEntityKind::Vehicle) {
        if (!CarExists(e.handle)) {
            if (mirror_.size() > 64 || !StreamModel(s.model, native::IS_THIS_MODEL_A_VEHICLE)) return; // episode check
            Invoke<void>(native::CREATE_CAR, s.model, s.position.x, s.position.y, s.position.z, &e.handle, true);
            Invoke<void>(native::MARK_MODEL_AS_NO_LONGER_NEEDED, s.model);
            if (!CarExists(e.handle)) return;
            Invoke<void>(native::SET_CAR_ENGINE_ON, e.handle, true, true);
            e.siren = -1;
            Invoke<void>(native::GET_CAR_HEALTH, e.handle, &e.car_health);
            Invoke<void>(native::CLEAR_CAR_LAST_DAMAGE_ENTITY, e.handle);
        }
        if (IsLocalEnteringCar(e.handle) || (local_car_ == e.handle && GetSeat(e.handle, local_ped_) <= 0)) return;
        const bool airborne = (s.flags & WorldEntityFlag::Airborne) != 0;
        DriveReplicaCar(e.handle, s.position, s.rotation, s.velocity, airborne, frame_seconds_);
        UpdateReplicaDriver(e.handle, s.position, s.velocity, airborne, game_time_ms_);
        const bool siren = (s.flags & WorldEntityFlag::Siren) != 0;
        if (e.siren != static_cast<int8_t>(siren)) {
            Invoke<void>(native::SET_SIREN_WITH_NO_DRIVER, e.handle, true);
            Invoke<void>(native::SWITCH_CAR_SIREN, e.handle, siren);
            e.siren = static_cast<int8_t>(siren);
        }
        return;
    }

    const bool dead = (s.flags & WorldEntityFlag::Dead) != 0;
    if (!dead && PedExists(e.handle) && Invoke<bool>(native::IS_CHAR_DEAD, e.handle).value_or(false)) {
        DeleteMirrorEntity(e); // died here but survived on the host: bring it back
    }
    if (!PedExists(e.handle)) {
        if (dead || mirror_.size() > 64 || !StreamModel(s.model, native::IS_THIS_MODEL_A_PED)) return; // episode check
        const int32_t type = s.ped_type <= 30 ? s.ped_type : 4;
        Invoke<void>(native::CREATE_CHAR, type, s.model, s.position.x, s.position.y, s.position.z, &e.handle, true);
        Invoke<void>(native::MARK_MODEL_AS_NO_LONGER_NEEDED, s.model);
        if (!PedExists(e.handle)) return;
        Invoke<void>(native::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS, e.handle, true); // a puppet: host's AI decides
        // Hits are measured against a large pool and reported to the host (which owns its life).
        Invoke<void>(native::SET_CHAR_SUFFERS_CRITICAL_HITS, e.handle, false);
        Invoke<void>(native::SET_CHAR_MAX_HEALTH, e.handle, kReplicaHealth);
        Invoke<void>(native::SET_CHAR_HEALTH, e.handle, kReplicaHealth);
        Invoke<void>(native::CLEAR_CHAR_LAST_DAMAGE_ENTITY, e.handle);
        Invoke<void>(native::SET_CHAR_HEADING, e.handle, HeadingDegrees(s.heading_rad));
        e.dead = false;
        e.moving = false;
    }
    if (dead) {
        if (!e.dead) { // died on the host: let it fall here too
            Invoke<void>(native::SET_CHAR_INVINCIBLE, e.handle, false);
            Invoke<void>(native::SET_CHAR_HEALTH, e.handle, uint32_t{0});
            e.dead = true;
        }
        return;
    }
    // In a car on the host: sit in the mirrored car.
    if (s.vehicle_id != 0) {
        const auto car = mirror_.find(s.vehicle_id);
        const auto shared = vehicles_.find(common::WorldVehicleNetId(s.vehicle_id));
        const int32_t handle = shared != vehicles_.end() ? shared->second.handle :
            car != mirror_.end() && !car->second.pending_removal ? car->second.handle : 0;
        if (!CarExists(handle) || IsLocalEnteringCar(handle) ||
            (handle == local_car_ && GetSeat(handle, local_ped_) <= 0)) return;
        if (CurrentCar(e.handle) == handle) {
            // The host's police passenger shooting at the local player from the car: a real drive-by here,
            // like the on-foot fight below (the driver's chase arrives through the car's own motion).
            if ((s.flags & WorldEntityFlag::Attacking) != 0 && s.seat > 0) {
                if (!e.attacking || game_time_ms_ - e.attack_task_ms >= 3000) {
                    constexpr uint32_t kPistol = 7;
                    if (!e.weapon) {
                        Invoke<void>(native::GIVE_WEAPON_TO_CHAR, e.handle, kPistol, uint32_t{300}, false);
                        e.weapon = kPistol;
                    }
                    Invoke<void>(native::TASK_DRIVE_BY, e.handle, local_ped_, int32_t{0}, 0.0f, 0.0f, 0.0f, 360.0f,
                                 int32_t{0}, false, int32_t{100});
                    e.attack_task_ms = game_time_ms_;
                }
                e.attacking = true;
            } else if (e.attacking) {
                Invoke<void>(native::CLEAR_CHAR_TASKS, e.handle);
                e.attacking = false;
            }
            return;
        }
        if (s.seat <= 0) {
            int32_t driver = 0;
            Invoke<void>(native::GET_DRIVER_OF_CAR, handle, &driver);
            if (!driver) Invoke<void>(native::WARP_CHAR_INTO_CAR, e.handle, handle);
        } else if (Invoke<bool>(native::IS_CAR_PASSENGER_SEAT_FREE, handle, uint32_t(s.seat - 1)).value_or(false)) {
            Invoke<void>(native::WARP_CHAR_INTO_CAR_AS_PASSENGER, e.handle, handle, uint32_t(s.seat - 1));
        }
        return;
    }
    if (const int32_t car = CurrentCar(e.handle)) Invoke<void>(native::TASK_LEAVE_CAR_IMMEDIATELY, e.handle, car);

    if (s.weapon != e.weapon) { // same gun in hand as on the host
        if (s.weapon && episode_guard_.IsWeaponAllowed(s.weapon)) {
            Invoke<void>(native::GIVE_WEAPON_TO_CHAR, e.handle, s.weapon, uint32_t{300}, false);
        }
        e.weapon = s.weapon;
    }
    // The host's police fighting the local player (the runtime keeps Attacking only when we are the
    // target): fight here with the game's own AI, so shots, aim and damage are real and local.
    // Position follows the host loosely (both sides chase the same player).
    if ((s.flags & WorldEntityFlag::Attacking) != 0) {
        Vec3 here;
        if (Invoke<void>(native::GET_CHAR_COORDINATES, e.handle, &here.x, &here.y, &here.z) &&
            (HorizontalDistance(s.position, here) > 12.0f || std::fabs(s.position.z - here.z) > 4.0f)) {
            Invoke<void>(native::SET_CHAR_COORDINATES_NO_OFFSET, e.handle, s.position.x, s.position.y, s.position.z);
            e.attack_task_ms = 0;
        }
        if (!e.attacking || game_time_ms_ - e.attack_task_ms >= 3000) {
            constexpr uint32_t kPistol = 7;
            if (!e.weapon) {
                Invoke<void>(native::GIVE_WEAPON_TO_CHAR, e.handle, kPistol, uint32_t{300}, false);
                e.weapon = kPistol;
            }
            Invoke<void>(native::TASK_COMBAT, e.handle, local_ped_);
            e.attack_task_ms = game_time_ms_;
        }
        e.attacking = true;
        e.moving = false;
        return;
    }
    if (e.attacking) {
        Invoke<void>(native::CLEAR_CHAR_TASKS, e.handle);
        e.attacking = false;
    }

    // On foot: same approach as partners (correct only on divergence, walk towards the target).
    Vec3 current;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, e.handle, &current.x, &current.y, &current.z)) return;
    const float speed = std::hypot(s.velocity.x, s.velocity.y);
    const bool moving = speed > 0.3f;
    const bool snapped = (HorizontalDistance(s.position, current) > (moving ? 4.0f : 1.5f) ||
                          std::fabs(s.position.z - current.z) > 2.5f) &&
                         Invoke<void>(native::SET_CHAR_COORDINATES_NO_OFFSET, e.handle, s.position.x, s.position.y, s.position.z);
    const auto now = game_time_ms_;
    if (!moving) {
        if (e.moving) Invoke<void>(native::CLEAR_CHAR_TASKS, e.handle);
        float heading = 0.0f;
        Invoke<void>(native::GET_CHAR_HEADING, e.handle, &heading);
        if (snapped || HeadingDifference(heading, HeadingDegrees(s.heading_rad)) > 15.0f) {
            Invoke<void>(native::SET_CHAR_HEADING, e.handle, HeadingDegrees(s.heading_rad));
        }
        e.moving = false;
        return;
    }
    const Vec3 target{s.position.x + s.velocity.x * 0.9f, s.position.y + s.velocity.y * 0.9f, s.position.z};
    const auto task_age = now - e.last_task_ms;
    if (snapped || !e.moving || (task_age >= 180 && NeedsNewPedTarget(current, e.last_target, target, s.velocity)) || task_age >= 1600) {
        const int32_t gait = speed > 4.5f ? 4 : speed > 2.0f ? 3 : 2;
        Invoke<void>(native::TASK_GO_STRAIGHT_TO_COORD, e.handle, target.x, target.y, target.z, gait, uint32_t{2000});
        e.last_task_ms = now;
        e.last_target = target;
    }
    e.moving = true;
}
std::vector<std::pair<uint16_t, uint32_t>> RageGameBridge::TakeWorldDamageDealt() {
    std::vector<std::pair<uint16_t, uint32_t>> hits;
    if (!mirror_on_ || !local_ped_) return hits;
    for (auto& [id, e] : mirror_) {
        if (e.kind == WorldEntityKind::Ped) {
            if (!PedExists(e.handle) || e.dead) continue;
            uint32_t health = kReplicaHealth;
            if (!Invoke<void>(native::GET_CHAR_HEALTH, e.handle, &health) || health >= kReplicaHealth) continue;
            const bool ours = Invoke<bool>(native::HAS_CHAR_BEEN_DAMAGED_BY_CHAR, e.handle, local_ped_, false).value_or(false);
            Invoke<void>(native::CLEAR_CHAR_LAST_DAMAGE_ENTITY, e.handle);
            if (!Invoke<bool>(native::IS_CHAR_DEAD, e.handle).value_or(false)) {
                Invoke<void>(native::SET_CHAR_HEALTH, e.handle, kReplicaHealth); // the host decides if it dies
            }
            if (ours) hits.emplace_back(id, std::min<uint32_t>(kReplicaHealth - health, 1000));
        } else if (CarExists(e.handle)) {
            uint32_t health = e.car_health;
            if (!Invoke<void>(native::GET_CAR_HEALTH, e.handle, &health) || health >= e.car_health) continue;
            const bool ours = Invoke<bool>(native::HAS_CAR_BEEN_DAMAGED_BY_CHAR, e.handle, local_ped_).value_or(false);
            Invoke<void>(native::CLEAR_CAR_LAST_DAMAGE_ENTITY, e.handle);
            const uint32_t lost = e.car_health - health;
            Invoke<void>(native::SET_CAR_HEALTH, e.handle, e.car_health);
            if (ours) hits.emplace_back(id, std::min<uint32_t>(lost, 1000));
        }
    }
    return hits;
}

void RageGameBridge::ApplyWorldDamage(uint16_t entity_id, uint32_t amount) {
    for (const auto& [ped, id] : world_peds_) {
        if (id != entity_id || !PedExists(ped)) continue;
        for (const auto& partner : remote_peds_) { // the same punch, already thrown here by the partner's character
            if (!partner.slot || !Invoke<bool>(native::HAS_CHAR_BEEN_DAMAGED_BY_CHAR, ped, partner.handle, false).value_or(false)) continue;
            Invoke<void>(native::CLEAR_CHAR_LAST_DAMAGE_ENTITY, ped);
            return;
        }
        uint32_t health = 0;
        if (Invoke<void>(native::GET_CHAR_HEALTH, ped, &health)) {
            Invoke<void>(native::SET_CHAR_HEALTH, ped, health > amount ? health - amount : uint32_t{0});
        }
        return;
    }
    for (const auto& [car, id] : world_cars_) {
        if (id != entity_id || !CarExists(car)) continue;
        uint32_t health = 0;
        if (Invoke<void>(native::GET_CAR_HEALTH, car, &health)) {
            Invoke<void>(native::SET_CAR_HEALTH, car, health > amount ? health - amount : uint32_t{0});
        }
        return;
    }
}

std::pair<size_t, size_t> RageGameBridge::CountMirroredEntities() const {
    size_t peds = 0, cars = 0;
    for (const auto& [id, e] : mirror_) {
        if (e.kind == WorldEntityKind::Vehicle) {
            if (CarExists(e.handle)) ++cars;
        } else if (PedExists(e.handle)) {
            ++peds;
        }
    }
    return {peds, cars};
}

void RageGameBridge::RemoveWorldEntity(uint16_t id) {
    const auto it = mirror_.find(id);
    if (it == mirror_.end()) return;
    auto& e = it->second;
    // The car the player is in or getting into stays until they are done with it (Refresh deletes it).
    if (e.kind == WorldEntityKind::Vehicle && e.handle && (e.handle == local_car_ || IsLocalEnteringCar(e.handle))) {
        e.pending_removal = true;
        if (!e.removal_started_ms) e.removal_started_ms = game_time_ms_;
        return;
    }
    DeleteMirrorEntity(e);
    mirror_.erase(it);
}

std::optional<uint8_t> RageGameBridge::TakeCheatUsed() {
    if (!local_ped_) return std::nullopt;
    uint32_t now = 0;
    Invoke<void>(native::GET_GAME_TIMER, &now);
    constexpr int32_t window_ms = 1500;
    std::optional<uint8_t> used;
    bool any_recent = false;
    for (uint8_t cheat = 0; cheat < cheat_reported_ms_.size(); ++cheat) {
        if (!Invoke<bool>(native::CHEAT_HAPPENED_RECENTLY, int32_t{cheat}, window_ms).value_or(false)) continue;
        any_recent = true;
        if (!used && (cheat_reported_ms_[cheat] == 0 || now - cheat_reported_ms_[cheat] > 5000)) {
            cheat_reported_ms_[cheat] = now ? now : 1;
            used = cheat;
        }
    }
    // Remember cheat-free values (every 0.5 s) so a blocked cheat can be undone.
    if (!any_recent && now >= next_safe_record_ms_) {
        RecordCheatFreeState();
        next_safe_record_ms_ = now + 500;
    }
    return used;
}

void RageGameBridge::RecordCheatFreeState() {
    safe_state_recorded_ = true;
    Invoke<void>(native::GET_CHAR_HEALTH, local_ped_, &safe_health_);
    if (const auto wanted = ReadWantedLevel()) safe_wanted_ = *wanted;
    // Weapon slots 1..11 (melee .. parachute), same reading as the respawn inventory.
    safe_weapons_.clear();
    for (uint32_t slot = 1; slot <= 11; ++slot) {
        uint32_t weapon = 0, slot_ammo = 0, extra = 0, ammo = 0;
        if (Invoke<void>(native::GET_CHAR_WEAPON_IN_SLOT, local_ped_, slot, &weapon, &slot_ammo, &extra) && weapon != 0 &&
            Invoke<void>(native::GET_AMMO_IN_CHAR_WEAPON, local_ped_, weapon, &ammo)) {
            safe_weapons_.push_back({slot, weapon, ammo});
        }
    }
    safe_current_weapon_ = 0;
    Invoke<bool>(native::GET_CURRENT_CHAR_WEAPON, local_ped_, &safe_current_weapon_);
    uint32_t weather = UINT32_MAX;
    if (Invoke<void>(native::GET_CURRENT_WEATHER, &weather) && weather <= kMaxWeatherType) safe_weather_ = weather;
    Vec3 pos;
    safe_closest_car_ = 0;
    if (Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &pos.x, &pos.y, &pos.z)) {
        safe_closest_car_ = Invoke<int32_t>(native::GET_CLOSEST_CAR, pos.x, pos.y, pos.z, 8.0f, false, uint32_t{70}).value_or(0);
    }
}

void RageGameBridge::UndoCheat() {
    if (!local_ped_ || !safe_state_recorded_) return;
    Invoke<void>(native::SET_CHAR_HEALTH, local_ped_, safe_health_);
    const auto wanted = ReadWantedLevel();
    if (wanted && *wanted != safe_wanted_) ApplyWantedLevel(safe_wanted_);

    // Weapons/ammo: back to exactly what the player had (armour cannot be lowered by any native).
    Invoke<void>(native::REMOVE_ALL_CHAR_WEAPONS, local_ped_);
    for (const auto& saved : safe_weapons_) {
        Invoke<void>(native::GIVE_WEAPON_TO_CHAR, local_ped_, saved.weapon, saved.ammo, false);
        Invoke<void>(native::SET_CHAR_AMMO, local_ped_, saved.weapon, saved.ammo);
    }
    Invoke<void>(native::SET_CURRENT_CHAR_WEAPON, local_ped_, safe_current_weapon_, true);

    // Weather: guests follow the host's weather anyway; the host goes back to its previous weather.
    uint32_t weather = UINT32_MAX;
    if (!environment_forced_ && safe_weather_ <= kMaxWeatherType && Invoke<void>(native::GET_CURRENT_WEATHER, &weather) &&
        weather != safe_weather_) {
        Invoke<void>(native::FORCE_WEATHER_NOW, safe_weather_);
        Invoke<void>(native::RELEASE_WEATHER);
    }

    // Spawned car: a parked car right next to us that was not there before the cheat.
    Vec3 pos;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &pos.x, &pos.y, &pos.z)) return;
    int32_t car = Invoke<int32_t>(native::GET_CLOSEST_CAR, pos.x, pos.y, pos.z, 8.0f, false, uint32_t{70}).value_or(0);
    Vec3 velocity;
    if (!CarExists(car) || car == safe_closest_car_ || car == CurrentCar(local_ped_) || IsPlayerOwnedCar(car) ||
        std::ranges::any_of(mirror_, [car](const auto& entry) { return entry.second.handle == car; }) ||
        !ReadCarWorldVelocity(car, velocity) || std::hypot(velocity.x, velocity.y, velocity.z) > 0.5f) {
        return;
    }
    int32_t driver = 0;
    Invoke<void>(native::GET_DRIVER_OF_CAR, car, &driver);
    if (driver) return; // a car with someone in it was not spawned by a cheat
    Invoke<void>(native::DELETE_CAR, &car);
    common::logging::LogInfo("Blocked cheat: removed the vehicle it spawned.");
}

bool RageGameBridge::EnterNearestPartnerCarAsPassenger() {
    if (!local_ped_ || CurrentCar(local_ped_) || !Invoke<bool>(native::IS_CHAR_ON_FOOT, local_ped_).value_or(false)) return false;
    Vec3 me;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &me.x, &me.y, &me.z)) return false;

    // Nearest car (within 6 m) that another player is driving.
    int32_t best_car = 0;
    float best_distance = 6.0f;
    for (const auto& [id, car] : vehicles_) {
        if (!car.replica || !CarExists(car.handle)) continue;
        int32_t driver = 0;
        Invoke<void>(native::GET_DRIVER_OF_CAR, car.handle, &driver);
        if (!driver || driver == local_ped_ || !IsPlayerPed(driver)) continue; // empty car: the game's normal F
        Vec3 pos;
        if (!Invoke<void>(native::GET_CAR_COORDINATES, car.handle, &pos.x, &pos.y, &pos.z)) continue;
        const float distance = std::hypot(pos.x - me.x, pos.y - me.y, pos.z - me.z);
        if (distance < best_distance) {
            best_distance = distance;
            best_car = car.handle;
        }
    }
    if (!best_car) return false;

    // Free passenger seat whose door is closest to us, in the car's own frame (+X right, +Y forward).
    Vec3 local;
    Invoke<void>(native::GET_OFFSET_FROM_CAR_GIVEN_WORLD_COORDS, best_car, me.x, me.y, me.z, &local.x, &local.y, &local.z);
    uint32_t passengers = 0;
    Invoke<void>(native::GET_MAXIMUM_NUMBER_OF_PASSENGERS, best_car, &passengers);
    passengers = std::min<uint32_t>(passengers, common::kMaxVehicleSeats - 1);
    int32_t best_seat = -1;
    float best_door = 1e9f;
    for (uint32_t seat = 0; seat < passengers; ++seat) {
        if (!Invoke<bool>(native::IS_CAR_PASSENGER_SEAT_FREE, best_car, seat).value_or(false)) continue;
        // Seat 0 = front right, 1 = rear left, 2 = rear right; further seats go back along the sides.
        const float door_x = seat == 0 ? 1.0f : (seat % 2 == 1 ? -1.0f : 1.0f);
        const float door_y = seat == 0 ? 0.3f : -0.8f - 0.7f * static_cast<float>((seat - 1) / 2);
        const float door = std::hypot(local.x - door_x, local.y - door_y);
        if (door < best_door) {
            best_door = door;
            best_seat = static_cast<int32_t>(seat);
        }
    }
    if (best_seat < 0) return false;
    Invoke<void>(native::TASK_ENTER_CAR_AS_PASSENGER, local_ped_, best_car, uint32_t{6000}, static_cast<uint32_t>(best_seat));
    return true; // the seat is then detected and synced like any other entry (host validates it)
}

IGameBridge::MissionStatus RageGameBridge::ReadMissionStatus() {
    MissionStatus status;
    if (!local_ped_) return status;
    status.in_mission = Invoke<bool>(native::GET_MISSION_FLAG).value_or(false);
    const int32_t cutscene_ms = Invoke<int32_t>(native::GET_CUTSCENE_TIME).value_or(0);
    status.cutscene = cutscene_ms > 0 && !Invoke<bool>(native::HAS_CUTSCENE_FINISHED).value_or(true);
    status.player_control = player_index_ < 0 || Invoke<bool>(native::IS_PLAYER_CONTROL_ON, player_index_).value_or(true);
    // Missions run as their own script thread: the newest one when the mission flag rises.
    if (status.in_mission && !mission_was_active_) mission_script_ = rage::NewestScriptName();
    if (!status.in_mission) mission_script_.clear();
    mission_was_active_ = status.in_mission;
    status.script = mission_script_;
    return status;
}

// ---- Spare vehicles for missions (host) ------------------------------------------------------
// Missions hand the player one vehicle (and sometimes fill its seats with mission characters), so the
// partners would be left on foot. When the host is on a mission vehicle, or one stands empty beside the
// host, spares of the same model are placed next to it: two of a bike, one of a car. They are normal
// vehicles for the world mirror and the traffic hand-over (a partner gets in and drives), and are
// released when the mission ends.
bool RageGameBridge::IsMissionExtra(int32_t car) const {
    return car && std::ranges::find(mission_extras_, car) != mission_extras_.end();
}

bool RageGameBridge::SpawnMissionExtra(int32_t source, uint32_t model, int index) {
    const bool bike = ClassOfVehicle(source) == VehicleClass::Bike;
    float heading = 0.0f;
    Vec3 source_pos;
    if (!Invoke<void>(native::GET_CAR_HEADING, source, &heading) ||
        !Invoke<void>(native::GET_CAR_COORDINATES, source, &source_pos.x, &source_pos.y, &source_pos.z)) return false;
    // Beside the source (right, left), then behind it; bikes park closer together.
    const float side = bike ? 1.8f : 3.6f;
    const float back = bike ? -3.0f : -6.5f;
    const float offsets[][2]{{side * (1 + index), 0.0f}, {-side * (1 + index), 0.0f},
                             {0.0f, back * (1 + index)}, {side, back}, {-side, back}};
    const auto free_at = [&](const Vec3& p) {
        const float r = bike ? 1.0f : 1.6f;
        float ground = 0.0f;
        Invoke<uint32_t>(native::GET_GROUND_Z_FOR_3D_COORD, p.x, p.y, p.z + 1.5f, &ground);
        if (ground == 0.0f || std::fabs(ground - source_pos.z) > 2.5f) return false;
        return !Invoke<bool>(native::IS_AREA_OCCUPIED, p.x - r, p.y - r, ground + 0.2f, p.x + r, p.y + r, ground + 2.0f,
                             false, true, false, false, false).value_or(true);
    };
    std::optional<Vec3> spot;
    for (const auto& o : offsets) {
        Vec3 p;
        if (Invoke<void>(native::GET_OFFSET_FROM_CAR_IN_WORLD_COORDS, source, o[0], o[1], 0.0f, &p.x, &p.y, &p.z) &&
            free_at(p)) {
            spot = p;
            break;
        }
    }
    for (uint32_t n = 1; !spot && n <= 4; ++n) { // nowhere beside it: the nearest free road nodes
        Vec3 p;
        float node_heading = 0.0f;
        if (Invoke<bool>(native::GET_NTH_CLOSEST_CAR_NODE_WITH_HEADING, source_pos.x, source_pos.y, source_pos.z, n,
                         &p.x, &p.y, &p.z, &node_heading).value_or(false) &&
            HorizontalDistance(p, source_pos) < 30.0f && free_at(p)) {
            spot = p;
            heading = node_heading;
        }
    }
    if (!spot || !StreamModel(model, native::IS_THIS_MODEL_A_VEHICLE)) return false; // episode check
    int32_t car = 0;
    Invoke<void>(native::CREATE_CAR, model, spot->x, spot->y, spot->z, &car, true);
    Invoke<void>(native::MARK_MODEL_AS_NO_LONGER_NEEDED, model);
    if (!CarExists(car)) return false;
    Invoke<void>(native::SET_CAR_HEADING, car, heading);
    Invoke<void>(native::SET_CAR_ON_GROUND_PROPERLY, car);
    mission_extras_.push_back(car);
    return true;
}

void RageGameBridge::ProvideMissionVehicles(size_t partners) {
    if (!local_ped_ || partners == 0 || game_time_ms_ < next_mission_vehicle_check_ms_) return;
    next_mission_vehicle_check_ms_ = game_time_ms_ + 1000;
    constexpr size_t kMaxSources = 2; // per mission: the vehicle(s) the mission gives the player
    constexpr size_t kMaxExtras = 4;
    if (mission_extra_sources_.size() >= kMaxSources || mission_extras_.size() >= kMaxExtras) return;
    const auto is_candidate = [this](int32_t car) {
        if (!CarExists(car) || IsMissionExtra(car) || std::ranges::find(mission_extra_sources_, car) != mission_extra_sources_.end() ||
            std::ranges::any_of(vehicles_, [car](const auto& entry) { return entry.second.handle == car && entry.second.replica; })) {
            return false;
        }
        return Invoke<bool>(native::IS_CAR_A_MISSION_CAR, car).value_or(false);
    };
    int32_t source = 0;
    if (const int32_t own = CurrentCar(local_ped_); own && GetSeat(own, local_ped_) == 0 && is_candidate(own)) {
        source = own; // the host is riding the mission's vehicle
    } else {
        Vec3 host;
        if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &host.x, &host.y, &host.z)) return;
        float best = 25.0f;
        for (const auto& [car, id] : world_cars_) {
            int32_t driver = 0;
            Vec3 p;
            if (!is_candidate(car) || (Invoke<void>(native::GET_DRIVER_OF_CAR, car, &driver) && driver) ||
                !Invoke<void>(native::GET_CAR_COORDINATES, car, &p.x, &p.y, &p.z) || std::fabs(p.z - host.z) > 4.0f) continue;
            if (const float d = HorizontalDistance(p, host); d < best) {
                best = d;
                source = car;
            }
        }
    }
    if (!source) return;
    const auto kind = ClassOfVehicle(source);
    if (kind == VehicleClass::Heli || kind == VehicleClass::Boat) return; // no safe spot logic for those
    uint32_t model = 0;
    if (!Invoke<void>(native::GET_CAR_MODEL, source, &model) || !model) return;
    mission_extra_sources_.push_back(source);
    int spawned = 0;
    for (int i = 0; i < MissionExtrasFor(kind) && mission_extras_.size() < kMaxExtras; ++i) {
        if (SpawnMissionExtra(source, model, i)) ++spawned;
    }
    common::logging::LogInfo("Mission vehicle found: " + std::to_string(spawned) + " spare " +
                             (kind == VehicleClass::Bike ? "bike(s)" : "vehicle(s)") + " placed beside it for the partners.");
}

void RageGameBridge::ReleaseMissionVehicles() {
    for (int32_t car : mission_extras_) {
        // One a partner is still driving is released when they leave it (ReleaseVehicle).
        const bool shared = std::ranges::any_of(vehicles_, [car](const auto& entry) { return entry.second.handle == car; });
        if (!shared && CarExists(car)) Invoke<void>(native::MARK_CAR_AS_NO_LONGER_NEEDED, &car);
    }
    if (!mission_extras_.empty()) {
        common::logging::LogInfo("Mission over: " + std::to_string(mission_extras_.size()) + " spare vehicle(s) released.");
    }
    mission_extras_.clear();
    mission_extra_sources_.clear();
}

bool RageGameBridge::SkipCutscene() {
    if (!local_ped_) return false;
    Invoke<void>(native::STOP_CUTSCENE); // the mission script waits for HAS_CUTSCENE_FINISHED and moves on
    return true;
}

std::optional<int32_t> RageGameBridge::ReadLocalMoney() const {
    if (!local_ped_ || player_index_ < 0) return std::nullopt;
    uint32_t money = 0;
    if (!Invoke<void>(native::STORE_SCORE, player_index_, &money)) return std::nullopt;
    return static_cast<int32_t>(money);
}

void RageGameBridge::AddLocalMoney(int32_t amount) {
    if (!local_ped_ || player_index_ < 0 || amount <= 0) return;
    Invoke<void>(native::ADD_SCORE, player_index_, amount);
}

void RageGameBridge::ApplyPartnerVisibility(common::PlayerId id) {
    const int32_t handle = remote_peds_[id].handle;
    if (!PedExists(handle)) return;
    Invoke<void>(native::SET_CHAR_VISIBLE, handle, !partner_hidden_[id]);
    if (!CurrentCar(handle)) Invoke<void>(native::SET_CHAR_COLLISION, handle, !partner_hidden_[id]);
}

void RageGameBridge::SetPartnerHidden(common::PlayerId id, bool hidden) {
    if (id >= partner_hidden_.size() || partner_hidden_[id] == hidden) return;
    partner_hidden_[id] = hidden;
    ApplyPartnerVisibility(id);
}

void RageGameBridge::SetCutsceneProtection(bool enabled) {
    if (enabled == cutscene_protection_) return;
    cutscene_protection_ = enabled;
    RefreshInvincibility();
}

void RageGameBridge::RefreshInvincibility() {
    const bool want = revive_stage_ != 0 || cutscene_protection_ ||
                      static_cast<int32_t>(explosion_shield_until_ms_ - game_time_ms_) > 0;
    if (want == invincible_applied_ || player_index_ < 0) return;
    Invoke<void>(native::SET_PLAYER_INVINCIBLE, player_index_, want);
    invincible_applied_ = want;
}

// ---- Host police after partners -----------------------------------------------------------
constexpr uint32_t kPedTypeCop = 6; // GTA IV CREATE_CHAR/GET_PED_TYPE: 4 civ male, 5 civ female, 6 cop
constexpr float kPoliceEngageRange = 60.0f;

bool RageGameBridge::IsCop(int32_t ped) {
    uint32_t type = 0;
    if (Invoke<void>(native::GET_PED_TYPE, ped, &type) && type == kPedTypeCop) return true;
    if (cop_models_.empty()) {
        for (const char* name : {"M_Y_COP", "M_M_FATCOP_01", "M_Y_COP_TRAFFIC", "M_Y_STROOPER", "M_Y_SWAT", "M_M_FBI",
                                 "M_Y_NHELIPILOT"}) {
            if (const auto hash = Invoke<uint32_t>(native::GET_HASH_KEY, name).value_or(0)) cop_models_.push_back(hash);
        }
    }
    uint32_t model = 0;
    return Invoke<void>(native::GET_CHAR_MODEL, ped, &model) && std::ranges::find(cop_models_, model) != cop_models_.end();
}

void RageGameBridge::ReleasePoliceTarget(int32_t ped) {
    if (police_targets_.erase(ped) && PedExists(ped)) Invoke<void>(native::CLEAR_CHAR_TASKS, ped); // back to its own AI
}

// Police in cars (rev. 40): a cop driving chases the partner's replica, a passenger close enough does a
// drive-by, and near a slow car they get out and fight on foot.
constexpr float kPoliceCarEngageRange = 150.0f;
constexpr float kPoliceDriveByRange = 40.0f;
constexpr float kPoliceLeaveCarRange = 20.0f;
constexpr float kPoliceLeaveCarSpeed = 3.0f;   // m/s
constexpr float kPoliceChaseSpeed = 30.0f;     // m/s cap for TASK_CAR_MISSION_PED_TARGET

void RageGameBridge::DirectPoliceAtPartners(bool wanted) {
    if (!local_ped_ || game_time_ms_ < next_police_ms_) return;
    next_police_ms_ = game_time_ms_ + 1000;
    for (auto& ped : remote_peds_) { // the session's stars decide, not what the copy seems to do here
        if (ped.slot && ped.police_ignore == wanted) {
            ped.police_ignore = !wanted;
            Invoke<void>(native::SET_POLICE_IGNORE_PLAYER, ped.slot, ped.police_ignore);
        }
    }
    for (auto it = police_targets_.begin(); it != police_targets_.end();) { // left the tracked set
        it = world_peds_.contains(it->first) ? std::next(it) : police_targets_.erase(it);
    }
    Vec3 host;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &host.x, &host.y, &host.z)) return;
    for (const auto& [ped, id] : world_peds_) {
        if (!wanted || !PedExists(ped) || Invoke<bool>(native::IS_CHAR_DEAD, ped).value_or(true) || !IsCop(ped)) {
            ReleasePoliceTarget(ped);
            continue;
        }
        Vec3 cop;
        if (!Invoke<void>(native::GET_CHAR_COORDINATES, ped, &cop.x, &cop.y, &cop.z)) continue;
        std::optional<common::PlayerId> nearest;
        float best = std::hypot(cop.x - host.x, cop.y - host.y, cop.z - host.z);
        for (common::PlayerId pid = 0; pid < common::kMaxPlayers; ++pid) {
            const int32_t replica = remote_peds_[pid].handle;
            Vec3 p;
            if (!PedExists(replica) || partner_hidden_[pid] ||
                !Invoke<void>(native::GET_CHAR_COORDINATES, replica, &p.x, &p.y, &p.z)) continue;
            const float d = std::hypot(cop.x - p.x, cop.y - p.y, cop.z - p.z);
            if (d < best) {
                best = d;
                nearest = pid;
            }
        }
        const int32_t car = CurrentCar(ped);
        if (!nearest || best > (car ? kPoliceCarEngageRange : kPoliceEngageRange)) {
            ReleasePoliceTarget(ped); // the host stays the game's own target
            continue;
        }
        const int32_t target = remote_peds_[*nearest].handle;
        PoliceMode mode = PoliceMode::Combat;
        if (car) {
            int32_t driver = 0;
            Invoke<void>(native::GET_DRIVER_OF_CAR, car, &driver);
            float car_speed = 0.0f;
            Invoke<void>(native::GET_CAR_SPEED, car, &car_speed);
            if (best < kPoliceLeaveCarRange && car_speed < kPoliceLeaveCarSpeed) {
                mode = PoliceMode::LeaveCar;
            } else if (driver == ped) {
                mode = PoliceMode::Chase;
            } else if (best < kPoliceDriveByRange) {
                mode = PoliceMode::DriveBy;
            } else {
                ReleasePoliceTarget(ped); // a passenger out of range just rides along
                continue;
            }
        }
        const auto found = police_targets_.find(ped);
        const uint32_t renew_ms = mode == PoliceMode::DriveBy ? 3000 : 4000;
        if (found != police_targets_.end() && found->second.player == *nearest && found->second.mode == mode &&
            (mode == PoliceMode::LeaveCar || game_time_ms_ - found->second.tasked_ms < renew_ms)) {
            continue;
        }
        switch (mode) {
        case PoliceMode::Combat:
            Invoke<void>(native::TASK_COMBAT, ped, target);
            break;
        case PoliceMode::Chase:
            // SC-CL TASK_CAR_MISSION_PED_TARGET(ped, car, target, mission 4, speed, 1, 5, 10); mission type not
            // confirmed in game (the catalogue's "unknown" defaults).
            Invoke<void>(native::TASK_CAR_MISSION_PED_TARGET, ped, car, target, uint32_t{4}, kPoliceChaseSpeed,
                         uint32_t{1}, uint32_t{5}, uint32_t{10});
            break;
        case PoliceMode::DriveBy:
            Invoke<void>(native::TASK_DRIVE_BY, ped, target, int32_t{0}, 0.0f, 0.0f, 0.0f, 360.0f, int32_t{0}, false,
                         int32_t{100});
            break;
        case PoliceMode::LeaveCar:
            Invoke<void>(native::TASK_LEAVE_CAR, ped, car); // next round, on foot: TASK_COMBAT
            break;
        }
        police_targets_[ped] = {*nearest, game_time_ms_, mode};
    }
}

// ---- Explosions ----------------------------------------------------------------------------
// eWeapon (SC-CL consts32.h): grenade, molotov, rocket launcher, grenade launcher (+ its grenade),
// pipe bomb, explosive AA12, explosive sniper, sticky bomb.
constexpr uint32_t kExplosiveWeapons[]{4, 5, 18, 21, 25, 28, 30, 35, 36};
constexpr uint8_t kSyncedExplosionTypes[]{0, 1, 2, 3, 4, 5, 6, 7, 12, 13, 14};
constexpr uint32_t kOwnExplosiveWindowMs = 10000;

bool RageGameBridge::IsRecentExplosion(const Vec3& p) const {
    return std::ranges::any_of(recent_explosions_, [&](const RecentExplosion& e) {
        return game_time_ms_ - e.ms < 3000 && std::hypot(p.x - e.position.x, p.y - e.position.y, p.z - e.position.z) < 6.0f;
    });
}

std::optional<IGameBridge::DetectedExplosion> RageGameBridge::DetectExplosion(const std::vector<Vec3>& focus, bool only_own) {
    RefreshInvincibility(); // the explosion shield runs out on its own
    if (!local_ped_) return std::nullopt;
    if (game_time_ms_ >= next_ammo_check_ms_) {
        next_ammo_check_ms_ = game_time_ms_ + 200;
        uint32_t total = 0;
        for (const uint32_t weapon : kExplosiveWeapons) {
            uint32_t ammo = 0;
            if (episode_guard_.IsWeaponAllowed(weapon) && Invoke<void>(native::GET_AMMO_IN_CHAR_WEAPON, local_ped_, weapon, &ammo)) {
                total += std::min<uint32_t>(ammo, 10000);
            }
        }
        if (total < explosive_ammo_) last_explosive_use_ms_ = game_time_ms_;
        explosive_ammo_ = total;
    }
    const bool own = last_explosive_use_ms_ != 0 && game_time_ms_ - last_explosive_use_ms_ < kOwnExplosiveWindowMs;
    if (only_own && !own) return std::nullopt;
    std::erase_if(recent_explosions_, [this](const RecentExplosion& e) { return game_time_ms_ - e.ms >= 3000; });

    Vec3 centre;
    const size_t pick = explosion_focus_++ % (focus.size() + 1);
    if (pick == 0) {
        if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &centre.x, &centre.y, &centre.z)) return std::nullopt;
    } else {
        centre = focus[pick - 1];
    }
    constexpr float kRadius = 120.0f, kHeight = 50.0f;
    for (const uint8_t type : kSyncedExplosionTypes) {
        if (!Invoke<bool>(native::IS_EXPLOSION_IN_SPHERE, int32_t{type}, centre.x, centre.y, centre.z, kRadius).value_or(false)) continue;
        // Binary search with IS_EXPLOSION_IN_AREA down to a ~2 m box. The half tried first alternates
        // between frames so several explosions at once are all found while they last.
        std::array<float, 3> lo{centre.x - kRadius, centre.y - kRadius, centre.z - kHeight};
        std::array<float, 3> hi{centre.x + kRadius, centre.y + kRadius, centre.z + kHeight};
        const auto in_box = [&](const std::array<float, 3>& a, const std::array<float, 3>& b) {
            return Invoke<bool>(native::IS_EXPLOSION_IN_AREA, int32_t{type}, a[0], a[1], a[2], b[0], b[1], b[2]).value_or(false);
        };
        bool found = true;
        const bool low_first = (game_time_ms_ / 16u) % 2u == 0;
        for (int step = 0; step < 32; ++step) {
            size_t axis = 0;
            for (size_t k = 1; k < 3; ++k) if (hi[k] - lo[k] > hi[axis] - lo[axis]) axis = k;
            if (hi[axis] - lo[axis] <= 2.0f) break;
            const float mid = (lo[axis] + hi[axis]) * 0.5f;
            auto lo_a = lo, hi_a = hi, lo_b = lo, hi_b = hi;
            hi_a[axis] = mid;
            lo_b[axis] = mid;
            if (!low_first) {
                std::swap(lo_a, lo_b);
                std::swap(hi_a, hi_b);
            }
            if (in_box(lo_a, hi_a)) {
                lo = lo_a;
                hi = hi_a;
            } else if (in_box(lo_b, hi_b)) {
                lo = lo_b;
                hi = hi_b;
            } else {
                found = false; // gone while searching
                break;
            }
        }
        if (!found) continue;
        const Vec3 position{(lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f};
        if (IsRecentExplosion(position)) continue;
        recent_explosions_.push_back({position, game_time_ms_});
        return DetectedExplosion{type, position, own};
    }
    return std::nullopt;
}

void RageGameBridge::ReplayExplosion(uint8_t type, const Vec3& position, bool shield_local) {
    if (!local_ped_ || !common::protocol::IsSyncedExplosionType(type)) return;
    if (game_time_ms_ - replay_window_ms_ >= 1000) {
        replay_window_ms_ = game_time_ms_;
        replays_in_window_ = 0;
    }
    if (++replays_in_window_ > 10) return; // flood guard
    recent_explosions_.push_back({position, game_time_ms_}); // never detected and sent again
    if (shield_local) {
        Vec3 here;
        if (Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &here.x, &here.y, &here.z) &&
            std::hypot(here.x - position.x, here.y - position.y, here.z - position.z) < 20.0f) {
            explosion_shield_until_ms_ = game_time_ms_ + 1500;
            RefreshInvincibility();
        }
    }
    const float radius = type == 1 ? 3.0f : type >= 3 ? 8.0f : 6.0f;
    Invoke<void>(native::ADD_EXPLOSION, position.x, position.y, position.z, int32_t{type}, radius, true, false, 0.5f);
}
// GTA IV player health runs 100 (dead) .. 200 (full); "down" = less than ~20% of the bar left.
constexpr uint32_t kDownHealth = 120;
constexpr uint32_t kFullHealth = 200;

bool RageGameBridge::IsLocalPlayerDown() const {
    if (!local_ped_ || revive_stage_ != 0 || Invoke<bool>(native::IS_CHAR_DEAD, local_ped_).value_or(true)) return false;
    uint32_t health = kFullHealth;
    return Invoke<void>(native::GET_CHAR_HEALTH, local_ped_, &health) && health < kDownHealth;
}

IGameBridge::TeleportResult RageGameBridge::ReviveLocalPlayer(const std::optional<Vec3>& revive_position, float heading_rad) {
    if (!local_ped_ || player_index_ < 0) {
        revive_stage_ = 0;
        RefreshInvincibility();
        return TeleportResult::Failed;
    }
    uint32_t now = 0;
    Invoke<void>(native::GET_GAME_TIMER, &now);
    const uint32_t elapsed = now - revive_started_ms_;
    switch (revive_stage_) {
        case 0: // can't be finished off while the screen goes dark
            revive_stage_ = 1;
            RefreshInvincibility();
            Invoke<void>(native::DO_SCREEN_FADE_OUT, uint32_t{300});
            revive_started_ms_ = now;
            return TeleportResult::InProgress;
        case 1: {
            if (!Invoke<bool>(native::IS_SCREEN_FADED_OUT).value_or(true) && elapsed < 800) return TeleportResult::InProgress;
            Vec3 here;
            Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &here.x, &here.y, &here.z);
            Vec3 target = here;
            if (revive_position) {
                target = *revive_position;
                Vec3 safe;
                if (Invoke<bool>(native::GET_SAFE_POSITION_FOR_CHAR, revive_position->x, revive_position->y, revive_position->z, true,
                                 &safe.x, &safe.y, &safe.z).value_or(false) &&
                    HorizontalDistance(safe, *revive_position) <= 4.0f && std::fabs(safe.z - revive_position->z) <= 3.0f) {
                    target = safe;
                }
                if (HorizontalDistance(target, here) > 50.0f) {
                    Invoke<void>(native::REQUEST_COLLISION_AT_POSN, target.x, target.y, target.z);
                    Invoke<void>(native::LOAD_SCENE, target.x, target.y, target.z);
                }
            }
            Invoke<void>(native::CLEAR_CHAR_TASKS_IMMEDIATELY, local_ped_); // out of ragdoll / a stuck vehicle
            Invoke<void>(native::SET_CHAR_COORDINATES, local_ped_, target.x, target.y, target.z);
            if (revive_position) Invoke<void>(native::SET_CHAR_HEADING, local_ped_, HeadingDegrees(heading_rad));
            Invoke<void>(native::SET_CHAR_HEALTH, local_ped_, kFullHealth);
            revive_stage_ = 2;
            return TeleportResult::InProgress;
        }
        case 2: // short black screen (~1.5 s in total), then back
            if (elapsed < 1500) return TeleportResult::InProgress;
            Invoke<void>(native::DO_SCREEN_FADE_IN, uint32_t{500});
            revive_stage_ = 3;
            return TeleportResult::InProgress;
        default: // 2 s of grace after the screen comes back
            if (elapsed < 3500) return TeleportResult::InProgress;
            revive_stage_ = 0;
            RefreshInvincibility();
            return TeleportResult::Done;
    }
}

void RageGameBridge::SetRespawnFallback(const std::optional<Vec3>& restart_position, float heading_rad) {
    if (restart_position) {
        Invoke<void>(native::OVERRIDE_NEXT_RESTART, restart_position->x, restart_position->y, restart_position->z,
                     HeadingDegrees(heading_rad));
        respawn_fallback_active_ = true; // weapons come back through the respawn inventory
    } else if (respawn_fallback_active_) {
        Invoke<void>(native::CANCEL_OVERRIDE_RESTART);
        respawn_fallback_active_ = false;
    }
}

void RageGameBridge::UpdateRespawnInventory(common::Episode episode) {
    const auto clear = [this] {
        respawn_weapons_.clear();
        respawn_death_ms_.reset();
        respawn_ready_ms_.reset();
    };
    if (inventory_episode_ != episode) {
        clear();
        inventory_episode_ = episode;
        inventory_capture_ms_ = game_time_ms_ - 250u;
    }
    if (!respawn_inventory_enabled_ || episode == common::Episode::Unknown) {
        clear();
        inventory_capture_ms_ = game_time_ms_ - 250u;
        return;
    }
    const bool dead = (player_index_ >= 0 && Invoke<bool>(native::IS_PLAYER_DEAD, player_index_).value_or(false)) ||
                      (local_ped_ && Invoke<bool>(native::IS_CHAR_DEAD, local_ped_).value_or(false));
    if (dead) {
        if (!respawn_death_ms_) respawn_death_ms_ = game_time_ms_;
        respawn_ready_ms_.reset();
        return;
    }
    if (!local_ped_) return;
    if (respawn_death_ms_ && !IsRespawning()) clear();

    if (IsRespawning()) {
        if (player_index_ < 0 || !Invoke<bool>(native::IS_PLAYER_CONTROL_ON, player_index_).value_or(false)) {
            respawn_ready_ms_.reset();
            return;
        }
        if (!respawn_ready_ms_) respawn_ready_ms_ = game_time_ms_;
        if (game_time_ms_ - *respawn_ready_ms_ < 300u) return;
        for (const auto& saved : respawn_weapons_) {
            uint32_t present = 0, slot_ammo = 0, extra = 0;
            if (!episode_guard_.IsWeaponAllowed(saved.weapon) ||
                !Invoke<void>(native::GET_CHAR_WEAPON_IN_SLOT, local_ped_, saved.slot, &present, &slot_ammo, &extra)) continue;
            if (present == 0) {
                Invoke<void>(native::GIVE_WEAPON_TO_CHAR, local_ped_, saved.weapon, saved.ammo, false);
            } else if (present == saved.weapon) {
                uint32_t ammo = 0;
                if (Invoke<void>(native::GET_AMMO_IN_CHAR_WEAPON, local_ped_, saved.weapon, &ammo) && ammo < saved.ammo) {
                    Invoke<void>(native::SET_CHAR_AMMO, local_ped_, saved.weapon, saved.ammo);
                }
            }
        }
        clear();
        return;
    }

    if (game_time_ms_ - inventory_capture_ms_ < 250u) return;
    inventory_capture_ms_ = game_time_ms_;
    respawn_weapons_.clear();
    // SC-CL eWeaponSlot: melee through parachute. Skip unarmed and the script detonator slot.
    for (uint32_t slot = 1; slot <= 11; ++slot) {
        uint32_t weapon = 0, slot_ammo = 0, extra = 0, ammo = 0;
        if (Invoke<void>(native::GET_CHAR_WEAPON_IN_SLOT, local_ped_, slot, &weapon, &slot_ammo, &extra) && weapon != 0 &&
            episode_guard_.IsWeaponAllowed(weapon) &&
            Invoke<void>(native::GET_AMMO_IN_CHAR_WEAPON, local_ped_, weapon, &ammo)) {
            respawn_weapons_.push_back({slot, weapon, ammo});
        }
    }
}

// ---- Player skin (F4) ---------------------------------------------------------------------
std::vector<std::string> RageGameBridge::AvailableSkins() const {
    const auto episode = episode_guard_.ActiveEpisode();
    if (episode != skins_episode_) {
        available_skins_.clear();
        for (const auto model : episode_guard_.Skins()) {
            const std::string name(model);
            const auto hash = Invoke<uint32_t>(native::GET_HASH_KEY, name.c_str()).value_or(0);
            if (hash && Invoke<bool>(native::IS_MODEL_IN_CDIMAGE, hash).value_or(false) &&
                Invoke<bool>(native::IS_THIS_MODEL_A_PED, hash).value_or(false)) available_skins_.push_back(name);
        }
        skins_episode_ = episode;
    }
    return available_skins_;
}

// CHANGE_PLAYER_MODEL gives the player a new ped: done only when nothing holds on to the old one (on foot,
// in control, alive, no mission script running), and the weapons, health and armour move across.
void RageGameBridge::ProtectLocalPassenger() {
    // A partner's vehicle here is a copy pushed by the physics blend toward where the partner drives. When the
    // copy clips a wall, a kerb or a car the real one missed, GTA IV threw the local passenger off the bike (or
    // through the windscreen) for a crash that never happened in the partner's game. In a copy, stay seated: the
    // partner's own game decides the real crashes.
    const bool replica = local_car_ != 0 && std::ranges::any_of(vehicles_, [this](const auto& entry) {
        return entry.second.replica && entry.second.handle == local_car_;
    });
    if (replica == passenger_protected_) return;
    Invoke<void>(native::SET_CHAR_CAN_BE_KNOCKED_OFF_BIKE, local_ped_, !replica);
    Invoke<void>(native::SET_CHAR_WILL_FLY_THROUGH_WINDSCREEN, local_ped_, !replica);
    passenger_protected_ = replica;
    common::logging::LogInfo(replica ? "Riding in a partner's vehicle: the local player stays seated through the copy's bumps."
                    : "Left the partner's vehicle: bike falls and windscreen ejection back to normal.");
}

void RageGameBridge::RestartGameClock(uint32_t now) {
    common::logging::LogInfo("Game timer restarted (" + std::to_string(game_time_ms_) + " -> " + std::to_string(now) +
                             " ms: another episode or a save was loaded); timed waits reset.");
    next_skin_try_ms_ = 0;
    skin_room_ = {};
    next_police_ms_ = 0;
    next_ammo_check_ms_ = 0;
    next_mission_vehicle_check_ms_ = 0;
    next_safe_record_ms_ = 0;
    next_world_discovery_ms_ = 0;
    explosion_shield_until_ms_ = now; // would have kept the player invincible for the old clock's minutes
    reload_until_ms_ = 0;
    respawn_ready_ms_.reset();
    // The loaded game brings its own player character: wear the chosen skin again (or leave the protagonist if it
    // does not exist in this episode), with a fresh voice.
    worn_skin_ = "PLAYER";
    voice_changed_ = false;
    female_pain_ = false;
    game_time_ms_ = now;
    if (test_player_.handle) EndTestPlayer("a game was loaded");
    if (test_player_.remove_ms) DeleteTestPlayer();
    for (common::PlayerId id = 0; id < remote_peds_.size(); ++id) {
        if (remote_peds_[id].slot) DespawnRemotePed(id);
    }
    DropPartnerPlayers();
    RefreshInvincibility();
}

void RageGameBridge::SetSkinWait(const char* reason) {
    if (skin_wait_ == reason) return;
    skin_wait_ = reason;
    if (!skin_wait_.empty()) common::logging::LogInfo("Skin " + wanted_skin_ + " waiting: " + skin_wait_ + ".");
}

void RageGameBridge::TickLocalSkin() {
    const auto same = [](const std::string& a, const std::string& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
            return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
        });
    };
    if (same(wanted_skin_, worn_skin_)) {
        SetSkinWait("");
        return;
    }
    if (game_time_ms_ < next_skin_try_ms_) return;
    next_skin_try_ms_ = game_time_ms_ + 250;
    const bool to_protagonist = same(wanted_skin_, "PLAYER");
    if (!to_protagonist && !episode_guard_.IsSkinAllowed(wanted_skin_)) {
        wanted_skin_ = worn_skin_;
        SetSkinWait("");
        return;
    }
    // Shown in F4 and logged: a skin that never goes on must say why (a host stayed the protagonist and
    // nothing in either log told what held it back).
    if (local_car_) return SetSkinWait("menu.skin_wait_vehicle");
    if (IsRespawning() || player_index_ < 0 || teleport_stage_ != 0 || revive_stage_ != 0 ||
        Invoke<bool>(native::IS_CHAR_DEAD, local_ped_).value_or(true)) return SetSkinWait("menu.skin_wait_busy");
    if (Invoke<bool>(native::GET_MISSION_FLAG).value_or(true)) return SetSkinWait("menu.skin_wait_mission");
    if (!Invoke<bool>(native::IS_PLAYER_CONTROL_ON, player_index_).value_or(false)) return SetSkinWait("menu.skin_wait_control");
    const auto hash = Invoke<uint32_t>(native::GET_HASH_KEY, to_protagonist ? "player" : wanted_skin_.c_str()).value_or(0);
    if (!StreamModel(hash, native::IS_THIS_MODEL_A_PED)) return SetSkinWait("menu.skin_wait_loading"); // try again shortly

    struct Kept { uint32_t weapon; uint32_t ammo; };
    std::vector<Kept> weapons;
    for (uint32_t slot = 1; slot <= 11; ++slot) {
        uint32_t weapon = 0, slot_ammo = 0, extra = 0, ammo = 0;
        if (Invoke<void>(native::GET_CHAR_WEAPON_IN_SLOT, local_ped_, slot, &weapon, &slot_ammo, &extra) && weapon != 0 &&
            Invoke<void>(native::GET_AMMO_IN_CHAR_WEAPON, local_ped_, weapon, &ammo)) weapons.push_back({weapon, ammo});
    }
    uint32_t current = 0, health = 0, armour = 0;
    Invoke<bool>(native::GET_CURRENT_CHAR_WEAPON, local_ped_, &current);
    Invoke<void>(native::GET_CHAR_HEALTH, local_ped_, &health);
    Invoke<void>(native::GET_CHAR_ARMOUR, local_ped_, &armour);

    uint32_t room = 0;
    int32_t interior = 0;
    Vec3 at;
    Invoke<void>(native::GET_KEY_FOR_CHAR_IN_ROOM, local_ped_, &room);
    if (Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &at.x, &at.y, &at.z)) {
        Invoke<void>(native::GET_INTERIOR_AT_COORDS, at.x, at.y, at.z, &interior);
        skin_room_.Remember(room, interior, at.x, at.y, at.z, game_time_ms_);
    }

    if (!Invoke<void>(native::CHANGE_PLAYER_MODEL, player_index_, hash)) return SetSkinWait("menu.skin_wait_failed");
    Invoke<void>(native::MARK_MODEL_AS_NO_LONGER_NEEDED, hash);
    int32_t ped = 0;
    Invoke<void>(native::GET_PLAYER_CHAR, player_index_, &ped);
    if (PedExists(ped)) {
        local_ped_ = ped;
        if (!to_protagonist) Invoke<void>(native::SET_CHAR_DEFAULT_COMPONENT_VARIATION, ped);
        for (const auto& kept : weapons) {
            Invoke<void>(native::GIVE_WEAPON_TO_CHAR, ped, kept.weapon, kept.ammo, false);
            Invoke<void>(native::SET_CHAR_AMMO, ped, kept.weapon, kept.ammo);
        }
        if (current) Invoke<void>(native::SET_CURRENT_CHAR_WEAPON, ped, current, true);
        if (health > 0) Invoke<void>(native::SET_CHAR_HEALTH, ped, health);
        uint32_t now_armour = 0;
        Invoke<void>(native::GET_CHAR_ARMOUR, ped, &now_armour);
        if (armour > now_armour) Invoke<void>(native::ADD_ARMOUR_TO_CHAR, ped, armour - now_armour);
        RefreshInvincibility();
    }
    worn_skin_ = to_protagonist ? "PLAYER" : wanted_skin_;
    SetSkinWait("");
    common::logging::LogInfo("Skin worn: " + worn_skin_ + " (" + std::to_string(weapons.size()) + " weapon(s) kept).");
    ApplySkinVoice(worn_skin_);
}

void RageGameBridge::KeepLocalRoom() {
    if (!skin_room_.Watching() || !local_ped_) return;
    uint32_t room = 0;
    int32_t interior = 0;
    Vec3 at;
    if (!Invoke<void>(native::GET_CHAR_COORDINATES, local_ped_, &at.x, &at.y, &at.z)) return;
    Invoke<void>(native::GET_KEY_FOR_CHAR_IN_ROOM, local_ped_, &room);
    Invoke<void>(native::GET_INTERIOR_AT_COORDS, at.x, at.y, at.z, &interior);
    const uint32_t back = skin_room_.Step(room, interior, at.x, at.y, at.z, game_time_ms_);
    if (!back) return;
    EnterRoom(local_ped_, back);
    Invoke<void>(native::GET_KEY_FOR_CHAR_IN_ROOM, local_ped_, &room);
    common::logging::LogInfo(room == back ? "Skin changed indoors: the player is back in their room."
                                          : "Skin changed indoors: the game did not take the player back into their room; trying again.");
}

// The model change keeps the player's voice: the skin's own voice (skin_voices.hpp), and a woman's pain cries.
void RageGameBridge::ApplySkinVoice(const std::string& skin) {
    const bool protagonist = skin == "PLAYER";
    if (protagonist && !voice_changed_ && !female_pain_) return; // never touched: the game's own voice stays
    const auto voice = VoiceForSkin(skin, episode_guard_.ActiveEpisode());
    const std::string name(voice.voice);
    Invoke<void>(native::SET_LOCAL_PLAYER_VOICE, name.c_str());
    voice_changed_ = !protagonist;
    std::string pain = "unchanged";
    if (voice.female != female_pain_) {
        pain = std::string(voice.female ? kFemalePainVoice : kMalePainVoice);
        Invoke<void>(native::SET_LOCAL_PLAYER_PAIN_VOICE, pain.c_str());
        female_pain_ = voice.female;
    }
    common::logging::LogInfo("Skin voice: " + name + " (pain voice " + pain + ").");
}

void RageGameBridge::ResetSession() {
    SetSharedVehicleCinematic(0);
    ReleaseEnvironment();
    SetWorldMirror(false);
    world_cars_.clear();
    world_peds_.clear();
    SetRespawnFallback(std::nullopt, 0.0f);
    respawn_inventory_enabled_ = false;
    respawn_weapons_.clear();
    respawn_death_ms_.reset();
    respawn_ready_ms_.reset();
    if (revive_stage_ != 0) {
        Invoke<void>(native::DO_SCREEN_FADE_IN, uint32_t{0});
        revive_stage_ = 0;
    }
    cutscene_protection_ = false;
    explosion_shield_until_ms_ = game_time_ms_;
    RefreshInvincibility();
    police_targets_.clear();
    recent_explosions_.clear();
    last_explosive_use_ms_ = 0;
    partner_hidden_ = {};
    if (teleport_stage_ != 0) Invoke<void>(native::DO_SCREEN_FADE_IN, uint32_t{0}); // never leave the screen black
    teleport_stage_ = 0;
    for (common::PlayerId id = 0; id < common::kMaxPlayers; ++id) DespawnRemotePed(id);
    partner_controls_ = {};
    ReleaseMissionVehicles();
    while (!vehicles_.empty()) ReleaseVehicle(vehicles_.begin()->first, false);
    next_vehicle_id_ = 0;
}

} // namespace ivcoop::game
