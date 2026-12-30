// Standalone harness for the actual transport implementation, excluded from DLL.
#include "../GameplayTelemetryBridge.hpp"
#include "../GameplayTelemetryHud.hpp"
#include "../../Framework/ModContext.hpp"
#include "../../Framework/SettingsStore.hpp"
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    GameplayTelemetryBridge bridge;
    GameplayTelemetryHud hud;
    Framework::ModContext context;
    Framework::SettingValues().SetValue(GameplayTelemetryHud::setting, "on");
    GameplayTelemetryAttempt::State attempt;
    bridge.Start(static_cast<uint16_t>(std::stoi(argv[1])));
    bridge.PublishSnapshot({{"status", "test"}, {"menu", "MainMenu"}});
    uint64_t attempts = 0;
    auto result = [&] {
        bridge.PublishResult({{"attempt_id", ++attempts}, {"completion_candidate", true},
            {"notes_hit", 2}, {"notes_missed", 135}, {"notes_total", 137}});
    };
    result();
    std::cout << "READY" << std::endl;
    std::string command;
    while (std::getline(std::cin, command)) {
        if (command == "stop") break;
        if (command == "result") result();
        if (command == "attempt" || command == "restart") {
            attempt = {command == "attempt" ? 1u : 2u, 0, true, true};
            bridge.PublishSnapshot({{"status", "observing"}, {"attempt", {{"id", attempt.id}, {"open", true}}}});
        }
        if (command.starts_with("hud")) {
            using Screen = GameplayTelemetryAttempt::Screen;
            const auto peer = bridge.ReadHudPeer();
            auto now = std::chrono::steady_clock::now();
            if (command == "hud-expired" && peer && peer->status) {
                now = peer->status->observedAt + std::chrono::seconds(3);
            }
            auto current = attempt;
            auto screen = Screen::Playing;
            if (command == "hud-review") screen = Screen::Review;
            if (command == "hud-rr") {
                current.eligible = false;
                current.invalidReason = "riff_repeater_opened";
                screen = Screen::RiffRepeater;
            }
            hud.Update(context, current, screen, peer.get(), now);
            const auto lines = Framework::Hud().SnapshotVisible();
            for (const auto& line : lines) {
                std::cout << line.order << "=" << line.snapshot.text << "|";
            }
            std::cout << std::endl;
        }
        if (command == "burst") for (int index = 0; index < 300; ++index) result();
        if (command == "pressure") {
            for (int index = 0; index < 600; ++index) {
                bridge.PublishSnapshot({{"blob", std::string(40000, 'x')}, {"index", index}});
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        std::cout << "DONE" << std::endl;
    }
    bridge.Stop();
}
