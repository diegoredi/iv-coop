#include "game/rage_runtime.hpp"

#include "common/logging/log.hpp"
#include "game/signatures/ce_1_2_0_59.hpp"
#include "game/signatures/native_ids.hpp"

#include <windows.h>
#include <MinHook.h>

#include <algorithm>
#include <cstdio>
#include <atomic>
#include <mutex>
#include <vector>

namespace ivcoop::game::rage {
namespace {

struct ModuleSections {
    const uint8_t* base = nullptr;
    size_t size = 0;
    const uint8_t* code = nullptr;
    size_t code_size = 0;
};

using UpdateScripts = bool (__cdecl*)(int32_t);
using NativeHandler = void (__cdecl*)(void*);
using FindNativeHandler = NativeHandler (__stdcall*)(uint32_t);

// 32-bit script-native context. Vector results may use 16-byte engine slots
// internally before being copied back to the caller's Vector3.
struct NativeContext {
    uint32_t* result;
    int32_t arg_count;
    uint32_t* args;
    int32_t pending_vectors;
    float* vector_destinations[4];
    float vector_results[4][4];
    uint32_t slots[16];
};

static_assert(offsetof(NativeContext, slots) == 96);

// Runs one native with an SEH guard: a native given a bad handle/argument faults inside game code,
// which would otherwise take the whole game down. No C++ objects here (required by __try).
// (Parameter names avoid the legacy macros excpt.h defines for the old SEH helper names.)
bool CallNativeGuarded(NativeHandler handler, NativeContext* context, DWORD* fault_code) noexcept {
    __try {
        handler(context);
        return true;
    } __except (*fault_code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- Engine physics (CPhysical::SetMoveSpeed) ------------------------------------------------
// __thiscall emulated with __fastcall: `this` in ECX, EDX unused, stack args cleaned by the callee.
using PoolGetAtFn = void*(__fastcall*)(void* pool, void* unused_edx, int32_t handle);
using SetMoveSpeedFn = void(__fastcall*)(void* self, void* unused_edx, const float* velocity);

bool CallSetMoveSpeedGuarded(void* const* pool_slot, uintptr_t get_at, uintptr_t set_move_speed,
                             int32_t handle, const float* velocity, DWORD* fault_code) noexcept {
    __try {
        void* const pool = *pool_slot;
        if (!pool) return false;
        void* const entity = reinterpret_cast<PoolGetAtFn>(get_at)(pool, nullptr, handle);
        if (!entity) return false;
        reinterpret_cast<SetMoveSpeedFn>(set_move_speed)(entity, nullptr, velocity);
        return true;
    } __except (*fault_code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Lists the live slots of a CPool after checking its layout against CPool::GetAt for a known handle.
// No C++ objects here (required by __try). Returns the number of handles written, or -1.
int ListPoolGuarded(void* const* pool_slot, uintptr_t get_at, int32_t known_handle, int32_t* out, int capacity,
                    DWORD* fault_code) noexcept {
    __try {
        const auto* pool = static_cast<const uint8_t*>(*pool_slot);
        if (!pool) return -1;
        const auto* objects = *reinterpret_cast<const uint8_t* const*>(pool + signatures::kPoolObjectsOffset);
        const auto* flags = *reinterpret_cast<const uint8_t* const*>(pool + signatures::kPoolFlagsOffset);
        const uint32_t count = *reinterpret_cast<const uint32_t*>(pool + signatures::kPoolCountOffset);
        const uint32_t entry_size = *reinterpret_cast<const uint32_t*>(pool + signatures::kPoolEntrySizeOffset);
        if (!objects || !flags || count == 0 || count > 0x4000 || entry_size < 0x40 || entry_size > 0x10000) return -1;
        const uint32_t slot = static_cast<uint32_t>(known_handle) >> 8;
        if (slot >= count || (flags[slot] & signatures::kPoolFreeFlag) ||
            flags[slot] != static_cast<uint8_t>(known_handle & 0xFF)) return -1;
        void* const entity = reinterpret_cast<PoolGetAtFn>(get_at)(const_cast<uint8_t*>(pool), nullptr, known_handle);
        if (entity != objects + static_cast<size_t>(slot) * entry_size) return -1;
        int written = 0;
        for (uint32_t i = 0; i < count && written < capacity; ++i) {
            const uint8_t flag = flags[i];
            if (flag & signatures::kPoolFreeFlag) continue;
            out[written++] = static_cast<int32_t>((i << 8) | flag);
        }
        return written;
    } __except (*fault_code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// Natives that faulted once are not called again this session (the game state they touch is suspect).
std::mutex g_faulted_mutex;
std::vector<uint32_t> g_faulted_natives;

bool IsFaultedNative(uint32_t hash) {
    std::lock_guard lock(g_faulted_mutex);
    return std::find(g_faulted_natives.begin(), g_faulted_natives.end(), hash) != g_faulted_natives.end();
}

std::mutex g_tick_mutex;
std::atomic<UpdateScripts> g_original_tick{nullptr};
std::atomic<DWORD> g_callback_thread{0};
signatures::RageAddresses g_addresses;
ModuleSections g_game;
TickCallback g_callback = nullptr;
void* g_user_data = nullptr;
bool g_hook_enabled = false;

ModuleSections ReadModuleSections() noexcept {
    const auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    if (!base) return {};
    // These headers belong to the executable already mapped and checked by
    // the Windows loader. The text range is checked against SizeOfImage.
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return {};
    const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (pe->Signature != IMAGE_NT_SIGNATURE || pe->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        pe->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
        return {};
    }
    const auto* sections = IMAGE_FIRST_SECTION(pe);
    for (WORD i = 0; i < pe->FileHeader.NumberOfSections; ++i) {
        const auto& section = sections[i];
        constexpr char kTextName[IMAGE_SIZEOF_SHORT_NAME] = ".text";
        if (std::memcmp(section.Name, kTextName, sizeof(kTextName)) != 0 ||
            (section.Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0) {
            continue;
        }
        const size_t image_size = pe->OptionalHeader.SizeOfImage;
        const size_t offset = section.VirtualAddress;
        const size_t length = std::min(section.Misc.VirtualSize, section.SizeOfRawData);
        if (length == 0 || offset >= image_size || length > image_size - offset) return {};
        return {base, image_size, base + offset, length};
    }
    return {};
}

class ScopedScriptContext {
public:
    ScopedScriptContext(signatures::ScriptThread** active, signatures::ScriptThread* script)
        : active_(active), previous_(*active) {
        *active_ = script;
        g_callback_thread.store(GetCurrentThreadId(), std::memory_order_release);
    }

    ~ScopedScriptContext() {
        g_callback_thread.store(0, std::memory_order_release);
        *active_ = previous_;
    }

private:
    signatures::ScriptThread** active_;
    signatures::ScriptThread* previous_;
};

bool __cdecl OnUpdateScripts(int32_t budget) noexcept {
    const bool updated = g_original_tick.load(std::memory_order_acquire)(budget);
    if (g_callback_thread.load(std::memory_order_acquire) == GetCurrentThreadId()) return updated;

    std::lock_guard lock(g_tick_mutex);
    if (!g_callback) return updated;
    if (auto* script = signatures::FindLiveScriptThread(g_addresses.threads)) {
        const ScopedScriptContext context(g_addresses.active_thread, script);
        try {
            g_callback(g_user_data);
        } catch (...) {
            common::logging::LogError("C++ exception in the script tick callback.");
        }
    }
    return updated;
}

} // namespace

std::string ExecutableVersion() {
    std::wstring path(MAX_PATH, L'\0');
    DWORD size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    while (size == path.size()) {
        path.resize(path.size() * 2);
        size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    }
    if (size == 0) return {};

    const DWORD info_size = GetFileVersionInfoSizeW(path.c_str(), nullptr);
    if (info_size == 0) return {};
    std::vector<uint8_t> data(info_size);
    if (!GetFileVersionInfoW(path.c_str(), 0, info_size, data.data())) return {};
    void* fixed_data = nullptr;
    UINT fixed_size = 0;
    if (!VerQueryValueW(data.data(), L"\\", &fixed_data, &fixed_size) ||
        fixed_size < sizeof(VS_FIXEDFILEINFO)) {
        return {};
    }
    const auto* fixed = static_cast<const VS_FIXEDFILEINFO*>(fixed_data);
    if (fixed->dwSignature != VS_FFI_SIGNATURE) return {};
    return std::to_string(HIWORD(fixed->dwFileVersionMS)) + "." +
        std::to_string(LOWORD(fixed->dwFileVersionMS)) + "." +
        std::to_string(HIWORD(fixed->dwFileVersionLS)) + "." +
        std::to_string(LOWORD(fixed->dwFileVersionLS));
}

bool InstallTick(TickCallback callback, void* user_data) {
    if (!callback || g_callback_thread.load(std::memory_order_acquire) == GetCurrentThreadId()) return false;
    std::lock_guard lock(g_tick_mutex);
    if (g_hook_enabled) return g_callback == callback && g_user_data == user_data;

    if (!g_original_tick.load(std::memory_order_acquire)) {
        if (ExecutableVersion() != "1.2.0.59") {
            common::logging::LogError("GTAIV.exe version '" + ExecutableVersion() + "' is not the supported 1.2.0.59 build; co-op disabled.");
            return false;
        }
        g_game = ReadModuleSections();
        const auto addresses = signatures::ResolveRageAddresses(
            g_game.base, g_game.size, g_game.code, g_game.code_size);
        if (!addresses) {
            common::logging::LogError("RAGE script signatures failed validation; co-op disabled.");
            return false;
        }
        g_addresses = *addresses;

        const auto init = MH_Initialize();
        if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) {
            common::logging::LogError("MinHook initialization failed (status " + std::to_string(static_cast<int>(init)) + ").");
            return false;
        }
        void* original = nullptr;
        if (MH_CreateHook(reinterpret_cast<void*>(g_addresses.tick),
                          reinterpret_cast<void*>(&OnUpdateScripts), &original) != MH_OK) {
            common::logging::LogError("Could not create RAGE script tick hook.");
            return false;
        }
        g_original_tick.store(reinterpret_cast<UpdateScripts>(original), std::memory_order_release);
    }
    if (MH_EnableHook(reinterpret_cast<void*>(g_addresses.tick)) != MH_OK) {
        common::logging::LogError("Could not enable RAGE script tick hook.");
        return false;
    }
    g_hook_enabled = true;
    common::logging::LogInfo("RAGE script tick hook installed.");
    g_callback = callback;
    g_user_data = user_data;
    return true;
}

void RemoveTick() {
    if (g_callback_thread.load(std::memory_order_acquire) == GetCurrentThreadId()) return;
    std::lock_guard lock(g_tick_mutex);
    g_callback = nullptr;
    g_user_data = nullptr;
    // Keep the original trampoline valid for any detour already in flight.
    if (g_hook_enabled && MH_DisableHook(reinterpret_cast<void*>(g_addresses.tick)) == MH_OK) {
        g_hook_enabled = false;
    }
}

namespace {
signatures::PhysicsAddresses g_physics;
int g_physics_state = 0; // 0 = not resolved yet, 1 = ready, -1 = unavailable

bool ResolvePhysics() {
    if (g_physics_state != 0) return g_physics_state > 0;
    if (g_callback_thread.load(std::memory_order_acquire) != GetCurrentThreadId() || !g_addresses.native_lookup) {
        return false;
    }
    const auto find_handler = reinterpret_cast<FindNativeHandler>(g_addresses.native_lookup);
    const auto set_char_velocity = reinterpret_cast<uintptr_t>(find_handler(native::SET_CHAR_VELOCITY));
    const auto get_car_speed = reinterpret_cast<uintptr_t>(find_handler(native::GET_CAR_SPEED_VECTOR));
    const auto set_object_spin = reinterpret_cast<uintptr_t>(find_handler(native::SET_OBJECT_INITIAL_ROTATION_VELOCITY));
    const auto resolved = set_char_velocity && get_car_speed
        ? signatures::ResolvePhysicsAddresses(set_char_velocity, get_car_speed, set_object_spin, g_game.base,
                                              g_game.size, g_game.code, g_game.code_size)
        : std::nullopt;
    if (!resolved) {
        g_physics_state = -1;
        common::logging::LogWarn("Engine physics not found in this GTAIV.exe; replicas use script natives.");
        return false;
    }
    g_physics = *resolved;
    g_physics_state = 1;
    common::logging::LogInfo(std::string("Engine physics ready (CPhysical::SetMoveSpeed") +
                             (g_physics.set_turn_speed ? " + SetTurnSpeed" : ", no SetTurnSpeed") +
                             "): replicas move like GTA IV's network blending.");
    return true;
}

bool SetSpeed(bool vehicle, bool angular, int32_t handle, float x, float y, float z) noexcept {
    if (!handle || !ResolvePhysics()) return false; // resolves the pools on first use
    const uintptr_t setter = angular ? g_physics.set_turn_speed : g_physics.set_move_speed;
    if (!setter) return false;
    void* const* pool_slot = vehicle ? g_physics.vehicle_pool : g_physics.ped_pool;
    const float velocity[4] = {x, y, z, 0.0f};
    DWORD fault_code = 0;
    if (CallSetMoveSpeedGuarded(pool_slot, g_physics.pool_get_at, setter, handle, velocity, &fault_code)) {
        return true;
    }
    if (fault_code != 0) {
        g_physics_state = -1;
        char text[128]{};
        std::snprintf(text, sizeof(text), "Engine physics faulted (exception 0x%08lX); back to script natives.",
                      static_cast<unsigned long>(fault_code));
        common::logging::LogError(text);
    }
    return false;
}
} // namespace

namespace {
signatures::VehicleControlAddresses g_controls;
int g_controls_state = 0; // 0 = not resolved yet, 1 = ready, -1 = unavailable

bool ResolveControls() {
    if (g_controls_state != 0) return g_controls_state > 0;
    if (!ResolvePhysics()) return false; // the vehicle pool
    const auto resolved = signatures::ResolveVehicleControls(g_game.code, g_game.code_size);
    g_controls_state = resolved ? 1 : -1;
    if (resolved) g_controls = *resolved;
    else common::logging::LogWarn("Vehicle pedals not found in this GTAIV.exe; partners' cars use the game's own.");
    return resolved.has_value();
}

// Reads (and with `set`, then writes) the control fields. No C++ objects here (required by __try).
bool VehicleControlsGuarded(int32_t handle, const signatures::VehicleControlAddresses* a, VehicleControls* read,
                            const VehicleControls* set, bool steer, DWORD* fault_code) noexcept {
    __try {
        void* const pool = *g_physics.vehicle_pool;
        if (!pool) return false;
        auto* const car = static_cast<uint8_t*>(reinterpret_cast<PoolGetAtFn>(g_physics.pool_get_at)(pool, nullptr, handle));
        if (!car) return false;
        uint8_t* const flags = car + a->flags;
        if (read) {
            read->gas = *reinterpret_cast<const float*>(car + a->gas);
            read->brake = *reinterpret_cast<const float*>(car + a->brake);
            read->steer = *reinterpret_cast<const float*>(car + a->steer);
            read->handbrake = (*flags & signatures::kVehicleHandbrakeFlag) != 0;
            read->engine_on = (*flags & signatures::kVehicleEngineFlag) != 0;
            read->status = static_cast<int>(*reinterpret_cast<const uint32_t*>(car + a->status) >>
                                            signatures::kVehicleStatusShift & signatures::kVehicleStatusMask);
        }
        if (set) {
            *reinterpret_cast<float*>(car + a->gas) = set->gas;
            *reinterpret_cast<float*>(car + a->brake) = set->brake;
            *flags = static_cast<uint8_t>((*flags & ~signatures::kVehicleHandbrakeFlag) |
                                          (set->handbrake ? signatures::kVehicleHandbrakeFlag : 0));
            const auto* const handling = *reinterpret_cast<const uint8_t* const*>(car + a->handling);
            if (steer && handling) {
                *reinterpret_cast<float*>(car + a->steer) = set->steer;
                *reinterpret_cast<float*>(car + a->steer_angle) =
                    set->steer * *reinterpret_cast<const float*>(handling + a->handling_lock);
            }
        }
        return true;
    } __except (*fault_code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool UseVehicleControls(int32_t handle, VehicleControls* read, const VehicleControls* set, bool steer) noexcept {
    if (!handle || !ResolveControls()) return false;
    DWORD fault_code = 0;
    if (VehicleControlsGuarded(handle, &g_controls, read, set, steer, &fault_code)) return true;
    if (fault_code != 0) {
        g_controls_state = -1;
        common::logging::LogError("Vehicle pedals faulted; partners' cars use the game's own from now on.");
    }
    return false;
}
} // namespace

bool ReadVehicleControls(int32_t vehicle_handle, VehicleControls& out) noexcept {
    return UseVehicleControls(vehicle_handle, &out, nullptr, false);
}

bool WriteVehicleControls(int32_t vehicle_handle, const VehicleControls& controls, bool steer) noexcept {
    return UseVehicleControls(vehicle_handle, nullptr, &controls, steer);
}

bool HasEnginePhysics() noexcept { return ResolvePhysics(); }

GameImage MainImage() noexcept { return {g_game.base, g_game.size, g_game.code, g_game.code_size}; }

uintptr_t NativeHandlerAddress(uint32_t hash) noexcept {
    if (g_callback_thread.load(std::memory_order_acquire) != GetCurrentThreadId() || !g_addresses.native_lookup) {
        return 0;
    }
    return reinterpret_cast<uintptr_t>(reinterpret_cast<FindNativeHandler>(g_addresses.native_lookup)(hash));
}

std::string NewestScriptName() {
    if (g_callback_thread.load(std::memory_order_acquire) != GetCurrentThreadId()) return {};
    return signatures::NewestScriptThreadName(g_addresses.threads);
}

bool SetPedMoveSpeed(int32_t ped_handle, float x, float y, float z) noexcept {
    return SetSpeed(false, false, ped_handle, x, y, z);
}

bool SetVehicleMoveSpeed(int32_t vehicle_handle, float x, float y, float z) noexcept {
    return SetSpeed(true, false, vehicle_handle, x, y, z);
}

bool SetVehicleTurnSpeed(int32_t vehicle_handle, float x, float y, float z) noexcept {
    return SetSpeed(true, true, vehicle_handle, x, y, z);
}

bool ListPoolHandles(bool vehicles, int32_t known_handle, std::vector<int32_t>& out) {
    out.clear();
    if (g_callback_thread.load(std::memory_order_acquire) != GetCurrentThreadId()) return false;
    static bool disabled = false; // a fault or a layout mismatch turns it off for the session
    if (disabled || known_handle <= 0 || !ResolvePhysics()) return false;
    void* const* pool_slot = vehicles ? g_physics.vehicle_pool : g_physics.ped_pool;
    if (!pool_slot || !g_physics.pool_get_at) return false;
    constexpr int kCapacity = 1024;
    static int32_t buffer[kCapacity];
    DWORD fault_code = 0;
    const int written = ListPoolGuarded(pool_slot, g_physics.pool_get_at, known_handle, buffer, kCapacity, &fault_code);
    if (written < 0) {
        static int mismatches = 0;
        if (fault_code != 0 || ++mismatches >= 20) {
            disabled = true;
            char text[160]{};
            std::snprintf(text, sizeof(text),
                          "Engine pool listing disabled (%s 0x%08lX); the world mirror falls back to area searches.",
                          fault_code ? "exception" : "layout mismatch, last handle", fault_code ? static_cast<unsigned long>(fault_code)
                                                                                                 : static_cast<unsigned long>(known_handle));
            common::logging::LogWarn(text);
        }
        return false;
    }
    static bool announced = false;
    if (!announced) {
        announced = true;
        common::logging::LogInfo("Engine pool listing ready: the host mirrors every ped and vehicle near the players.");
    }
    out.assign(buffer, buffer + written);
    return true;
}

bool detail::InvokeNative(uint32_t hash, std::span<const uint32_t> arguments, uint32_t& result) noexcept {
    if (g_callback_thread.load(std::memory_order_acquire) != GetCurrentThreadId() || arguments.size() > 16) {
        return false;
    }
    const auto find_handler = reinterpret_cast<FindNativeHandler>(g_addresses.native_lookup);
    const auto handler = find_handler(hash);
    const auto address = reinterpret_cast<uintptr_t>(handler);
    const auto code = reinterpret_cast<uintptr_t>(g_game.code);
    if (!handler || address < code || address - code >= g_game.code_size) return false;

    if (IsFaultedNative(hash)) return false;

    NativeContext context{};
    context.result = context.args = context.slots;
    context.arg_count = static_cast<int32_t>(arguments.size());
    std::copy(arguments.begin(), arguments.end(), context.slots);
    DWORD fault_code = 0;
    if (!CallNativeGuarded(handler, &context, &fault_code)) {
        {
            std::lock_guard lock(g_faulted_mutex);
            g_faulted_natives.push_back(hash);
        }
        char text[160]{};
        std::snprintf(text, sizeof(text),
                      "Native 0x%08X faulted (exception 0x%08lX, %u args); disabled for this session. "
                      "Look the id up in src/game/signatures/native_ids.hpp.",
                      hash, static_cast<unsigned long>(fault_code), static_cast<unsigned>(arguments.size()));
        common::logging::LogError(text);
        return false;
    }
    if (context.pending_vectors < 0 || context.pending_vectors > 4) return false;
    while (context.pending_vectors > 0) {
        const int index = --context.pending_vectors;
        if (!context.vector_destinations[index]) return false;
        std::copy_n(context.vector_results[index], 3, context.vector_destinations[index]);
    }
    result = context.slots[0];
    return true;
}

} // namespace ivcoop::game::rage
