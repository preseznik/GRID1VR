using System.Globalization;
using System.Runtime.InteropServices;

namespace GRID1VR;

// Monitor video (Launch, not VR): each setting is the game's own unless chosen. The chosen ones are
// written into GRID's settings just before a monitor launch, so they stay as if chosen in the game's
// options (a VR session changes the file for itself and puts it back, these included).
internal sealed record MonitorVideoChoice(string Resolution, int Refresh, string Display, string Vsync, int Msaa, string Quality)
{
    public static MonitorVideoChoice From(LauncherSettings s) => new(s.MonitorResolution, s.MonitorRefresh, s.MonitorDisplay, s.MonitorVsync, s.MonitorMsaa, s.MonitorQuality);
}

internal static class MonitorVideo
{
    // GRID's own graphics presets.
    public static readonly (string Id, string Label)[] Qualities = [("", "The game's setting"), ("low", "Low"), ("medium", "Medium"), ("high", "High"), ("ultra", "Ultra")];

    public static (int Width, int Height)? ParseResolution(string id)
    {
        var parts = id.Split('x');
        return parts.Length == 2 && int.TryParse(parts[0], NumberStyles.None, CultureInfo.InvariantCulture, out var w) &&
               int.TryParse(parts[1], NumberStyles.None, CultureInfo.InvariantCulture, out var h) && w is >= 640 and <= 16384 && h is >= 480 and <= 16384
            ? (w, h) : null;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct DevMode
    {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string DeviceName;
        public ushort SpecVersion, DriverVersion, Size, DriverExtra;
        public uint Fields;
        public int PositionX, PositionY;
        public uint DisplayOrientation, DisplayFixedOutput;
        public short Color, Duplex, YResolution, TTOption, Collate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string FormName;
        public ushort LogPixels;
        public uint BitsPerPel, PelsWidth, PelsHeight, DisplayFlags, DisplayFrequency;
        public uint IcmMethod, IcmIntent, MediaType, DitherType, Reserved1, Reserved2, PanningWidth, PanningHeight;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern bool EnumDisplaySettingsW(string? device, int mode, ref DevMode devMode);

    // The main monitor's modes (32-bit colour, at least 800 by 600) from the largest, each with its
    // refresh rates from the highest.
    public static List<(string Size, List<int> Rates)> Modes()
    {
        var found = new Dictionary<(uint Width, uint Height), SortedSet<int>>();
        var mode = new DevMode { Size = (ushort)Marshal.SizeOf<DevMode>() };
        for (var i = 0; i < 2000 && EnumDisplaySettingsW(null, i, ref mode); ++i)
        {
            if (mode.BitsPerPel != 32 || mode.PelsWidth < 800 || mode.PelsHeight < 600 || mode.DisplayFrequency < 24) continue;
            var size = (mode.PelsWidth, mode.PelsHeight);
            if (!found.TryGetValue(size, out var rates)) found[size] = rates = [];
            rates.Add((int)mode.DisplayFrequency);
        }
        return found.OrderByDescending(m => m.Key.Width * m.Key.Height).ThenByDescending(m => m.Key.Width)
                    .Select(m => (string.Create(CultureInfo.InvariantCulture, $"{m.Key.Width}x{m.Key.Height}"), m.Value.Reverse().ToList())).ToList();
    }

    // GRID's aspect for a size (its options: 4:3, 5:4, 5:3, 16:9, 16:10; "normal" otherwise).
    public static string Aspect(int width, int height)
    {
        var ratio = (double)width / height;
        foreach (var (name, value) in new[] { ("16:9", 16.0 / 9), ("16:10", 16.0 / 10), ("5:3", 5.0 / 3), ("4:3", 4.0 / 3), ("5:4", 5.0 / 4) })
            if (Math.Abs(ratio - value) < 0.02) return name;
        return "normal";
    }

    // GRID asks whether to keep a size that is not the one it ran with last, and starts itself again when
    // nobody answers: this one counts as kept.
    public static void Confirm(Dictionary<string, string> values, int width, int height)
    {
        values["resolution@oldWidth"] = width.ToString(CultureInfo.InvariantCulture);
        values["resolution@oldHeight"] = height.ToString(CultureInfo.InvariantCulture);
    }

    // The refresh rate to write for a full-screen size: GRID drops a size the monitor does not have at
    // exactly that rate. The rate itself when it does or the size is not known, else the next lower one, else the lowest.
    public static int Rate(List<(string Size, List<int> Rates)> modes, int width, int height, int wanted)
    {
        var size = string.Create(CultureInfo.InvariantCulture, $"{width}x{height}");
        if (modes.FirstOrDefault(mode => mode.Size == size).Rates is not { Count: > 0 } rates || rates.Contains(wanted)) return wanted;
        return rates.Where(rate => rate < wanted).DefaultIfEmpty(rates.Min()).Max();
    }

    // What the choice writes ("element@attribute" and its value), and lines for the log. settings: GRID's
    // own, for what is not chosen; modes: what the monitor can show.
    public static Dictionary<string, string> Values(string game, MonitorVideoChoice choice, List<string> notes, HardwareSettings settings, List<(string Size, List<int> Rates)> modes)
    {
        var values = new Dictionary<string, string>();
        void Take(Dictionary<string, string> more) { foreach (var (key, value) in more) values[key] = value; }
        if (choice.Quality.Length > 0 && Qualities.FirstOrDefault(q => q.Id == choice.Quality) is { Id: not null } quality)
        {
            Take(GraphicsQuality.Values(GraphicsQuality.Read(game), new(quality.Id, quality.Label, quality.Id, "", new Dictionary<string, string>())));
            values["graphics_detail@level"] = quality.Id;
            notes.Add($"Graphics quality {quality.Label}.");
        }
        if (ParseResolution(choice.Resolution) is { } size)
        {
            values["resolution@width"] = size.Width.ToString(CultureInfo.InvariantCulture);
            values["resolution@height"] = size.Height.ToString(CultureInfo.InvariantCulture);
            values["resolution@aspect"] = Aspect(size.Width, size.Height);
            Confirm(values, size.Width, size.Height);
            notes.Add($"Resolution {size.Width}x{size.Height}.");
        }
        else size = settings.Resolution ?? default;
        if (choice.Display is "fullscreen" or "window")
        {
            values["resolution@fullscreen"] = choice.Display == "fullscreen" ? "true" : "false";
            notes.Add(choice.Display == "fullscreen" ? "Fullscreen." : "In a window.");
        }
        var own = int.TryParse(settings["refreshRate@rate"], NumberStyles.None, CultureInfo.InvariantCulture, out var current) ? current : 60;
        var wanted = choice.Refresh is >= 24 and <= 1000 ? choice.Refresh : own;
        var window = (values.GetValueOrDefault("resolution@fullscreen") ?? settings["resolution@fullscreen"]) == "false";
        var rate = window ? wanted : Rate(modes, size.Width, size.Height, wanted);
        if (rate != own)
        {
            values["refreshRate@rate"] = rate.ToString(CultureInfo.InvariantCulture);
            notes.Add(rate == wanted ? $"Refresh rate {rate} Hz." : $"Refresh rate {rate} Hz: the monitor has no {wanted} Hz at {size.Width}x{size.Height}.");
        }
        if (choice.Vsync is "on" or "off")
        {
            values["resolution@vsync"] = choice.Vsync == "on" ? "1" : "0";
            notes.Add($"Vsync {choice.Vsync}.");
        }
        if (choice.Msaa >= 0)
        {
            Take(GraphicsQuality.Msaa(choice.Msaa));
            notes.Add(choice.Msaa > 1 ? $"Antialiasing {choice.Msaa}x." : "Antialiasing off.");
        }
        return values;
    }
}
