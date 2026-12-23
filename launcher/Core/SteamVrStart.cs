// Launch VR starts SteamVR first when SteamVR is the session's runtime (chosen in the launcher, or this
// PC's default) and it is not running, and waits for its compositor: the headset is then ready when
// GRID asks for it, as with other VR mods. Nothing happens for other runtimes.
using System.Diagnostics;

namespace GRID1VR;

internal static class SteamVrStart
{
    internal static readonly TimeSpan Timeout = TimeSpan.FromSeconds(60);

    public static bool Running() => Exists("vrserver");
    private static bool Ready() => Exists("vrcompositor");

    private static bool Exists(string name)
    {
        var processes = Process.GetProcessesByName(name);
        foreach (var process in processes) process.Dispose();
        return processes.Length > 0;
    }

    // SteamVR's own starter in its folder (64-bit first), or null.
    public static string? Starter(string folder) =>
        new[] { @"bin\win64\vrstartup.exe", @"bin\win32\vrstartup.exe" }.Select(part => Path.Combine(folder, part)).FirstOrDefault(File.Exists);

    // Does nothing unless the runtime is SteamVR and SteamVR is not running; true when it started it.
    // status shows in the launcher.
    public static bool Ensure(string runtime, Action<string> note, Action<string> status, CancellationToken cancel = default)
    {
        if (OpenXrRuntimes.SteamVrFolder(OpenXrRuntimes.EffectiveManifest(runtime)) is not { } folder) return false;
        if (Running()) { note("SteamVR is already running."); return false; }
        if (Starter(folder) is not { } starter)
        {
            note($"SteamVR is not running, and its vrstartup.exe is not in {folder}: GRID's VR start has to start it.");
            return false;
        }
        status("Starting SteamVR…");
        note($"Starting SteamVR: {starter}");
        try
        {
            using var process = Process.Start(new ProcessStartInfo(starter) { WorkingDirectory = Path.GetDirectoryName(starter)!, UseShellExecute = false });
        }
        catch (Exception error) when (error is System.ComponentModel.Win32Exception or IOException)
        {
            note("SteamVR did not start: " + error.Message);
            return false;
        }
        var waited = Stopwatch.StartNew();
        while (!Ready() && waited.Elapsed < Timeout && !cancel.IsCancellationRequested) Thread.Sleep(500);
        note(Ready() ? $"SteamVR is up after {waited.Elapsed.TotalSeconds:0.0} s."
            : $"SteamVR's compositor did not start within {Timeout.TotalSeconds:0} s (is the headset connected and on?); starting GRID anyway.");
        return true;
    }
}
