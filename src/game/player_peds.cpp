#include "game/player_peds.hpp"

#include "common/logging/fault_info.hpp"
#include "common/logging/log.hpp"
#include "game/control_codec.hpp"
#include "game/rage_runtime.hpp"
#include "game/signatures/ce_1_2_0_59.hpp"
#include "game/signatures/native_ids.hpp"

#include <MinHook.h>
#include <windows.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace ivcoop::game::player_peds {
namespace {

namespace sig = signatures;

using GetModelIndexFn = int(__cdecl*)(const char*);
using FindPlayerPedFn = void*(__cdecl*)();
using CreatePlayerFn = void*(__cdecl*)(const uint8_t*, int, int, int);
using RemovePlayerFn = void(__cdecl*)(int);
using PlacePlayerFn = bool(__cdecl*)(void*, const float*);
// __thiscall emulated with __fastcall: `this` in ECX, EDX unused, stack arguments cleaned by the callee.
using SetupIntelligenceFn = void(__fastcall*)(void*, void*, uint32_t);
using DefaultTaskFn = void*(__fastcall*)(void*, void*);
using AssignTaskFn = void(__fastcall*)(void*, void*, void*, int, int);
using CreateGroupFn = void(__fastcall*)(void*, void*);
using ProcessInputFn = void(__fastcall*)(void*, void*);
using CameraHeadingFn = float(__fastcall*)(void*, void*, void*, int);

sig::PlayerAddresses g_addr;
sig::PlayerInputAddresses g_input;
int g_state = 0; // 0 = not resolved yet, 1 = ready, -1 = unavailable or broken
bool g_hooked = false;
std::string g_error;

struct Slot {
    void* ped = nullptr;
    void* info = nullptr;
    PadFrame current{};
    PadFrame previous{};
    bool has_pad = false;
    uint32_t calls = 0;
};
constexpr size_t kPadBytes = 0x4000;
std::array<Slot, sig::kMaxGamePlayers> g_slots{};
uint8_t g_saved_pad[kPadBytes];
uint8_t g_slot_pads[sig::kMaxGamePlayers][kPadBytes]; // each slot's own CPad, for GetPad outside ProcessInput
using GetPedPadFn = uint8_t*(__fastcall*)(void*, void*);
GetPedPadFn g_get_ped_pad = nullptr; // the game's own
const void* g_processing = nullptr;  // the ped whose ProcessInput runs on the swapped pad
rage::GameImage g_image;
char g_fault_text[1024]{};

// Exception filter of every guarded call: notes where it happened before the stack unwinds.
int NoteFault(const EXCEPTION_POINTERS* info, DWORD* fault) noexcept {
    *fault = info->ExceptionRecord->ExceptionCode;
    common::logging::DescribeFault(info, g_image.base, g_image.code, g_image.code_size, g_fault_text, sizeof(g_fault_text));
    return EXCEPTION_EXECUTE_HANDLER;
}

void Fail(const char* what, DWORD code) {
    char text[200]{};
    std::snprintf(text, sizeof(text), "Player peds: %s faulted (exception 0x%08lX); the prototype is off for this game.",
                  what, static_cast<unsigned long>(code));
    g_error = text;
    g_state = -1;
    common::logging::LogError(text);
    common::logging::LogError(std::string("Player peds: fault ") + g_fault_text);
}

// ---- Engine calls, SEH-guarded (no C++ objects in these functions) ---------------------------

void* FindPlayerPedGuarded(uintptr_t find, DWORD* fault) noexcept {
    __try {
        return reinterpret_cast<FindPlayerPedFn>(find)();
    } __except (NoteFault(GetExceptionInformation(), fault)) {
        return nullptr;
    }
}

void* CreateGuarded(const sig::PlayerAddresses* a, int slot, const char* model_name, const float* position, size_t clone_flags,
                    bool* has_task, DWORD* fault) noexcept {
    __try {
        const int model = reinterpret_cast<GetModelIndexFn>(a->get_model_index)(model_name);
        if (model < 0) return nullptr;
        // data[0] == 0 with data[1] != 0 would make this slot the local player (CreatePlayer writes the
        // local index): both set = a network player, as IV-Network created remote players.
        const uint8_t data[2] = {1, 1};
        void* const ped = reinterpret_cast<CreatePlayerFn>(a->create_player)(data, slot, model, 1);
        if (!ped) return nullptr;
        reinterpret_cast<SetupIntelligenceFn>(a->setup_intelligence)(ped, nullptr, 2);
        reinterpret_cast<PlacePlayerFn>(a->place_player)(ped, position);
        // Both "network clone" bytes set make ProcessInput ignore the pad; clear the first, as for the local player.
        static_cast<uint8_t*>(ped)[clone_flags] = 0;
        // The player's own group, which the game skips for clones. Then the last step of its CREATE_PLAYER: the
        // default (on foot) task. Without it the ped reads its controls but nothing turns them into movement
        // (seen in the rev. 54 test).
        reinterpret_cast<CreateGroupFn>(a->create_group)(ped, nullptr);
        auto* const bytes = static_cast<uint8_t*>(ped);
        void* const source = *reinterpret_cast<void**>(bytes + a->task_source_offset);
        const auto* const vtable = *static_cast<const uint8_t* const*>(source);
        void* const task = (*reinterpret_cast<const DefaultTaskFn*>(vtable + a->default_task_slot))(source, nullptr);
        auto* const intelligence = *reinterpret_cast<uint8_t**>(bytes + a->intelligence_offset);
        *has_task = task != nullptr;
        if (task) {
            reinterpret_cast<AssignTaskFn>(a->assign_task)(intelligence + a->task_manager_offset, nullptr, task, 4, 0);
        }
        return ped;
    } __except (NoteFault(GetExceptionInformation(), fault)) {
        return nullptr;
    }
}

bool CameraHeadingGuarded(const sig::PlayerAddresses* a, void* ped, float* radians, DWORD* fault) noexcept {
    __try {
        if (!ped) ped = reinterpret_cast<FindPlayerPedFn>(a->find_player_ped)();
        if (!ped) return false;
        *radians = reinterpret_cast<CameraHeadingFn>(a->camera_heading)(a->camera, nullptr, ped, 1);
        return true;
    } __except (NoteFault(GetExceptionInformation(), fault)) {
        return false;
    }
}

bool RemoveGuarded(uintptr_t remove, int slot, DWORD* fault) noexcept {
    __try {
        reinterpret_cast<RemovePlayerFn>(remove)(slot);
        return true;
    } __except (NoteFault(GetExceptionInformation(), fault)) {
        return false;
    }
}

// IV-Network's context switch: during the remote player's ProcessInput the global pad holds its controls
// and the local player's slot holds its CPlayerInfo, so everything the game reads as "the player's input"
// is the remote player's. Both are put back afterwards, also when the call faults.
bool SwitchAndProcessGuarded(uintptr_t process_input, void* ped, uint8_t* pad, size_t pad_size, uint8_t* saved,
                             const uint8_t* current, const uint8_t* previous, void** players, const int32_t* local_index,
                             void* info, uint8_t* own_pad, DWORD* fault) noexcept {
    const int32_t local = *local_index;
    void* local_info = nullptr;
    bool pad_saved = false;
    bool swapped = false;
    __try {
        std::memcpy(saved, pad, pad_size);
        pad_saved = true;
        for (size_t i = 0; i < sig::kPadControlCount; ++i) {
            uint8_t* const control = pad + sig::kPadControlsOffset + i * sig::kPadControlStride;
            control[sig::kPadCurrentValue] = current[i];
            control[sig::kPadPreviousValue] = previous[i];
        }
        if (local >= 0 && local < sig::kMaxGamePlayers) {
            local_info = players[local];
            players[local] = info;
            swapped = true;
        }
        reinterpret_cast<ProcessInputFn>(process_input)(ped, nullptr);
        if (swapped) players[local] = local_info;
        std::memcpy(own_pad, pad, pad_size); // with whatever the game noted in it
        std::memcpy(pad, saved, pad_size);
        return true;
    } __except (NoteFault(GetExceptionInformation(), fault)) {
        if (swapped) players[local] = local_info;
        if (pad_saved) std::memcpy(pad, saved, pad_size);
        return false;
    }
}

// Vehicles and tasks outside ProcessInput: a partner's own pad instead of the local player's.
uint8_t* __cdecl PedPad(void* ped) {
    if (ped && ped != g_processing) {
        for (int i = 1; i < sig::kMaxGamePlayers; ++i) {
            if (g_slots[i].ped == ped) return g_slot_pads[i];
        }
    }
    return g_get_ped_pad(ped, nullptr);
}

// The original is a few instructions that touch little, and the game's compiler may count on it: keep ecx and edx.
__declspec(naked) void GetPedPadHook() {
    __asm {
        push ecx
        push edx
        push ecx
        call PedPad
        add esp, 4
        pop edx
        pop ecx
        ret
    }
}

void __fastcall ProcessInputHook(void* ped, void* edx) {
    Slot* slot = nullptr;
    for (int i = 1; i < sig::kMaxGamePlayers && ped; ++i) {
        if (g_slots[i].ped == ped) {
            slot = &g_slots[i];
            break;
        }
    }
    if (!slot) {
        reinterpret_cast<ProcessInputFn>(g_input.process_input)(ped, edx); // the local player and anyone else
        return;
    }
    // A slot without controls yet (or after a fault) stands still: its ProcessInput would read the local pad.
    if (g_state != 1 || !slot->has_pad) return;
    ++slot->calls;
    DWORD fault = 0;
    g_processing = ped;
    const bool processed = SwitchAndProcessGuarded(g_input.process_input, ped, g_addr.pad, g_addr.pad_size, g_saved_pad,
                                 slot->current.data(), slot->previous.data(), g_addr.players, g_addr.local_index,
                                 slot->info, g_slot_pads[slot - g_slots.data()], &fault);
    g_processing = nullptr;
    if (!processed) {
        Fail("CPlayerPed::ProcessInput (remote player)", fault);
    }
    slot->previous = slot->current;
}

bool InstallHook() {
    if (g_hooked) return true;
    const auto init = MH_Initialize();
    void* original = nullptr;
    auto* const get_pad = reinterpret_cast<void*>(g_addr.get_ped_pad);
    if ((init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) ||
        MH_CreateHook(get_pad, reinterpret_cast<void*>(&GetPedPadHook), &original) != MH_OK) return false;
    g_get_ped_pad = reinterpret_cast<GetPedPadFn>(original);
    if (MH_EnableHook(get_pad) != MH_OK) {
        MH_RemoveHook(get_pad);
        return false;
    }
    DWORD old = 0;
    if (!VirtualProtect(g_input.vtable_slot, sizeof(uintptr_t), PAGE_READWRITE, &old)) {
        MH_RemoveHook(get_pad);
        return false;
    }
    *g_input.vtable_slot = reinterpret_cast<uintptr_t>(&ProcessInputHook);
    DWORD ignored = 0;
    VirtualProtect(g_input.vtable_slot, sizeof(uintptr_t), old, &ignored);
    FlushInstructionCache(GetCurrentProcess(), g_input.vtable_slot, sizeof(uintptr_t));
    g_hooked = true;
    common::logging::LogInfo("Player peds: CPlayerPed::ProcessInput and GetPad hooked (each player reads its own controls).");
    return true;
}

} // namespace

bool Available() {
    if (g_state != 0) return g_state > 0;
    const auto image = rage::MainImage();
    g_image = image;
    const auto create = rage::NativeHandlerAddress(native::CREATE_PLAYER);
    const auto sticks = rage::NativeHandlerAddress(native::GET_POSITION_OF_ANALOGUE_STICKS);
    if (!image.code || !create || !sticks) return false; // not on the script thread yet: try again later
    // Scanned once (it reads the whole code section); only the live-ped part below is retried while loading.
    static const auto resolved = sig::ResolvePlayerAddresses(create, sticks, image.base, image.size, image.code, image.code_size);
    if (!resolved) {
        g_state = -1;
        g_error = "Player peds: this GTAIV.exe does not match the expected CreatePlayer/pad code; prototype off.";
        common::logging::LogWarn(g_error);
        return false;
    }
    DWORD fault = 0;
    void* const local = FindPlayerPedGuarded(resolved->find_player_ped, &fault);
    if (fault) {
        Fail("FindPlayerPed", fault);
        return false;
    }
    if (!local) return false; // no player yet (loading): try again later
    const auto input = sig::ResolvePlayerInput(local, image.base, image.size, image.code, image.code_size);
    if (!input || input->clone_flags_offset != resolved->get_ped_pad_flags || resolved->pad_size > kPadBytes) {
        g_state = -1;
        g_error = "Player peds: CPlayerPed::ProcessInput not recognized in this GTAIV.exe; prototype off.";
        common::logging::LogWarn(g_error);
        return false;
    }
    g_addr = *resolved;
    g_input = *input;
    g_state = 1;
    char text[200]{};
    std::snprintf(text, sizeof(text),
                  "Player peds ready: %d game player slots, pad %u bytes, ProcessInput clone flags at +0x%X.",
                  sig::kMaxGamePlayers, static_cast<unsigned>(g_addr.pad_size), static_cast<unsigned>(g_input.clone_flags_offset));
    common::logging::LogInfo(text);
    if (!g_addr.camera_heading) common::logging::LogWarn("Player peds: walking camera not found; using the script camera.");
    return true;
}

int32_t Create(int slot, const common::Vec3& position, const char* model) {
    if (slot < 1 || slot >= sig::kMaxGamePlayers || !Available()) return 0;
    if (*g_addr.local_index == slot) return 0; // never the local player's slot
    alignas(16) const float where[4] = {position.x, position.y, position.z, 0.0f}; // the game passes an aligned vector
    DWORD fault = 0;
    bool has_task = false;
    void* const ped = CreateGuarded(&g_addr, slot, model ? model : g_addr.player_model, where, g_input.clone_flags_offset, &has_task, &fault);
    if (!ped) {
        if (fault) {
            Fail("CreatePlayer", fault);
            // A half-made player would stay in the world reading the local player's controls.
            DWORD ignored = 0;
            if (g_addr.players[slot]) RemoveGuarded(g_addr.remove_player, slot, &ignored);
        } else {
            g_error = "Player peds: CreatePlayer returned no ped.";
        }
        return 0;
    }
    // Its own pad, at rest, before anything can ask for it.
    std::memcpy(g_slot_pads[slot], g_addr.pad, g_addr.pad_size);
    const PadFrame rest = NeutralPad();
    WritePadFrame(g_slot_pads[slot], rest, rest);
    g_slots[slot] = Slot{};
    g_slots[slot].ped = ped;
    g_slots[slot].info = g_addr.players[slot];
    if (!InstallHook()) {
        Remove(slot); // without the hook it would read the local player's controls
        g_error = "Player peds: could not hook ProcessInput.";
        return 0;
    }
    int32_t handle = 0;
    rage::Invoke<void>(native::GET_PLAYER_CHAR, slot, &handle);
    if (!handle) {
        Remove(slot);
        g_error = "Player peds: the new game player has no script handle (GET_PLAYER_CHAR).";
        return 0;
    }
    char text[160]{};
    std::snprintf(text, sizeof(text), "Player peds: game player %d created (ped handle %ld).", slot, static_cast<long>(handle));
    common::logging::LogInfo(text);
    if (has_task) common::logging::LogInfo("Player peds: default on-foot task assigned.");
    else common::logging::LogWarn("Player peds: the game gave no default task; the player will ignore its controls.");
    return handle;
}

void Remove(int slot) {
    if (slot < 1 || slot >= sig::kMaxGamePlayers || !g_slots[slot].ped) return;
    void* const info = g_slots[slot].info;
    g_slots[slot] = Slot{}; // the hook lets go of it first
    // Gone already (a loaded game rebuilds the player table): nothing of ours to remove. Still removed after an
    // engine fault (the call is guarded), so a frozen copy is not left in the world.
    if (!g_addr.remove_player || !info || g_addr.players[slot] != info) return;
    DWORD fault = 0;
    if (!RemoveGuarded(g_addr.remove_player, slot, &fault)) {
        Fail("RemovePlayer", fault);
        return;
    }
    common::logging::LogInfo("Player peds: game player " + std::to_string(slot) + " removed.");
}

bool Exists(int slot) {
    if (slot < 1 || slot >= sig::kMaxGamePlayers || g_state != 1 || !g_slots[slot].ped) return false;
    return g_addr.players[slot] == g_slots[slot].info;
}

void SetPad(int slot, const PadFrame& frame) {
    if (slot < 1 || slot >= sig::kMaxGamePlayers || !g_slots[slot].ped) return;
    g_slots[slot].current = frame;
    if (!g_slots[slot].has_pad) g_slots[slot].previous = frame;
    g_slots[slot].has_pad = true;
    WritePadFrame(g_slot_pads[slot], frame, g_slots[slot].previous);
}

void ClearPad(int slot) {
    if (slot < 1 || slot >= sig::kMaxGamePlayers || !g_slots[slot].ped) return;
    g_slots[slot].has_pad = false;
    const PadFrame rest = NeutralPad();
    WritePadFrame(g_slot_pads[slot], rest, rest);
}

bool ReadLocalPad(PadFrame& out) {
    if (g_state != 1) return false;
    ReadPadFrame(g_addr.pad, out);
    return true;
}

bool ReadWalkCamera(int slot, float& degrees) {
    if (g_state != 1 || !g_addr.camera_heading || slot < 0 || slot >= sig::kMaxGamePlayers || (slot != 0 && !g_slots[slot].ped)) return false;
    float radians = 0.0f;
    DWORD fault = 0;
    if (!CameraHeadingGuarded(&g_addr, slot == 0 ? nullptr : g_slots[slot].ped, &radians, &fault)) {
        if (fault) {
            g_addr.camera_heading = 0;
            common::logging::LogWarn("Player peds: the walking camera could not be read; using the script camera.");
        }
        return false;
    }
    if (!std::isfinite(radians)) return false;
    degrees = radians * 57.29578f;
    return true;
}

uint32_t InputCalls(int slot) {
    return slot >= 1 && slot < sig::kMaxGamePlayers ? g_slots[slot].calls : 0;
}

bool Broken() { return g_state < 0; }
std::string LastError() { return g_error; }

} // namespace ivcoop::game::player_peds
