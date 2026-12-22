#pragma once

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

// Where an access violation happened inside the game: address, registers and the chain of callers, as
// "+offset" from the start of the module (GTAIV.exe). Called from an exception filter,
// before the stack unwinds: no allocations, no C++ objects.
namespace ivcoop::common::logging {

// True if the bytes just before `address` are a call instruction (so `address` can be a return address).
inline bool FollowsCall(const uint8_t* address) noexcept {
    if (address[-5] == 0xE8) return true;                                  // call rel32
    const auto indirect = [](uint8_t modrm) { return (modrm & 0x38) == 0x10; }; // FF /2
    return (address[-2] == 0xFF && indirect(address[-1])) || (address[-3] == 0xFF && indirect(address[-2])) ||
           (address[-6] == 0xFF && indirect(address[-5]));
}

inline void DescribeFault(const EXCEPTION_POINTERS* info, const uint8_t* image, const uint8_t* code, size_t code_size,
                          char* out, size_t out_size) noexcept {
    if (!out || out_size == 0) return;
    out[0] = '\0';
#if defined(_M_IX86)
    if (!info || !info->ExceptionRecord || !info->ContextRecord) return;
    size_t used = 0;
    const auto add = [&](const char* format, auto... values) {
        if (used >= out_size) return;
        const int n = std::snprintf(out + used, out_size - used, format, values...);
        if (n > 0) used += static_cast<size_t>(n);
    };
    const auto text = reinterpret_cast<uintptr_t>(code);
    const auto base = reinterpret_cast<uintptr_t>(image);
    const auto in_code = [&](uintptr_t at) { return code && at >= text + 6 && at < text + code_size; };
    const auto shown = [&](uintptr_t at) { return static_cast<unsigned>(in_code(at) ? at - base : at); };
    const auto& record = *info->ExceptionRecord;
    const auto& c = *info->ContextRecord;
    add("at %s%08X%s", in_code(c.Eip) ? "+" : "", shown(c.Eip), in_code(c.Eip) ? "" : " (outside the module)");
    if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2) {
        add(" %s %08X", record.ExceptionInformation[0] == 1 ? "writing" : "reading",
            static_cast<unsigned>(record.ExceptionInformation[1]));
    }
    add(" | thread %lu | eax=%08lX ebx=%08lX ecx=%08lX edx=%08lX esi=%08lX edi=%08lX ebp=%08lX | callers:",
        GetCurrentThreadId(), c.Eax, c.Ebx, c.Ecx, c.Edx, c.Esi, c.Edi, c.Ebp);
    // Every stack value that looks like a return address (a few may be leftovers of earlier calls).
    const auto stack_end = reinterpret_cast<uintptr_t>(reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
    int found = 0;
    for (uintptr_t at = c.Esp & ~uintptr_t{3}; at + 4 <= stack_end && at < c.Esp + 0x2000 && found < 24; at += 4) {
        const uintptr_t value = *reinterpret_cast<const uintptr_t*>(at);
        if (!in_code(value) || !FollowsCall(reinterpret_cast<const uint8_t*>(value))) continue;
        add(" +%08X", shown(value));
        ++found;
    }
#else
    (void)info; (void)image; (void)code; (void)code_size;
#endif
}

} // namespace ivcoop::common::logging
