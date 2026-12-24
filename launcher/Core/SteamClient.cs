using System.Diagnostics;
using System.Globalization;
using Microsoft.Win32;

namespace GRID1VR;

// GRID from Steam is wrapped in SteamStub: as it starts it asks the Steam client whether it may run.
// So Steam has to be running and signed in first; the launcher starts it when it is not. Steam also has
// to start GRID: SteamStub looks for steam.exe in the folders above the game's own, and in a library on
// another drive it finds none and says "Application load error 5:0000065434".
internal static class SteamClient
{
    private const string ActiveProcess = @"Software\Valve\Steam\ActiveProcess";
    private static readonly TimeSpan StartWait = TimeSpan.FromSeconds(90), RunningWait = TimeSpan.FromSeconds(12);

    private static List<int> ProcessIds()
    {
        var processes = Process.GetProcessesByName("steam");
        var ids = processes.Select(p => p.Id).ToList();
        foreach (var process in processes) process.Dispose();
        return ids;
    }

    public static bool Running() => ProcessIds().Count > 0;

    // Steam writes the signed-in account's number here when it signs in, 0 before. A steam.exe that ran only
    // briefly can leave 0 behind while the Steam that runs is signed in: a number says yes, 0 nothing for sure.
    private static bool SignedIn() => Running() && Value("ActiveUser") is { } user && user != 0;

    private static int? Value(string name)
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(ActiveProcess);
            return key?.GetValue(name) is int value ? value : null;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Security.SecurityException) { return null; }
    }

    // Starts Steam when it is not running and waits until somebody is signed in. Null when GRID can
    // start, else why not. Waiting ends early when cancelled (also null: the caller looks at its token).
    public static string? Ensure(Action<string> note, Action<string> report, CancellationToken cancel)
    {
        var running = Running();
        if (!running)
        {
            if (SteamLibrary.SteamClient() is not { } client) return "Steam is not installed on this PC, and GRID from Steam does not start without it.";
            report("Starting Steam…");
            note($"Steam is not running; starting {client}.");
            try
            {
                var start = new ProcessStartInfo(client) { UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(client)! };
                start.ArgumentList.Add("-silent");
                using var process = Process.Start(start);
            }
            catch (Exception error) when (error is IOException or System.ComponentModel.Win32Exception)
            {
                return "Steam did not start: " + error.Message;
            }
        }
        if (AwaitSignIn(running, SignedIn, running ? RunningWait : StartWait, note, report, cancel) is { } problem) return problem;
        if (!cancel.IsCancellationRequested && RepairProcessId() is { } repaired) note(repaired);
        return null;
    }

    // A Steam that was running already gets asked to start GRID even when nobody seems to be signed in: it
    // shows its own window for that if it has to, and starts GRID afterwards.
    internal static string? AwaitSignIn(bool wasRunning, Func<bool> signedIn, TimeSpan patience, Action<string> note, Action<string> report, CancellationToken cancel)
    {
        var waited = Stopwatch.StartNew();
        var told = false;
        while (!signedIn())
        {
            if (cancel.IsCancellationRequested) return null;
            if (waited.Elapsed > patience)
            {
                if (!wasRunning) return "Nobody is signed in to Steam. Sign in to Steam, then launch again.";
                note("Steam runs, but its registry entry names nobody as signed in; asking it to start GRID all the same.");
                return null;
            }
            if (!told && waited.Elapsed > TimeSpan.FromSeconds(3)) { told = true; report("Waiting for Steam to sign in…"); }
            Thread.Sleep(250);
        }
        if (waited.Elapsed > TimeSpan.FromSeconds(1)) note($"Steam is signed in after {waited.Elapsed.TotalSeconds:0.0} s.");
        return null;
    }

    // Has Steam start a game, as its Play button does. Null when Steam was asked, else why not.
    public static string? Launch(int app, Action<string> note)
    {
        if (SteamLibrary.SteamClient() is not { } client) return "Steam is not installed on this PC, and GRID from Steam does not start without it.";
        try
        {
            var start = new ProcessStartInfo(client) { UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(client)! };
            start.ArgumentList.Add("-applaunch");
            start.ArgumentList.Add(app.ToString(CultureInfo.InvariantCulture));
            using var process = Process.Start(start);
            note($"Asked Steam to start GRID ({client} -applaunch {app}).");
            return null;
        }
        catch (Exception error) when (error is IOException or System.ComponentModel.Win32Exception) { return "Steam did not start GRID: " + error.Message; }
    }

    // SteamStub looks Steam up by the process id in the registry. A steam.exe that ran only briefly (a
    // steam:// link) can leave its own id there; SteamStub then finds no Steam and hands every start
    // back to it (rFactor1VR's finding). An id that is not the one running Steam is set to it.
    internal static int? ProcessIdRepair(int? registered, IReadOnlyCollection<int> running) =>
        running.Count == 1 && registered != running.First() ? running.First() : null;

    private static string? RepairProcessId()
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(ActiveProcess, writable: true);
            if (key is null) return null;
            var registered = key.GetValue("pid") is int value ? value : (int?)null;
            if (ProcessIdRepair(registered, ProcessIds()) is not { } pid) return null;
            key.SetValue("pid", pid, RegistryValueKind.DWord);
            return $"Steam's process id in the registry was {registered?.ToString(CultureInfo.InvariantCulture) ?? "missing"}, not the running Steam's; set it to {pid}, so that GRID finds Steam.";
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Security.SecurityException) { return null; }
    }
}
