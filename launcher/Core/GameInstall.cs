using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.RegularExpressions;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;

namespace GRID1VR;

// Steam: wrapped in SteamStub, which needs Steam running (GameSession.RunAsync).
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

    // The folder Steam starts GRID from, by the library's own record of the game. It may be chosen under another name for it.
    public static bool InSteamLibrary(string folder) => Recorded(Path.GetFullPath(folder)) || Recorded(Real(folder));
    private static bool Recorded(string folder)
    {
        var full = folder.TrimEnd('\\');
        return Path.GetDirectoryName(Path.GetDirectoryName(full)) is { } apps && Path.GetFileName(full).Equals(SteamFolderName(Path.Combine(apps, $"appmanifest_{SteamAppId}.acf")), StringComparison.OrdinalIgnoreCase);
    }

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
        string? real = null;
        foreach (var process in Process.GetProcessesByName(Path.GetFileNameWithoutExtension(ExeName)))
            using (process)
            {
                if (process.Id == except || PathOf(process.Id) is not { } path) continue;
                if (path.Length == 0) return 0; // cannot tell: assume it is ours
                if (path.Equals(exe, StringComparison.OrdinalIgnoreCase) || path.Equals(real ??= Real(exe), StringComparison.OrdinalIgnoreCase)) return process.Id;
            }
        return null;
    }

    // Another GRID running from this folder than the one that has ended, or null when none comes up in time.
    public static async Task<RunningGame?> NextCopy(string folder, int ended, TimeSpan wait, CancellationToken cancel = default)
    {
        for (var clock = Stopwatch.StartNew(); ; await Task.Delay(100, CancellationToken.None))
        {
            if (RunningProcess(folder, except: ended) is > 0 and { } id && RunningGame.Of(id) is { } copy) return copy;
            if (clock.Elapsed > wait || cancel.IsCancellationRequested) return null;
        }
    }

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] private static extern SafeFileHandle CreateFileW(string name, uint access, FileShare share, nint security, FileMode mode, uint flags, nint template);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] private static extern int GetFinalPathNameByHandleW(SafeFileHandle file, [Out] char[] path, int length, uint flags);

    // Where a file or folder really is, when its path goes through a junction, a link or a drive letter made with subst:
    // Windows names a running program so. The path itself when Windows does not say.
    internal static string Real(string path)
    {
        using var file = CreateFileW(path, 0, FileShare.ReadWrite | FileShare.Delete, 0, FileMode.Open, 0x02000000 /* backup semantics: folders too */, 0);
        if (file.IsInvalid) return path;
        var name = new char[1024];
        var length = GetFinalPathNameByHandleW(file, name, name.Length, 0);
        if (length <= 0 || length >= name.Length) return path;
        var real = new string(name, 0, length);
        return real.StartsWith(@"\\?\UNC\", StringComparison.Ordinal) ? @"\\" + real[8..] : real.StartsWith(@"\\?\", StringComparison.Ordinal) ? real[4..] : real;
    }

    [DllImport("kernel32.dll", SetLastError = true)] internal static extern SafeProcessHandle OpenProcess(uint access, bool inherit, int id);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] private static extern bool QueryFullProcessImageNameW(SafeProcessHandle process, uint flags, [Out] char[] path, ref int length);

    // A program's path: null when it has ended, "" when Windows does not say. Unlike .NET's MainModule
    // this also knows one that is only just starting, or that runs as administrator.
    internal static string? PathOf(int id)
    {
        using var process = OpenProcess(0x1000 /* query limited information */, false, id);
        if (process.IsInvalid) return Marshal.GetLastPInvokeError() == 87 ? null : "";
        var path = new char[1024];
        var length = path.Length;
        return QueryFullProcessImageNameW(process, 0, path, ref length) ? new string(path, 0, length) : "";
    }
}

// A GRID that was started: by the launcher, by Steam or by itself. .NET waits for a program with every right to it, which
// Windows does not give for one that runs as administrator; these two it does.
internal sealed class RunningGame : IDisposable
{
    private readonly SafeProcessHandle handle;
    private RunningGame(int id, SafeProcessHandle handle) => (Id, this.handle) = (id, handle);
    public int Id { get; }

    // Null when it has ended.
    public static RunningGame? Of(int id)
    {
        var handle = GameInstall.OpenProcess(0x101000 /* synchronize, query limited information */, false, id);
        if (!handle.IsInvalid) return new(id, handle);
        handle.Dispose();
        return null;
    }

    private sealed class End : WaitHandle
    {
        public End(SafeProcessHandle process) => SafeWaitHandle = new(process.DangerousGetHandle(), false);
    }
    public Task Ended()
    {
        var ended = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        ThreadPool.RegisterWaitForSingleObject(new End(handle), (_, _) => ended.SetResult(), null, Timeout.Infinite, true);
        return ended.Task;
    }

    [DllImport("kernel32.dll")] private static extern bool GetExitCodeProcess(SafeProcessHandle process, out int code);
    // Once it has ended; 0 when Windows does not say.
    public int ExitCode => GetExitCodeProcess(handle, out var code) ? code : 0;

    public void Kill()
    {
        using var process = Process.GetProcessById(Id);
        process.Kill();
    }
    public void Dispose() => handle.Dispose();
}
