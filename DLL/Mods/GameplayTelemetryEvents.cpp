#include "../stdafx.h"
#include "GameplayTelemetryEvents.hpp"

#include "../Log.hpp"
#include "../MemUtil.hpp"

#include <algorithm>
#include <array>
#include <iomanip>
#include <iterator>
#include <string>

namespace {
    // Only these three pass-through observers remain. Detours/trampolines live
    // until process exit. Hook work is bounded integer/POD work with no logging.
    using NativeEntry = void(__cdecl*)(); // Tail-jump targets, never called as C++.
    NativeEntry originalNativeResume = nullptr;
    NativeEntry originalNativeRestart = nullptr;
    NativeEntry originalLoftState = nullptr;
    __declspec(align(4)) volatile LONG nativeResumeCount = 0;
    __declspec(align(4)) volatile LONG nativeRestartCount = 0;
    __declspec(align(4)) volatile LONG observedLoftState = -1;
    __declspec(align(4)) volatile LONG loftTransitionCount = 0;
    __declspec(align(4)) volatile LONG rrEntryCount = 0;
    bool enabled = false; // Framework thread only, as are Drain and SetEnabled.

    void __declspec(naked) NativeResumeThunk() {
        __asm {
            pushfd
            lock inc dword ptr [nativeResumeCount]
            popfd
            jmp dword ptr [originalNativeResume]
        }
    }

    void __declspec(naked) NativeRestartThunk() {
        __asm {
            pushfd
            lock inc dword ptr [nativeRestartCount]
            popfd
            jmp dword ptr [originalNativeRestart]
        }
    }

    void __cdecl ObserveLoftState(uintptr_t requested) {
        // Layout from UltrawideRRDim.cpp. State 19 is the observed RR presentation
        // state. A failed read explicitly invalidates the latest observation.
        uint32_t state = 0;
        const bool readable = requested && requested <= UINTPTR_MAX - 0x14 &&
            MemUtil::TryRead(requested + 0x14, state) && state <= 0xFF;
        InterlockedExchange(&observedLoftState, readable ? static_cast<LONG>(state) : -1);
        if (readable && state == 19) InterlockedIncrement(&rrEntryCount);
        InterlockedIncrement(&loftTransitionCount);
    }

    // Existing custom ABI: EAX=requested state, stack arguments left untouched.
    // Preserve registers/flags before calling the integer-only observer.
    void __declspec(naked) LoftStateThunk() {
        __asm {
            pushfd
            pushad
            push eax
            call ObserveLoftState
            add esp, 4
            popad
            popfd
            jmp dword ptr [originalLoftState]
        }
    }

    void CopyName(const char* source, std::array<char, 128>& destination) {
        for (size_t index = 0; source && index + 1 < destination.size(); ++index) {
            char character = 0;
            if (!MemUtil::TryRead(reinterpret_cast<uintptr_t>(source) + index, character) ||
                character < 0 || character > 126) {
                destination.fill(0);
                destination[0] = '?';
                return;
            }
            destination[index] = character;
            if (!character) return;
        }
    }

    template <typename Function>
    void InstallOne(const char* name, Function& original, uintptr_t address, Function observer,
        bool requirePrologue = true) {
        if (original) return;
        // Leave unexpected or already-patched code alone.
        constexpr unsigned char expectedPrologue[] = {0x55, 0x8B, 0xEC};
        if (!address || (requirePrologue && !MemUtil::MatchesBytes(address, expectedPrologue))) {
            LOG_WARNING("[TelemetryHooks] skipped=" << name << " reason=unexpected_prologue" << std::endl);
            return;
        }
        auto trampoline = static_cast<PBYTE>(VirtualAlloc(nullptr, DETOUR_TRAMPOLINE_SIZE,
            MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!trampoline) {
            LOG_WARNING("[TelemetryHooks] skipped=" << name << " reason=trampoline_allocation" << std::endl);
            return;
        }
        // Detours 1.5 requires the two-NOP signature from DETOUR_TRAMPOLINE_EMPTY.
        // A VirtualAlloc buffer is zero-filled and is rejected before target patching.
        std::fill_n(trampoline, DETOUR_TRAMPOLINE_SIZE, static_cast<BYTE>(0x90));
        constexpr BYTE emptyStub[] = {0x90, 0x90, 0x33, 0xC0, 0x8B, 0x00, 0xC3};
        std::copy(std::begin(emptyStub), std::end(emptyStub), trampoline);
        FlushInstructionCache(GetCurrentProcess(), trampoline, DETOUR_TRAMPOLINE_SIZE);
        // Publish the destination before the target is patched, so an arriving game
        // thread cannot enter the observer with a null original-function pointer.
        original = reinterpret_cast<Function>(trampoline);
        if (!DetourFunctionWithEmptyTrampoline(trampoline, reinterpret_cast<PBYTE>(address),
            reinterpret_cast<PBYTE>(observer))) {
            original = nullptr;
            VirtualFree(trampoline, 0, MEM_RELEASE);
            LOG_WARNING("[TelemetryHooks] skipped=" << name << " reason=detour_install_failed" << std::endl);
            return;
        }
        // Trampoline and detour remain valid until process exit, including in-flight calls.
        LOG_INFO("[TelemetryHooks] hook=" << name << " installed=1" << std::endl);
    }

    bool InstallNativePauseBranches() {
        // Derived from the tester-confirmed November 28 Resume/Restart caller trace.
        // The compare literal AND accepted branch bytes must match before patching.
        const uintptr_t image = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
        constexpr BYTE resumeCompare[] = {0x68,0x18,0x37,0x1B,0x01,0x50,0xFF,0xD6,
            0x83,0xC4,0x0C,0x85,0xC0,0x75,0x20};
        constexpr BYTE resumeBranch[] = {0x8B,0xCF,0xE8,0xC4,0x03,0x00,0x00,
            0xE8,0x8F,0x51,0xFE,0xFF,0xE8,0x0A,0x2E,0xE8,0xFF};
        constexpr BYTE restartCompare[] = {0x68,0x40,0x37,0x1B,0x01,0x50,0xFF,0xD6,
            0x83,0xC4,0x0C,0x85,0xC0,0x75,0x18};
        constexpr BYTE restartBranch[] = {0xBE,0xB0,0xB7,0x19,0x01,0xE8,0x40,0x2B,
            0x1A,0x00,0x8B,0x07,0x8B,0x90,0x0C,0x01,0x00,0x00,0x8B,0xCF,0xFF,0xD2};
        std::array<char, 128> resumeName{};
        std::array<char, 128> restartName{};
        CopyName(reinterpret_cast<const char*>(image + 0x00DB3718), resumeName);
        CopyName(reinterpret_cast<const char*>(image + 0x00DB3740), restartName);
        const bool resumeMatches = std::string_view(resumeName.data()) == "resumesong" &&
            MemUtil::MatchesBytes(image + 0x0022BC76, resumeCompare) &&
            MemUtil::MatchesBytes(image + 0x0022BC85, resumeBranch);
        const bool restartMatches = std::string_view(restartName.data()) == "restartsong" &&
            MemUtil::MatchesBytes(image + 0x0022BD77, restartCompare) &&
            MemUtil::MatchesBytes(image + 0x0022BD86, restartBranch);
        LOG_INFO("[TelemetryNativeAction] native_action_schema=1 resume_literal="
            << std::quoted(resumeName.data()) << " restart_literal=" << std::quoted(restartName.data())
            << " resume_signature=" << resumeMatches << " restart_signature=" << restartMatches << std::endl);
        // Resume relocates MOV ECX,EDI + CALL rel32. Restart relocates MOV ESI,imm32.
        // Detours copies whole instructions and executes them before continuing.
        if (!resumeMatches || !restartMatches) return false;
        InstallOne("NativePause.Resume", originalNativeResume,
            image + 0x0022BC85, &NativeResumeThunk, false);
        if (!originalNativeResume) return false;
        InstallOne("NativePause.Restart", originalNativeRestart,
            image + 0x0022BD86, &NativeRestartThunk, false);
        return originalNativeResume && originalNativeRestart;
    }

}

bool GameplayTelemetryEvents::Install() {
    LOG_INFO("[TelemetryHooks] installer_schema=3 retained_hooks=3" << std::endl);
    char executable[MAX_PATH]{};
    DWORD headerChecksum = 0;
    DWORD checksum = 0;
    GetModuleFileNameA(nullptr, executable, MAX_PATH);
    // These action branches and loft layout were validated on Remastered only.
    if (MapFileAndCheckSumA(executable, &headerChecksum, &checksum) != CHECKSUM_SUCCESS ||
        !SupportsImage(checksum, reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr)))) {
        LOG_WARNING("[TelemetryHooks] skipped_all=unsupported_executable" << std::endl);
        return false;
    }
    const uintptr_t loft = Offsets::func_loftPostFxSetState.GetValue();
    // Existing UltrawideRRDim target signature and RET 8 guard, no new offset.
    constexpr BYTE loftPrefix[] = {0x55,0x8B,0xEC,0x53,0x8B,0x5D,0x08,0x83,
        0x7B,0x0C,0x00,0x56,0x57,0x8B,0xF0};
    constexpr BYTE loftReturn[] = {0xC2,0x08,0x00};
    if (loft && MemUtil::MatchesBytes(loft, loftPrefix) &&
        MemUtil::MatchesBytes(loft + 0x2A9, loftReturn)) {
        // Validate every required signature before patching any target.
        if (!InstallNativePauseBranches()) return false;
        // Observe the target without taking ownership of the ultrawide CALL site.
        InstallOne("LoftPostFxState", originalLoftState, loft, &LoftStateThunk);
    }
    else {
        LOG_WARNING("[TelemetryHooks] skipped=LoftPostFxState reason=signature_mismatch" << std::endl);
    }
    return originalNativeResume && originalNativeRestart && originalLoftState;
}

void GameplayTelemetryEvents::SetEnabled(bool value) {
    if (value) {
        InterlockedExchange(&nativeResumeCount, 0);
        InterlockedExchange(&nativeRestartCount, 0);
        InterlockedExchange(&loftTransitionCount, 0);
        InterlockedExchange(&rrEntryCount, 0);
    }
    // Keep the latest state across enable/disable, since the hook is process-lifetime.
    enabled = value;
}

GameplayTelemetryEvents::Observation GameplayTelemetryEvents::Drain(std::string_view menuAtDrain, bool verbose) {
    Observation observation;
    observation.resumeHookInstalled = originalNativeResume != nullptr;
    observation.restartHookInstalled = originalNativeRestart != nullptr;
    observation.rrHookInstalled = originalLoftState != nullptr;
    observation.resumeCount = static_cast<uint32_t>(InterlockedExchange(&nativeResumeCount, 0));
    observation.restartCount = static_cast<uint32_t>(InterlockedExchange(&nativeRestartCount, 0));
    observation.loftTransitions = static_cast<uint32_t>(InterlockedExchange(&loftTransitionCount, 0));
    observation.rrEntries = static_cast<uint32_t>(InterlockedExchange(&rrEntryCount, 0));
    const LONG state = InterlockedCompareExchange(&observedLoftState, 0, 0);
    if (observation.rrHookInstalled && state >= 0) observation.loftState = static_cast<uint32_t>(state);
    if (!enabled || !verbose) return observation;
    const ULONGLONG now = GetTickCount64();
    if (observation.resumeCount || observation.restartCount) {
        LOG_INFO("[TelemetryNativeAction] observed_at_uptime_ms=" << now
            << " resume_count=" << observation.resumeCount << " restart_count=" << observation.restartCount
            << " menu_at_drain=" << std::quoted(std::string(menuAtDrain))
            << " timing=framework_drain order_within_interval=unknown" << std::endl);
    }
    if (observation.loftTransitions) {
        LOG_INFO("[TelemetryRiffRepeater] observed_at_uptime_ms=" << now
            << " loft_state=" << (observation.loftState ? std::to_string(*observation.loftState) : "unknown")
            << " rr_active=" << (observation.loftState ? (*observation.loftState == 19 ? "1" : "0") : "unknown")
            << " transition_count=" << observation.loftTransitions
            << " rr_entry_count=" << observation.rrEntries
            << " menu_at_drain=" << std::quoted(std::string(menuAtDrain))
            << " timing=framework_drain state=latest_observation order_within_interval=unknown" << std::endl);
    }
    return observation;
}
