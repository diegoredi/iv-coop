#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace ivcoop::game::rage {

using TickCallback = void (*)(void*);

// Start and stop outside DllMain. The plugin must remain loaded for the life
// of the game process if installation succeeds.
bool InstallTick(TickCallback callback, void* user_data);
void RemoveTick();
std::string ExecutableVersion();

// Engine physics, the same calls GTA IV's own network blending uses (CPhysical::SetMoveSpeed through
// the ped/vehicle pools). Resolved from native handlers on first use (script thread only).
// They return false when unavailable or after a fault; callers then fall back to script natives.
bool HasEnginePhysics() noexcept;
// Name of the newest live script thread (script thread only); empty if unavailable.
std::string NewestScriptName();
bool SetPedMoveSpeed(int32_t ped_handle, float x, float y, float z) noexcept;
bool SetVehicleMoveSpeed(int32_t vehicle_handle, float x, float y, float z) noexcept;
// Angular velocity (rad/s, world axes) through CPhysical::SetTurnSpeed; false if not resolved.
bool SetVehicleTurnSpeed(int32_t vehicle_handle, float x, float y, float z) noexcept;

// What the vehicle's driver does with it, in the engine's own fields. False if not found in this GTAIV.exe.
struct VehicleControls {
    float gas = 0.0f;       // -1 (reverse) .. 1
    float brake = 0.0f;     // 0 .. 1
    float steer = 0.0f;     // -1 (right) .. 1 (left)
    bool handbrake = false;
    bool engine_on = false; // read only
    int status = -1;        // read only: who controls it, 0 = a player's pad
};
bool ReadVehicleControls(int32_t vehicle_handle, VehicleControls& out) noexcept;
// steer: false leaves the steering alone (a bike's follows its lean).
bool WriteVehicleControls(int32_t vehicle_handle, const VehicleControls& controls, bool steer) noexcept;
// Every live ped/vehicle in the engine pool (script handles), so the host can mirror all of them and not
// only what random-search natives happen to return. known_handle must be a live entity of that pool: the
// pool layout is checked against CPool::GetAt for it first. False (and nothing listed) when unavailable.
bool ListPoolHandles(bool vehicles, int32_t known_handle, std::vector<int32_t>& out);

// The running GTAIV.exe image and code section (empty before InstallTick), and the handler of a native
// (script thread only; 0 if unknown), for code that derives engine addresses from native handlers.
struct GameImage {
    const uint8_t* base = nullptr;
    size_t size = 0;
    const uint8_t* code = nullptr;
    size_t code_size = 0;
};
GameImage MainImage() noexcept;
uintptr_t NativeHandlerAddress(uint32_t hash) noexcept;

namespace detail {

bool InvokeNative(uint32_t hash, std::span<const uint32_t> arguments, uint32_t& result) noexcept;

template <typename T>
uint32_t NativeSlot(T value) noexcept {
    static_assert(std::is_trivially_copyable_v<T> && sizeof(T) <= sizeof(uint32_t));
    uint32_t slot = 0;
    std::memcpy(&slot, &value, sizeof(T));
    return slot;
}

} // namespace detail

// Valid only during the game tick callback. Scalar results use an optional so
// the caller can distinguish a missing handler from a native returning zero.
template <typename Result = void, typename... Args>
auto Invoke(uint32_t hash, Args... args) noexcept {
    static_assert(sizeof...(Args) <= 16);
    const std::array<uint32_t, sizeof...(Args)> slots{detail::NativeSlot(args)...};
    uint32_t result_slot = 0;
    const bool invoked = detail::InvokeNative(hash, slots, result_slot);
    if constexpr (std::is_void_v<Result>) {
        return invoked;
    } else {
        static_assert(std::is_trivially_copyable_v<Result> && sizeof(Result) <= sizeof(uint32_t));
        if (!invoked) return std::optional<Result>{};
        if constexpr (std::is_same_v<Result, bool>) {
            return std::optional<bool>{result_slot != 0};
        } else {
            Result result{};
            std::memcpy(&result, &result_slot, sizeof(Result));
            return std::optional<Result>{result};
        }
    }
}

} // namespace ivcoop::game::rage
