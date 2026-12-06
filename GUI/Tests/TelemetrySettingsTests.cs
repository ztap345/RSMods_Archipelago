using System;
using System.Collections.Generic;
using System.IO;
using RSMods.Archipelago;
using RSMods.Data;

// Standalone tests against the built launcher; never construct MainForm or touch a real install.
internal static class TelemetrySettingsTests
{
    private static void Check(bool value, string reason)
    {
        if (!value) throw new Exception(reason);
    }

    [STAThread]
    private static int Main()
    {
        string folder = Path.Combine(Path.GetTempPath(), "rsmods-launcher-test-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(folder);
        try
        {
            string path = Path.Combine(folder, "RSMods.ini");
            var settings = TelemetrySettings.Read(path);
            Check(!settings.Enabled && !settings.Verbose && settings.Port == 53513, "Missing settings default off in both native builds");
            Check(!File.Exists(path), "Reading defaults must not create settings");
            foreach (string invalid in new[] { "0", "65536", "-1", "+1", "1.5", "53514junk", "999999999999999", "" })
            {
                File.WriteAllText(path, "[Archipelago]\nEnableTelemetry=true\nTelemetryPort=" + invalid + "\n");
                settings = TelemetrySettings.Read(path);
                Check(!settings.Enabled && settings.InvalidEnabled && settings.InvalidPort && settings.Port == 53513,
                    "Invalid settings must match native fallback: " + invalid);
            }
            foreach (int port in new[] { 1, 53514, 65535 })
            {
                File.WriteAllText(path, "[Other]\nEnableTelemetry=0\nTelemetryPort=2\n[Archipelago]\nEnableTelemetry = 1\nTelemetryPort = " + port + "\n");
                settings = TelemetrySettings.Read(path);
                Check(settings.Enabled && settings.Port == port && !settings.InvalidPort && !settings.InvalidEnabled,
                    "Section-aware parsing / valid boundary");
            }
            File.WriteAllText(path, "[Archipelago]\nVerboseTelemetry=bad\n");
            settings = TelemetrySettings.Read(path);
            Check(!settings.Verbose && settings.InvalidVerbose && !settings.Enabled, "Invalid verbosity fails quiet without enabling telemetry");

            // Exercise the actual full-settings dictionary/writer, including unrelated-setting preservation.
            File.WriteAllText(Path.Combine(folder, "cache.psarc"), "fake archive, never opened");
            Constants.RSFolder = folder;
            File.WriteAllText(path, "[Archipelago]\nEnableTelemetry=0\nTelemetryPort=53514\nVerboseTelemetry=1\n[ModToggles]\nShowSongTimer = on\n");
            Type writer = typeof(TelemetrySettings).Assembly.GetType("RSMods.WriteSettings", true);
            Action reload = () => writer.GetMethod("LoadSettingsFromINI").Invoke(null, null);
            reload();
            var dictionary = (Dictionary<string, Dictionary<string, string>>)writer.GetField("saveSettingsOrDefaults").GetValue(null);
            Check(dictionary["[Archipelago]"][TelemetrySettings.EnabledIdentifier] == "0", "Existing disabled value retained");
            Check(dictionary["[Archipelago]"][TelemetrySettings.PortIdentifier] == "53514", "Existing custom port retained");
            Action<string, string> save = (key, value) =>
            {
                dictionary["[Archipelago]"][key] = value;
                writer.GetMethod("WriteINI").Invoke(null, new object[] { dictionary });
            };
            save(TelemetrySettings.EnabledIdentifier, "1");
            settings = TelemetrySettings.Read(path);
            Check(settings.Enabled && settings.Port == 53514, "Enabling preserves selected port");
            save(TelemetrySettings.PortIdentifier, "53515");
            settings = TelemetrySettings.Read(path);
            Check(settings.Enabled && settings.Port == 53515, "Actual GUI writer round trip");
            reload();
            dictionary = (Dictionary<string, Dictionary<string, string>>)writer.GetField("saveSettingsOrDefaults").GetValue(null);
            writer.GetMethod("WriteINI").Invoke(null, new object[] { dictionary });
            settings = TelemetrySettings.Read(path);
            Check(settings.Enabled && settings.Port == 53515, "Unrelated save / reload preserves telemetry settings");
            Check(settings.Verbose && !settings.InvalidVerbose, "Normal GUI saves preserve the hidden verbose setting");
            Check(File.ReadAllText(path).Contains("ShowSongTimer = on"), "Telemetry save preserves known unrelated settings");
            Check(File.ReadAllText(Path.Combine(folder, "cache.psarc")) == "fake archive, never opened", "Game assets unchanged");
            Console.WriteLine("TelemetrySettingsTests passed: parsing, boundaries, INI round trip, unrelated-save preservation.");
            return 0;
        }
        catch (Exception error)
        {
            Console.Error.WriteLine(error);
            return 1;
        }
        finally
        {
            // Delete only this test's known files, never recurse through a game directory.
            File.Delete(Path.Combine(folder, "RSMods.ini"));
            File.Delete(Path.Combine(folder, "cache.psarc"));
            Directory.Delete(folder);
        }
    }
}
