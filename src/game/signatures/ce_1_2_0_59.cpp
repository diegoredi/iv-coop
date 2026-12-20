#include "game/signatures/ce_1_2_0_59.hpp"

#ifdef _WIN32
#include "game/pattern_scanner.hpp"

#include <windows.h>

#include <cstring>
#endif

namespace ivcoop::game::signatures {
namespace {

// The native-table call site is unique in the Steam CE .text section. Its
// rel32 target has the expected stdcall lookup prologue and is also in .text.
constexpr std::string_view kNativeCall =
    "0F B6 46 03 C1 E7 08 0B F8 57 E8 ? ? ? ? 8B D8 85 DB 75 17 50 57 68 ? ? ? ?";
constexpr std::string_view kNativePrologue = "56 8B 35 ? ? ? ? 85 F6 75 06 33 C0 5E C2 04 00";
constexpr std::string_view kTick = "66 8B 15 ? ? ? ? 53 56 57 8B 7C 24 10 32 DB B8";
constexpr std::string_view kActiveThread =
    "A1 ? ? ? ? C3 CC CC CC CC CC CC CC CC CC CC 8B 44 24 04 56 8B F1 89 46 6C";
constexpr std::string_view kThreads = "8B 15 ? ? ? ? 5E 85 D2 74 ? 8B 03";

// RAGE script layout and tick/active-thread patterns cross-checked against the
// Steam 1.2.0.59 executable and the reverse-engineering notes from DanOSG.
// Reference copyright (c) 2026 DanOSG and contributors, MIT.
// https://github.com/DanOSG/iv-coop/blob/main/src/game/addresses.cpp
} // namespace

const std::vector<SignatureEntry>& GetCompleteEdition12059Table() {
    static const std::vector<SignatureEntry> kTable = {
        {"native_invoke", "GTAIV.exe", kNativeCall, true, "Unique call to native-handler lookup"},
        {"game_tick", "GTAIV.exe", kTick, true, "scrThread::UpdateAll"},
        {"active_script_thread", "GTAIV.exe", kActiveThread, true, "scrThread::GetActiveThread"},
        {"script_threads", "GTAIV.exe", kThreads, true, "Instruction reading scrThread::sm_Threads"},
        {"physics_set_move_speed", "GTAIV.exe", "", true,
         "Derived from SET_CHAR_VELOCITY handler -> impl (55 8B EC 83 E4 F0 8B 0D ...) -> CPhysical::SetMoveSpeed (56 8B F1 8B 46 38 85 C0)"},
        {"physics_pools", "GTAIV.exe", "", true,
         "Ped pool from SET_CHAR_VELOCITY impl, vehicle pool from GET_CAR_SPEED_VECTOR impl, shared CPool::GetAt"},
        {"kill_player_hook", "GTAIV.exe", "", false, "TODO(RE): intercept Wasted/death before hospital respawn for Revive"},
        {"cheat_handler", "GTAIV.exe", "", false, "TODO(RE): intercept cheat execution for global CheatPolicySync"},
        {"d3d9_present", "d3d9.dll", "", false, "TODO(RE): D3D9 Present/Reset hook for Dear ImGui overlays (FusionFix-safe)"}
    };
    return kTable;
}

#ifdef _WIN32
struct ScriptThread {
    uint32_t vtable;
    uint32_t id;
    uint32_t script_hash;
    uint32_t state;
    uint8_t metadata[0x60];
    char name[24];
};

struct ScriptThreadArray {
    ScriptThread** data;
    uint16_t count;
    uint16_t capacity;
};

static_assert(sizeof(void*) == 4);
static_assert(offsetof(ScriptThread, name) == 0x70);

namespace {

constexpr size_t kNativeCallDisplacement = 11;
constexpr size_t kActiveThreadOperand = 1;
constexpr size_t kScriptThreadsOperand = 2;
constexpr size_t kNativePrologueSize = 17;

template <typename Value>
Value ReadOperand(uintptr_t address) noexcept {
    Value value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

bool Contains(uintptr_t start, size_t size, uintptr_t address, size_t bytes) noexcept {
    return address >= start && bytes <= size && address - start <= size - bytes;
}

bool IsReadable(const void* pointer, size_t size, bool writable = false) noexcept {
    if (!pointer) return false;
    MEMORY_BASIC_INFORMATION page{};
    if (!VirtualQuery(pointer, &page, sizeof(page)) || page.State != MEM_COMMIT ||
        (page.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) {
        return false;
    }
    constexpr DWORD kWrite = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    constexpr DWORD kRead = kWrite | PAGE_READONLY | PAGE_EXECUTE_READ;
    return (page.Protect & (writable ? kWrite : kRead)) != 0 &&
        Contains(reinterpret_cast<uintptr_t>(page.BaseAddress), page.RegionSize,
                 reinterpret_cast<uintptr_t>(pointer), size);
}

} // namespace

std::optional<RageAddresses> ResolveRageAddresses(
    const uint8_t* image, size_t image_size, const uint8_t* code, size_t code_size
) {
    const auto call = ScanUniquePattern(code, code_size, kNativeCall);
    const auto tick = ScanUniquePattern(code, code_size, kTick);
    const auto active = ScanUniquePattern(code, code_size, kActiveThread);
    const auto threads = ScanUniquePattern(code, code_size, kThreads);
    if (!call || !tick || !active || !threads) return std::nullopt;

    const uintptr_t operand = *call + kNativeCallDisplacement;
    const uintptr_t native = operand + sizeof(int32_t) + static_cast<uintptr_t>(ReadOperand<int32_t>(operand));
    if (!Contains(reinterpret_cast<uintptr_t>(code), code_size, native, kNativePrologueSize) ||
        !ScanPattern(reinterpret_cast<const uint8_t*>(native), kNativePrologueSize, kNativePrologue)) {
        return std::nullopt;
    }

    auto** active_slot = ReadOperand<ScriptThread**>(*active + kActiveThreadOperand);
    auto* const thread_array = ReadOperand<const ScriptThreadArray*>(*threads + kScriptThreadsOperand);
    const auto base = reinterpret_cast<uintptr_t>(image);
    if (!Contains(base, image_size, reinterpret_cast<uintptr_t>(active_slot), sizeof(*active_slot)) ||
        !Contains(base, image_size, reinterpret_cast<uintptr_t>(thread_array), sizeof(*thread_array)) ||
        !IsReadable(active_slot, sizeof(*active_slot), true) ||
        !IsReadable(thread_array, sizeof(*thread_array))) {
        return std::nullopt;
    }
    return RageAddresses{native, *tick, active_slot, thread_array};
}

namespace {

// Native handler: reads its arguments and calls the implementation (first rel32 call).
std::optional<uintptr_t> FirstCallTarget(uintptr_t start, size_t length, const uint8_t* code, size_t code_size) {
    if (!Contains(reinterpret_cast<uintptr_t>(code), code_size, start, length)) return std::nullopt;
    for (size_t i = 0; i + 5 <= length; ++i) {
        const auto* at = reinterpret_cast<const uint8_t*>(start + i);
        if (*at != 0xE8) continue;
        const uintptr_t target = start + i + 5 + static_cast<uintptr_t>(ReadOperand<int32_t>(start + i + 1));
        if (Contains(reinterpret_cast<uintptr_t>(code), code_size, target, 16)) return target;
    }
    return std::nullopt;
}

bool MatchesAt(uintptr_t address, std::string_view pattern, size_t length) {
    return ScanPattern(reinterpret_cast<const uint8_t*>(address), length, pattern) == address;
}

uintptr_t RelCallTarget(uintptr_t call_instruction) {
    return call_instruction + 5 + static_cast<uintptr_t>(ReadOperand<int32_t>(call_instruction + 1));
}

// SET_CHAR_VELOCITY implementation (Steam CE 1.2.0.59):
//   55 8B EC 83 E4 F0 | 8B 0D <ped pool> | 83 EC 1C 56 | FF 75 08 | E8 <CPool::GetAt>
//   ... 8D 44 24 10 50 8B CE ... E8 <CPhysical::SetMoveSpeed>
constexpr std::string_view kPedVelocityImpl = "55 8B EC 83 E4 F0 8B 0D ? ? ? ? 83 EC ? 56 FF 75 08 E8";
constexpr size_t kPedPoolOperand = 8;
constexpr size_t kPedGetAtCall = 19;
constexpr std::string_view kPushVectorThisPed = "8D 44 24 10 50 8B CE";
// GET_CAR_SPEED_VECTOR implementation: same frame, vehicle pool, same CPool::GetAt.
constexpr std::string_view kCarSpeedImpl = "55 8B EC 83 E4 F0 8B 0D ? ? ? ? 83 EC ? 56 57 FF 75 08 E8";
constexpr size_t kCarPoolOperand = 8;
constexpr size_t kCarGetAtCall = 20;
// CPhysical::SetMoveSpeed and SetTurnSpeed are twins (the only two such functions in the Steam CE
// executable): mov esi,ecx; mov eax,[esi+38h] (phInst); ...; at +0x89 `call [edx+0A8h]` (linear)
// or `call [edx+0B0h]` (angular).
constexpr std::string_view kSetMoveSpeedPrologue = "56 8B F1 8B 46 38 85 C0";
constexpr std::string_view kVelocitySetterTwin = "56 8B F1 8B 46 38 85 C0 0F 84 ? ? ? ? 0F B7 40 08 53 BB FF FF 00 00";
constexpr size_t kTwinVirtualCall = 0x89;
constexpr std::string_view kLinearVirtualCall = "FF 92 A8 00 00 00";
constexpr std::string_view kAngularVirtualCall = "FF 92 B0 00 00 00";
// CPool::GetAt's own bytes are not checked: that region of the Steam executable is only
// decoded at runtime. It is accepted only when both implementations call the same function.

} // namespace

std::optional<PhysicsAddresses> ResolvePhysicsAddresses(
    uintptr_t set_char_velocity_handler, uintptr_t get_car_speed_vector_handler,
    uintptr_t set_object_rotation_velocity_handler,
    const uint8_t* image, size_t image_size, const uint8_t* code, size_t code_size
) {
    const auto ped_impl = FirstCallTarget(set_char_velocity_handler, 64, code, code_size); // call at +0x2C on CE
    const auto car_impl = FirstCallTarget(get_car_speed_vector_handler, 96, code, code_size);
    if (!ped_impl || !car_impl || !MatchesAt(*ped_impl, kPedVelocityImpl, 24) ||
        !MatchesAt(*car_impl, kCarSpeedImpl, 25)) {
        return std::nullopt;
    }
    PhysicsAddresses out;
    out.ped_pool = ReadOperand<void* const*>(*ped_impl + kPedPoolOperand);
    out.vehicle_pool = ReadOperand<void* const*>(*car_impl + kCarPoolOperand);
    out.pool_get_at = RelCallTarget(*ped_impl + kPedGetAtCall);
    if (RelCallTarget(*car_impl + kCarGetAtCall) != out.pool_get_at) return std::nullopt; // must share CPool::GetAt

    // The SetMoveSpeed call follows "lea eax,[esp+10h]; push eax; mov ecx,esi" within the implementation.
    const auto push = ScanPattern(reinterpret_cast<const uint8_t*>(*ped_impl), 128, kPushVectorThisPed);
    if (!push) return std::nullopt;
    const auto call = FirstCallTarget(*push, 32, code, code_size);
    if (!call) return std::nullopt;
    out.set_move_speed = *call;

    const auto base = reinterpret_cast<uintptr_t>(image);
    const auto text = reinterpret_cast<uintptr_t>(code);
    if (!Contains(text, code_size, out.pool_get_at, 8) || !Contains(text, code_size, out.set_move_speed, 8) ||
        !MatchesAt(out.set_move_speed, kSetMoveSpeedPrologue, 8) ||
        !MatchesAt(out.set_move_speed + kTwinVirtualCall, kLinearVirtualCall, 6) ||
        !Contains(base, image_size, reinterpret_cast<uintptr_t>(out.ped_pool), sizeof(void*)) ||
        !Contains(base, image_size, reinterpret_cast<uintptr_t>(out.vehicle_pool), sizeof(void*)) ||
        !IsReadable(out.ped_pool, sizeof(void*)) || !IsReadable(out.vehicle_pool, sizeof(void*))) {
        return std::nullopt;
    }

    // Angular velocity (optional): the twin setter called by SET_OBJECT_INITIAL_ROTATION_VELOCITY.
    if (const auto rot_impl = set_object_rotation_velocity_handler
            ? FirstCallTarget(set_object_rotation_velocity_handler, 64, code, code_size) : std::nullopt) {
        for (size_t i = 0; i + 5 <= 0x140; ++i) {
            const uintptr_t at = *rot_impl + i;
            if (!Contains(text, code_size, at, 5) || *reinterpret_cast<const uint8_t*>(at) != 0xE8) continue;
            const uintptr_t target = RelCallTarget(at);
            if (target != out.set_move_speed && Contains(text, code_size, target, kTwinVirtualCall + 6) &&
                MatchesAt(target, kVelocitySetterTwin, 24) && MatchesAt(target + kTwinVirtualCall, kAngularVirtualCall, 6)) {
                out.set_turn_speed = target;
                break;
            }
        }
    }
    return out;
}

ScriptThread* FindLiveScriptThread(const ScriptThreadArray* threads) noexcept {
    if (!threads || threads->count == 0 || threads->count > threads->capacity ||
        !IsReadable(threads->data, sizeof(ScriptThread*) * threads->count)) {
        return nullptr;
    }
    ScriptThread* earliest = nullptr;
    for (uint16_t i = 0; i < threads->count; ++i) {
        auto* script = threads->data[i];
        if (!IsReadable(script, sizeof(*script)) || script->id == 0 || script->state > 1) continue;
        if (std::memcmp(script->name, "main", sizeof("main")) == 0) return script;
        if (!earliest || script->id < earliest->id) earliest = script;
    }
    return earliest;
}

std::string NewestScriptThreadName(const ScriptThreadArray* threads) {
    if (!threads || threads->count == 0 || threads->count > threads->capacity ||
        !IsReadable(threads->data, sizeof(ScriptThread*) * threads->count)) {
        return {};
    }
    const ScriptThread* newest = nullptr;
    for (uint16_t i = 0; i < threads->count; ++i) {
        const auto* script = threads->data[i];
        if (!IsReadable(script, sizeof(*script)) || script->id == 0 || script->state > 1) continue;
        if (!newest || script->id > newest->id) newest = script;
    }
    if (!newest) return {};
    const auto* end = static_cast<const char*>(std::memchr(newest->name, '\0', sizeof(newest->name)));
    return std::string(newest->name, end ? end : newest->name + sizeof(newest->name));
}
#endif

} // namespace ivcoop::game::signatures
