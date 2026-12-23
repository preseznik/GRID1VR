using System.Text.Json;

namespace GRID1VR;

internal static class Program
{
    // Held while the launcher runs, so that the installer does not replace or remove it mid-session.
    public const string MutexName = "GRID1VR.Launcher";

    [STAThread]
    private static int Main(string[] args)
    {
        switch (args)
        {
            // --recover-all: puts back what any unfinished session left in a game folder (the uninstaller).
            // Exit code 0 when nothing is left pending.
            case ["--recover-all"]: return RecoverAll();
            // --guard ...: started by a session (GameSession.StartGuard), never by hand.
            case ["--guard", ..]: return GameSession.Guard(args[1..]);
            // --cleanup-plan <file> [game]: writes what Clean up would list; --cleanup-run <file> [game]: moves the
            // entries it ticks to the Recycle Bin and writes what it did; --cleanup-uninstall: the
            // uninstaller's, when the player chose to: session logs and downloaded installers.
            case ["--cleanup-plan" or "--cleanup-run", var file, ..] when args.Length <= 3:
                return CleanupCommand(args[0] == "--cleanup-run", file, args.Length == 3 ? args[2] : null);
            case ["--cleanup-uninstall"]:
                var plan = Cleanup.Plan(null, everything: true);
                return Cleanup.Run(plan.Items.Where(item => item.Ticked && item.Kind is CleanupKind.Installer or CleanupKind.Download or CleanupKind.SessionLogs),
                    null, everything: true).Problems.Count == 0 ? 0 : 3;
            // --runtimes <file>: writes what each VR runtime choice would use (support).
            case ["--runtimes", var file]:
                OpenXrRuntimes.OtherManifest = LauncherSettings.Load().OtherRuntimeManifest;
                File.WriteAllLines(file, OpenXrRuntimes.Choices.Select(choice => $"{OpenXrRuntimes.Label(choice)}: {OpenXrRuntimes.Describe(choice)}"));
                return 0;
        }
        using var mutex = new Mutex(false, MutexName);
        if (args is ["--launch" or "--no-ui", ..]) return Launch(args[1..]);
        return Wpf.LauncherApp.Run(args);
    }

    // --launch [--flat] [--game <folder>] [--runtime Default|VDXR|SteamVR|Oculus|Other]
    // [--runtime-manifest <json>] [--set <Setting>=<value>]...: one session without the window, with
    // the saved settings for the rest. --set changes a setting for this session only. Exit code: the
    // game's, 2 when VR did not start, 3 when the session could not start, 4 when GRID crashed.
    private static int Launch(string[] args)
    {
        var settings = LauncherSettings.Load();
        var vr = true;
        var game = settings.GameFolder ?? GameInstall.Detect();
        var runtime = settings.Runtime;
        OpenXrRuntimes.OtherManifest = settings.OtherRuntimeManifest;
        for (var i = 0; i < args.Length; ++i)
        {
            if (args[i] == "--flat") { vr = false; continue; }
            if (i + 1 == args.Length) return 3;
            var value = args[i + 1];
            switch (args[i++])
            {
                case "--game": game = value; break;
                case "--runtime":
                    if (OpenXrRuntimes.Choices.FirstOrDefault(c => c.Equals(value, StringComparison.OrdinalIgnoreCase)) is not { } choice) return 3;
                    runtime = choice;
                    break;
                case "--runtime-manifest": OpenXrRuntimes.OtherManifest = Path.GetFullPath(value); runtime = OpenXrRuntimes.Other; break;
                case "--set": if (!settings.SetOne(value)) return 3; break;
                default: return 3;
            }
        }
        if (game is null) return 3;
        try
        {
            var result = GameSession.RunAsync(SessionRequest.From(settings, game, vr, runtime), new Progress<SessionProgress>()).GetAwaiter().GetResult();
            // What the panel in the headset saved, as after a session from the window (not with --set).
            if (!args.Contains("--set") && settings.MergePanel()) settings.Save();
            return result.VrProblem is not null ? 2 : result.Crash is not null ? 4 : result.ExitCode;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.ComponentModel.Win32Exception) { return 3; }
    }

    private static int CleanupCommand(bool run, string file, string? game)
    {
        var plan = Cleanup.Plan(game);
        var lines = plan.Items.Select(item => $"{(item.Ticked ? "x" : " ")} {item.Kind} {item.Bytes} {item.Path} | {item.What}").Concat(plan.Notes.Select(note => "note: " + note)).ToList();
        var code = 0;
        if (run)
        {
            var result = Cleanup.Run(plan.Items.Where(item => item.Ticked), game);
            lines.Add($"moved {result.Moved} {result.Bytes}");
            lines.AddRange(result.Problems.Select(problem => "problem: " + problem));
            code = result.Problems.Count == 0 ? 0 : 3;
        }
        File.WriteAllLines(file, lines);
        return code;
    }

    private static int RecoverAll()
    {
        if (!Directory.Exists(SessionJournal.Folder)) return 0;
        var failed = 0;
        foreach (var path in Directory.GetFiles(SessionJournal.Folder, "*.json"))
        {
            try
            {
                var journal = JsonSerializer.Deserialize<SessionJournal>(File.ReadAllText(path));
                if (journal is null || !GameSession.Recover(journal.Game, out var kept) || kept.Count == 0) continue;
                ++failed; // left in place, and the journal kept
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException) { ++failed; }
        }
        return failed == 0 ? 0 : 1;
    }
}
