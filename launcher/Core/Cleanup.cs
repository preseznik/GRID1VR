using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.RegularExpressions;

namespace GRID1VR;

// Clean up (after GRID2VR's cleanup of verified downloads and old sessions): what GRID 1 VR itself
// left behind and no longer needs, shown first (Plan), then moved to the Recycle Bin (Run) only
// for the entries the player ticked. Only files the mod made qualify, each one checked again just
// before it is moved:
//   - downloaded installers of this version or older (updates\GRID1VR-<version>-Setup.exe; when the
//     download left a receipt, size and SHA-256 must still match it) and unfinished downloads,
//   - session log folders (logs\<yyyyMMdd-HHmmss>-vr|flat) older than the newest five,
//   - crash dumps in the newest five (not ticked: they help a bug report),
//   - session journals for a game folder that no longer has GRID in it (nothing left to restore),
//   - in the game folder, with no unfinished session: a d3d9.dll byte-identical to this version's
//     renderer, and a GRID1VR_Session.env,
//   - NVIDIA's shader cache files for GRID (not ticked; the driver rebuilds them).
// Never: GRID's saves, settings, other game files, the player's GRID 1 VR settings, seat
// positions, settings profiles or careers, or anything another program made. A session that
// has not finished is never cleaned around: Restore original files comes first.
internal enum CleanupKind { Installer, Download, SessionLogs, CrashDump, Journal, Renderer, SessionFile, ShaderCache }

internal sealed record CleanupItem(CleanupKind Kind, string Path, long Bytes, string What, bool Ticked)
{
    public string Size => Cleanup.FormatBytes(Bytes);
}

internal sealed record CleanupPlan(List<CleanupItem> Items, List<string> Notes);

internal static class Cleanup
{
    public const int KeepSessions = LogCleanup.KeepNewest;
    private static readonly Regex InstallerName = new(@"\AGRID1VR-(.+)-Setup\.exe\z", RegexOptions.CultureInvariant);
    private static readonly Regex PartialName = new(@"\AGRID1VR-.+-Setup\.exe\.[0-9a-f]{32}\.part\z", RegexOptions.CultureInvariant);

    public static string Updates => GRID1VR.Updates.DownloadFolder;
    public static string Logs => GameSession.LogDirectory;

    // The receipt a download leaves beside its installer: "<sha256> <size>".
    public static string ReceiptFor(string installer) => installer + ".sha256";

    public static bool IsSessionFolder(string name) =>
        name.Length >= 18 && DateTime.TryParseExact(name[..15], "yyyyMMdd-HHmmss", CultureInfo.InvariantCulture, DateTimeStyles.None, out _) &&
        name[15..] is "-vr" or "-flat";

    // everything: for the uninstaller, all session log folders (not only those past the newest five).
    public static CleanupPlan Plan(string? game, bool everything = false)
    {
        var items = new List<CleanupItem>();
        var notes = new List<string>();
        Downloads(items);
        SessionLogs(items, everything);
        Journals(items, notes);
        if (!everything && game is { Length: > 0 } && GameInstall.LooksLikeGame(game.Trim())) GameFolder(Path.GetFullPath(game.Trim()), items, notes);
        if (!everything) Shaders(items);
        return new(items, notes);
    }

    private static bool Plain(FileSystemInfo entry) => !entry.Attributes.HasFlag(FileAttributes.ReparsePoint);

    private static void Downloads(List<CleanupItem> items)
    {
        if (!Directory.Exists(Updates) || !Plain(new DirectoryInfo(Updates))) return;
        var current = ReleaseVersion.Parse(GRID1VR.Updates.CurrentVersion);
        foreach (var file in new DirectoryInfo(Updates).EnumerateFiles().Take(1000))
        {
            if (!Plain(file)) continue;
            if (PartialName.IsMatch(file.Name))
            {
                if (DateTime.UtcNow - file.LastWriteTimeUtc > TimeSpan.FromHours(1))
                    items.Add(new(CleanupKind.Download, file.FullName, file.Length, "An unfinished update download", true));
                continue;
            }
            var m = InstallerName.Match(file.Name);
            if (!m.Success || current is null || ReleaseVersion.Parse(m.Groups[1].Value) is not { } version || version.CompareTo(current) > 0) continue;
            if (InstallerProblem(file.FullName) is not null) continue; // changed since it was downloaded: not ours to judge
            var receipt = File.Exists(ReceiptFor(file.FullName));
            items.Add(new(CleanupKind.Installer, file.FullName, file.Length + (receipt ? new FileInfo(ReceiptFor(file.FullName)).Length : 0),
                $"The installer of {version.Major}.{version.Minor}.{version.Patch}{(version.Pre.Length > 0 ? "-" + version.Pre : "")}, already installed or older" +
                (receipt ? " (checked against its download)" : ""), true));
        }
    }

    // Null when the installer is as it was downloaded (or an older launcher left no receipt).
    private static string? InstallerProblem(string path)
    {
        var receipt = ReceiptFor(path);
        if (!File.Exists(receipt)) return null;
        try
        {
            var parts = File.ReadAllText(receipt).Trim().Split(' ');
            if (parts.Length != 2 || !long.TryParse(parts[1], NumberStyles.None, CultureInfo.InvariantCulture, out var size)) return "unreadable receipt";
            using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
            if (stream.Length != size) return "size changed";
            return Convert.ToHexStringLower(SHA256.HashData(stream)) == parts[0].ToLowerInvariant() ? null : "contents changed";
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return error.Message; }
    }

    private static void SessionLogs(List<CleanupItem> items, bool everything)
    {
        if (!Directory.Exists(Logs) || !Plain(new DirectoryInfo(Logs))) return;
        var sessions = new DirectoryInfo(Logs).EnumerateDirectories().Where(d => IsSessionFolder(d.Name))
            .OrderByDescending(d => d.Name, StringComparer.Ordinal).ToList();
        var running = GameSession.RunningVr is { } r ? Path.GetFullPath(r) : null;
        for (var i = 0; i < sessions.Count; ++i)
        {
            var folder = sessions[i];
            if (running is not null && string.Equals(folder.FullName, running, StringComparison.OrdinalIgnoreCase)) continue;
            if (FolderBytes(folder) is not { } bytes) continue; // a link inside: left alone
            if (i >= KeepSessions || everything)
                items.Add(new(CleanupKind.SessionLogs, folder.FullName, bytes, $"Logs of the session of {When(folder.Name)}", true));
            else
                foreach (var dump in folder.EnumerateFiles("*.dmp").Where(Plain))
                    items.Add(new(CleanupKind.CrashDump, dump.FullName, dump.Length, $"A crash dump of the session of {When(folder.Name)} (keep it for a bug report)", false));
        }
    }

    private static string When(string name) =>
        DateTime.ParseExact(name[..15], "yyyyMMdd-HHmmss", CultureInfo.InvariantCulture).ToString("d MMM yyyy HH:mm", CultureInfo.InvariantCulture) +
        (name.EndsWith("-vr", StringComparison.Ordinal) ? " (VR)" : " (monitor)");

    // The size of a folder's files; null when it holds a link (junction, symbolic link) anywhere.
    private static long? FolderBytes(DirectoryInfo folder)
    {
        if (!Plain(folder)) return null;
        long total = 0;
        foreach (var entry in folder.EnumerateFileSystemInfos("*", new EnumerationOptions { RecurseSubdirectories = true, AttributesToSkip = 0, IgnoreInaccessible = false }))
        {
            if (!Plain(entry)) return null;
            if (entry is FileInfo file) total += file.Length;
        }
        return total;
    }

    private static void Journals(List<CleanupItem> items, List<string> notes)
    {
        if (!Directory.Exists(SessionJournal.Folder)) return;
        foreach (var file in new DirectoryInfo(SessionJournal.Folder).EnumerateFiles("*.json").Where(Plain))
        {
            SessionJournal? journal;
            try { journal = System.Text.Json.JsonSerializer.Deserialize<SessionJournal>(File.ReadAllText(file.FullName)); }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Text.Json.JsonException) { continue; }
            if (journal?.Game is not { Length: > 0 } game || !string.Equals(SessionJournal.PathFor(game), file.FullName, StringComparison.OrdinalIgnoreCase)) continue;
            if (GameInstall.LooksLikeGame(game))
                notes.Add($"A session in {game} did not finish: click Restore original files with that folder chosen (cleanup leaves it alone).");
            else
                items.Add(new(CleanupKind.Journal, file.FullName, file.Length, $"The record of an unfinished session in {game}, which no longer has GRID in it: nothing is left to restore", true));
        }
    }

    private static void GameFolder(string game, List<CleanupItem> items, List<string> notes)
    {
        if (GameSession.Pending(game) || GameInstall.IsRunning(game)) return; // Restore original files first / GRID is running
        var proxy = Path.Combine(game, GameSession.ProxyName);
        if (File.Exists(proxy) && Plain(new FileInfo(proxy)))
        {
            if (GameSession.ProxySource() is { } shipped && SameBytes(proxy, shipped))
                items.Add(new(CleanupKind.Renderer, proxy, new FileInfo(proxy).Length,
                    $"GRID 1 VR's renderer left in the game folder without a session (it stops the next launch)", true));
            else
                notes.Add($"{proxy} is not GRID 1 VR's (or is an older version's): cleanup leaves it. If it came from another mod, move it out before launching.");
        }
        var environment = Path.Combine(game, GameSession.EnvironmentFile);
        if (File.Exists(environment) && Plain(new FileInfo(environment)))
            items.Add(new(CleanupKind.SessionFile, environment, new FileInfo(environment).Length, "A session's settings file, no longer used by the game", true));
    }

    private static void Shaders(List<CleanupItem> items)
    {
        foreach (var folder in ShaderCache.Folders())
        {
            if (!Directory.Exists(folder)) continue;
            foreach (var file in Directory.EnumerateFiles(folder, "*.nvph"))
            {
                try
                {
                    var info = new FileInfo(file);
                    if (Plain(info) && ShaderCache.IsGrid(file))
                        items.Add(new(CleanupKind.ShaderCache, file, info.Length, "NVIDIA's shader cache for GRID (rebuilt by the driver; the first races may stutter)", false));
                }
                catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
            }
        }
    }

    private static bool SameBytes(string a, string b)
    {
        try
        {
            if (new FileInfo(a).Length != new FileInfo(b).Length) return false;
            return GameInstall.Sha256(a).Equals(GameInstall.Sha256(b), StringComparison.OrdinalIgnoreCase);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return false; }
    }

    public sealed record Result(int Moved, long Bytes, List<string> Problems);

    // Moves the chosen entries to the Recycle Bin. Each must still be in a fresh plan (same kind,
    // place and size), so nothing changed since it was shown is touched; GRID must not be running.
    public static Result Run(IEnumerable<CleanupItem> chosen, string? game, bool everything = false)
    {
        var problems = new List<string>();
        var processes = Process.GetProcessesByName("grid");
        try
        {
            if (processes.Length != 0) return new(0, 0, ["Close GRID first: nothing was moved."]);
        }
        finally { foreach (var process in processes) process.Dispose(); }
        var fresh = Plan(game, everything).Items.ToDictionary(item => item.Path, StringComparer.OrdinalIgnoreCase);
        int moved = 0;
        long bytes = 0;
        foreach (var item in chosen)
        {
            if (!fresh.TryGetValue(item.Path, out var now) || now.Kind != item.Kind || now.Bytes != item.Bytes)
            {
                problems.Add($"{item.Path} changed since it was listed, so it was left in place.");
                continue;
            }
            var paths = new List<string> { item.Path };
            if (item.Kind == CleanupKind.Installer && File.Exists(ReceiptFor(item.Path))) paths.Add(ReceiptFor(item.Path));
            if (Recycle(paths) is { } problem) { problems.Add($"{item.Path}: {problem}"); continue; }
            moved++;
            bytes += item.Bytes;
        }
        return new(moved, bytes, problems);
    }

    // The Recycle Bin (the shell's delete with undo). If a file would be deleted for good instead
    // (too large for the bin, or a drive without one), Windows asks first.
    internal static string? Recycle(List<string> paths)
    {
        // The installed-build check's fixture (its own data folder only): deleted, not recycled,
        // so checks leave nothing in the player's Recycle Bin.
        if (Environment.GetEnvironmentVariable("GRID1VR_DATA_DIR") is { Length: > 0 } && Environment.GetEnvironmentVariable("GRID1VR_CLEANUP_TEST_DELETE") == "1")
        {
            try
            {
                foreach (var path in paths)
                    if (Directory.Exists(path)) Directory.Delete(path, true);
                    else File.Delete(path);
                return null;
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return error.Message; }
        }
        var operation = new ShFileOperation
        {
            Func = 3, // FO_DELETE
            From = string.Join('\0', paths) + "\0\0",
            Flags = 0x0040 | 0x0010 | 0x0004 | 0x0400 | 0x4000, // ALLOWUNDO, NOCONFIRMATION, SILENT, NOERRORUI, WANTNUKEWARNING
        };
        var code = SHFileOperationW(ref operation);
        if (code != 0) return $"could not be moved to the Recycle Bin (error {code:x})";
        if (operation.Aborted) return "left in place (cancelled)";
        return paths.Any(Path.Exists) ? "left in place" : null;
    }

    public static string FormatBytes(long bytes) => bytes switch
    {
        >= 1L << 30 => $"{bytes / (double)(1L << 30):0.0} GB",
        >= 1L << 20 => $"{bytes / (double)(1L << 20):0.0} MB",
        >= 1L << 10 => $"{bytes / 1024.0:0} KB",
        _ => $"{bytes} bytes",
    };

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct ShFileOperation
    {
        public IntPtr Window;
        public uint Func;
        [MarshalAs(UnmanagedType.LPWStr)] public string From;
        [MarshalAs(UnmanagedType.LPWStr)] public string? To;
        public ushort Flags;
        [MarshalAs(UnmanagedType.Bool)] public bool Aborted;
        public IntPtr NameMappings;
        [MarshalAs(UnmanagedType.LPWStr)] public string? Title;
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern int SHFileOperationW(ref ShFileOperation operation);
}
