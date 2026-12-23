using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace GRID1VR;

internal sealed record JournalFile(string Relative, string Sha256);

// What a session changed, written before the change itself, so that a crash, a power cut or a killed
// launcher can always be undone with Restore original files.
// Files: what it put into the game folder; only files that still are what it wrote are removed.
// Settings: GRID's hardware settings before the session ("element@attribute"), in SettingsFile.
internal sealed record SessionJournal(string Game, DateTime StartedUtc, bool Vr, string LogFolder, List<JournalFile> Files,
    Dictionary<string, string> Settings, string? SettingsFile = null, int ProcessId = 0)
{
    private static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

    public static string Folder => Path.Combine(AppData.Root, "sessions");

    public static string PathFor(string game)
    {
        var key = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(Path.GetFullPath(game).TrimEnd('\\').ToUpperInvariant())))[..16];
        return Path.Combine(Folder, key + ".json");
    }

    public static SessionJournal? Load(string game)
    {
        var path = PathFor(game);
        return File.Exists(path) ? JsonSerializer.Deserialize<SessionJournal>(File.ReadAllText(path)) : null;
    }

    public static void Delete(string game) => File.Delete(PathFor(game));

    public void Save() => WriteAtomically(PathFor(Game), JsonSerializer.SerializeToUtf8Bytes(this, Json));

    public static void WriteAtomically(string path, byte[] bytes)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var temporary = path + ".grid1vr-tmp";
        File.WriteAllBytes(temporary, bytes);
        File.Move(temporary, path, true);
    }

    // A path inside the game folder (refuses anything that climbs out of it).
    public static string CheckRelative(string game, string relative)
    {
        var root = Path.GetFullPath(game).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        var full = Path.GetFullPath(Path.Combine(root, relative));
        if (!full.StartsWith(root, StringComparison.OrdinalIgnoreCase)) throw new IOException($"{relative} is outside the game folder.");
        return full;
    }

    // Undoes the session. Returns what was kept, and why; what was put back is added to notes.
    public IReadOnlyList<string> Restore(List<string>? notes = null)
    {
        var kept = new List<string>();
        foreach (var file in Files)
        {
            var path = CheckRelative(Game, file.Relative);
            if (!File.Exists(path)) continue;
            if (!string.Equals(GameInstall.Sha256(path), file.Sha256, StringComparison.OrdinalIgnoreCase))
                kept.Add($"{file.Relative} changed since this session wrote it, so it was left in place.");
            else
            {
                try
                {
                    File.Delete(path);
                    notes?.Add($"Removed {file.Relative}.");
                }
                catch (Exception error) when (error is IOException or UnauthorizedAccessException)
                {
                    kept.Add($"Could not remove {file.Relative} yet: {error.Message}");
                }
            }
        }
        if (Settings.Count == 0 || SettingsFile is null) return kept;
        try
        {
            if (HardwareSettings.Load(SettingsFile) is not { } settings) return kept;
            var changed = Settings.Where(s => settings[s.Key] != s.Value).ToList();
            foreach (var (key, value) in changed) settings.Set(key, value);
            settings.Save();
            if (changed.Count > 0) notes?.Add($"Put GRID's own graphics settings back ({string.Join(", ", changed.Select(s => s.Key))}).");
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            kept.Add($"Could not put GRID's graphics settings back: {error.Message}");
        }
        return kept;
    }
}
