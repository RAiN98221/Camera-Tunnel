using System;
using System.Collections.Generic;
using System.Globalization;

namespace CameraTunnel.Panel;

/// <summary>What the host program reported, read out of one pipe reply.</summary>
internal sealed class HostStatus
{
    public string State { get; private init; } = "idle";   // idle, live, paused or problem
    /// <summary>With "live": the stream has just ended and the camera is closed again.</summary>
    public bool Recent { get; private init; }
    public bool Paused { get; private init; }
    public string Camera { get; private init; } = "";
    public int Width { get; private init; }
    public int Height { get; private init; }
    public int CameraWidth { get; private init; }
    public int CameraHeight { get; private init; }
    public int Fps { get; private init; }                    // rounded; 0 while not yet known
    public int LiveSeconds { get; private init; }
    public bool Notifications { get; private init; }
    public bool Autostart { get; private init; }
    public IReadOnlyList<string>? Cameras { get; private init; }  // null unless the reply listed them
    public string? Error { get; private init; }

    public static HostStatus Parse(IReadOnlyDictionary<string, string> reply)
    {
        List<string>? cameras = null;
        if (reply.ContainsKey("cameras"))
        {
            cameras = new List<string>();
            int count = Math.Clamp(Number(reply, "cameras"), 0, 64);
            for (int i = 0; i < count; i++)
            {
                if (reply.TryGetValue("camera." + i.ToString(CultureInfo.InvariantCulture), out string? name) &&
                    name.Length > 0)
                {
                    cameras.Add(name);
                }
            }
        }

        double fps = reply.TryGetValue("fps", out string? fpsText) &&
                     double.TryParse(fpsText, NumberStyles.Float, CultureInfo.InvariantCulture, out double parsed)
            ? parsed : 0;

        return new HostStatus
        {
            State = reply.GetValueOrDefault("state", "idle"),
            Recent = reply.GetValueOrDefault("recent") == "1",
            Paused = reply.GetValueOrDefault("paused") == "1",
            Camera = reply.GetValueOrDefault("camera", ""),
            Width = Number(reply, "width"),
            Height = Number(reply, "height"),
            CameraWidth = Number(reply, "camera_width"),
            CameraHeight = Number(reply, "camera_height"),
            Fps = (int)Math.Round(Math.Clamp(fps, 0, 1000), MidpointRounding.AwayFromZero),
            LiveSeconds = Number(reply, "live_seconds"),
            Notifications = reply.GetValueOrDefault("notify") == "1",
            Autostart = reply.GetValueOrDefault("autostart") == "1",
            Cameras = cameras,
            Error = reply.GetValueOrDefault("error"),
        };
    }

    private static int Number(IReadOnlyDictionary<string, string> reply, string key) =>
        reply.TryGetValue(key, out string? text) &&
        int.TryParse(text, NumberStyles.None, CultureInfo.InvariantCulture, out int value) ? value : 0;
}
