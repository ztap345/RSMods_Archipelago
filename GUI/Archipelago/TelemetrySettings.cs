using System;
using System.Globalization;
using System.IO;

namespace RSMods.Archipelago
{
    // These startup settings use numeric values, unlike the older on/off mod toggles.
    public sealed class TelemetrySettings
    {
        public const string EnabledIdentifier = "EnableTelemetry = ";
        public const string PortIdentifier = "TelemetryPort = ";
        public const int DefaultPort = 53513;
        public bool Enabled { get; private set; } = true; // Preserve the native Debug default.
        public int Port { get; private set; } = DefaultPort;
        public bool InvalidEnabled { get; private set; }
        public bool InvalidPort { get; private set; }

        public static TelemetrySettings Read(string path)
        {
            var settings = new TelemetrySettings();
            if (!File.Exists(path)) return settings;
            bool inSection = false;
            foreach (string raw in File.ReadLines(path))
            {
                string line = raw.Trim();
                if (line.Length == 0 || line.StartsWith(";") || line.StartsWith("#")) continue;
                if (line.StartsWith("["))
                {
                    inSection = line.Equals("[Archipelago]", StringComparison.OrdinalIgnoreCase);
                    continue;
                }
                int separator = line.IndexOf('=');
                if (!inSection || separator < 0) continue;
                string key = line.Substring(0, separator).Trim();
                string value = line.Substring(separator + 1).Trim();
                if (key.Equals("EnableTelemetry", StringComparison.OrdinalIgnoreCase))
                {
                    settings.InvalidEnabled = value != "0" && value != "1";
                    settings.Enabled = value == "1";
                }
                else if (key.Equals("TelemetryPort", StringComparison.OrdinalIgnoreCase))
                {
                    settings.InvalidPort = !int.TryParse(value, NumberStyles.None, CultureInfo.InvariantCulture, out int port)
                        || port < 1 || port > ushort.MaxValue;
                    settings.Port = settings.InvalidPort ? DefaultPort : port;
                }
            }
            return settings;
        }
    }
}
