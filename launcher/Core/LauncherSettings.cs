using System.Globalization;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace GRID1VR;

// A setting of this PC or of the launcher itself: settings profiles and Restore defaults leave it alone.
[AttributeUsage(AttributeTargets.Property)]
internal sealed class ThisPcAttribute : Attribute;

// Everything the player chose, in settings.json. The renderer gets it as GRID1VR_* values
// (src/common.h lists them).
internal sealed class LauncherSettings
{
    [ThisPc] public string? GameFolder { get; set; }
    [ThisPc] public string Runtime { get; set; } = OpenXrRuntimes.Default;
    [ThisPc] public string? OtherRuntimeManifest { get; set; }
    [ThisPc] public List<string> DisabledLayers { get; set; } = []; // implicit OpenXR API layers kept out of GRID, by name

    // VR picture. Msaa: -1 GRID's own setting, 0 off, 2, 4, 8. VrQuality: a GraphicsQuality preset, "" GRID's own settings.
    public int EyePercent { get; set; } = 100;
    public int FovPercent { get; set; } = 100;     // of the headset's field of view, 70..100
    public int Msaa { get; set; } = -1;
    public string VrQuality { get; set; } = "";
    public bool SharpVr { get; set; } = true;      // without the game's depth of field and motion blur
    public bool NoBloomVr { get; set; }
    public bool DetailAllAround { get; set; } = true; // trackside detail follows the head
    public int NearCm { get; set; } = 5;           // the cockpit's near plane, 2..9; 10: GRID's own

    // The race in 3D.
    public bool CockpitStart { get; set; } = true;
    public bool SteadyCockpit { get; set; } = true;
    public bool StereoOutside { get; set; }        // 3D in chase, bonnet and replay cameras too
    public bool HideDriver { get; set; }
    public bool WheelFollows { get; set; }         // the cockpit's steering wheel turns as far as the player's own
    public int WheelRotation { get; set; } = 900;  // of the player's wheel, lock to lock in degrees
    public bool LevelHorizon { get; set; } = true;
    public int Mirror { get; set; } = 1;           // the game window: 0 right eye, 1 left eye, 2 both

    // The race HUD's panel and the menu screen, in centimetres from the recentred eyes.
    public int HudDistanceCm { get; set; } = 200;
    public int HudWidthCm { get; set; } = 200;
    public int HudHeightCm { get; set; } = -10;
    public bool HudFollow { get; set; }
    public bool HudDial { get; set; } = true;      // the race HUD's parts: rev counter, speed and gear
    public bool HudMap { get; set; } = true;
    public bool HudPosition { get; set; } = true;
    public bool HudLaps { get; set; } = true;
    public int ScreenDistanceCm { get; set; } = 220;
    public int ScreenWidthCm { get; set; } = 280;
    public int ScreenHeightCm { get; set; }
    public int ScreenCurvePercent { get; set; }
    public bool ScreenFollow { get; set; }
    public bool FpsDisplay { get; set; }
    public bool FpsFixed { get; set; } = true;

    // Shortcuts: virtual-key codes, modifiers Ctrl 1, Alt 2, Shift 4; controller or wheel buttons by device name.
    public int RecenterKey { get; set; } = 0x2E;   // Delete
    public int RecenterMods { get; set; } = 1;
    public string? RecenterDevice { get; set; }
    public int RecenterButton { get; set; }
    public int PanelKey { get; set; } = 0x09;      // Tab
    public int PanelPadButton { get; set; } = 0x20; // Xbox controller View (an XINPUT_GAMEPAD_* mask, 0 none)
    public int VrKey { get; set; } = 0x78;         // F9
    public int VrMods { get; set; }
    public string? VrDevice { get; set; }
    public int VrButton { get; set; }
    public int FpsKey { get; set; } = 0x46;        // F
    public int FpsMods { get; set; } = 1;
    public int ShotKey { get; set; } = 0x7B;       // F12
    public int ShotMods { get; set; } = 1;

    // Every session, on the monitor too.
    public bool SkipIntro { get; set; } = true;         // the intro film at start (no game file is changed)
    public bool BackgroundPlay { get; set; } = true;    // GRID runs on behind other windows
    public int FfbWeight { get; set; } = 100;           // a wheel's steering forces and friction, percent of GRID's own, 0..200
    public int FfbEffects { get; set; } = 100;          // a wheel's bumps, surfaces and impacts, 0..200
    public int RumblePercent { get; set; } = 100;       // a controller's rumble, 0..400

    // The game on the monitor (Launch, not VR): "", 0 and -1 keep GRID's own setting.
    public string MonitorResolution { get; set; } = ""; // "1920x1080"
    public int MonitorRefresh { get; set; }
    public string MonitorDisplay { get; set; } = "";    // "fullscreen" or "window"
    public string MonitorVsync { get; set; } = "";      // "on" or "off"
    public int MonitorMsaa { get; set; } = -1;
    public string MonitorQuality { get; set; } = "";

    // The launcher.
    [ThisPc] public bool SimpleView { get; set; }
    [ThisPc] public string Theme { get; set; } = "";    // "dark" or "light"; "" follows Windows
    [ThisPc] public int WindowWidth { get; set; }
    [ThisPc] public int WindowHeight { get; set; }
    [ThisPc] public bool WindowMaximized { get; set; }
    [ThisPc] public string LauncherPage { get; set; } = "";
    [ThisPc] public List<string> CollapsedSections { get; set; } = [];
    [ThisPc] public bool CheckUpdatesAtStartup { get; set; } = true;
    [ThisPc] public bool ExperimentalUpdates { get; set; }
    [ThisPc] public string? LastVersion { get; set; }   // the version that last ran: What's new after an update

    private static string Number(int value) => value.ToString(CultureInfo.InvariantCulture);
    private static string Flag(bool value) => value ? "1" : "0";

    // What the renderer reads in a VR session.
    public Dictionary<string, string> RendererEnvironment()
    {
        var environment = new Dictionary<string, string>
        {
            ["GRID1VR_EYE_PERCENT"] = Number(Math.Clamp(EyePercent, 50, 150)),
            ["GRID1VR_FOV_PERCENT"] = Number(Math.Clamp(FovPercent, 70, 100)),
            ["GRID1VR_NEAR_CM"] = NearCm is >= 2 and <= 9 ? Number(NearCm) : "0",
            ["GRID1VR_NO_POST_BLUR"] = Flag(SharpVr),
            ["GRID1VR_NO_BLOOM"] = Flag(NoBloomVr),
            ["GRID1VR_CULL_HEAD"] = Flag(DetailAllAround),
            ["GRID1VR_COCKPIT_START"] = Flag(CockpitStart),
            ["GRID1VR_STEADY_COCKPIT"] = Flag(SteadyCockpit),
            ["GRID1VR_STEREO_OUTSIDE"] = Flag(StereoOutside),
            ["GRID1VR_HIDE_DRIVER"] = Flag(HideDriver),
            ["GRID1VR_WHEEL_ROTATION"] = WheelFollows ? Number(Math.Clamp(WheelRotation, 90, 2520)) : "0",
            ["GRID1VR_LEVEL_HORIZON"] = Flag(LevelHorizon),
            ["GRID1VR_MIRROR"] = Number(Math.Clamp(Mirror, 0, 2)),
            // distance, width, how far below eye level
            ["GRID1VR_HUD_CM"] = $"{Number(HudDistanceCm)},{Number(HudWidthCm)},{Number(-HudHeightCm)}",
            ["GRID1VR_HUD_FOLLOW"] = Flag(HudFollow),
            ["GRID1VR_HUD_HIDE"] = HiddenHudParts() is { Length: > 0 } hidden ? string.Join(',', hidden) : "none",
            ["GRID1VR_SCREEN_CM"] = $"{Number(ScreenDistanceCm)},{Number(ScreenWidthCm)},{Number(ScreenHeightCm)},{Number(ScreenCurvePercent)}",
            ["GRID1VR_SCREEN_FOLLOW"] = Flag(ScreenFollow),
            ["GRID1VR_FPS"] = Flag(FpsDisplay),
            ["GRID1VR_FPS_FIXED"] = Flag(FpsFixed),
            ["GRID1VR_RECENTER_KEY"] = Number(RecenterKey), ["GRID1VR_RECENTER_MODS"] = Number(RecenterMods),
            ["GRID1VR_PANEL_KEY"] = Number(PanelKey), ["GRID1VR_PANEL_PAD"] = Number(PanelPadButton),
            ["GRID1VR_VR_KEY"] = Number(VrKey), ["GRID1VR_VR_MODS"] = Number(VrMods),
            ["GRID1VR_FPS_KEY"] = Number(FpsKey), ["GRID1VR_FPS_MODS"] = Number(FpsMods),
            ["GRID1VR_SHOT_KEY"] = Number(ShotKey), ["GRID1VR_SHOT_MODS"] = Number(ShotMods),
            // The renderer copies it into its performance summary: which settings the numbers belong to.
            ["GRID1VR_QUALITY_KEY"] = GraphicsQuality.Key(this),
        };
        foreach (var (name, value) in SharedEnvironment()) environment[name] = value;
        if (Recenter is { } recenter) environment["GRID1VR_RECENTER_BUTTON"] = recenter.Environment;
        if (VrSwitch is { } vr) environment["GRID1VR_VR_BUTTON"] = vr.Environment;
        foreach (var (name, value) in VrApiLayers.Environment(DisabledLayers)) environment[name] = value;
        return environment;
    }

    // The race HUD's parts the player left out, by the renderer's names (src/hud_parts.cpp).
    private string[] HiddenHudParts() =>
        [.. new[] { (HudDial, "dial"), (HudMap, "map"), (HudPosition, "position"), (HudLaps, "laps") }.Where(part => !part.Item1).Select(part => part.Item2)];

    // What it reads in every session, on the monitor too.
    public Dictionary<string, string> SharedEnvironment() => new()
    {
        ["GRID1VR_SKIP_INTRO"] = Flag(SkipIntro),
        ["GRID1VR_BACKGROUND_PLAY"] = Flag(BackgroundPlay),
        ["GRID1VR_FFB_WEIGHT"] = Number(Math.Clamp(FfbWeight, 0, 200)),
        ["GRID1VR_FFB_EFFECTS"] = Number(Math.Clamp(FfbEffects, 0, 200)),
        ["GRID1VR_RUMBLE"] = Number(Math.Clamp(RumblePercent, 0, 400)),
    };

    [JsonIgnore] public DeviceButton? Recenter => Button(RecenterDevice, RecenterButton);
    [JsonIgnore] public DeviceButton? VrSwitch => Button(VrDevice, VrButton);
    private static DeviceButton? Button(string? device, int button) => !string.IsNullOrEmpty(device) && button is >= 1 and <= 32 ? new(device, button) : null;

    // Every setting that is not this PC's or the launcher's own (settings profiles, Restore defaults).
    public void CopyVrSettings(LauncherSettings from)
    {
        foreach (var property in typeof(LauncherSettings).GetProperties().Where(p => p.CanWrite && !p.IsDefined(typeof(ThisPcAttribute), false)))
            property.SetValue(this, property.GetValue(from));
    }

    public void RestoreDefaults() => CopyVrSettings(new LauncherSettings());

    private static string PathName => Path.Combine(AppData.Root, "settings.json");
    // What the settings panel in the headset saved: taken over when it is newer than settings.json.
    private static string PanelPathName => Path.Combine(AppData.Root, "panel.txt");
    private static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

    public static LauncherSettings Load()
    {
        var settings = new LauncherSettings();
        try
        {
            if (File.Exists(PathName)) settings = JsonSerializer.Deserialize<LauncherSettings>(File.ReadAllText(PathName)) ?? new();
        }
        catch (JsonException)
        {
            // Not readable: the defaults, and the file kept aside so nothing the player set is lost.
            try { File.Copy(PathName, PathName + ".unreadable", true); }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
        settings.MergePanel();
        return settings;
    }

    // True when the panel's file changed something (the caller saves).
    public bool MergePanel()
    {
        try
        {
            if (!File.Exists(PanelPathName)) return false;
            if (File.Exists(PathName) && File.GetLastWriteTimeUtc(PanelPathName) <= File.GetLastWriteTimeUtc(PathName)) return false;
            foreach (var line in File.ReadAllLines(PanelPathName))
            {
                var parts = line.Split('=', 2);
                if (parts.Length != 2 || !int.TryParse(parts[1].Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out var value)) continue;
                switch (parts[0].Trim())
                {
                    case nameof(HudDistanceCm): HudDistanceCm = value; break;
                    case nameof(HudWidthCm): HudWidthCm = value; break;
                    case nameof(HudHeightCm): HudHeightCm = value; break;
                    case nameof(ScreenDistanceCm): ScreenDistanceCm = value; break;
                    case nameof(ScreenWidthCm): ScreenWidthCm = value; break;
                    case nameof(ScreenHeightCm): ScreenHeightCm = value; break;
                    case nameof(ScreenCurvePercent): ScreenCurvePercent = value; break;
                    case nameof(HudFollow): HudFollow = value != 0; break;
                    case nameof(FpsFixed): FpsFixed = value != 0; break;
                }
            }
            return true;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return false; }
    }

    public void Save() => SessionJournal.WriteAtomically(PathName, JsonSerializer.SerializeToUtf8Bytes(this, Json));

    // One setting by its name, for --set (a bool, a number, a text or a comma-separated list). False when there is none such.
    public bool SetOne(string assignment)
    {
        var parts = assignment.Split('=', 2);
        var property = parts.Length == 2 ? typeof(LauncherSettings).GetProperty(parts[0].Trim()) : null;
        if (property is null || !property.CanWrite) return false;
        var text = parts[1].Trim();
        object? value = property.PropertyType == typeof(bool) ? bool.TryParse(text, out var flag) ? flag : null
            : property.PropertyType == typeof(int) ? int.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out var number) ? number : null
            : property.PropertyType == typeof(string) ? text
            : property.PropertyType == typeof(List<string>) ? text.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries).ToList() : null;
        if (value is null) return false;
        property.SetValue(this, value);
        return true;
    }
}
