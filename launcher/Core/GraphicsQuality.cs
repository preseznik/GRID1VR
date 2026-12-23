using System.Globalization;
using System.Xml.Linq;

namespace GRID1VR;

// Graphics presets. The values come from the game's own system\hardware_settings_options.xml: its
// graphicsDetail presets (ultralow to ultra) name an option of each category (shadows, particles,
// crowd, ...), and each option is the attributes it writes into the game's hardware settings. A VR
// session writes the chosen preset for the session only (the journal keeps the originals and puts
// them back). Antialiasing, vsync, the resolution and the sound have their own settings, and damage
// is part of the driving: none of them is part of a preset. Every VR preset turns motion blur off.
internal static class GraphicsQuality
{
    public const string OptionsRelative = @"system\hardware_settings_options.xml";

    // Base: the game's preset it starts from; Changes: the categories changed from it.
    public sealed record Preset(string Id, string Label, string Base, string Note, IReadOnlyDictionary<string, string> Changes);

    private static Preset Make(string id, string label, string basis, string note, params (string Category, string Option)[] changes) =>
        new(id, label, basis, note, changes.Append(("motionBlur", "off")).ToDictionary(c => c.Item1, c => c.Item2));

    // From the heaviest to the lightest.
    public static readonly IReadOnlyList<Preset> Presets =
    [
        Make("vrultra", "Ultra", "ultra", "GRID's Ultra without motion blur."),
        Make("vrhigh", "High", "high", "GRID's High without motion blur."),
        Make("vrbalanced", "Balanced", "high", "GRID's High with medium shadows, particles, trees and ground cover: most of the look for less.",
            ("shadows", "medium"), ("particles", "medium"), ("trees", "medium"), ("groundCover", "medium"), ("wind", "off")),
        Make("vrmedium", "Medium", "medium", "GRID's Medium, its default, without motion blur."),
        Make("vrlow", "Low", "low", "GRID's Low: no sun shadows, no crowd and no mirrors."),
        Make("potato", "Potato", "ultralow", "The lightest: Low without particles, drivers and flags in the wind.", ("trees", "low")),
    ];

    public static int Rank(string id) => Presets.ToList().FindIndex(p => p.Id == id);
    public static Preset? Find(string? id) => Presets.FirstOrDefault(p => p.Id == id);

    // The categories a preset sets.
    private static readonly HashSet<string> Categories =
        ["headlights", "wind", "shadows", "particles", "mirrors", "crowd", "cloth", "groundCover", "trees", "reflections", "post", "motionBlur", "skidmarks",
         "vehicleDrivers", "vehicleLOD", "track_relections"]; // the last as the game spells it

    // Options: category, option, "element@attribute" and its value; GamePresets: preset, category and option.
    public sealed record Catalog(Dictionary<string, Dictionary<string, Dictionary<string, string>>> Options, Dictionary<string, Dictionary<string, string>> GamePresets);

    public static Catalog Read(string game)
    {
        var root = XDocument.Load(SessionJournal.CheckRelative(game, OptionsRelative)).Root ?? throw new IOException($"{OptionsRelative} is empty.");
        var options = new Dictionary<string, Dictionary<string, Dictionary<string, string>>>();
        var presets = new Dictionary<string, Dictionary<string, string>>();
        foreach (var category in root.Elements("category"))
        {
            var name = (string?)category.Attribute("name") ?? "";
            if (name == "graphicsDetail")
                foreach (var option in category.Elements("option"))
                    presets[(string?)option.Attribute("name") ?? ""] = option.Elements("ref")
                        .Where(r => Categories.Contains((string?)r.Attribute("category") ?? ""))
                        .ToDictionary(r => (string)r.Attribute("category")!, r => (string?)r.Attribute("option") ?? "");
            else if (Categories.Contains(name))
                options[name] = category.Elements("option").ToDictionary(option => (string?)option.Attribute("name") ?? "",
                    option => option.Elements().SelectMany(e => e.Attributes().Select(a => (Key: e.Name.LocalName + "@" + a.Name.LocalName, a.Value))).ToDictionary(v => v.Key, v => v.Value));
        }
        return new Catalog(options, presets);
    }

    // What a preset writes: "element@attribute" and its value.
    public static Dictionary<string, string> Values(Catalog catalog, Preset preset)
    {
        if (!catalog.GamePresets.TryGetValue(preset.Base, out var basis)) throw new IOException($"The game has no \"{preset.Base}\" graphics preset.");
        var chosen = new Dictionary<string, string>(basis);
        foreach (var (category, option) in preset.Changes) chosen[category] = option;
        var values = new Dictionary<string, string>();
        foreach (var (category, option) in chosen)
        {
            if (!catalog.Options.TryGetValue(category, out var choices) || !choices.TryGetValue(option, out var written))
                throw new IOException($"The game's graphics options have no {category} \"{option}\".");
            foreach (var (key, value) in written) values[key] = value;
        }
        return values;
    }

    // Antialiasing as the game's options write it (0 off, 2, 4, 8). The mirror and the reflections stay without.
    public static readonly int[] MsaaLevels = [0, 2, 4, 8];
    public static Dictionary<string, string> Msaa(int level)
    {
        var text = level > 1 ? level.ToString(CultureInfo.InvariantCulture) + "xmsaa" : "0";
        return new()
        {
            ["multisampling@option"] = level > 1 ? text : "off", ["back_buffer@level"] = text, ["colour_target@level"] = text,
            ["minimap@level"] = level > 4 ? "4xmsaa" : text,
        };
    }

    // What a VR session's quality is, for matching a measured session to the settings now.
    public static string Key(LauncherSettings s) => string.Create(CultureInfo.InvariantCulture, $"{Find(s.VrQuality)?.Id ?? "game"}|{s.EyePercent}|{s.FovPercent}|{s.Msaa}");
}
