using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace GRID1VR;

internal sealed record JournalFile(string Relative, string Sha256);

// What a session changed, written before the change itself, so that a crash, a power cut or a killed
// launcher can always be undone with Restore original files.
// Files: what it put into the game folder; only files that still are what it wrote are removed.
// Settings: GRID's hardware settings before the session ("element@attribute"), in SettingsFile. Written: the
// session's in their place.
// Theater: SteamVR's switch for its theater screen, which the session has off (SteamVrTheater.cs).
internal sealed record SessionJournal(string Game, DateTime StartedUtc, bool Vr, string LogFolder, List<JournalFile> Files,
    Dictionary<string, string> Settings, string? SettingsFile = null, int ProcessId = 0)
{
    private static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

    public Dictionary<string, string> Written { get; init; } = [];
    public SteamVrTheater? Theater { get; init; }
    // Something could not be put back at the session's end: GRID may have run without the launcher since then.
    public bool Over { get; init; }
    // The journal could not be read. Only what every session puts into the game folder is known then.
    [JsonIgnore] public bool Unreadable { get; init; }
    // All that is left is on a drive that is not connected.
    [JsonIgnore] public bool Away => Theater is null && (Files.Count > 0 || Settings.Count > 0) && (Files.Count == 0 || !Connected(Game)) && (Settings.Count == 0 || SettingsAway);
    private bool SettingsAway => SettingsFile is not null && !File.Exists(SettingsFile) && !File.Exists(HardwareSettings.DefaultPath) && !Connected(SettingsFile);
    private static bool Connected(string path) => Directory.Exists(Path.GetPathRoot(Path.GetFullPath(path)));
    // What there is still to put back, for the player who has chosen this game folder.
    public string Left(string game) => Files.Count > 0 && PathFor(Game) == PathFor(game) ? "Its files are still in the game folder. Launching puts the original ones back first."
        : Settings.Count > 0 ? "GRID still has that session's graphics settings. Launching puts its own back first."
        : Theater is not null ? "SteamVR's theater screen for games is still off. Launching switches it on again first."
        : $"Its files are still in {Game}. Launching removes them first.";

    public static string Folder => Path.Combine(AppData.Root, "sessions");

    public static string PathFor(string game)
    {
        var key = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(Path.GetFullPath(game).TrimEnd('\\').ToUpperInvariant())))[..16];
        return Path.Combine(Folder, key + ".json");
    }

    public static SessionJournal? Load(string game)
    {
        try { return At(PathFor(game)); }
        catch (JsonException) { return Guessed(game, PathFor(game)); }
    }
    private static SessionJournal? At(string path) => Patiently(() =>
    {
        if (!File.Exists(path)) return null;
        using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        return JsonSerializer.Deserialize<SessionJournal>(file);
    });

    // Every session that is not put back yet. The game folder of one whose journal cannot be read is known by the file's
    // name: the one chosen in the launcher, or another that GRID is found in.
    public static List<SessionJournal> All(string? game)
    {
        var all = new List<SessionJournal>();
        foreach (var path in Directory.Exists(Folder) ? Directory.GetFiles(Folder, "*.json") : [])
        {
            string? of;
            try { of = At(path)?.Game; }
            catch (JsonException) { of = GameInstall.DetectAll().Append(game ?? "").FirstOrDefault(folder => folder.Length > 0 && PathFor(folder).Equals(path, StringComparison.OrdinalIgnoreCase)); }
            if (of is { Length: > 0 } && PathFor(of).Equals(path, StringComparison.OrdinalIgnoreCase) && Load(of) is { } journal) all.Add(journal);
        }
        return all;
    }

    private static SessionJournal Guessed(string game, string path)
    {
        var files = new List<JournalFile>();
        if (GameSession.ProxySource() is { } proxy) files.Add(new(GameSession.ProxyName, GameInstall.Sha256(proxy)));
        var environment = CheckRelative(game, GameSession.EnvironmentFile); // nobody else's, whatever is in it
        if (File.Exists(environment)) files.Add(new(GameSession.EnvironmentFile, GameInstall.Sha256(environment)));
        return new(game, File.GetLastWriteTimeUtc(path), false, "", files, []) { Unreadable = true };
    }

    // The restore guard reads and writes these files too, and a virus scanner may hold one for a moment.
    public static T Patiently<T>(Func<T> act)
    {
        for (var tries = 0; ; ++tries)
            try { return act(); }
            catch (Exception error) when (tries < 10 && error is (IOException or UnauthorizedAccessException)) { Thread.Sleep(50); }
    }

    public static void Delete(string game) => Patiently(() => { File.Delete(PathFor(game)); return true; });

    public void Save() => WriteAtomically(PathFor(Game), JsonSerializer.SerializeToUtf8Bytes(this, Json));

    // The launcher, a launch without its window and the restore guard all put files in place and take them out again: one at a time.
    public static IDisposable Alone()
    {
        var mutex = new Mutex(false, "GRID1VR.Files");
        try { if (mutex.WaitOne(TimeSpan.FromSeconds(30))) return new Turn(mutex); }
        catch (AbandonedMutexException) { return new Turn(mutex); } // the one before was ended in the middle of it
        mutex.Dispose();
        throw new IOException("GRID 1 VR still works on the files of another session. Try again in a moment.");
    }
    private sealed class Turn(Mutex mutex) : IDisposable
    {
        public void Dispose() { mutex.ReleaseMutex(); mutex.Dispose(); }
    }

    // Held for as long as they live by those who see to a folder's session: the launcher that runs it, and after it the
    // restore guard. What an unfinished session changed is anyone's to put back only once nobody holds it.
    public static IDisposable Hold(string game) => new EventWaitHandle(false, EventResetMode.ManualReset, HoldName(game));
    public static bool Held(string game)
    {
        try
        {
            if (!EventWaitHandle.TryOpenExisting(HoldName(game), out var held)) return false;
            held.Dispose();
            return true;
        }
        catch (UnauthorizedAccessException) { return true; } // by one that runs as administrator
    }
    private static string HoldName(string game) => "GRID1VR.Session." + Path.GetFileNameWithoutExtension(PathFor(game));

    private const string Unfinished = ".grid1vr-tmp";
    // The new file takes the old one's place once it is on the disk: a power cut leaves the one or the other. A file that
    // the player has made read-only is so again afterwards. replace false: only where there is none.
    public static void WriteAtomically(string path, byte[] bytes, bool replace = true)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var temporary = path + Unfinished;
        var locked = replace && File.Exists(path) && File.GetAttributes(path).HasFlag(FileAttributes.ReadOnly);
        try
        {
            using (var file = new FileStream(temporary, FileMode.Create, FileAccess.Write, FileShare.None))
            {
                file.Write(bytes);
                file.Flush(true);
            }
            if (locked) File.SetAttributes(path, File.GetAttributes(path) & ~FileAttributes.ReadOnly);
            Patiently(() => { File.Move(temporary, path, replace); return true; });
        }
        catch
        {
            try { File.Delete(temporary); }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
            throw;
        }
        finally { if (locked && File.Exists(path)) File.SetAttributes(path, File.GetAttributes(path) | FileAttributes.ReadOnly); }
    }

    // A path inside the game folder (refuses anything that climbs out of it).
    public static string CheckRelative(string game, string relative)
    {
        var root = Path.GetFullPath(game).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        var full = Path.GetFullPath(Path.Combine(root, relative));
        if (!full.StartsWith(root, StringComparison.OrdinalIgnoreCase)) throw new IOException($"{relative} is outside the game folder.");
        return full;
    }

    // Undoes the session. Returns what was not put back, and why; what was, is added to notes. What another try may still
    // put back stays in the journal, and only that; without any the journal goes.
    // late: not at the session's own end. GRID may have run without the launcher since then: a graphics setting that is
    // neither the session's nor the one before it is the player's, and stays.
    public IReadOnlyList<string> Restore(List<string>? notes = null, bool late = false)
    {
        late |= Over;
        var kept = new List<string>();
        if (Unreadable) kept.Add("The note of what that session changed cannot be read. GRID's own settings stay as they are now: look at the window mode and V-sync in GRID's options.");
        List<JournalFile> files;
        if (Files.Count > 0 && !Connected(Game))
        {
            files = Files;
            kept.Add($"The session's files in {Game} are still there: its drive is not connected.");
        }
        else files = [.. Files.Where(file => !Remove(file, kept, notes))];
        var theater = Theater;
        if (Theater?.Back() is { } problem) kept.Add(problem);
        else if (Theater is not null)
        {
            theater = null;
            notes?.Add("SteamVR's theater screen for games is as it was.");
        }
        var settings = SettingsBack(kept, notes, late) ? [] : Settings;
        try
        {
            if (files.Count == 0 && theater is null && settings.Count == 0) Delete(Game);
            else (this with { Files = files, Theater = theater, Settings = settings, Over = true }).Save();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            notes?.Add($"The note of this session stays for now, and all of it is tried again: {error.Message}");
        }
        return kept;
    }

    // False: it is still there, and may go another time.
    private bool Remove(JournalFile file, List<string> kept, List<string>? notes)
    {
        var path = CheckRelative(Game, file.Relative);
        try
        {
            if (File.Exists(path + Unfinished)) File.Delete(path + Unfinished);
            if (!File.Exists(path)) return true;
            if (!string.Equals(GameInstall.Sha256(path), file.Sha256, StringComparison.OrdinalIgnoreCase))
            {
                kept.Add($"{file.Relative} changed since this session wrote it, so it was left in place.");
                return true;
            }
            File.Delete(path);
            notes?.Add($"Removed {file.Relative}.");
            return true;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            kept.Add($"Could not remove {file.Relative} yet: {error.Message}");
            return false;
        }
    }

    private bool SettingsBack(List<string> kept, List<string>? notes, bool late)
    {
        if (Settings.Count == 0 || SettingsFile is null) return true;
        try
        {
            // Documents may have moved since, to OneDrive for example.
            if ((HardwareSettings.Load(SettingsFile) ?? HardwareSettings.Load()) is not { } settings)
            {
                if (!SettingsAway) return true; // gone: GRID makes itself a new one
                kept.Add($"GRID still has that session's graphics settings: the drive of {SettingsFile} is not connected.");
                return false;
            }
            var changed = Settings.Where(s => settings[s.Key] != s.Value).ToLookup(s => late && Written.TryGetValue(s.Key, out var ours) && settings[s.Key] is { } now && !HardwareSettings.Same(now, ours));
            foreach (var (key, value) in changed[false]) settings.Set(key, value);
            settings.Save();
            if (changed[false].Any()) notes?.Add($"Put GRID's own graphics settings back ({string.Join(", ", changed[false].Select(s => s.Key))}).");
            if (changed[true].Any()) notes?.Add($"Changed in GRID since that session, so they stay: {string.Join(", ", changed[true].Select(s => s.Key))}.");
            return true;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            kept.Add($"Could not put GRID's graphics settings back yet: {error.Message}");
            return false;
        }
    }
}
