#pragma once

#include "../Lib/Ini/SimpleIni.h"
#include <string_view>

// Read once before installing process-lifetime observers. Changes require restart.
namespace GameplayTelemetryConfig {
    struct Startup {
        bool enabled;
        bool invalidValue;
        bool fileLoaded;
    };

    inline Startup Read(const char* path, bool supportedBuild) {
        CSimpleIniA ini;
        ini.SetUnicode();
        const bool loaded = ini.LoadFile(path) >= 0;
        const char* value = ini.GetValue("Archipelago", "EnableTelemetry", nullptr);
        // Preserve the existing Debug default. Release never installs these hooks.
        if (!value) return {supportedBuild, false, loaded};
        const std::string_view text(value);
        const bool valid = text == "0" || text == "1";
        return {supportedBuild && text == "1", !valid, loaded};
    }
}
