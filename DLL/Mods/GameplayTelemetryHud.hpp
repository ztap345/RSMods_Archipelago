#pragma once

#include "GameplayTelemetryAttempt.hpp"
#include "GameplayTelemetryBridge.hpp"

namespace Framework { struct ModContext; }

class GameplayTelemetryHud {
public:
    static constexpr char setting[] = "ShowArchipelagoAttemptStatus";

    void Update(Framework::ModContext& context, const GameplayTelemetryAttempt::State& attempt,
        GameplayTelemetryAttempt::Screen screen, const GameplayTelemetryBridge::HudPeer* peer,
        std::chrono::steady_clock::time_point now);
    void Clear(Framework::ModContext& context);

private:
    struct Display {
        GameplayTelemetryBridge::StatusState state;
        GameplayTelemetryBridge::StatusReason reason;
        bool offline = false;

        bool operator==(const Display&) const = default;
    };

    void Publish(Framework::ModContext& context, Display display);
    void ClearStatus(Framework::ModContext& context);

    bool panelEnabled = false;
    uint64_t attemptId = 0;
    std::chrono::steady_clock::time_point pendingSince{};
    std::optional<Display> displayed;
};
