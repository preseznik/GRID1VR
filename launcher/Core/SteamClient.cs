using System.Diagnostics;
using System.Globalization;
using Microsoft.Win32;

namespace GRID1VR;

// GRID from Steam is wrapped in SteamStub: as it starts it asks the Steam client whether it may run.
// So Steam has to be running and signed in first; the launcher starts it when it is not.
internal static class SteamClient
{
    private const string ActiveProcess = @"Software\Valve\Steam\ActiveProcess";
    public static readonly TimeSpan StartWait = TimeSpan.FromSeconds(90);

    private static List<int> ProcessIds()
    {
        var processes = Process.GetProcessesByName("steam");
        var ids = processes.Select(p => p.Id).ToList();
        foreach (var process in processes) process.Dispose();
        return ids;
    }

    public static bool Running() => ProcessIds().Count > 0;

    // Steam keeps the signed-in account's number here, 0 while nobody is signed in.
    public static bool SignedIn() => Running() && Value("ActiveUser") is { } user && user != 0;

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
        if (!Running())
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
        var waited = Stopwatch.StartNew();
        var told = false;
        while (!SignedIn())
        {
            if (cancel.IsCancellationRequested) return null;
            if (waited.Elapsed > StartWait) return "Nobody is signed in to Steam. Sign in to Steam, then launch again.";
            if (!told && waited.Elapsed > TimeSpan.FromSeconds(3)) { told = true; report("Waiting for Steam to sign in…"); }
            Thread.Sleep(250);
        }
        if (waited.Elapsed > TimeSpan.FromSeconds(1)) note($"Steam is signed in after {waited.Elapsed.TotalSeconds:0.0} s.");
        if (RepairProcessId() is { } repaired) note(repaired);
        return null;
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
            return $"Steam's process id in the registry was {registered?.ToString(CultureInfo.InvariantCulture) ?? "missing"}, not the running Steam's; set it to {pid}, so that GRID starts here and not through Steam.";
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Security.SecurityException) { return null; }
    }
}
