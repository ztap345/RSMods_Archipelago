#pragma once

#include "../Lib/Ini/SimpleIni.h"
#include <string_view>
#include <charconv>
#include <cstdint>

// Read once before installing process-lifetime observers. Changes require restart.
namespace GameplayTelemetryConfig {
    inline constexpr uint16_t defaultPort = 53513;

    inline uint16_t ParsePort(std::string_view text, uint16_t fallback, bool& invalid) {
        unsigned value = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        invalid = parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value == 0 || value > UINT16_MAX;
        return invalid ? fallback : static_cast<uint16_t>(value);
    }

    struct Startup {
        bool enabled;
        bool invalidValue;
        bool fileLoaded;
        uint16_t port;
        bool invalidPort;
    };

    inline Startup Read(const char* path, bool supportedBuild) {
        CSimpleIniA ini;
        ini.SetUnicode();
        const bool loaded = ini.LoadFile(path) >= 0;
        const char* value = ini.GetValue("Archipelago", "EnableTelemetry", nullptr);
        // Preserve the existing Debug default. Release never installs these hooks.
        const std::string_view text(value ? value : "1");
        const bool valid = text == "0" || text == "1";
        bool invalidPort = false;
        const char* portValue = ini.GetValue("Archipelago", "TelemetryPort", nullptr);
        const auto port = portValue ? ParsePort(portValue, defaultPort, invalidPort) : defaultPort;
        return {supportedBuild && text == "1", !valid, loaded, port, invalidPort};
    }
}
