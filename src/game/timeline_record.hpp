#pragma once

#include "common/protocol/messages.hpp"
#include "game/player_pad.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

// Building blocks of the second-by-second timeline (ivcoop-timeline.log): what a pad did during one second
// and what a character was seen doing, in words. Pure code, so it is unit-tested.
namespace ivcoop::game::timeline {

// GTA IV control names by pad index (the order of the game's control list; names as IV-Network's eInput).
inline constexpr std::array<std::string_view, signatures::kPadControlCount> kControlNames{
    "NEXT_CAMERA", "SPRINT", "JUMP", "ENTER", "ATTACK", "ATTACK2", "AIM", "LOOK_BEHIND", "NEXT_WEAPON", "PREV_WEAPON",
    "NEXT_TARGET_LEFT", "NEXT_TARGET_RIGHT", "MOVE_LEFT", "MOVE_RIGHT", "MOVE_UP", "MOVE_DOWN", "LOOK_LEFT",
    "LOOK_RIGHT", "LOOK_UP", "LOOK_DOWN", "DUCK", "PHONE_TAKE_OUT", "PHONE_PUT_AWAY", "PICKUP", "SNIPER_ZOOM_IN",
    "SNIPER_ZOOM_OUT", "SNIPER_ZOOM_IN_ALTERNATE", "SNIPER_ZOOM_OUT_ALTERNATE", "COVER", "RELOAD", "VEH_MOVE_LEFT",
    "VEH_MOVE_RIGHT", "VEH_MOVE_UP", "VEH_MOVE_DOWN", "VEH_GUN_LEFT", "VEH_GUN_RIGHT", "VEH_GUN_UP", "VEH_GUN_DOWN",
    "VEH_ATTACK", "VEH_ATTACK2", "VEH_ACCELERATE", "VEH_BRAKE", "VEH_HEADLIGHT", "VEH_EXIT", "VEH_HANDBRAKE",
    "VEH_HANDBRAKE_ALT", "VEH_HOTWIRE_LEFT", "VEH_HOTWIRE_RIGHT", "VEH_LOOK_LEFT", "VEH_LOOK_RIGHT", "VEH_LOOK_BEHIND",
    "VEH_CIN_CAM", "VEH_NEXT_RADIO", "VEH_PREV_RADIO", "VEH_HORN", "VEH_FLY_THROTTLE_UP", "VEH_FLY_THROTTLE_DOWN",
    "VEH_FLY_YAW_LEFT", "VEH_FLY_YAW_RIGHT", "MELEE_ATTACK1", "MELEE_ATTACK2", "MELEE_ATTACK3", "MELEE_KICK",
    "MELEE_BLOCK", "FRONTEND_DOWN", "FRONTEND_UP", "FRONTEND_LEFT", "FRONTEND_RIGHT", "FRONTEND_RDOWN", "FRONTEND_RUP",
    "FRONTEND_RLEFT", "FRONTEND_RRIGHT", "FRONTEND_AXIS_X", "FRONTEND_AXIS_Y", "FRONTEND_RIGHT_AXIS_X",
    "FRONTEND_RIGHT_AXIS_Y", "FRONTEND_PAUSE", "FRONTEND_ACCEPT", "FRONTEND_CANCEL", "FRONTEND_X", "FRONTEND_Y",
    "FRONTEND_LB", "FRONTEND_RB", "FRONTEND_LT", "FRONTEND_RT", "MELEE_ATTACK4", "ZOOM_RADAR", "FREE_AIM", "MOUSE_UD",
    "MOUSE_LR", "MOVE_KEY_FB", "MOVE_KEY_LR", "MOVE_KEY_STUNTJUMP", "MOUSE_WHEEL_UP", "MOUSE_WHEEL_DOWN",
    "FRONTEND_AXIS_UD", "FRONTEND_AXIS_LR", "FRONTEND_LEGEND", "FRONTEND_APPLY", "FRONTEND_SHOWSCORE", "WEAPON_UNARMED",
    "WEAPON_MELEE", "WEAPON_HANDGUN", "WEAPON_SHOTGUN", "WEAPON_SMG", "WEAPON_RIFLE", "WEAPON_SNIPER", "WEAPON_HEAVY",
    "WEAPON_THROWN", "WEAPON_SPECIAL", "VEH_KEY_UD", "VEH_KEY_LR", "VEH_NEXT_WEAPON", "VEH_PREV_WEAPON",
    "TURN_OFF_RADIO", "FRONTEND_MINIGAME_1", "FRONTEND_MINIGAME_2", "FRONTEND_MINIGAME_3", "FRONTEND_MINIGAME_4",
    "FRONTEND_MODEL_SCREEN", "FRONTEND_VEHICLE_TOGGLE", "FRONTEND_DELETE_FILTER", "FRONTEND_REFRESH",
    "FRONTEND_PLAYER_LIST", "TEXT_CHAT_TOGGLE", "TEXT_CHAT_TEAM", "TEXT_CHAT_UNIVERSAL", "TEXT_CHAT_RESULTS_TOGGLE",
    "TEXT_CHAT_Y", "FRONTEND_LOCK_LOBBY", "KB_UP", "KB_DOWN", "KB_LEFT", "KB_RIGHT", "NEXT_TRACK", "PREV_TRACK",
    "DROP_WEAPON", "MOUSE_LMB", "MOUSE_RMB", "FE_MOUSE_UD", "FE_MOUSE_LR", "VEH_FLY_PITCH_UP", "VEH_FLY_PITCH_DOWN",
    "VEH_FLY_ROLL_LEFT", "VEH_FLY_ROLL_RIGHT", "REPLAY_PLAY", "REPLAY_SAVE_TO_HDD", "REPLAY_LOAD_FROM_HDD",
    "REPLAY_EXIT", "FRONTEND_MARKER_DELETE", "FRONTEND_REPLAY_PAUSE", "FRONTEND_REPLAY_REWIND", "FRONTEND_REPLAY_FFWD",
    "FRONTEND_REPLAY_NEWMARKER", "FRONTEND_REPLAY_RECORD", "FRONTEND_REPLAY_SCREENSHOT", "FRONTEND_REPLAY_HIDEHUD",
    "FRONTEND_REPLAY_STARTPOINT", "FRONTEND_REPLAY_ENDPOINT", "FRONTEND_REPLAY_ADVANCE", "FRONTEND_REPLAY_BACK",
    "FRONTEND_REPLAY_SHOWHOTKEY", "FRONTEND_REPLAY_TOOLS", "FRONTEND_REPLAY_RESTART",
    "FRONTEND_REPLAY_CYCLEMARKERLEFT", "FRONTEND_REPLAY_CYCLEMARKERRIGHT", "FRONTEND_AXIS_FWD", "FRONTEND_AXIS_BACK",
    "FRONTEND_AXIS_LEFT", "FRONTEND_AXIS_RIGHT", "FRONTEND_DEFINITION", "FRONTEND_F6", "FE_REPLAY_TOGGLETIME",
    "FE_REPLAY_TOGGLETIPS", "FE_REPLAY_PREVIEW", "FRONTEND_PASTE", "FRONTEND_CUT", "FRONTEND_COPY", "VOICE_CHAT",
    "SNIPER_ZOOM_IN_KB", "SNIPER_ZOOM_OUT_KB", "KB_PHONE_ACCEPT", "KB_PHONE_CANCEL", "VEH_ATTACK3_KB", "DETONATE",
    "VEH_MOVE_LEFT_2", "VEH_MOVE_RIGHT_2"};

static_assert(kControlNames.back() == "VEH_MOVE_RIGHT_2", "one name per pad control");

// Axes (128 = centred); every other control is a button (0 = up, 255 = fully pressed).
inline constexpr bool IsAnalogControl(size_t index) {
    switch (index) {
        case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19: // move, look
        case 24: case 25: case 26: case 27:                                     // sniper zoom
        case 30: case 31: case 32: case 33:                                     // vehicle steering
        case 88: case 89: case 92: case 95: case 96: case 139: case 140: case 185: case 186:
            return true;
        default:
            return false;
    }
}

// One pad over one second: how many frames each button was held, and the range of each axis.
struct PadSecond {
    uint32_t frames = 0;
    std::array<uint16_t, signatures::kPadControlCount> held{};
    std::array<uint8_t, signatures::kPadControlCount> low{};
    std::array<uint8_t, signatures::kPadControlCount> high{};

    void Add(const PadFrame& frame) {
        for (size_t i = 0; i < frame.size(); ++i) {
            const uint8_t value = frame[i];
            if (frames == 0 || value < low[i]) low[i] = value;
            if (frames == 0 || value > high[i]) high[i] = value;
            if (!IsAnalogControl(i) && value > 127) ++held[i];
        }
        ++frames;
    }
    void Clear() { *this = {}; }
};

// "SPRINT(45f) JUMP(2f) MOVE_UP=0..128": buttons held at some point (frames held), axes off centre.
inline std::string DescribePad(const PadSecond& pad) {
    if (pad.frames == 0) return "-";
    std::string out;
    for (size_t i = 0; i < pad.held.size(); ++i) {
        char item[64]{};
        if (IsAnalogControl(i)) {
            constexpr int kDeadZone = 12; // the stick at rest reads 127 or 128
            if (pad.low[i] >= 128 - kDeadZone && pad.high[i] <= 128 + kDeadZone) continue;
            std::snprintf(item, sizeof(item), "%.*s=%u..%u", static_cast<int>(kControlNames[i].size()),
                          kControlNames[i].data(), pad.low[i], pad.high[i]);
        } else {
            if (pad.held[i] == 0) continue;
            std::snprintf(item, sizeof(item), "%.*s(%uf)", static_cast<int>(kControlNames[i].size()),
                          kControlNames[i].data(), pad.held[i]);
        }
        if (!out.empty()) out += ' ';
        out += item;
    }
    return out.empty() ? "nothing" : out;
}

// What a character was seen doing during a second (any frame).
enum PedState : uint32_t {
    InCar = 1u << 0,
    GettingIn = 1u << 1,
    InAir = 1u << 2,
    Climbing = 1u << 3,
    Ragdoll = 1u << 4,
    GettingUp = 1u << 5,
    Cover = 1u << 6,
    Ducking = 1u << 7,
    Swimming = 1u << 8,
    Shooting = 1u << 9,
    Melee = 1u << 10,
    Jacking = 1u << 11,
    Injured = 1u << 12,
    Dead = 1u << 13,
    Moving = 1u << 14,
    Running = 1u << 15,
};

inline std::string DescribeStates(uint32_t states) {
    static constexpr std::array<std::pair<uint32_t, std::string_view>, 16> kNames{{
        {InCar, "in a vehicle"}, {GettingIn, "getting into a vehicle"}, {Moving, "walking"}, {Running, "running"},
        {InAir, "in the air (jump/fall)"}, {Climbing, "CLIMBING"}, {Ragdoll, "ragdoll"}, {GettingUp, "getting up"},
        {Cover, "in cover"}, {Ducking, "crouched"}, {Swimming, "swimming"}, {Shooting, "shooting"},
        {Melee, "MELEE FIGHT"}, {Jacking, "jacking a car"}, {Injured, "injured"}, {Dead, "DEAD"},
    }};
    if ((states & Running) != 0) states &= ~static_cast<uint32_t>(Moving);
    std::string out;
    for (const auto& [bit, name] : kNames) {
        if ((states & bit) == 0) continue;
        if (!out.empty()) out += ", ";
        out += name;
    }
    return out.empty() ? "standing" : out;
}

// What a partner's snapshot said it was doing.
inline std::string DescribeSentFlags(uint16_t flags) {
    namespace F = common::protocol::PlayerAnimFlag;
    static constexpr std::array<std::pair<uint16_t, std::string_view>, 15> kNames{{
        {F::Moving, "moving"}, {F::Sprinting, "sprinting"}, {F::Crouching, "crouched"}, {F::Jumping, "in the air"},
        {F::Climbing, "climbing"}, {F::InCover, "in cover"}, {F::Aiming, "aiming"}, {F::Shooting, "shooting"},
        {F::Swimming, "swimming"}, {F::Ragdoll, "ragdoll"}, {F::InVehicle, "in a vehicle"}, {F::Dead, "dead"},
        {F::VehicleCinematic, "vehicle cinematic"}, {F::DriveBy, "drive-by"}, {F::Reloading, "reloading"},
    }};
    std::string out;
    for (const auto& [bit, name] : kNames) {
        if ((flags & bit) == 0) continue;
        if (!out.empty()) out += ", ";
        out += name;
    }
    return out.empty() ? "standing" : out;
}

// GTA IV heading (degrees, 0 = north, counter-clockwise) as a compass point.
inline const char* Compass(float degrees) {
    static constexpr std::array<const char*, 8> kPoints{"N", "NW", "W", "SW", "S", "SE", "E", "NE"};
    float d = std::fmod(degrees, 360.0f);
    if (d < 0.0f) d += 360.0f;
    return kPoints[static_cast<size_t>((d + 22.5f) / 45.0f) % kPoints.size()];
}

} // namespace ivcoop::game::timeline
