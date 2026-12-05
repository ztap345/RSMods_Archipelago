#pragma once

#include "../Lib/Json/json.hpp"
#include <cstdint>
#include <memory>

// Main-thread publisher; the implementation owns all socket I/O on one worker.
// No incoming gameplay commands. Only protocol negotiation and result ACKs.
class GameplayTelemetryBridge {
public:
    static constexpr uint16_t defaultPort = 53513;
    static constexpr size_t resultCapacity = 256;
    GameplayTelemetryBridge();
    ~GameplayTelemetryBridge();
    GameplayTelemetryBridge(const GameplayTelemetryBridge&) = delete;
    GameplayTelemetryBridge& operator=(const GameplayTelemetryBridge&) = delete;

    void Start(uint16_t port = defaultPort);
    void Stop();
    void PublishSnapshot(nlohmann::json data);
    void PublishResult(nlohmann::json data);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
