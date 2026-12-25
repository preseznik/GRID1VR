// SteamVR opens its dashboard as it starts, and a game that was not started from the dashboard leaves it open: it
// would stand over the race, and closing it takes a VR controller. GRID's OpenXR session tells: its picture is
// shown, but the focus stays with the dashboard. Then SteamVR's own command line closes it, as GRID's picture
// comes to the headset. A dashboard that the player opens later stays open.
using System.Diagnostics;
using System.Globalization;

namespace GRID1VR;

internal static class SteamVrDashboard
{
    private const string State = "XR session state "; // the renderer writes each one down
    private const int Shown = 4, Focused = 5;         // XrSessionState
    private const int Tries = 3;

    // How long the focus may take when nothing is in the way.
    internal static TimeSpan Patience { get; set; } = TimeSpan.FromSeconds(3);
    // Closes it: null, or why not. The tests have one of their own.
    internal static Func<string, string?> Close { get; set; } = Command;

    // Beside a GRID that has just been started, until its session has the focus. log: the renderer's so far.
    public static async Task Watch(string runtime, Func<string[]> log, Action<string> note, CancellationToken over)
    {
        if (OpenXrRuntimes.SteamVrFolder(OpenXrRuntimes.EffectiveManifest(runtime)) is not { } folder) return;
        var before = States(log()).Count; // of a GRID that ran before in this session
        var shown = new Stopwatch();
        var (tries, asked, seen, told) = (0, false, 0, false);
        while (true)
        {
            var states = States(log()).Skip(before).ToList();
            if (states.Contains(Focused))
            {
                if (asked) note("SteamVR's dashboard was open over GRID: closed.");
                return;
            }
            // Anything new, as when the headset is put on, is a new beginning.
            if (states.Count != seen) (seen, tries) = (states.Count, 0);
            if (states.LastOrDefault() == Shown && tries <= Tries) shown.Start(); else shown.Reset();
            if (shown.Elapsed >= Patience)
            {
                var problem = tries++ < Tries ? Close(folder) : "it stays open.";
                asked = true;
                shown.Restart();
                if (problem is not null && !told) note($"SteamVR's dashboard is open over GRID, and could not be closed: {problem}");
                told |= problem is not null;
            }
            try { await Task.Delay(tries > Tries ? Patience : Patience / 6, over); } catch (OperationCanceledException) { return; }
        }
    }

    private static List<int> States(string[] log) => [.. log
        .Select(line => line.IndexOf(State, StringComparison.Ordinal) is >= 0 and var at && int.TryParse(line.AsSpan(at + State.Length).Trim(), CultureInfo.InvariantCulture, out var state) ? state : 0)
        .Where(state => state > 0)];

    private static string? Command(string folder)
    {
        try
        {
            using var command = Process.Start(new ProcessStartInfo(Path.Combine(folder, @"bin\win64\vrcmd.exe"), "--hidedashboard") { UseShellExecute = false, CreateNoWindow = true });
            if (command is null) return "SteamVR's vrcmd.exe did not start.";
            if (command.WaitForExit(TimeSpan.FromSeconds(10))) return null;
            command.Kill();
            return "SteamVR's vrcmd.exe did not end.";
        }
        catch (Exception error) when (error is System.ComponentModel.Win32Exception or InvalidOperationException) { return error.Message; }
    }
}
