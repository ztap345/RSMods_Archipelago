#include "../GameplayTelemetryConfig.hpp"
#include "../GameplayTelemetryEvents.hpp"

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
            std::filesystem::remove(path / "telemetry-test.cfg");
            std::filesystem::remove(path);
        }
    } cleanup{directory};
    const auto path = directory / "telemetry-test.cfg";
    const auto name = path.string();
    auto config = GameplayTelemetryConfig::Read(name.c_str());
    Check(!config.enabled && !config.verbose && !config.fileLoaded, "Missing INI defaults off in Debug and Release");
    Check(config.port == 53513 && !config.invalidPort, "Missing INI uses default port");
    auto write = [&](const char* contents) { std::ofstream(path) << contents; };
    write("[Other]\nEnabled=0\n");
    Check(!GameplayTelemetryConfig::Read(name.c_str()).enabled, "Missing key stays disabled");
    write("[Archipelago]\nEnableTelemetry=0\n");
    config = GameplayTelemetryConfig::Read(name.c_str());
    Check(!config.enabled && !config.invalidValue && config.fileLoaded, "Explicit disabled");
    write("[Archipelago]\nEnableTelemetry = 1\n");
    Check(!config.enabled, "Previously read startup value does not change with an INI edit");
    config = GameplayTelemetryConfig::Read(name.c_str());
    Check(config.enabled && !config.invalidValue, "Explicit enabled");
    Check(GameplayTelemetryConfig::Read(name.c_str()).enabled, "Explicit opt-in works in Debug and Release");
    Check(GameplayTelemetryEvents::SupportsImage(0x00B13D7C, 0x00400000), "Validated image remains supported");
    Check(!GameplayTelemetryEvents::SupportsImage(0, 0x00400000), "Unknown checksum rejected");
    Check(!GameplayTelemetryEvents::SupportsImage(0x00B13D7C, 0x00500000), "Relocated image rejected");
    Check(!GameplayTelemetryEvents::SupportsImage(0x00B13D7C, 0), "Missing image rejected");
    write("[Archipelago]\nEnableTelemetry=1\nVerboseTelemetry=1\n");
    const auto verbose = GameplayTelemetryConfig::Read(name.c_str());
    Check(verbose.enabled && verbose.verbose && !verbose.invalidVerbose, "Verbose opt-in is independent of build configuration");
    for (const char* invalid : {"true", "2", "-1", ""}) {
        write((std::string("[Archipelago]\nEnableTelemetry=1\nVerboseTelemetry=") + invalid + "\n").c_str());
        const auto quiet = GameplayTelemetryConfig::Read(name.c_str());
        Check(quiet.enabled && !quiet.verbose && quiet.invalidVerbose, "Invalid verbose mode stays quiet without disabling telemetry");
    }
    Check(verbose.verbose, "Previously read verbosity remains latched");
    write("[Archipelago]\nVerboseTelemetry=1\n");
    const auto disabledVerbose = GameplayTelemetryConfig::Read(name.c_str());
    Check(!disabledVerbose.enabled && disabledVerbose.verbose, "Verbose logging never enables telemetry by itself");
    for (const char* port : {"1", "53514", "65535"}) {
        write((std::string("[Archipelago]\nEnableTelemetry=1\nTelemetryPort = ") + port + "\n").c_str());
        const auto current = GameplayTelemetryConfig::Read(name.c_str());
        Check(current.enabled && !current.invalidPort && current.port == std::stoi(port), "Configured port boundary");
    }
    Check(config.port == 53513, "Previously read port remains unchanged");
    for (const char* invalid : {"0", "65536", "-1", "+1", "1.5", "53514junk", "999999999999999", ""}) {
        write((std::string("[Archipelago]\nEnableTelemetry=1\nTelemetryPort=") + invalid + "\n").c_str());
        const auto current = GameplayTelemetryConfig::Read(name.c_str());
        Check(current.enabled && current.invalidPort && current.port == 53513, "Invalid INI port falls back without disabling telemetry");
        bool badOverride = false;
        Check(GameplayTelemetryConfig::ParsePort(invalid, 53514, badOverride) == 53514 && badOverride,
            "Invalid diagnostic override retains configured port");
    }
    bool badOverride = true;
    Check(GameplayTelemetryConfig::ParsePort("53515", 53514, badOverride) == 53515 && !badOverride,
        "Valid diagnostic override takes priority");
    write("[Other]\nTelemetryPort=1\n[Archipelago]\nEnableTelemetry=0\nTelemetryPort=53514\n");
    const auto disabled = GameplayTelemetryConfig::Read(name.c_str());
    Check(!disabled.enabled && disabled.port == 53514, "Disabled retains configured port in correct section");
    for (const char* invalid : {"true", "2", "-1", "garbage", ""}) {
        write((std::string("[Archipelago]\nEnableTelemetry=") + invalid + "\n").c_str());
        config = GameplayTelemetryConfig::Read(name.c_str());
        Check(!config.enabled && config.invalidValue, "Invalid setting fails closed");
    }
    std::cout << "GameplayTelemetryConfigTests passed\n";
}
