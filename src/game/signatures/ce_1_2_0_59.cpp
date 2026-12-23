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

namespace {
// The car's input function: push brake_hold; mov ecx,car; push pad; movss [car+steer],xmm0; call Pedals;
// mov eax,[car+handling]; movss xmm3,[eax+lock]; mulss xmm3,[car+steer]; movss [car+steer_angle],xmm3.
constexpr std::string_view kVehicleSteer = "FF 74 24 14 8B CF 56 F3 0F 11 87 ? ? ? ? E8 ? ? ? ? 8B 87 ? ? ? ? F3 0F 10 98 ? ? ? ? "
                                           "F3 0F 59 9F ? ? ? ? F3 0F 11 9F";
// Pedals(pad, brake_hold), when holding: brake = 1, gas = 0.
constexpr std::string_view kVehiclePedals = "80 7D 0C 00 F3 0F 11 4C 24 18 74 ? C7 87 ? ? ? ? 00 00 80 3F C7 87 ? ? ? ? 00 00 00 00";
// push pad; call IsHandbrakeOn; cl = [car+flags] & 7Fh | al << 7.
constexpr std::string_view kVehicleHandbrake = "50 E8 ? ? ? ? 8A 8F ? ? ? ? 80 E1 7F C0 E0 07 0A C8 88 8F";
// status = [car+28h] >> 10 & 1Fh.
constexpr std::string_view kVehicleStatus = "8B 46 ? C1 E8 0A 83 E0 1F 83 F8 02 74 ? 83 F8 03 74 ? 85 C0";
} // namespace

std::optional<VehicleControlAddresses> ResolveVehicleControls(const uint8_t* code, size_t code_size) {
    const auto text = reinterpret_cast<uintptr_t>(code);
    const auto only = [&](std::string_view pattern) -> uintptr_t {
        const auto found = ScanPattern(code, code_size, pattern);
        if (!found) return 0;
        const size_t next = *found - text + 1;
        return ScanPattern(code + next, code_size - next, pattern) ? 0 : *found;
    };
    const uintptr_t steer = only(kVehicleSteer), pedals = only(kVehiclePedals), handbrake = only(kVehicleHandbrake),
                    status = only(kVehicleStatus);
    if (!steer || !pedals || !handbrake || !status) return std::nullopt;
    VehicleControlAddresses out;
    out.steer = ReadOperand<uint32_t>(steer + 11);
    out.handling = ReadOperand<uint32_t>(steer + 22);
    out.handling_lock = ReadOperand<uint32_t>(steer + 30);
    out.steer_angle = ReadOperand<uint32_t>(steer + 46);
    out.brake = ReadOperand<uint32_t>(pedals + 14);
    out.gas = ReadOperand<uint32_t>(pedals + 24);
    out.flags = ReadOperand<uint32_t>(handbrake + 8);
    out.status = ReadOperand<uint8_t>(status + 2);
    // The steering code calls the pedal code, and follows the handbrake's in the same function.
    const uintptr_t called = RelCallTarget(steer + 15);
    if (called > pedals || pedals - called > 0x100 || handbrake > steer || steer - handbrake > 0x400 ||
        ReadOperand<uint32_t>(steer + 38) != out.steer || ReadOperand<uint32_t>(handbrake + 22) != out.flags) {
        return std::nullopt;
    }
    for (const uint32_t offset : {out.gas, out.brake, out.steer, out.steer_angle, out.handling, out.handling_lock, out.flags}) {
        if (offset > 0x2000) return std::nullopt;
    }
    return out;
}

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

namespace {

// CREATE_PLAYER handler: reads x, y, z and the out pointer, then calls the implementation.
constexpr std::string_view kCreatePlayerHandler = "8B 44 24 04 8B 40 08 FF 70 10 F3 0F 10 40 0C";
// The handler calls a wrapper that copies x, y, z to an aligned vector and calls the implementation.
constexpr std::string_view kCreatePlayerWrapper = "55 8B EC 83 E4 F0 83 EC 10 F3 0F 10 45 0C";
// Implementation start: push ecx/ebx/esi/edi; push "player"; call GetModelIndex.
constexpr std::string_view kCreatePlayerImpl = "51 53 56 57 68 ? ? ? ? E8";
// xor ebx,ebx; call FindPlayerPed; test eax,eax; jne (the CE only creates a player when there is none).
constexpr std::string_view kFindThenCreate = "33 DB E8 ? ? ? ? 85 C0 75";
// mov word [esp+1Ch],0100h (data: local player); call CreatePlayer.
constexpr std::string_view kCreateCall = "66 C7 44 24 1C 00 01 E8";
// push 2; mov ecx,ebx; call CPed::SetupIntelligence.
constexpr std::string_view kSetupCall = "6A 02 8B CB E8";
// push edi (position); push ebx (ped); movss [edi+8],xmm0; call PlacePlayer.
constexpr std::string_view kPlaceCall = "57 53 F3 0F 11 47 08 E8";
// mov ecx,[ebx+source]; mov esi,[ebx+intelligence]; mov eax,[ecx]; add esp,10h; call [eax+slot]; push 0; push 4;
// push eax; lea ecx,[esi+tasks]; call AssignTask.
constexpr std::string_view kDefaultTask =
    "8B 8B ? ? ? ? 8B B3 ? ? ? ? 8B 01 83 C4 10 FF 50 ? 6A 00 6A 04 50 8D 4E ? E8";
// AssignTask: sub esp,18h; push ebx; push ebp; mov ebp,[esp+28h]; push esi; mov esi,[esp+28h]; push edi; mov edi,ecx.
constexpr std::string_view kAssignTask = "83 EC 18 53 55 8B 6C 24 28 56 8B 74 24 28 57 8B F9";
// CPlayerPed::CreateGroup: esi=this; eax=[esi+info]; ecx = eax ? eax+70h : 0; cmp [ecx+group],0; jl.
constexpr std::string_view kCreateGroup =
    "56 8B F1 8B 86 ? ? ? ? 85 C0 74 05 8D 48 70 EB 02 33 C9 83 B9 ? ? ? ? 00 7C";
// CPlayerPed::GetPad: cmp [ecx+clone],0; jne null; cmp [ecx+clone+1],0; jne GetLocalPad; null: xor eax,eax; ret.
constexpr std::string_view kGetPedPad = "80 B9 ? ? ? ? 00 75 0D 80 B9 ? ? ? ? 00 0F 85 ? ? ? ? 33 C0 C3";
// The on-foot move task: push 1; push edi (ped); mov ecx,camera; call CameraHeading; fstp [esp+18h]; movss xmm0,[esp+10h].
constexpr std::string_view kWalkCamera = "6A 01 57 B9 ? ? ? ? E8 ? ? ? ? D9 5C 24 18 F3 0F 10 44 24 10";
constexpr std::string_view kCameraHeading = "56 57 6A 00 8B F9 8B 0D ? ? ? ? 6A 01 E8";
// FindPlayerPed: mov eax,[local]; cmp eax,-1; je; mov eax,[players+eax*4]; test; je; mov eax,[eax+ped]; ret.
constexpr std::string_view kFindPlayerPed = "A1 ? ? ? ? 83 F8 FF 74 ? 8B 04 85 ? ? ? ? 85 C0 74 ? 8B 80 ? ? ? ? C3";
// CreatePlayer: frame; mov esi,[ebp+0Ch] (index); cmp [players+esi*4],0; je; push esi; call RemovePlayer.
constexpr std::string_view kCreatePlayer = "55 8B EC 83 E4 F0 83 EC 48 56 8B 75 0C 57 83 3C B5 ? ? ? ? 00 74 09 56 E8";
// GET_POSITION_OF_ANALOGUE_STICKS implementation: push 0; call GetPad; add esp,4; cmp byte [eax+...],0.
constexpr std::string_view kSticksImpl = "6A 00 E8 ? ? ? ? 83 C4 04 80 B8";
constexpr std::string_view kGetPad = "B8 ? ? ? ? C3";
// The pad update loop: mov esi,pad0; ...; call; add esi,<pad size>; cmp esi,<end>; jl.
constexpr std::string_view kPadLoop = "BE ? ? ? ? 8D 49 00 8B CE E8 ? ? ? ? 81 C6 ? ? ? ? 81 FE ? ? ? ? 7C";
// CPlayerPed::ProcessInput: frame; mov esi,ecx; cmp byte [esi+clone],0; je; cmp byte [esi+clone+1],0; jne.
constexpr std::string_view kProcessInput = "55 8B EC 83 E4 F0 83 EC ? 53 56 8B F1 57 80 BE ? ? 00 00 00 74 ? 80 BE ? ? 00 00 00 0F 85";
constexpr size_t kProcessInputVtableOffset = 0x74;

std::optional<uintptr_t> FindIn(uintptr_t start, size_t length, std::string_view pattern) {
    return ScanPattern(reinterpret_cast<const uint8_t*>(start), length, pattern);
}

} // namespace

std::optional<PlayerAddresses> ResolvePlayerAddresses(
    uintptr_t create_player_handler, uintptr_t analog_sticks_handler,
    const uint8_t* image, size_t image_size, const uint8_t* code, size_t code_size
) {
    const auto text = reinterpret_cast<uintptr_t>(code);
    const auto base = reinterpret_cast<uintptr_t>(image);
    const auto in_code = [&](uintptr_t at, size_t bytes) { return Contains(text, code_size, at, bytes); };
    const auto in_image = [&](uintptr_t at, size_t bytes) { return Contains(base, image_size, at, bytes); };
    if (!in_code(create_player_handler, 0x40) || !in_code(analog_sticks_handler, 0x20) ||
        !MatchesAt(create_player_handler, kCreatePlayerHandler, 15)) {
        return std::nullopt;
    }
    const auto wrapper = FirstCallTarget(create_player_handler, 0x40, code, code_size);
    if (!wrapper || !in_code(*wrapper, 0x40) || !MatchesAt(*wrapper, kCreatePlayerWrapper, 14)) return std::nullopt;
    const auto impl = FirstCallTarget(*wrapper, 0x40, code, code_size);
    if (!impl || !in_code(*impl, 0x140) || !MatchesAt(*impl, kCreatePlayerImpl, 10)) return std::nullopt;

    PlayerAddresses out;
    out.player_model = ReadOperand<const char*>(*impl + 5);
    out.get_model_index = RelCallTarget(*impl + 9);
    const auto find = FindIn(*impl, 0xC0, kFindThenCreate);
    const auto create = FindIn(*impl, 0xC0, kCreateCall);
    const auto setup = FindIn(*impl, 0xC0, kSetupCall);
    const auto place = FindIn(*impl, 0x100, kPlaceCall);
    if (!find || !create || !setup || !place) return std::nullopt;
    out.find_player_ped = RelCallTarget(*find + 2);
    out.create_player = RelCallTarget(*create + 7);
    out.setup_intelligence = RelCallTarget(*setup + 4);
    out.place_player = RelCallTarget(*place + 7);
    const auto task = FindIn(*place, 0x40, kDefaultTask);
    if (!task) return std::nullopt;
    out.task_source_offset = ReadOperand<uint32_t>(*task + 2);
    out.intelligence_offset = ReadOperand<uint32_t>(*task + 8);
    out.default_task_slot = ReadOperand<uint8_t>(*task + 19);
    out.task_manager_offset = ReadOperand<uint8_t>(*task + 27);
    out.assign_task = RelCallTarget(*task + 28);
    if (out.task_source_offset > 0x2000 || out.intelligence_offset > 0x2000 || out.default_task_slot % 4 != 0 ||
        !in_code(out.assign_task, 17) || !MatchesAt(out.assign_task, kAssignTask, 17)) {
        return std::nullopt;
    }
    if (!in_code(out.get_model_index, 16) || !in_code(out.find_player_ped, 28) || !in_code(out.create_player, 30) ||
        !in_code(out.setup_intelligence, 16) || !in_code(out.place_player, 16) ||
        !in_image(reinterpret_cast<uintptr_t>(out.player_model), 8) ||
        std::memcmp(out.player_model, "player", 7) != 0 ||
        !MatchesAt(out.find_player_ped, kFindPlayerPed, 28) || !MatchesAt(out.create_player, kCreatePlayer, 26)) {
        return std::nullopt;
    }
    const auto group = ScanPattern(code, code_size, kCreateGroup);
    if (!group || ScanPattern(reinterpret_cast<const uint8_t*>(*group + 1), text + code_size - *group - 1, kCreateGroup)) {
        return std::nullopt; // must be the only match
    }
    out.create_group = *group;
    const auto ped_pad = ScanPattern(code, code_size, kGetPedPad);
    if (!ped_pad || ScanPattern(reinterpret_cast<const uint8_t*>(*ped_pad + 1), text + code_size - *ped_pad - 1, kGetPedPad)) {
        return std::nullopt;
    }
    out.get_ped_pad = *ped_pad;
    out.get_ped_pad_flags = ReadOperand<uint32_t>(*ped_pad + 2);
    if (ReadOperand<uint32_t>(*ped_pad + 11) != out.get_ped_pad_flags + 1) return std::nullopt;
    const auto walk = ScanPattern(code, code_size, kWalkCamera);
    if (walk && !ScanPattern(reinterpret_cast<const uint8_t*>(*walk + 1), text + code_size - *walk - 1, kWalkCamera)) {
        const auto heading = RelCallTarget(*walk + 8);
        const auto camera = ReadOperand<uintptr_t>(*walk + 4);
        if (in_code(heading, 15) && MatchesAt(heading, kCameraHeading, 15) && in_image(camera, 0x100)) {
            out.camera_heading = heading;
            out.camera = reinterpret_cast<void*>(camera);
        }
    }
    out.local_index = ReadOperand<int32_t*>(out.find_player_ped + 1);
    out.players = ReadOperand<void**>(out.find_player_ped + 13);
    out.info_ped_offset = ReadOperand<uint32_t>(out.find_player_ped + 23);
    // CreatePlayer must index the same player table, and call RemovePlayer for an occupied slot.
    if (ReadOperand<void**>(out.create_player + 17) != out.players) return std::nullopt;
    out.remove_player = RelCallTarget(out.create_player + 25);
    if (!in_code(out.remove_player, 16) || out.info_ped_offset == 0 || out.info_ped_offset > 0x1000 ||
        !in_image(reinterpret_cast<uintptr_t>(out.players), sizeof(void*) * kMaxGamePlayers) ||
        !in_image(reinterpret_cast<uintptr_t>(out.local_index), sizeof(int32_t)) ||
        !IsReadable(out.players, sizeof(void*) * kMaxGamePlayers, true) || !IsReadable(out.local_index, sizeof(int32_t))) {
        return std::nullopt;
    }

    // The pad: GetPad() returns pad 0; its size comes from the loop that updates every pad.
    const auto sticks = FirstCallTarget(analog_sticks_handler, 0x20, code, code_size);
    if (!sticks || !in_code(*sticks, 16) || !MatchesAt(*sticks, kSticksImpl, 12)) return std::nullopt;
    const auto get_pad = RelCallTarget(*sticks + 2);
    if (!in_code(get_pad, 6) || !MatchesAt(get_pad, kGetPad, 6)) return std::nullopt;
    out.pad = ReadOperand<uint8_t*>(get_pad + 1);
    for (size_t offset = 0; offset < code_size;) {
        const auto loop = ScanPattern(code + offset, code_size - offset, kPadLoop);
        if (!loop) break;
        if (ReadOperand<uint8_t*>(*loop + 1) == out.pad) {
            out.pad_size = ReadOperand<uint32_t>(*loop + 17);
            break;
        }
        offset = *loop - text + 1;
    }
    if (out.pad_size != kPadExpectedSize || !in_image(reinterpret_cast<uintptr_t>(out.pad), out.pad_size) ||
        !IsReadable(out.pad, out.pad_size, true)) {
        return std::nullopt;
    }
    return out;
}

std::optional<PlayerInputAddresses> ResolvePlayerInput(
    const void* player_ped, const uint8_t* image, size_t image_size, const uint8_t* code, size_t code_size
) {
    if (!IsReadable(player_ped, sizeof(void*))) return std::nullopt;
    auto* const vtable = *static_cast<uintptr_t* const*>(player_ped);
    auto* const slot = vtable + kProcessInputVtableOffset / sizeof(uintptr_t);
    if (!Contains(reinterpret_cast<uintptr_t>(image), image_size, reinterpret_cast<uintptr_t>(slot), sizeof(uintptr_t)) ||
        !IsReadable(slot, sizeof(uintptr_t))) {
        return std::nullopt;
    }
    PlayerInputAddresses out;
    out.vtable_slot = slot;
    out.process_input = *slot;
    if (!Contains(reinterpret_cast<uintptr_t>(code), code_size, out.process_input, 36) ||
        !MatchesAt(out.process_input, kProcessInput, 36)) {
        return std::nullopt;
    }
    out.clone_flags_offset = ReadOperand<uint32_t>(out.process_input + 16);
    if (ReadOperand<uint32_t>(out.process_input + 25) != out.clone_flags_offset + 1 || out.clone_flags_offset > 0x2000) {
        return std::nullopt;
    }
    return out;
}
#endif

} // namespace ivcoop::game::signatures
