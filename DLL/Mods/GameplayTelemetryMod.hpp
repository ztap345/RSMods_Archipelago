#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include "../Framework/Framework.hpp"
#include "GameplayTelemetryAttempt.hpp"
#include "GameplayTelemetryResult.hpp"
#include "GameplayTelemetryBridge.hpp"
#include "GameplayTelemetryHud.hpp"

class GameplayTelemetryMod : public Framework::IMod {
public:
    MOD_ID(GameplayTelemetryMod)

    Framework::SettingDefs Settings() const override;
    bool IsEnabled(const Framework::ModContext&) const override;

    void OnInitialize(Framework::ModContext&) override;
    void OnEnabled(Framework::ModContext&) override;
    void OnTick(Framework::ModContext&) override;
    void OnDisabled(Framework::ModContext&) override;
    void OnShutdown(Framework::ModContext&) override;

private:
    bool startupEnabled = false; // Immutable after OnInitialize; INI edits require restart.
    bool startupVerbose = false;
    uint16_t startupPort = GameplayTelemetryBridge::defaultPort;

    // Diagnostic sampling and change detection, owned by the framework thread.
    std::chrono::steady_clock::time_point startedAt{};
    std::chrono::steady_clock::time_point nextHeartbeat{};

    std::optional<std::string> previousObservedPreview;
    std::optional<std::string> cachedPreviewEvent;

    std::chrono::steady_clock::time_point candidateLastSeenAt{};
    std::string candidateLastSeenMenu;

    std::string previousMenu;
    std::string previousArrangementFields;
    std::optional<uint32_t> previousLoftState;
    std::string previousTimerSource;
    std::optional<float> previousPosition;
    std::optional<float> previousGreyTimer;
    std::optional<int64_t> previousNoteTotal;
    bool havePreviousMenu = false;

    // Attempt/result policy; bridge socket I/O belongs to its worker thread.
    GameplayTelemetryAttempt::Tracker attemptTracker;
    GameplayTelemetryResult::Collector resultCollector;
    GameplayTelemetryBridge bridge;
    GameplayTelemetryHud hud;
};
