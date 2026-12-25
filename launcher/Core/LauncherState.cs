using System.Diagnostics;
using System.Globalization;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace GRID1VR;

internal enum GameState { Missing, Unreadable, OtherVersion, Ready }

// What the chosen folder holds. Pending: an earlier session was not put back (Left: what of it), or GRID runs in one;
// Foreign: another mod's d3d9.dll is in the way of the renderer; Locked: Windows lets nobody add files to the folder.
internal sealed record GameCheck(GameState State, string Text, bool Pending = false, bool Running = false, bool Foreign = false)
{
    public string Left { get; init; } = "";
    // What another GRID 1 VR does with a session just now: Starting, Running (from another folder) or Restoring.
    public SessionStage? Elsewhere { get; init; }
    public VrSupport Vr { get; init; } // Ready only
    public bool Locked { get; init; }
    public bool CanLaunch => State is GameState.Ready or GameState.OtherVersion && !Running && !Foreign && !Locked && Elsewhere is null;
    public bool CanLaunchVr => State == GameState.Ready && CanLaunch;
}

// The launcher's logic that is not drawing.
internal static partial class LauncherState
{
    public const string Title = "GRID 1 VR";
    public const string ProjectPage = Updates.Repository;

    // Hashing grid.exe takes a moment, so it is read again only when the file changed.
    private static (string Path, long Length, DateTime Written, GameBuild Build) hashed;

    public static GameCheck Check(string? game)
    {
        game = game?.Trim() ?? "";
        if (game.Length == 0) return new(GameState.Missing, "Choose the folder Race Driver: GRID is in.");
        if (!GameInstall.LooksLikeGame(game)) return new(GameState.Missing, "Race Driver: GRID (grid.exe) is not in this folder.");
        var running = GameInstall.IsRunning(game);
        var journal = running ? SessionJournal.Load(game) : GameSession.Unfinished(game);
        // A launch without a window, or the restore guard of a launcher that was closed.
        SessionStage? elsewhere = running || journal is null || !SessionJournal.Held(journal.Game) ? null
            : GameInstall.IsRunning(journal.Game) ? SessionStage.Running : journal.ProcessId == 0 ? SessionStage.Starting : SessionStage.Restoring;
        GameCheck Found(GameState state, string text, bool foreign = false) =>
            new(state, text, journal is not null && elsewhere is null, running, foreign) { Left = journal?.Left(game) ?? "", Elsewhere = elsewhere, Locked = !running && !FolderAccess.CanAdd(game) };
        try
        {
            var exe = new FileInfo(GameInstall.ExePath(game));
            if (hashed.Path != exe.FullName || hashed.Length != exe.Length || hashed.Written != exe.LastWriteTimeUtc)
                hashed = (exe.FullName, exe.Length, exe.LastWriteTimeUtc, GameInstall.Build(game, out _));
            var proxy = Path.Combine(game, GameSession.ProxyName);
            var foreign = !running && File.Exists(proxy) && !GameSession.IsOwn(proxy);
            var build = hashed.Build;
            return build.Vr == VrSupport.No ? Found(GameState.OtherVersion, GameInstall.OtherVersionText, foreign) : Found(GameState.Ready, $"GRID {build.Name}", foreign) with { Vr = build.Vr };
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            return Found(GameState.Unreadable, "grid.exe cannot be read: " + error.Message);
        }
    }

    // Restore original files: the line it leaves.
    public static string Restore(string game)
    {
        try
        {
            return GameSession.Recover(game.Trim(), out var kept)
                ? kept.Count == 0 ? "The original files are back." : string.Join(" ", kept)
                : "There was nothing to restore.";
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException) { return error.Message; }
    }

    private static IEnumerable<DirectoryInfo> VrSessions() => Directory.Exists(GameSession.LogDirectory)
        ? new DirectoryInfo(GameSession.LogDirectory).GetDirectories("*-vr").OrderByDescending(d => d.Name, StringComparer.Ordinal) : [];

    // The newest VR session that measured something. folder: only that session's log folder.
    public static VrReport? LastVr(string? folder = null)
    {
        if (folder is not null) return VrReport.Read(folder);
        try { return VrSessions().Take(20).Select(session => VrReport.Read(session.FullName)).FirstOrDefault(report => report is { Usable: true }); }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return null; }
    }

    // The size per eye the headset asked for in the newest VR session, or null before the first one.
    public static (int Width, int Height)? HeadsetSize()
    {
        try
        {
            foreach (var session in VrSessions().Take(5))
            {
                var log = Path.Combine(session.FullName, "proxy.log");
                if (!File.Exists(log)) continue;
                using var reader = new StreamReader(new FileStream(log, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete));
                for (var i = 0; i < 600 && reader.ReadLine() is { } line; ++i)
                    if (RecommendedSize().Match(line) is { Success: true } size)
                        return (int.Parse(size.Groups[1].Value, CultureInfo.InvariantCulture), int.Parse(size.Groups[2].Value, CultureInfo.InvariantCulture));
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
        return null;
    }

    [GeneratedRegex(@"XR recommended eye size (\d{3,5})x(\d{3,5})")] private static partial Regex RecommendedSize();

    // Opens a folder in Explorer.
    public static void OpenFolder(string path)
    {
        var start = new ProcessStartInfo("explorer.exe") { UseShellExecute = false };
        start.ArgumentList.Add(path);
        using var process = Process.Start(start);
    }

    // The newest session's log folder. A line when there is none yet.
    public static string? OpenLogs()
    {
        var root = GameSession.LogDirectory;
        var newest = Directory.Exists(root) ? new DirectoryInfo(root).GetDirectories().OrderByDescending(d => d.LastWriteTimeUtc).FirstOrDefault() : null;
        if (newest is null) return "There are no logs yet. They are written when GRID runs from here.";
        OpenFolder(newest.FullName);
        return null;
    }

    // The 3D screenshots (screenshot.cpp).
    public static string PhotosFolder => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyPictures), "GRID 1 VR");
    public static void OpenPhotos()
    {
        Directory.CreateDirectory(PhotosFolder);
        OpenFolder(PhotosFolder);
    }

    public static void OpenUrl(string target) => Process.Start(new ProcessStartInfo(target) { UseShellExecute = true })?.Dispose();

    // The Xbox controller buttons that can open the settings panel in the headset (not the ones the
    // panel itself uses, nor Start, the game's pause). In GRID's own two layouts neither stick is pressed for
    // anything, View starts a Flashback, and LB and RB change gear or the camera.
    public static readonly (string Name, int Mask)[] PanelPadButtons =
        [("None", 0), ("Right stick click", 0x80), ("Left stick click", 0x40), ("View (Back)", 0x20), ("LB", 0x100), ("RB", 0x200)];

    // Seat positions saved in the game with their cars' names, the one for all cars first.
    public static (List<(SeatPosition Seat, string Name)> Seats, string? Error) Seats(string game)
    {
        try
        {
            var seats = SeatPositions.Load();
            var lists = seats.Count == 0 ? new() : GameLists.For(game);
            return ([.. seats.Select(seat => (Seat: seat, Name: seat.Name(lists))).OrderBy(row => row.Seat.Car != SeatPosition.AllCars).ThenBy(row => row.Name, StringComparer.CurrentCulture)], null);
        }
        catch (IOException error) { return ([], "The seat positions could not be read: " + error.Message); }
    }

    // The words of an OpenXR add-on's switch.
    public static string LayerNote(VrApiLayer layer) =>
        (layer.Missing ? "Its file is missing. " : layer.KnownTrouble ? "Known to cause trouble in VR mods. " : "") +
        "Turned off, it stays out of GRID only; other programs keep it." + (layer.Description == layer.DisplayName ? "" : " " + layer.Description).TrimEnd();

    public static string CleanupTotal(IEnumerable<CleanupItem> ticked) => ticked.ToList() is { Count: > 0 } list
        ? $"{Count(list.Count, "item")}, {Cleanup.FormatBytes(list.Sum(item => item.Bytes))}" : "Nothing chosen";
    public static string CleanupDone(Cleanup.Result result) =>
        (result.Moved > 0 ? $"Moved {Count(result.Moved, "item")}, {Cleanup.FormatBytes(result.Bytes)}, to the Recycle Bin." : "Nothing was moved.") +
        (result.Problems.Count > 0 ? " " + string.Join(" ", result.Problems) : "");

    public static string Count(int number, string what) => $"{number.ToString(CultureInfo.CurrentCulture)} {what}{(number == 1 ? "" : "s")}";
}

// The CHANGELOG.md shipped next to the launcher.
internal static class Changelog
{
    public static string? Read()
    {
        var path = Path.Combine(AppContext.BaseDirectory, "CHANGELOG.md");
        try { return File.Exists(path) ? File.ReadAllText(path) : null; }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return null; }
    }

    // One version's part ("## 0.1.0 ..." to the next version), or null.
    public static string? Part(string? markdown, string version)
    {
        if (markdown is null) return null;
        var lines = markdown.Replace("\r\n", "\n").Split('\n');
        var from = Array.FindIndex(lines, line => line.StartsWith("## ", StringComparison.Ordinal) && Regex.IsMatch(line, $@"(?<![0-9.]){Regex.Escape(version)}(?![0-9A-Za-z.-])"));
        if (from < 0) return null;
        var to = Array.FindIndex(lines, from + 1, line => line.StartsWith("## ", StringComparison.Ordinal));
        return string.Join("\n", lines[(from + 1)..(to < 0 ? lines.Length : to)]).Trim();
    }
}
