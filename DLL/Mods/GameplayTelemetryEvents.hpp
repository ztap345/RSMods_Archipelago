#pragma once

#include <string_view>
#include <optional>
#include <cstdint>

// Read-only native observations. Native detours live until process exit.
namespace GameplayTelemetryEvents {
    struct Observation {
        std::optional<uint32_t> loftState;
        uint32_t resumeCount = 0;
        uint32_t restartCount = 0;
        uint32_t loftTransitions = 0;
        uint32_t rrEntries = 0; // Retained even if loft enters/exits RR in one tick.
        bool resumeHookInstalled = false;
        bool restartHookInstalled = false;
        bool rrHookInstalled = false;
    };

    void Install();
    void SetEnabled(bool enabled);
    Observation Drain(std::string_view menuAtDrain);
}
