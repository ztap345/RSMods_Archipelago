#pragma once

#include "../Lib/Json/json.hpp"
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

// Main-thread publisher; the implementation owns all socket I/O on one worker.
// Incoming messages are negotiation, result ACKs, and negotiated display status.
class GameplayTelemetryBridge {
public:
    static constexpr uint16_t defaultPort = 53513;
    static constexpr size_t resultCapacity = 256;
    static constexpr auto statusLifetime = std::chrono::seconds(3);

    enum class StatusState { Pending, Valid, Invalid, Inactive, Unavailable };
    enum class StatusReason {
        None, Identifying, ClientNotReady, UnobservedStart, SongLocked, PathLocked,
        Unassigned, NoObjectives, RiffRepeater, TelemetryFault, SamplingGap, ArrangementChanged,
        CatalogUnavailable, Rerolled, RoomChanged, JournalGap, DeathLink, ClientDisconnected,
        StatusExpired
    };

    struct AttemptStatus {
        uint64_t attemptId;
        std::chrono::steady_clock::time_point observedAt;
        StatusState state;
        StatusReason reason;
        bool apConnected;
    };

    struct HudPeer {
        bool connected;
        std::optional<AttemptStatus> status;
    };

    GameplayTelemetryBridge();
    ~GameplayTelemetryBridge();
    GameplayTelemetryBridge(const GameplayTelemetryBridge&) = delete;
    GameplayTelemetryBridge& operator=(const GameplayTelemetryBridge&) = delete;

    void Start(uint16_t port = defaultPort);
    void Stop();
    void PublishSnapshot(nlohmann::json data);
    void PublishResult(nlohmann::json data);
    // A null peer means HUD support has not been negotiated for this connection.
    [[nodiscard]] std::shared_ptr<const HudPeer> ReadHudPeer() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
