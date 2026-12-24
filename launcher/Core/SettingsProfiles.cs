using System.Text;
using System.Text.Json;

namespace GRID1VR;

// Named settings profiles: the VR settings (LauncherSettings.CopyVrSettings) saved as
// %LOCALAPPDATA%\GRID1VR\profiles\<name>.json, loaded back, deleted, imported from and exported to
// a .json file anywhere (to share a setup or keep one per headset).
internal static class SettingsProfiles
{
    public const int MaxName = 40;
    public static string Folder => Path.Combine(AppData.Root, "profiles");

    public static bool ValidName(string? name) =>
        name is { Length: >= 1 and <= MaxName } && name.Trim() == name && name.IndexOfAny(Path.GetInvalidFileNameChars()) < 0 && name.Trim('.').Length > 0;

    private static string PathOf(string name) =>
        ValidName(name) ? Path.Combine(Folder, name + ".json") : throw new ArgumentException($"\"{name}\" is not a valid profile name.");

    public static List<string> Names() => Directory.Exists(Folder)
        ? Directory.GetFiles(Folder, "*.json").Select(Path.GetFileNameWithoutExtension).OfType<string>().Where(ValidName)
            .OrderBy(name => name, StringComparer.CurrentCultureIgnoreCase).ToList()
        : [];

    public static void Save(string name, LauncherSettings settings)
    {
        var profile = new LauncherSettings();
        profile.CopyVrSettings(settings);
        SessionJournal.WriteAtomically(PathOf(name), Encoding.UTF8.GetBytes(Serialize(profile)));
    }

    // The profile's VR settings; throws InvalidDataException for a file that is not a profile.
    public static LauncherSettings Read(string file)
    {
        var info = new FileInfo(file);
        if (!info.Exists) throw new FileNotFoundException("The profile is gone.", file);
        if (info.Length > 256 * 1024) throw new InvalidDataException("That file is too large for a GRID 1 VR settings profile.");
        try
        {
            var read = JsonSerializer.Deserialize<LauncherSettings>(File.ReadAllText(file), AppData.Strict) ?? throw new InvalidDataException("The file is empty.");
            var profile = new LauncherSettings();
            profile.CopyVrSettings(read);
            return profile;
        }
        catch (JsonException error) { throw new InvalidDataException($"That file is not a GRID 1 VR settings profile ({error.Message})."); }
    }

    public static LauncherSettings Load(string name) => Read(PathOf(name));

    public static void Delete(string name) => File.Delete(PathOf(name));

    // A profile file from anywhere, saved under its file name, or that and a number when there is another profile
    // of that name; returns the name.
    public static string Import(string file)
    {
        var profile = Read(file);
        var name = Path.GetFileNameWithoutExtension(file).Trim();
        if (name.Length > MaxName) name = name[..MaxName].Trim();
        if (!ValidName(name)) name = "Imported";
        var free = name;
        for (var i = 2; Names().Contains(free, StringComparer.OrdinalIgnoreCase); ++i)
        {
            if (File.ReadAllText(PathOf(free)) == Serialize(profile)) return free; // the same one
            free = name[..Math.Min(name.Length, MaxName - $" ({i})".Length)].TrimEnd() + $" ({i})";
        }
        Save(free, profile);
        return free;
    }

    public static void Export(string name, string file) => File.WriteAllText(file, Serialize(Load(name)));

    private static string Serialize(LauncherSettings profile) => JsonSerializer.Serialize(profile, new JsonSerializerOptions { WriteIndented = true });
}
