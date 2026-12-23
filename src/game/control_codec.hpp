#pragma once

#include "common/protocol/messages.hpp"
#include "game/player_pad.hpp"
#include "game/timeline_record.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

// The part of the game's pad that travels to the partners. Only controls that move, fight or drive: the phone,
// the camera, the menus and the radio stay with their player. Pure code, unit-tested.
namespace ivcoop::game {

namespace control_codec {

consteval size_t Index(std::string_view name) {
    for (size_t i = 0; i < timeline::kControlNames.size(); ++i) {
        if (timeline::kControlNames[i] == name) return i;
    }
    throw "unknown control name";
}

// Bit order on the wire: only ever append.
inline constexpr std::array<size_t, 30> kButtons{
    Index("SPRINT"), Index("JUMP"), Index("ENTER"), Index("ATTACK"), Index("ATTACK2"), Index("AIM"), Index("DUCK"),
    Index("COVER"), Index("RELOAD"), Index("MELEE_ATTACK1"), Index("MELEE_ATTACK2"), Index("MELEE_ATTACK3"),
    Index("MELEE_ATTACK4"), Index("MELEE_KICK"), Index("MELEE_BLOCK"), Index("FREE_AIM"), Index("MOUSE_LMB"),
    Index("MOUSE_RMB"), Index("VEH_EXIT"), Index("VEH_HANDBRAKE"), Index("VEH_HANDBRAKE_ALT"),
    Index("MOVE_KEY_STUNTJUMP"), Index("VEH_FLY_THROTTLE_UP"), Index("VEH_FLY_THROTTLE_DOWN"),
    Index("VEH_FLY_YAW_LEFT"), Index("VEH_FLY_YAW_RIGHT"), Index("VEH_FLY_PITCH_UP"), Index("VEH_FLY_PITCH_DOWN"),
    Index("VEH_FLY_ROLL_LEFT"), Index("VEH_FLY_ROLL_RIGHT")};
inline constexpr std::array<size_t, common::protocol::kControlAxes> kAxes{
    Index("MOVE_LEFT"), Index("MOVE_RIGHT"), Index("MOVE_UP"), Index("MOVE_DOWN"), Index("VEH_MOVE_LEFT"),
    Index("VEH_MOVE_RIGHT"), Index("VEH_MOVE_UP"), Index("VEH_MOVE_DOWN"), Index("VEH_ACCELERATE"), Index("VEH_BRAKE")};
inline constexpr size_t kFirstPedal = 8; // axes from here on rest at 0, the sticks at 128

consteval uint32_t Bit(std::string_view name) {
    for (size_t i = 0; i < kButtons.size(); ++i) {
        if (kButtons[i] == Index(name)) return 1u << i;
    }
    throw "not a sent button";
}
// Not a button for the game but a steering axis that rests at 128, and anything else takes over from the wheel keys:
// sent as a button it kept every partner's car on full left lock (rev. 61 test). Its bit stays, unused.
inline constexpr size_t kSteerAxis = Index("MOVE_KEY_STUNTJUMP");
inline constexpr uint32_t kJump = Bit("JUMP");
inline constexpr uint32_t kAttacks = Bit("ATTACK") | Bit("ATTACK2") | Bit("AIM") | Bit("FREE_AIM") | Bit("MOUSE_LMB") |
    Bit("MOUSE_RMB") | Bit("MELEE_ATTACK1") | Bit("MELEE_ATTACK2") | Bit("MELEE_ATTACK3") | Bit("MELEE_ATTACK4") |
    Bit("MELEE_KICK") | Bit("MELEE_BLOCK");
inline constexpr uint32_t kDriving = Bit("VEH_HANDBRAKE") | Bit("VEH_HANDBRAKE_ALT") |
    Bit("VEH_FLY_THROTTLE_UP") | Bit("VEH_FLY_THROTTLE_DOWN") | Bit("VEH_FLY_YAW_LEFT") | Bit("VEH_FLY_YAW_RIGHT") |
    Bit("VEH_FLY_PITCH_UP") | Bit("VEH_FLY_PITCH_DOWN") | Bit("VEH_FLY_ROLL_LEFT") | Bit("VEH_FLY_ROLL_RIGHT");

} // namespace control_codec

// Nothing pressed: buttons up, axes centred (rest values from the recorded timelines).
inline PadFrame NeutralPad() {
    PadFrame pad{};
    for (size_t i = 0; i < pad.size(); ++i) {
        const bool centred = timeline::IsAnalogControl(i) || (i >= control_codec::Index("VEH_GUN_LEFT") && i <= control_codec::Index("VEH_GUN_DOWN")) ||
                             (i >= control_codec::Index("FRONTEND_AXIS_X") && i <= control_codec::Index("FRONTEND_RIGHT_AXIS_Y"));
        if (centred) pad[i] = 128;
    }
    return pad;
}

inline void PackControls(const PadFrame& pad, common::protocol::PlayerControlFrame& out) {
    out.buttons = 0;
    for (size_t i = 0; i < control_codec::kButtons.size(); ++i) {
        if (control_codec::kButtons[i] != control_codec::kSteerAxis && pad[control_codec::kButtons[i]] > 127) out.buttons |= 1u << i;
    }
    for (size_t i = 0; i < out.axes.size(); ++i) out.axes[i] = pad[control_codec::kAxes[i]];
}

inline PadFrame UnpackControls(uint32_t buttons, const std::array<uint8_t, common::protocol::kControlAxes>& axes) {
    PadFrame pad = NeutralPad();
    for (size_t i = 0; i < control_codec::kButtons.size(); ++i) {
        if (control_codec::kButtons[i] != control_codec::kSteerAxis) pad[control_codec::kButtons[i]] = (buttons >> i) & 1u ? 255 : 0;
    }
    for (size_t i = 0; i < axes.size(); ++i) pad[control_codec::kAxes[i]] = axes[i];
    return pad;
}

// What a partner's character may do with its player's controls. Seats, cover, crouching and firearms have their own
// sync (one shot must not count twice, and guns aim with the camera, which here is the local player's).
enum class PartnerRole : uint8_t { Idle, OnFoot, OnFootWithGun, Driver };

inline PadFrame PartnerPad(const PadFrame& pad, PartnerRole role) {
    using namespace control_codec;
    if (role == PartnerRole::Idle) return NeutralPad();
    common::protocol::PlayerControlFrame kept;
    PackControls(pad, kept);
    if (role == PartnerRole::Driver) {
        kept.buttons &= kDriving;
        for (size_t i = 0; i < 4; ++i) kept.axes[i] = 128;
    } else {
        kept.buttons &= Bit("SPRINT") | Bit("JUMP") | (role == PartnerRole::OnFoot ? kAttacks : 0u);
        for (size_t i = 4; i < kept.axes.size(); ++i) kept.axes[i] = i < kFirstPedal ? 128 : 0;
    }
    return UnpackControls(kept.buttons, kept.axes);
}

// What a driver's controls ask of the car, as the game itself works them out: the pedal against the way it is rolling
// brakes, the other one drives.
struct DriverInputs {
    float gas = 0.0f;   // -1 (reverse) .. 1
    float brake = 0.0f; // 0 .. 1
    float steer = 0.0f; // -1 (right) .. 1 (left)
    bool handbrake = false;
};

inline DriverInputs InputsFromPad(const PadFrame& pad, float forward_speed) {
    using control_codec::Index;
    const auto axis = [&pad](size_t i) { return static_cast<float>(pad[i]); };
    DriverInputs out;
    const float pedal = (axis(Index("VEH_ACCELERATE")) - axis(Index("VEH_BRAKE"))) / 255.0f;
    if (std::fabs(forward_speed) > 0.5f && pedal * forward_speed < 0.0f) out.brake = std::fabs(pedal);
    else out.gas = pedal;
    out.steer = std::clamp((axis(Index("VEH_MOVE_LEFT")) - axis(Index("VEH_MOVE_RIGHT"))) / 127.0f, -1.0f, 1.0f);
    out.handbrake = pad[Index("VEH_HANDBRAKE")] > 127 || pad[Index("VEH_HANDBRAKE_ALT")] > 127;
    return out;
}

} // namespace ivcoop::game
