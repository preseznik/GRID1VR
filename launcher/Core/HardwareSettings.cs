using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

namespace GRID1VR;

// GRID's own graphics and telemetry settings: Documents\Codemasters\GRID\hardwaresettings\
// hardware_settings_config.xml. Values are read and written by "element@attribute" (each element is
// in the file once); everything else in the file stays as it is, byte for byte.
internal sealed class HardwareSettings
{
    // GRID1VR_DOCUMENTS_DIR: another Documents folder, for tests.
    public static string Documents => Environment.GetEnvironmentVariable("GRID1VR_DOCUMENTS_DIR") is { Length: > 0 } other
        ? Path.GetFullPath(other) : Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments);
    public static string GameFolder => Path.Combine(Documents, "Codemasters", "GRID");
    public static string DefaultPath => Path.Combine(GameFolder, "hardwaresettings", "hardware_settings_config.xml");

    private readonly string path;
    private readonly UTF8Encoding encoding;
    private readonly string original;
    private string text;

    private HardwareSettings(string file)
    {
        path = file;
        var bytes = File.ReadAllBytes(file);
        encoding = new UTF8Encoding(bytes.AsSpan().StartsWith("\uFEFF"u8));
        text = original = encoding.GetString(bytes).TrimStart('\uFEFF');
    }

    // Null when the game has not written its settings yet (it does on its first start).
    public static HardwareSettings? Load(string? file = null)
    {
        file ??= DefaultPath;
        return File.Exists(file) ? new HardwareSettings(file) : null;
    }

    // The element's opening tag, when the file has it exactly once.
    private Match? Tag(string element)
    {
        var matches = Regex.Matches(text, $@"<{Regex.Escape(element)}(?=[\s/>])[^<>]*>");
        return matches.Count == 1 ? matches[0] : null;
    }

    private static Match Attribute(string tag, string name) => Regex.Match(tag, $@"(?<=\s){Regex.Escape(name)}\s*=\s*""([^""]*)""");

    public string? this[string key]
    {
        get
        {
            var (element, attribute) = Split(key);
            return Tag(element) is { } tag && Attribute(tag.Value, attribute) is { Success: true } found ? found.Groups[1].Value : null;
        }
    }

    // An attribute the element lacks is added. False when the file has no single such element.
    public bool Set(string key, string value)
    {
        var (element, attribute) = Split(key);
        if (Tag(element) is not { } tag || value.AsSpan().IndexOfAny("\"<>&") >= 0) return false;
        var found = Attribute(tag.Value, attribute);
        string changed;
        if (found.Success) changed = tag.Value[..found.Groups[1].Index] + value + tag.Value[(found.Groups[1].Index + found.Groups[1].Length)..];
        else
        {
            var end = tag.Value.EndsWith("/>", StringComparison.Ordinal) ? tag.Value.Length - 2 : tag.Value.Length - 1;
            changed = tag.Value[..end].TrimEnd() + $" {attribute}=\"{value}\"" + (end == tag.Value.Length - 2 ? " />" : ">");
        }
        text = text[..tag.Index] + changed + text[(tag.Index + tag.Length)..];
        return true;
    }

    public void Save()
    {
        if (text == original) return;
        try { SessionJournal.WriteAtomically(path, [.. encoding.GetPreamble(), .. encoding.GetBytes(text)]); }
        catch (UnauthorizedAccessException)
        {
            throw new IOException($"Windows does not let GRID 1 VR change GRID's settings file, {path}. Controlled folder access or the file's permissions stop it: allow GRID1VR.exe there, then try again.");
        }
    }

    private static (string Element, string Attribute) Split(string key)
    {
        var at = key.IndexOf('@');
        return at > 0 ? (key[..at], key[(at + 1)..]) : throw new ArgumentException($"\"{key}\" is not element@attribute.");
    }

    // Whether two values mean the same: GRID may write a number in another way than it was given.
    internal static bool Same(string a, string b) => a.Equals(b, StringComparison.OrdinalIgnoreCase) ||
        double.TryParse(a, NumberStyles.Float, CultureInfo.InvariantCulture, out var one) && double.TryParse(b, NumberStyles.Float, CultureInfo.InvariantCulture, out var other) && Math.Abs(one - other) < 0.0001;

    // The current values of these keys that the file has.
    public Dictionary<string, string> Read(IEnumerable<string> keys) =>
        keys.Select(key => (key, value: this[key])).Where(pair => pair.value is not null).ToDictionary(pair => pair.key, pair => pair.value!);

    public (int Width, int Height)? Resolution =>
        int.TryParse(this["resolution@width"], out var width) && int.TryParse(this["resolution@height"], out var height) ? (width, height) : null;
}
