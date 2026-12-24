using System.Globalization;
using System.Text.Json;

namespace GRID1VR;

// A VR session as the renderer measured it (src/perf_summary.cpp writes performance-summary.json into
// the session's log folder every 10 seconds of driving in 3D). Limit: at_target, gpu, cpu, mixed,
// unknown or insufficient; DipLimit the same for the seconds below the headset's rate.
internal sealed record VrReport(DateTime When, double Target, double Median, double Low, int Seconds, double? Gpu, string Limit,
    double DipShare, string DipLimit, int Width, int Height, int Scale, string Adapter, string Quality)
{
    public bool Usable => Seconds >= 10 && Target > 0 && Median > 0 && Limit != "insufficient";
    // Enough slow seconds to notice while driving.
    public bool Dips => DipShare >= 0.05;

    // What held the frame rate back, in a few words.
    public string LimitText => Limit switch
    {
        "at_target" when Dips => $"holds the headset's rate, except in {(DipShare * 100).ToString("0", CultureInfo.CurrentCulture)}% of the seconds",
        "at_target" => "holds the headset's rate",
        "gpu" => "limited by the graphics card",
        "cpu" => "limited by the processor",
        _ => "below the headset's rate",
    };

    public string SizeText => Width > 0 ? $"{Width} × {Height} per eye" : "";

    public static VrReport? Read(string folder)
    {
        try
        {
            var file = new FileInfo(Path.Combine(folder, "performance-summary.json"));
            return file.Exists && file.Length <= 65536 ? Parse(File.ReadAllText(file.FullName), file.LastWriteTime) : null;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return null; }
    }

    public static VrReport? Parse(string json, DateTime when)
    {
        static JsonElement Child(JsonElement e, string name) => e.ValueKind == JsonValueKind.Object && e.TryGetProperty(name, out var child) ? child : default;
        static double? Number(JsonElement e) => e.ValueKind == JsonValueKind.Number && e.TryGetDouble(out var value) && double.IsFinite(value) ? value : null;
        static int Whole(JsonElement e) => (int)Math.Clamp(Number(e) ?? 0, 0, int.MaxValue);
        static string Text(JsonElement e) => e.ValueKind == JsonValueKind.String ? e.GetString() ?? "" : "";
        try
        {
            using var document = JsonDocument.Parse(json);
            var root = document.RootElement;
            if (Number(Child(root, "schema")) != 1) return null;
            JsonElement fps = Child(root, "fps"), dips = Child(root, "dips"), headset = Child(root, "headset");
            return new VrReport(when, Number(Child(root, "targetFps")) ?? 0, Number(Child(fps, "p50")) ?? 0, Number(Child(fps, "p5")) ?? 0, Whole(Child(fps, "windows")),
                Number(Child(Child(root, "gpuPercent"), "p50")), Text(Child(root, "limit")), Number(Child(dips, "share")) ?? 0, Text(Child(dips, "limit")),
                Whole(Child(headset, "width")), Whole(Child(headset, "height")), Whole(Child(headset, "scale")),
                Text(Child(Child(root, "adapter"), "name")).Trim(), Text(Child(root, "quality")));
        }
        catch (JsonException) { return null; }
    }
}

// "Recommend for this PC": a VR resolution and quality from the last VR session's measured frame rate.
// Only when that session ran the settings the launcher holds now. It is a starting point the player
// asks for and can undo, never a silent change.
internal sealed record Recommendation(bool Changes, string Quality, int EyePercent, string Reason)
{
    public static Recommendation For(VrReport? last, LauncherSettings now)
    {
        const string drive = "Launch VR, drive for at least 10 seconds, then ask again.";
        var quality = GraphicsQuality.Find(now.VrQuality)?.Id ?? "";
        var eye = Math.Clamp(now.EyePercent, 50, 150);
        Recommendation Keep(string reason) => new(false, quality, eye, reason);
        Recommendation Eye(int percent, string reason) => new(percent != eye, quality, percent, reason);
        Recommendation Lighter(string reason)
        {
            // GRID's own settings count as Medium, its default.
            var next = GraphicsQuality.Presets[Math.Min(GraphicsQuality.Rank(quality.Length > 0 ? quality : "vrmedium") + 1, GraphicsQuality.Presets.Count - 1)];
            return new(next.Id != quality, next.Id, eye, $"{reason} A lower resolution would not help, so the quality goes down to {next.Label}. Fewer opponents help too.");
        }
        static int Five(double value) => (int)Math.Round(value / 5, MidpointRounding.AwayFromZero) * 5;

        if (last is null) return Keep("No VR session has been measured yet. " + drive);
        if (!last.Usable) return Keep("The last VR session was too short to measure. " + drive);
        if (last.Quality != GraphicsQuality.Key(now)) return Keep("The last VR session used other settings, so its frame rate says nothing about these. " + drive);
        var c = CultureInfo.CurrentCulture;
        string rate = $"{last.Median.ToString("0", c)} of {last.Target.ToString("0", c)} FPS", target = last.Target.ToString("0", c) + " FPS";
        switch (last.Limit)
        {
            case "at_target" when last.Dips && last.DipLimit == "gpu":
                var lower = Math.Clamp(Math.Min(Five(eye * Math.Sqrt(last.Low / last.Target)), eye - 5), 50, 150);
                return Eye(lower, $"The last session mostly held {target}, with drops to {last.Low.ToString("0", c)} where the graphics card was the limit. The resolution goes down to {lower}%.");
            case "at_target" when last.Dips && last.DipLimit == "cpu":
                return Lighter($"The last session mostly held {target}, with drops where the processor was the limit.");
            case "at_target" when !last.Dips && last.Gpu is < 70 && eye < 150:
                var higher = Math.Min(150, eye + 10);
                return Eye(higher, $"The last session held {target} with the graphics card at {last.Gpu.Value.ToString("0", c)}%. The resolution goes up to {higher}% for a sharper picture.");
            case "at_target":
                return Keep($"The last session held {target} with these settings. Keep them.");
            case "gpu":
                var fits = Five(eye * Math.Sqrt(last.Median / last.Target) * 0.95);
                var lighter = Lighter("");
                if (fits >= 70 || !lighter.Changes)
                {
                    var smaller = Math.Max(Math.Min(fits, eye - 5), 50);
                    return smaller == eye ? Keep($"The last session ran at {rate} with the graphics card as the limit, with the lightest quality and the lowest resolution there are. Fewer opponents help.")
                        : Eye(smaller, $"The last session ran at {rate} with the graphics card as the limit. The resolution goes down to {smaller}%.");
                }
                var together = Math.Min(80, eye);
                var label = GraphicsQuality.Find(lighter.Quality)!.Label;
                return new(true, lighter.Quality, together, $"The last session ran at {rate} with the graphics card as the limit, even at {eye}%. " +
                    (together < eye ? $"{label} quality and {together}% are lighter." : $"The quality goes down to {label}."));
            case "cpu":
                return Lighter($"The last session ran at {rate} with the processor as the limit.");
            default:
                var less = Math.Clamp(Five(eye * 0.9), 50, 150);
                return Eye(less, $"The last session ran at {rate} without one clear limit. The resolution goes down to {less}%.");
        }
    }
}
