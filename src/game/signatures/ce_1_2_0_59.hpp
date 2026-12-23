#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ivcoop::game::signatures {

struct SignatureEntry {
    std::string_view name;
    std::string_view module;
    std::string_view ida_pattern;
    bool verified = false;
    std::string_view notes;
};

const std::vector<SignatureEntry>& GetCompleteEdition12059Table();

#ifdef _WIN32
struct ScriptThread;
struct ScriptThreadArray;

struct RageAddresses {
    uintptr_t native_lookup = 0;
    uintptr_t tick = 0;
    ScriptThread** active_thread = nullptr;
    const ScriptThreadArray* threads = nullptr;
};

std::optional<RageAddresses> ResolveRageAddresses(
    const uint8_t* image, size_t image_size, const uint8_t* code, size_t code_size
);

// Engine physics used by GTA IV's own network blending: CPhysical::SetMoveSpeed and the ped/vehicle
// pools. Derived at runtime from the SET_CHAR_VELOCITY / GET_CAR_SPEED_VECTOR native handlers
// (no fixed addresses): handler -> implementation -> `mov ecx,[pool]; push handle; call CPool::GetAt`
// and the `call CPhysical::SetMoveSpeed` that follows. Every step is checked against expected bytes.
struct PhysicsAddresses {
    uintptr_t pool_get_at = 0;     // void* __thiscall CPool::GetAt(int handle)
    void* const* ped_pool = nullptr;      // CPool* slot
    void* const* vehicle_pool = nullptr;  // CPool* slot
    uintptr_t set_move_speed = 0;  // void __thiscall CPhysical::SetMoveSpeed(const CVector*)
    uintptr_t set_turn_speed = 0;  // void __thiscall CPhysical::SetTurnSpeed(const CVector*), 0 if not found
};

// CPool layout (RAGE, GTA IV): objects, per-slot flags, slot count, entry size. A slot is free when its
// flag has bit 0x80; a live entity's script handle is (slot << 8) | flag. Never trusted blindly: the
// runtime checks it against CPool::GetAt for a handle it already knows before listing a pool.
inline constexpr size_t kPoolObjectsOffset = 0x0;
inline constexpr size_t kPoolFlagsOffset = 0x4;
inline constexpr size_t kPoolCountOffset = 0x8;
inline constexpr size_t kPoolEntrySizeOffset = 0xC;
inline constexpr uint8_t kPoolFreeFlag = 0x80;

// set_object_rotation_velocity_handler: SET_OBJECT_INITIAL_ROTATION_VELOCITY, whose implementation
// calls CPhysical::SetTurnSpeed (the twin of SetMoveSpeed that forwards to phInst vtable +0xB0).
std::optional<PhysicsAddresses> ResolvePhysicsAddresses(
    uintptr_t set_char_velocity_handler, uintptr_t get_car_speed_vector_handler,
    uintptr_t set_object_rotation_velocity_handler,
    const uint8_t* image, size_t image_size, const uint8_t* code, size_t code_size
);

// Where a vehicle keeps what its driver does (offsets in the engine's vehicle object), read from the code that turns
// the player's pad into them. The same for cars and bikes.
struct VehicleControlAddresses {
    uint32_t gas = 0;             // float, -1 (reverse) .. 1
    uint32_t brake = 0;           // float, 0 .. 1
    uint32_t steer = 0;           // float, -1 (right) .. 1 (left)
    uint32_t steer_angle = 0;     // float, radians: steer * the handling's lock
    uint32_t handling = 0;        // handling data pointer
    uint32_t handling_lock = 0;   // float in it
    uint32_t flags = 0;           // byte: see below
    uint8_t status = 0;           // dword: bits 10-14 = who controls it
};
inline constexpr uint8_t kVehicleHandbrakeFlag = 0x80;
inline constexpr uint8_t kVehicleEngineFlag = 0x08;
inline constexpr uint32_t kVehicleStatusShift = 10;
inline constexpr uint32_t kVehicleStatusMask = 0x1F; // 0 = a player's pad

std::optional<VehicleControlAddresses> ResolveVehicleControls(const uint8_t* code, size_t code_size);

ScriptThread* FindLiveScriptThread(const ScriptThreadArray* threads) noexcept;
// Name of the most recently started live script thread (missions are started as new threads).
std::string NewestScriptThreadName(const ScriptThreadArray* threads);

// ---- Game players (partners as real player peds) ---------------------------------------------
// Derived from the CREATE_PLAYER handler (whose CE implementation only creates the local player)
// and the GET_POSITION_OF_ANALOGUE_STICKS handler. Background and addresses for orientation:
// RESEARCH_player_peds_ce_1_2_0_59.md next to this file.
struct PlayerAddresses {
    uintptr_t get_model_index = 0;   // int __cdecl (const char* model_name)
    const char* player_model = nullptr; // the protagonist's model name ("player")
    uintptr_t find_player_ped = 0;   // CPlayerPed* __cdecl () - the local player's ped
    uintptr_t create_player = 0;     // CPlayerPed* __cdecl (const uint8_t data[2], int index, int model, int flag)
    uintptr_t remove_player = 0;     // void __cdecl (int index)
    uintptr_t setup_intelligence = 0; // void __thiscall CPed::(uint8_t kind) - 2 for players
    uintptr_t place_player = 0;      // bool __cdecl (CPlayerPed*, const float position[3])
    // The default task, which turns the pad into movement; CREATE_PLAYER assigns it after PlacePlayer:
    // task = [ped + task_source]->vtable[default_task_slot](); assign_task(&[ped + intelligence]->tasks, task, 4, 0).
    size_t task_source_offset = 0;
    size_t default_task_slot = 0;    // byte offset in the vtable
    size_t intelligence_offset = 0;
    size_t task_manager_offset = 0;  // within the intelligence
    uintptr_t assign_task = 0;       // void __thiscall TaskManager::(task, int priority, bool)
    // void __thiscall CPlayerPed::(): makes the player's own group (leader), which entering a car consults
    // without checking. The game skips it for peds created as network clones.
    uintptr_t create_group = 0;
    void** players = nullptr;        // CPlayerInfo* players[kMaxGamePlayers]
    int32_t* local_index = nullptr;  // index of the local player in `players`, -1 = none
    size_t info_ped_offset = 0;      // CPlayerInfo -> CPlayerPed*
    uint8_t* pad = nullptr;          // the player's CPad (pad 0)
    size_t pad_size = 0;
    // CPad* __thiscall CPlayerPed::GetPad(): where vehicles and on-foot tasks read a player's controls. For a
    // non-local player it returns the local player's pad.
    uintptr_t get_ped_pad = 0;
    size_t get_ped_pad_flags = 0;    // the clone flag it checks (must be the one of ProcessInput)
    // float __thiscall Camera::(CPed*, bool): the heading (radians) a player's walking stick is relative to. The player
    // the camera follows gets the follow camera's, any other the final camera's. 0 = not found (the rest still works).
    uintptr_t camera_heading = 0;
    void* camera = nullptr;
};
inline constexpr int kMaxGamePlayers = 32;

std::optional<PlayerAddresses> ResolvePlayerAddresses(
    uintptr_t create_player_handler, uintptr_t analog_sticks_handler,
    const uint8_t* image, size_t image_size, const uint8_t* code, size_t code_size
);

// CPlayerPed::ProcessInput, read from a live player ped's vtable (slot +0x74, as in IV-Network's 1.0.7.0
// hook). It skips all input while the ped's two "network clone" bytes are both set.
struct PlayerInputAddresses {
    uintptr_t* vtable_slot = nullptr;
    uintptr_t process_input = 0;     // void __thiscall CPlayerPed::ProcessInput()
    size_t clone_flags_offset = 0;   // two bytes in CPlayerPed
};
std::optional<PlayerInputAddresses> ResolvePlayerInput(
    const void* player_ped, const uint8_t* image, size_t image_size, const uint8_t* code, size_t code_size
);
#endif

// CPad layout (same as IV-Network's 1.0.7.0 IPad, size checked against the executable's pad loop):
// 5 pad configs, then one 16-byte entry per control: +6 current value, +7 previous value.
inline constexpr size_t kPadControlsOffset = 0x2698;
inline constexpr size_t kPadControlStride = 16;
inline constexpr size_t kPadControlCount = 187;
inline constexpr size_t kPadCurrentValue = 6;
inline constexpr size_t kPadPreviousValue = 7;
inline constexpr size_t kPadExpectedSize = 0x3A84;

} // namespace ivcoop::game::signatures
