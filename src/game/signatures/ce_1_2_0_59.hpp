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
ScriptThread* FindLiveScriptThread(const ScriptThreadArray* threads) noexcept;
// Name of the most recently started live script thread (missions are started as new threads).
std::string NewestScriptThreadName(const ScriptThreadArray* threads);
#endif

} // namespace ivcoop::game::signatures
