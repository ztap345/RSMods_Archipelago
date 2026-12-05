#include "../GameplayTelemetryConfig.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

void Check(bool value, const char* reason) {
    if (!value) throw std::runtime_error(reason);
}

int main() {
    const auto directory = std::filesystem::temp_directory_path() /
        ("rsmods-telemetry-config-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directory(directory);
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::filesystem::remove(path / "RSMods.ini");
            std::filesystem::remove(path);
        }
    } cleanup{directory};
    const auto path = directory / "RSMods.ini";
    const auto name = path.string();
    auto config = GameplayTelemetryConfig::Read(name.c_str(), true);
    Check(config.enabled && !config.fileLoaded, "Missing INI preserves Debug default");
    Check(config.port == 53513 && !config.invalidPort, "Missing INI uses default port");
    auto write = [&](const char* contents) { std::ofstream(path) << contents; };
    write("[Other]\nEnabled=0\n");
    Check(GameplayTelemetryConfig::Read(name.c_str(), true).enabled, "Missing key preserves default");
    write("[Archipelago]\nEnableTelemetry=0\n");
    config = GameplayTelemetryConfig::Read(name.c_str(), true);
    Check(!config.enabled && !config.invalidValue && config.fileLoaded, "Explicit disabled");
    write("[Archipelago]\nEnableTelemetry = 1\n");
    Check(!config.enabled, "Previously read startup value does not change with an INI edit");
    config = GameplayTelemetryConfig::Read(name.c_str(), true);
    Check(config.enabled && !config.invalidValue, "Explicit enabled");
    Check(!GameplayTelemetryConfig::Read(name.c_str(), false).enabled, "Release cannot enable hooks");
    for (const char* port : {"1", "53514", "65535"}) {
        write((std::string("[Archipelago]\nEnableTelemetry=1\nTelemetryPort = ") + port + "\n").c_str());
        const auto current = GameplayTelemetryConfig::Read(name.c_str(), true);
        Check(current.enabled && !current.invalidPort && current.port == std::stoi(port), "Configured port boundary");
    }
    Check(config.port == 53513, "Previously read port remains unchanged");
    for (const char* invalid : {"0", "65536", "-1", "+1", "1.5", "53514junk", "999999999999999", ""}) {
        write((std::string("[Archipelago]\nEnableTelemetry=1\nTelemetryPort=") + invalid + "\n").c_str());
        const auto current = GameplayTelemetryConfig::Read(name.c_str(), true);
        Check(current.enabled && current.invalidPort && current.port == 53513, "Invalid INI port falls back without disabling telemetry");
        bool badOverride = false;
        Check(GameplayTelemetryConfig::ParsePort(invalid, 53514, badOverride) == 53514 && badOverride,
            "Invalid diagnostic override retains configured port");
    }
    bool badOverride = true;
    Check(GameplayTelemetryConfig::ParsePort("53515", 53514, badOverride) == 53515 && !badOverride,
        "Valid diagnostic override takes priority");
    write("[Other]\nTelemetryPort=1\n[Archipelago]\nEnableTelemetry=0\nTelemetryPort=53514\n");
    const auto disabled = GameplayTelemetryConfig::Read(name.c_str(), true);
    Check(!disabled.enabled && disabled.port == 53514, "Disabled retains configured port in correct section");
    for (const char* invalid : {"true", "2", "-1", "garbage", ""}) {
        write((std::string("[Archipelago]\nEnableTelemetry=") + invalid + "\n").c_str());
        config = GameplayTelemetryConfig::Read(name.c_str(), true);
        Check(!config.enabled && config.invalidValue, "Invalid setting fails closed");
    }
    std::cout << "GameplayTelemetryConfigTests passed\n";
}
