// Standalone harness for the actual transport implementation, excluded from DLL.
#include "../GameplayTelemetryBridge.hpp"
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    GameplayTelemetryBridge bridge;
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
