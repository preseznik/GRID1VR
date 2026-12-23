using System.Diagnostics;
using System.Security.Cryptography;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace GRID1VR;

// Steam: started through SteamStub, which needs Steam running and the app id (GameSession.Stage).
internal sealed record GameBuild(string Name, bool Steam);

// A Race Driver: GRID folder: where grid.exe is, and whether it is a build the renderer knows.
internal static class GameInstall
{
    public const string ExeName = "grid.exe";
    public const int SteamAppId = 12750;

    // Must match src/game_build.h (kKnownBuilds). Other builds run without VR.
    public static readonly IReadOnlyDictionary<string, GameBuild> KnownBuilds = new Dictionary<string, GameBuild>(StringComparer.OrdinalIgnoreCase)
    {
        ["dd7b0933abf0d421bec3fa6f123319d3d3cc7221e5ef82b7a1201c3d1979e48f"] = new("1.30 (Steam)", true),
    };

    public static string ExePath(string folder) => Path.Combine(folder, ExeName);

    // grid.exe with this game's own settings file beside it: other programs are called grid.exe too.
    public static bool LooksLikeGame(string? folder) =>
        !string.IsNullOrWhiteSpace(folder) && File.Exists(ExePath(folder)) && File.Exists(Path.Combine(folder, GraphicsQuality.OptionsRelative));

    // Installed by Steam here: beside the library's record of the game (an unknown build may still go through Steam).
    public static bool InSteamLibrary(string folder) =>
        Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(folder).TrimEnd('\\'))) is { } apps && File.Exists(Path.Combine(apps, $"appmanifest_{SteamAppId}.acf"));

    // Folders worth trying when nothing was saved yet.
    public static IEnumerable<string> Candidates()
    {
        foreach (var library in SteamLibrary.SteamLibraries())
        {
            var apps = Path.Combine(library, "steamapps");
            if (SteamFolderName(Path.Combine(apps, $"appmanifest_{SteamAppId}.acf")) is { } name) yield return Path.Combine(apps, "common", name);
            yield return Path.Combine(apps, "common", "Grid");
        }
        foreach (var folder in RegisteredFolders()) yield return folder;
        foreach (var root in new[] { Environment.SpecialFolder.ProgramFilesX86, Environment.SpecialFolder.ProgramFiles }.Select(Environment.GetFolderPath).Where(r => r.Length > 0))
        {
            yield return Path.Combine(root, "Codemasters", "GRID");
            yield return Path.Combine(root, "Codemasters", "Race Driver GRID");
        }
        foreach (var drive in DriveInfo.GetDrives().Where(d => d.DriveType == DriveType.Fixed && d.IsReady))
            foreach (var name in new[] { "GRID", "Race Driver GRID", "GRID 1" })
                yield return Path.Combine(drive.RootDirectory.FullName, "Games", name);
    }

    internal static string? SteamFolderName(string manifest)
    {
        try
        {
            var match = File.Exists(manifest) ? Regex.Match(File.ReadAllText(manifest), "\"installdir\"\\s+\"([^\"\\\\/:]+)\"") : Match.Empty;
            return match.Success ? match.Groups[1].Value : null;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return null; }
    }

    // Where the game's installer said it is (Codemasters' own key, also written by Steam's setup script).
    private static List<string> RegisteredFolders()
    {
        var folders = new List<string>();
        foreach (var view in new[] { RegistryView.Registry32, RegistryView.Registry64 })
        {
            try
            {
                using var root = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, view);
                using var key = root.OpenSubKey(@"SOFTWARE\Codemasters\GRID");
                if (key?.GetValue("path_application") is string path && path.Trim().Length > 0) folders.Add(path.Trim().Trim('"'));
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Security.SecurityException) { }
        }
        return folders;
    }

    // Every game folder found, once each.
    public static List<string> DetectAll()
    {
        var found = new List<string>();
        foreach (var candidate in Candidates())
        {
            string full;
            try { full = Path.GetFullPath(candidate).TrimEnd('\\'); }
            catch (Exception error) when (error is ArgumentException or NotSupportedException or PathTooLongException) { continue; }
            if (LooksLikeGame(full) && !found.Contains(full, StringComparer.OrdinalIgnoreCase)) found.Add(full);
        }
        return found;
    }

    public static string? Detect() => DetectAll().FirstOrDefault();

    public static string Sha256(string path)
    {
        using var stream = File.OpenRead(path);
        return Convert.ToHexString(SHA256.HashData(stream)).ToLowerInvariant();
    }

    // The build, or null for one the renderer does not know.
    public static GameBuild? KnownBuild(string folder, out string hash)
    {
        hash = Sha256(ExePath(folder));
        return KnownBuilds.GetValueOrDefault(hash);
    }

    public const string UnknownBuildText = "This grid.exe is not a build GRID 1 VR knows. It needs version 1.30 from Steam, unmodified. Launch works without VR.";

    public static bool IsRunning(string folder) => RunningProcess(folder) is { } id && id >= 0;

    // The process id of the GRID running from this folder: 0 for a grid.exe that hides its path, null when none runs.
    public static int? RunningProcess(string folder, int except = -1)
    {
        var exe = Path.GetFullPath(ExePath(folder));
        foreach (var process in Process.GetProcessesByName(Path.GetFileNameWithoutExtension(ExeName)))
        {
            using (process)
            {
                try
                {
                    if (process.Id != except && string.Equals(process.MainModule?.FileName, exe, StringComparison.OrdinalIgnoreCase)) return process.Id;
                }
                catch (Exception error) when (error is System.ComponentModel.Win32Exception or InvalidOperationException)
                {
                    if (process.Id != except) return 0; // cannot tell: assume it is ours
                }
            }
        }
        return null;
    }
}
