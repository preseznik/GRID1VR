using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

namespace GRID1VR;

internal sealed record SessionRequest(string Game, bool Vr, string Runtime, IReadOnlyDictionary<string, string> Renderer, string VrQuality, int Msaa)
{
    public MonitorVideoChoice? Monitor { get; init; } // monitor sessions: what to write into GRID's own settings first
    public DrivingControls Controls { get; init; } = new();
    public IReadOnlyDictionary<string, string> Telemetry { get; init; } = new Dictionary<string, string>(); // GRID's settings for it

    public static SessionRequest From(LauncherSettings settings, string game, bool vr, string? runtime = null)
    {
        var controls = DrivingControls.Load();
        var renderer = vr ? settings.RendererEnvironment() : settings.SharedEnvironment();
        if (controls.FromProfile() is { Length: > 0 } axes) renderer["GRID1VR_AXES"] = axes;
        if (settings.StartInRace && RaceDay.For(game).Choose(settings) is { } race) renderer["GRID1VR_RACE"] = race.Environment;
        return new(game, vr, runtime ?? settings.Runtime, renderer, settings.VrQuality, settings.Msaa)
        {
            Monitor = vr ? null : MonitorVideoChoice.From(settings),
            Controls = controls,
            Telemetry = settings.TelemetryValues(),
        };
    }
}

// Where a launch stands; the launcher shows the steps up to Running with the time each took.
internal enum SessionStage { Checking, Steam, Headset, Files, Starting, Running, Restoring }
internal sealed record SessionProgress(SessionStage Stage, string Text);

// How a session ended. VrProblem: why there was no VR; Crash: a sentence naming the crash report, or why
// GRID closed itself; Unused: settings the player chose that GRID did not get; Kept: what could not be put back.
internal sealed record SessionResult(int ExitCode, string? VrProblem, string? Crash, IReadOnlyList<string> Kept)
{
    public string? Unused { get; init; }
    public bool Fine => VrProblem is null && Crash is null && Unused is null && Kept.Count == 0;

    public string Outcome => string.Join(" ", new[]
    {
        VrProblem, Crash, Unused, Kept.Count > 0 ? string.Join(" ", Kept) : "The original files are back.",
    }.Where(part => part is not null));
}

// One play session: put the renderer into the game folder, start grid.exe with the renderer's
// settings, wait for it to close, and take everything out again. The journal is written before each
// change, so a crash, a power cut or a killed launcher can always be undone (SessionJournal.cs).
internal static class GameSession
{
    public const string ProxyName = "d3d9.dll";
    // The renderer's settings, next to grid.exe: a GRID that Steam starts has none of this launcher's
    // environment (src/session_file.cpp).
    public const string EnvironmentFile = "GRID1VR_Session.env";
    private const string LauncherExe = "GRID1VR.exe"; // the only name session_file.cpp accepts as the file's writer

    // How long Steam gets to start GRID, and when the player is told to look at Steam. Before the first start of a
    // GRID that has just been installed Steam runs OpenAL's setup, which waits for the player.
    internal static TimeSpan SteamStartWait { get; set; } = TimeSpan.FromMinutes(5);
    internal static TimeSpan SteamQuiet { get; set; } = TimeSpan.FromSeconds(15);
    // A GRID that ends within the window without having drawn has not really started: one started here was
    // handed to Steam by SteamStub, or what protects another copy starts the game as a second program.
    private static readonly TimeSpan HandOffWindow = TimeSpan.FromSeconds(8), SecondStart = TimeSpan.FromSeconds(5);
    // GRID ends and starts itself again after some changes to its graphics options. The new copy is there
    // before the old one has ended.
    private static readonly TimeSpan RestartWait = TimeSpan.FromMilliseconds(600);
    // As long there may be a second process of it for a moment while it shuts down.
    internal static TimeSpan ShutdownWait { get; set; } = TimeSpan.FromSeconds(10);

    // What a session asks of Steam: to be running and signed in, and to start GRID. The tests have a Steam of their own.
    internal sealed record SteamCalls(Func<Action<string>, Action<string>, CancellationToken, string?> Ensure, Func<int, Action<string>, string?> Launch);
    internal static SteamCalls Steam { get; set; } = new(SteamClient.Ensure, SteamClient.Launch);

    // What a VR session needs of GRID's own settings: its picture is copied to the headset from a
    // window, and the monitor's refresh must not hold the headset's back.
    internal static readonly IReadOnlyDictionary<string, string> VrValues = new Dictionary<string, string>
    {
        ["resolution@fullscreen"] = "false", ["resolution@vsync"] = "0",
    };

    // The mirrors' picture has 512 by 128 pixels in GRID. A mirror in the cockpit shows half of it or a little
    // more, on 350 to 500 of the headset's pixels: in VR it is twice as fine. A player's own larger one stays.
    internal static void FinerMirrors(Dictionary<string, string> changes, HardwareSettings? settings)
    {
        const int width = 1024, height = 256;
        var larger = int.TryParse(settings?["mirrors@width"], out var own) && own >= width;
        foreach (var (key, value) in new[] { ("mirrors@width", width), ("mirrors@height", height) })
            if (larger) changes.Remove(key);
            else changes[key] = value.ToString(CultureInfo.InvariantCulture);
    }

    public static string LogDirectory => Path.Combine(AppData.Root, "logs");

    // The renderer shipped next to the launcher (renderer\d3d9.dll), or null.
    public static string? ProxySource()
    {
        var path = Path.Combine(AppContext.BaseDirectory, "renderer", ProxyName);
        return File.Exists(path) ? path : null;
    }

    // The renderer in a game folder is GRID 1 VR's, of whatever version, by what it says of itself.
    public static bool IsOwn(string renderer)
    {
        try { return FileVersionInfo.GetVersionInfo(renderer) is { ProductName: "GRID 1 VR", OriginalFilename: ProxyName }; }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return false; }
    }

    // An earlier session is not put back yet: this folder's first, or another's, unless what is left of that is on a drive
    // that is not connected.
    public static SessionJournal? Unfinished(string game)
    {
        var here = SessionJournal.PathFor(game);
        return SessionJournal.All(game).Where(journal => !journal.Away || SessionJournal.PathFor(journal.Game) == here).MaxBy(journal => SessionJournal.PathFor(journal.Game) == here);
    }
    public static bool Pending(string game) => Unfinished(game) is not null;

    // GRID runs in a session that is to be put back.
    internal sealed class StillRunningException(string game) : IOException($"GRID is still running from {game}. Close it first, then restore the original files.");

    // Puts back what earlier sessions left (crash, killed launcher), wherever GRID was then: GRID's folder may have moved
    // since, its settings in Documents are the same. False when nothing was pending. game: the folder it is in now.
    public static bool Recover(string? game, out IReadOnlyList<string> kept, List<string>? notes = null)
    {
        var pending = SessionJournal.All(game);
        foreach (var journal in pending) AwaitOwner(journal.Game);
        using var alone = SessionJournal.Alone();
        var journals = SessionJournal.All(game);
        if (journals.FirstOrDefault(journal => GameInstall.IsRunning(journal.Game)) is { } running) throw new StillRunningException(running.Game);
        kept = [.. journals.SelectMany(journal => journal.Restore(notes, late: true))];
        return pending.Count > 0 || journals.Count > 0;
    }

    // Those who still see to that folder's session put its files back themselves, once GRID has run.
    private static void AwaitOwner(string game)
    {
        for (var clock = Stopwatch.StartNew(); SessionJournal.Held(game) && SessionJournal.Load(game) is { } journal; Thread.Sleep(100))
        {
            if (GameInstall.IsRunning(game)) throw new StillRunningException(game);
            // The guard of a launcher that was ended just then sees within two seconds that no GRID comes.
            if (journal.ProcessId == 0 && clock.Elapsed > TimeSpan.FromSeconds(5)) throw new IOException(StartingElsewhere);
            if (clock.Elapsed > TimeSpan.FromSeconds(30)) throw new IOException("GRID 1 VR still puts the files of another session back. Try again in a moment.");
        }
    }
    private const string StartingElsewhere = "Another GRID 1 VR is starting GRID right now. Wait until GRID runs.";

    // The log folder of the VR session this launcher runs now (null: none), and what was asked for it.
    public static string? RunningVr { get; private set; }
    private static SessionRequest? asked;

    // Why GRID runs without VR by now, for the player: null while it has it, "" once the player stopped it.
    // folder: the running session's logs. runtime: what is chosen for VR, for a session an earlier launcher started.
    public static string? VrEnded(string folder, string runtime)
    {
        var lines = ProxyLog(folder);
        if (lines.Any(line => line.Contains("VR: Stop VR from the launcher", StringComparison.Ordinal))) return "";
        return folder == RunningVr && asked is { } request ? VrProblem(lines, request.Runtime, request.Renderer) : VrProblem(lines, runtime, new Dictionary<string, string>(), []);
    }

    // The same for a session an earlier launcher started and GRID still runs in: its journal knows it.
    public static string? VrFolder(string game)
    {
        if (RunningVr is { } own) return own;
        try
        {
            return SessionJournal.Load(game) is { Vr: true, ProcessId: > 0 } journal && GameInstall.RunningProcess(game) == journal.ProcessId ? journal.LogFolder : null;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Text.Json.JsonException) { return null; }
    }

    // Asks the running VR session to let the headset go while the game goes on ("vr-stop"), or to
    // switch the race between 3D and the flat screen ("vr-toggle"). False when no VR session runs.
    public static bool Request(string game, string what)
    {
        if (VrFolder(game) is not { } folder || what is not ("vr-stop" or "vr-toggle")) return false;
        try { File.WriteAllText(Path.Combine(folder, what + ".request"), ""); return true; }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return false; }
    }

    // End session: asks the GRID this folder's session started to close, and ends it when it has not
    // after the grace period. Only that process, checked by its path, is ever ended.
    private static volatile int ending; // that process
    public static async Task<bool> EndAsync(string game, TimeSpan grace)
    {
        SessionJournal? journal;
        try { journal = SessionJournal.Load(game); }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Text.Json.JsonException) { return false; }
        if (journal is not { ProcessId: > 0 } || GameInstall.RunningProcess(game) != journal.ProcessId) return false;
        try
        {
            using var process = Process.GetProcessById(journal.ProcessId);
            ending = process.Id;
            using var timeout = new CancellationTokenSource(grace);
            try
            {
                while (!process.CloseMainWindow() && !process.HasExited) await Task.Delay(250, timeout.Token); // it has no window yet
                await process.WaitForExitAsync(timeout.Token);
            }
            catch (OperationCanceledException) { process.Kill(); await process.WaitForExitAsync(CancellationToken.None); }
            // Closed in the middle of a change to its graphics options it starts itself again: that copy goes too.
            using var copy = await GameInstall.NextCopy(game, process.Id, RestartWait);
            copy?.Kill();
            return true;
        }
        catch (Exception error) when (error is ArgumentException or InvalidOperationException or System.ComponentModel.Win32Exception) { return false; }
    }

    // Cancelling works until GRID starts; after that the game's own exit (or EndAsync) ends the session.
    public static async Task<SessionResult> RunAsync(SessionRequest request, IProgress<SessionProgress> status, CancellationToken cancel = default)
    {
        void Report(SessionStage stage, string text) => status.Report(new(stage, text));
        Report(SessionStage.Checking, "Checking the game…");
        var game = Path.GetFullPath(request.Game);
        if (!GameInstall.LooksLikeGame(game)) throw new IOException($"Race Driver: GRID is not in {game}.");
        if (GameInstall.IsRunning(game)) throw new IOException("GRID is already running from this folder.");
        var proxy = ProxySource() ?? throw new IOException(@"The renderer (renderer\d3d9.dll) is missing next to GRID1VR.exe. Reinstall GRID 1 VR.");
        if (request.Vr && OpenXrRuntimes.Problem(request.Runtime) is { } runtimeProblem) throw new IOException(runtimeProblem);

        var pruned = LogCleanup.Prune(LogDirectory, DateTime.Now);
        string logFolder;
        var started = DateTime.Now;
        do logFolder = Path.Combine(LogDirectory, $"{started:yyyyMMdd-HHmmss}-{(request.Vr ? "vr" : "flat")}"); // each session its own, also when tried again at once
        while (Directory.Exists(logFolder) && (started = started.AddSeconds(1)) != default);
        Directory.CreateDirectory(logFolder);
        using var log = new StreamWriter(Path.Combine(logFolder, "launcher.log")) { AutoFlush = true };
        void Note(string text) { lock (log) log.WriteLine($"{DateTime.Now:HH:mm:ss.fff} {text}"); }
        Note($"GRID 1 VR {Updates.CurrentVersion}, session for {game}, {(request.Vr ? "VR" : "monitor")}");
        if (pruned.Count > 0) Note($"Removed {pruned.Count} old session log folder(s) and crash dumps: {string.Join(", ", pruned)}");
        try { return await RunAsync(request, game, proxy, logFolder, Report, Note, cancel); }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.ComponentModel.Win32Exception or OperationCanceledException)
        {
            Note(error is OperationCanceledException ? "Cancelled before GRID started." : "Failed: " + error.Message);
            throw;
        }
    }

    private static async Task<SessionResult> RunAsync(SessionRequest request, string game, string proxy, string logFolder,
        Action<SessionStage, string> report, Action<string> note, CancellationToken cancel)
    {
        var notes = new List<string>();
        IReadOnlyList<string> leftovers = [];
        if (await Task.Run(() => Recover(game, out leftovers, notes), CancellationToken.None))
        {
            note("Restored what an earlier session left first.");
            foreach (var line in notes.Concat(leftovers)) note("  " + line);
        }
        // What is still open would pass for what was there before this session. SteamVR's switch is taken over into its journal.
        var here = SessionJournal.PathFor(game);
        if (SessionJournal.All(game).Any(journal => journal.Settings.Count > 0 && !journal.Away || (journal.Settings.Count > 0 || journal.Files.Count > 0) && SessionJournal.PathFor(journal.Game) == here))
            throw new IOException("An earlier session is not put back yet, so GRID was not started. " + string.Join(" ", leftovers));
        var (build, hash) = await Task.Run(() => (GameInstall.Build(game, out var hash), hash), cancel);
        note($"{GameInstall.ExeName} sha256 {hash}: GRID {build.Name}");
        if (build.Vr == VrSupport.No && request.Vr) throw new IOException(GameInstall.OtherVersionText);
        var target = SessionJournal.CheckRelative(game, ProxyName);
        void NoOther()
        {
            if (File.Exists(target) && !IsOwn(target))
                throw new IOException($"Another {ProxyName} is in the game folder, probably from another mod. Move {target} out of the folder, then launch again.");
        }
        NoOther();

        // Steam starts the copy it installed; any other is started here.
        var throughSteam = build.Steam && GameInstall.InSteamLibrary(game);
        if (build.Steam && !throughSteam && !SteamLibrary.ClientAbove(game))
            throw new IOException($"This is GRID's Steam version, but {game} is not where Steam installed it, and it starts from nowhere else. Choose the folder in your Steam library.");
        if (build.Steam)
        {
            report(SessionStage.Steam, "Checking Steam…");
            if (await Task.Run(() => Steam.Ensure(note, text => report(SessionStage.Steam, text), cancel)) is { } steamProblem) throw new IOException(steamProblem);
            cancel.ThrowIfCancellationRequested();
        }
        if (request.Vr)
        {
            report(SessionStage.Headset, "Checking the headset's software…");
            note("VR runtime: " + OpenXrRuntimes.Describe(request.Runtime));
            await Task.Run(() => SteamVrStart.Ensure(request.Runtime, note, text => report(SessionStage.Headset, text), cancel));
            cancel.ThrowIfCancellationRequested();
        }

        report(SessionStage.Files, "Preparing the game folder…");
        // An oversized NVIDIA shader cache leaves the 32-bit game no room for a race (ShaderCache.cs).
        if (ShaderCache.Clear(ShaderCache.Folders()) is var cleared and > 0)
            note($"Removed {cleared} oversized NVIDIA shader cache file(s) of GRID; the driver builds it again.");

        // The renderer's settings: in the game's environment, and in the file for a game Steam starts.
        var environment = SessionEnvironment(request, logFolder);
        // The driving controls: GRID's files with them in, which the renderer gives GRID for its own.
        var lines = new List<string>();
        foreach (var (name, text) in request.Controls.SessionFiles(game, lines) ?? [])
        {
            var copies = environment["GRID1VR_FILES"] = Path.Combine(logFolder, "files");
            var copy = Path.Combine(copies, name);
            Directory.CreateDirectory(Path.GetDirectoryName(copy)!);
            File.WriteAllText(copy, text, new UTF8Encoding(false));
        }
        foreach (var line in lines) note(line);
        // The names of GRID's cars, for the seat page of the panel in the headset.
        if (request.Vr) File.WriteAllLines(Path.Combine(logFolder, "cars.txt"), GameLists.For(game).Cars.Select(car => $"{car.Folder}={car.Name}"));
        var file = EnvironmentBytes(environment, Environment.ProcessId);
        var renderer = File.ReadAllBytes(proxy);
        var files = new List<JournalFile> { new(ProxyName, Hash(renderer)), new(EnvironmentFile, Hash(file)) };
        var changes = request.Vr ? VrSettings(request, game, note) : [];
        foreach (var (key, value) in request.Telemetry) changes[key] = value;
        var settings = HardwareSettings.Load();
        if (settings is null) note($"GRID has not written its settings yet ({HardwareSettings.DefaultPath}): it starts with its own.");
        if (request.Vr && settings?.Resolution is { } size) MonitorVideo.Confirm(changes, size.Width, size.Height);
        if (request.Vr) FinerMirrors(changes, settings);
        // Monitor video: written as if chosen in GRID's options, so it stays after the session.
        var unused = !request.Vr && settings is not null && request.Monitor is { } monitor ? ApplyMonitorVideo(settings, game, monitor, note) : null;
        var originals = settings?.Read(changes.Keys) ?? [];
        var journal = new SessionJournal(game, DateTime.UtcNow, request.Vr, logFolder, files, originals, originals.Count > 0 ? HardwareSettings.DefaultPath : null)
        {
            Written = originals.Keys.ToDictionary(key => key, key => changes[key]),
        };
        IDisposable? held = null;
        var restored = true; // nothing to put back yet
        async Task<IReadOnlyList<string>> Restore()
        {
            restored = true;
            return await RestoreAsync(journal, report, note);
        }
        void InGameFolder(Action act)
        {
            try { act(); }
            catch (UnauthorizedAccessException error)
            {
                note(error.Message);
                throw new IOException($"Windows does not let GRID 1 VR write into the game folder, {game}. " + (FolderAccess.CanAdd(game)
                    ? "Controlled folder access in Windows Security stops it: allow GRID1VR.exe there, then launch again."
                    : "Click Allow in GRID 1 VR's window, then launch again."));
            }
        }
        void Place()
        {
            using var alone = SessionJournal.Alone();
            var earlier = SessionJournal.Load(game);
            if (earlier is { Files.Count: > 0 } || SessionJournal.Held(game)) throw new IOException(StartingElsewhere);
            NoOther();
            if (File.Exists(target))
            {
                InGameFolder(() => File.Delete(target));
                note($"Removed an earlier {ProxyName} of GRID 1 VR's own from the game folder.");
            }
            held = SessionJournal.Hold(game);
            journal = journal with { Theater = earlier?.Theater };
            journal.Save(); // before the files, so a crash in between is still undone
            restored = false;
            InGameFolder(() =>
            {
                SessionJournal.WriteAtomically(target, renderer, replace: false);
                SessionJournal.WriteAtomically(SessionJournal.CheckRelative(game, EnvironmentFile), file);
            });
            note($"Placed {ProxyName} and {EnvironmentFile}.");
            if (settings is not null && originals.Count > 0)
            {
                foreach (var key in originals.Keys) settings.Set(key, changes[key]);
                settings.Save();
                note("GRID's settings for this session: " + string.Join(", ",
                    originals.Where(o => o.Value != changes[o.Key]).Select(o => $"{o.Key} {o.Value} -> {changes[o.Key]}").DefaultIfEmpty("already right")));
            }
        }
        try
        {
            await Task.Run(Place, CancellationToken.None);
            foreach (var key in settings is null ? [] : changes.Keys.Except(originals.Keys)) note($"GRID's settings file has no {key}: left out.");
            if (request.Vr && await Task.Run(() => SteamVrTheater.Find(request.Runtime, note)) is { } theater)
            {
                journal = journal with { Theater = theater };
                journal.Save(); // before the change, here too
                note(await Task.Run(theater.Off) is { } stays ? "SteamVR's theater screen for games stays as it is: " + stays
                    : "SteamVR's theater screen for games is off for this session: it would open over GRID.");
            }
            cancel.ThrowIfCancellationRequested();

            StartGuard(game, journal.StartedUtc, logFolder, note);
            report(SessionStage.Starting, throughSteam ? "Steam is starting GRID…" : "Starting GRID…");
            var process = throughSteam ? await SteamStart(game, text => report(SessionStage.Starting, text), note, cancel)
                                       : StartHere(game, environment);
            try
            {
                if (request.Vr) (asked, RunningVr) = (request, logFolder);
                for (var copies = 1; ; ++copies)
                {
                    var clock = Stopwatch.StartNew();
                    note($"GRID runs as process {process.Id}.");
                    journal = journal with { ProcessId = process.Id };
                    journal.Save();
                    report(SessionStage.Running, "GRID is running. Quit the game as usual to finish.");
                    using (var over = new CancellationTokenSource())
                    {
                        var dashboard = request.Vr ? Task.Run(() => SteamVrDashboard.Watch(request.Runtime, () => ProxyLog(logFolder), note, over.Token), CancellationToken.None) : Task.CompletedTask;
                        await process.Ended();
                        over.Cancel();
                        await dashboard;
                    }
                    var code = process.ExitCode;
                    note($"GRID exited with code {code} after {clock.Elapsed.TotalSeconds:0} s.");
                    var next = await GameInstall.NextCopy(game, process.Id, RestartWait);
                    if (next is not null) note("GRID started itself again.");
                    else if (copies == 1 && ending != process.Id && clock.Elapsed < HandOffWindow && !GameReached(logFolder))
                    {
                        if (throughSteam) throw new IOException($"GRID closed at once (exit code {code}). Start it once from Steam to see what is wrong; Open logs has the details.");
                        note(build.Steam ? "GRID closed at once, as when SteamStub hands the start to Steam; waiting for the GRID Steam starts." : "GRID closed at once; waiting for a second one.");
                        report(SessionStage.Starting, build.Steam ? "Steam is starting GRID…" : "Waiting for GRID…");
                        journal = journal with { ProcessId = 0 }; // it is yet to come
                        journal.Save();
                        next = build.Steam ? await FromSteam(game, process.Id, text => report(SessionStage.Starting, text), cancel) : await GameInstall.NextCopy(game, process.Id, SecondStart, cancel);
                        if (next is null) cancel.ThrowIfCancellationRequested();
                        if (next is null) throw new IOException(build.Steam ? $"GRID closed at once (exit code {code}) and Steam did not start it. Start GRID once from Steam, then launch again. Open logs has the details."
                            : $"GRID closed at once (exit code {code}). Start it once without GRID 1 VR to see what is wrong; Open logs has the details.");
                    }
                    if (next is null) break;
                    process.Dispose();
                    process = next;
                }
                var problem = Problem(request, logFolder, target);
                if (problem is not null) note(problem);
                var crash = CrashNote(logFolder) ?? QuitNote(ProxyLog(logFolder)) ?? ErrorNote(process.ExitCode, ProxyLog(logFolder));
                if (crash is not null) note(crash);
                return new SessionResult(process.ExitCode, problem, crash, await Restore()) { Unused = unused };
            }
            finally
            {
                RunningVr = null;
                process.Dispose();
            }
        }
        catch (Exception error) when (!restored) // a failed or cancelled start
        {
            if (await Restore() is not { Count: > 0 } kept) throw;
            throw new IOException($"{(error is OperationCanceledException ? "Launch cancelled." : error.Message)} {string.Join(" ", kept)}", error);
        }
        finally { held?.Dispose(); }
    }

    private static RunningGame StartHere(string game, Dictionary<string, string> environment)
    {
        try
        {
            using var process = Process.Start(StartInfo(game, environment));
            return (process is null ? null : RunningGame.Of(process.Id)) ?? throw new IOException("GRID did not start.");
        }
        catch (System.ComponentModel.Win32Exception error) when (error.NativeErrorCode == 740) // elevation required
        {
            throw new IOException("Windows starts this GRID as administrator only, and the headset's software may not reach it then. Right-click grid.exe, choose Properties and Compatibility, untick \"Run this program as an administrator\", then launch again.");
        }
    }

    private static ProcessStartInfo StartInfo(string game, Dictionary<string, string> environment)
    {
        var start = new ProcessStartInfo(GameInstall.ExePath(game)) { WorkingDirectory = game, UseShellExecute = false };
        // Only this session's values, not what the launcher itself was started with.
        foreach (var name in start.Environment.Keys.Where(name => name.StartsWith("GRID1VR_", StringComparison.OrdinalIgnoreCase)).ToList()) start.Environment.Remove(name);
        start.Environment.Remove("__COMPAT_LAYER");
        foreach (var (name, value) in environment) start.Environment[name] = value;
        // SteamStub needs the game's id when Steam itself did not start it.
        start.Environment["SteamAppId"] = start.Environment["SteamGameId"] = GameInstall.SteamAppId.ToString(CultureInfo.InvariantCulture);
        return start;
    }

    private static async Task<IReadOnlyList<string>> RestoreAsync(SessionJournal journal, Action<SessionStage, string> report, Action<string> note)
    {
        const string restoring = "Restoring the original files…";
        report(SessionStage.Restoring, restoring);
        for (var clock = Stopwatch.StartNew(); clock.Elapsed < ShutdownWait && GameInstall.IsRunning(journal.Game);) await Task.Delay(200);
        // One that stays is GRID all the same, as when Steam goes on with a start that was cancelled here.
        while (await GameInstall.NextCopy(journal.Game, -1, TimeSpan.Zero) is { } still)
        {
            using (still)
            {
                note($"GRID runs as process {still.Id}.");
                journal = journal with { ProcessId = still.Id };
                journal.Save();
                report(SessionStage.Running, "GRID is running. Quit the game as usual to finish.");
                await still.Ended();
            }
            report(SessionStage.Restoring, restoring);
            await Task.Delay(RestartWait);
        }
        var notes = new List<string>();
        var kept = await Task.Run(() =>
        {
            using var alone = SessionJournal.Alone();
            return journal.Restore(notes);
        });
        foreach (var line in notes.Concat(kept)) note(line);
        note(kept.Count == 0 ? "The original files are back." : "Some of it was left in place, see above.");
        return kept;
    }

    // GRID's own settings a VR session changes: "element@attribute" and the value for the session.
    internal static Dictionary<string, string> VrSettings(SessionRequest request, string game, Action<string> note)
    {
        var values = new Dictionary<string, string>();
        if (GraphicsQuality.Find(request.VrQuality) is { } preset)
        {
            try
            {
                foreach (var (key, value) in GraphicsQuality.Values(GraphicsQuality.Read(game), preset)) values[key] = value;
                note($"VR quality {preset.Label}.");
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Xml.XmlException)
            {
                note($"VR quality {preset.Label} not applied, GRID's own settings are used: {error.Message}");
            }
        }
        if (GraphicsQuality.MsaaLevels.Contains(request.Msaa))
        {
            foreach (var (key, value) in GraphicsQuality.Msaa(request.Msaa)) values[key] = value;
            note(request.Msaa > 1 ? $"Antialiasing {request.Msaa}x." : "Antialiasing off.");
        }
        foreach (var (key, value) in VrValues) values[key] = value;
        return values;
    }

    // Null when GRID has them, else why not.
    private static string? ApplyMonitorVideo(HardwareSettings settings, string game, MonitorVideoChoice choice, Action<string> note)
    {
        try
        {
            var lines = new List<string>();
            foreach (var (key, value) in MonitorVideo.Values(game, choice, lines, settings, MonitorVideo.Modes()))
                if (!settings.Set(key, value)) lines.Add($"GRID's settings file has no {key}: left out.");
            settings.Save();
            foreach (var line in lines) note("Monitor video: " + line);
            return null;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Xml.XmlException)
        {
            note("Monitor video settings not applied, GRID's own are used: " + error.Message);
            return "GRID ran without your monitor video settings. " + error.Message;
        }
    }

    // The renderer's settings for this session: everything in VR, only what every session has on the monitor.
    internal static Dictionary<string, string> SessionEnvironment(SessionRequest request, string logFolder)
    {
        var environment = new Dictionary<string, string>(request.Renderer);
        if (request.Vr)
        {
            environment["GRID1VR_VR"] = "1";
            environment["GRID1VR_DATA_DIR"] = AppData.Root; // where the panel in the headset saves
            environment["GRID1VR_D3D9ON12"] = "1";
            if (OpenXrRuntimes.EnvironmentManifest(request.Runtime) is { } manifest) environment["XR_RUNTIME_JSON"] = manifest;
        }
        environment["GRID1VR_ACTIVE"] = "1";
        environment["GRID1VR_LOG_DIR"] = logFolder;
        return environment;
    }

    // GRID1VR_Session.env: UTF-16 lines NAME=VALUE, first the launcher's process id.
    internal static byte[] EnvironmentBytes(IReadOnlyDictionary<string, string> environment, int launcher)
    {
        var text = new StringBuilder($"GRID1VR_SUPERVISOR={launcher.ToString(CultureInfo.InvariantCulture)}\r\n");
        foreach (var (name, value) in environment.OrderBy(e => e.Key, StringComparer.Ordinal))
            if (value.AsSpan().IndexOfAny('\r', '\n') < 0 && (name.StartsWith("GRID1VR_", StringComparison.Ordinal) || name == "XR_RUNTIME_JSON" || VrApiLayer.SafeVariable(name)))
                text.Append(name).Append('=').Append(value).Append("\r\n");
        return [.. Encoding.Unicode.GetPreamble(), .. Encoding.Unicode.GetBytes(text.ToString())];
    }

    // The GRID that Steam starts from this folder, not the one that has ended. Null: none in that time.
    private static async Task<RunningGame?> FromSteam(string game, int ended, Action<string> report, CancellationToken cancel)
    {
        var process = await GameInstall.NextCopy(game, ended, SteamQuiet, cancel);
        if (process is not null || cancel.IsCancellationRequested) return process;
        report("Waiting for Steam to start GRID. If Steam or a setup asks you something, answer that first.");
        return await GameInstall.NextCopy(game, ended, SteamStartWait, cancel);
    }

    private static async Task<RunningGame> SteamStart(string game, Action<string> report, Action<string> note, CancellationToken cancel)
    {
        if (Steam.Launch(GameInstall.SteamAppId, note) is { } problem) throw new IOException(problem);
        var process = await FromSteam(game, -1, report, cancel);
        if (process is null) cancel.ThrowIfCancellationRequested(); // one that is there by now is followed all the same
        return process ?? throw new IOException("Steam did not start GRID. Start it once from Steam to see why, then launch again.");
    }

    // A second, windowless GRID1VR.exe (--guard) that outlives the launcher: when GRID has exited and
    // this launcher is gone (closed, killed, crashed) without putting things back, the guard does it.
    // While the launcher runs, the launcher restores and the guard only waits.
    private static void StartGuard(string game, DateTime started, string logFolder, Action<string> note)
    {
        try
        {
            var exe = Environment.ProcessPath;
            if (exe is null || !Path.GetFileName(exe).Equals(LauncherExe, StringComparison.OrdinalIgnoreCase)) return; // tests host Core elsewhere
            var start = new ProcessStartInfo(exe) { UseShellExecute = false, CreateNoWindow = true };
            foreach (var argument in new[] { "--guard", Environment.ProcessId.ToString(CultureInfo.InvariantCulture), game, started.ToString("O", CultureInfo.InvariantCulture), logFolder })
                start.ArgumentList.Add(argument);
            using var guard = Process.Start(start);
            note($"Restore guard started (process {guard?.Id}): it puts everything back if the launcher closes before GRID does.");
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.ComponentModel.Win32Exception or InvalidOperationException)
        {
            note("Restore guard not started: " + error.Message);
        }
    }

    // GRID1VR.exe --guard <launcher pid> <game> <session start, round-trip UTC> <log folder>.
    // Exit code 0: nothing left to do, or restored; 3: could not restore (the launcher still can).
    public static int Guard(string[] args)
    {
        if (args.Length != 4 || !int.TryParse(args[0], out var launcherPid) ||
            !DateTime.TryParse(args[2], CultureInfo.InvariantCulture, DateTimeStyles.RoundtripKind, out var started)) return 3;
        var game = args[1];
        var logFolder = args[3];
        void Note(string text)
        {
            try { File.AppendAllText(Path.Combine(logFolder, "launcher.log"), $"{DateTime.Now:HH:mm:ss.fff} {text}{Environment.NewLine}"); }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
        }
        bool Ours()
        {
            try { return SessionJournal.Load(game) is { } journal && journal.StartedUtc == started; } // not a later session's
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Text.Json.JsonException) { return true; } // being written just now
        }
        try
        {
            using var launcher = Process.GetProcessById(launcherPid);
            while (!launcher.WaitForExit(1000) && Ours()) { } // the launcher restores by itself
        }
        catch (ArgumentException) { } // already gone
        if (!Ours()) return 0;
        using var held = SessionJournal.Hold(game);
        var ran = false; // GRID outlived the launcher: this is the session's own end
        for (var quiet = 0; quiet < 2 && Ours(); Thread.Sleep(1000)) // twice: GRID may be starting itself again
            if (Follow(game)) (quiet, ran) = (0, true);
            else ++quiet;
        if (!Ours()) return 0;
        try
        {
            Note("GRID exited after the launcher closed; the restore guard puts the original files back.");
            var notes = new List<string>();
            IReadOnlyList<string> kept;
            using (SessionJournal.Alone())
            {
                if (SessionJournal.Load(game) is not { } journal || journal.StartedUtc != started) return 0; // the launcher, opened again, has just done it
                kept = journal.Restore(notes, late: !ran);
            }
            foreach (var line in notes.Concat(kept)) Note("  " + line);
            Note(kept.Count == 0 ? "The original files are back." : "Some of it was left in place, see above. Restore original files in the launcher tries again.");
            return kept.Count == 0 ? 0 : 3;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            Note("The restore guard could not put the files back: " + error.Message + " Open the launcher and use Restore original files.");
            return 3;
        }
    }

    // Whether GRID runs from this folder. A copy that GRID started in its own place takes over in the
    // journal, so that a launcher opened again knows the session.
    private static bool Follow(string game)
    {
        if (GameInstall.RunningProcess(game) is not { } id) return false;
        try
        {
            if (id <= 0 || SessionJournal.Load(game) is not { Over: false } seen || seen.ProcessId == id) return true;
            using var alone = SessionJournal.Alone();
            if (SessionJournal.Load(game) is { } journal && journal.StartedUtc == seen.StartedUtc) (journal with { ProcessId = id }).Save();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Text.Json.JsonException) { }
        return true;
    }

    internal static string Hash(byte[] bytes) => Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(bytes)).ToLowerInvariant();

    private static string[] ProxyLog(string logFolder)
    {
        try
        {
            using var stream = new FileStream(Path.Combine(logFolder, "proxy.log"), FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var reader = new StreamReader(stream);
            return reader.ReadToEnd().Split('\n');
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return []; }
    }

    // The renderer logs the game's Direct3D start, which only comes once SteamStub has let GRID run.
    private static bool GameReached(string logFolder) => ProxyLog(logFolder).Any(line => line.Contains("Direct3DCreate9", StringComparison.Ordinal));

    // Why this session had no VR, or ran without the renderer at all; null when all was well.
    private static string? Problem(SessionRequest request, string logFolder, string proxy)
    {
        if (!File.Exists(Path.Combine(logFolder, "proxy.log")))
            return File.Exists(proxy)
                ? $"GRID closed without having used the renderer ({ProxyName}). If the game did run, an antivirus may have blocked it: allow {ProxyName} from the GRID1VR folder, then launch again."
                : $"The renderer ({ProxyName}) was removed from the game folder while GRID ran, often by an antivirus. Allow it there, then launch again.";
        return request.Vr ? VrProblem(ProxyLog(logFolder), request.Runtime, request.Renderer) ?? NoStereo(ProxyLog(logFolder)) : null;
    }

    // The renderer compares each place in GRID's program that it needs for 3D (src/stereo.cpp). One was not the same.
    internal static string? NoStereo(string[] lines) => lines.Any(line => line.Contains("stereo: not available", StringComparison.Ordinal))
        ? "The races were not in 3D: this copy of GRID differs from the version 1.30 that GRID 1 VR knows. Report it and attach proxy.log from Open logs." : null;

    // The renderer says when GRID's program is not the one it knows (src/host.cpp), and logs "VR disabled: <why>" when OpenXR did
    // not start; the game then ran on the monitor only.
    // addons: the OpenXR add-ons on this PC (looked up when not given).
    internal static string? VrProblem(string[] lines, string runtime, IReadOnlyDictionary<string, string> environment, IReadOnlyList<VrApiLayer>? addons = null)
    {
        static string Text(string line) => line.IndexOf("] ", StringComparison.Ordinal) is var at and >= 0 ? line[(at + 2)..].Trim() : line.Trim();
        if (lines.Any(line => line.Contains("grid.exe build not recognised: no game hooks, and no VR", StringComparison.Ordinal)))
            return "VR did not start, so GRID ran on the monitor only: " + (lines.Any(line => line.Contains("Windows has loaded GRID at ", StringComparison.Ordinal))
                ? "a setting of Windows loads GRID at another place than usual. In Windows Security, open App & browser control and Exploit protection, and turn \"Force randomization for images\" off for grid.exe."
                : "this copy is not the version 1.30 that GRID 1 VR knows. If it is an older one, install the official patch 1.3. If it is 1.30, report it and attach proxy.log from Open logs.");
        if (lines.FirstOrDefault(line => line.Contains("VR disabled:", StringComparison.Ordinal)) is not { } disabled)
            return lines.Any(line => line.Contains("VR ended: the headset's software closed it", StringComparison.Ordinal))
                ? "VR ended while GRID ran: the headset's PC software closed it. GRID went on on the monitor only. Check that the headset is connected and that software is running, then launch again." : null;
        // It ran and stopped later. With GRID's own picture gone too, QuitNote says it all.
        if (lines.TakeWhile(line => line != disabled).Any(line => line.Contains(" frame submitted", StringComparison.Ordinal)))
            return NoPicture(lines) ? null : $"VR stopped while GRID ran ({Text(disabled)["VR disabled:".Length..].Trim()}). GRID went on on the monitor only. Check that the headset's PC software is still running, then launch again.";
        // The part of Windows that puts GRID's Direct3D 9 on the headset's Direct3D 12 (src/proxy.cpp): nothing about the headset.
        if (lines.Any(line => line.Contains("D3D9On12 unavailable", StringComparison.Ordinal)))
            return "VR did not start: Windows could not run GRID's Direct3D 9 on Direct3D 12, which VR needs. GRID ran on the monitor only. Install the latest Windows updates and graphics driver, then launch again.";
        var name = lines.Select(line => Regex.Match(line, @"\] XR runtime (.+?) \d+\.\d+\.\d+")).FirstOrDefault(match => match.Success)?.Groups[1].Value;
        var other = runtime == OpenXrRuntimes.Default ? " If your headset runs through other software, such as SteamVR or Virtual Desktop, choose that VR runtime in the launcher." : "";
        if (lines.Any(line => line.Contains("XR: no headset connected", StringComparison.Ordinal)))
            return $"VR did not start: {name ?? OpenXrRuntimes.Label(runtime)} found no headset. GRID ran on the monitor only. Connect the headset, start its PC software, then launch again.{other}";
        var why = lines.Where(line => Regex.IsMatch(line, @"\] (XR|VR)\b.* failed: ")).Select(Text).LastOrDefault() ?? Text(disabled);
        var hint = $" Check that the headset is connected and its PC software is running.{other}";
        // An add-on that is registered without its file, or one that breaks the start, is the next thing to look at.
        var loaded = (addons ?? VrApiLayers.Installed32()).Where(layer => !environment.ContainsKey(layer.DisableVariable)).ToLookup(layer => layer.Missing, layer => layer.DisplayName);
        if (loaded.Contains(true)) hint += $" The file of this OpenXR add-on is missing: {string.Join(", ", loaded[true])}. Turn it off for GRID under System.";
        if (loaded.Contains(false)) hint += $" OpenXR add-ons loaded into GRID: {string.Join(", ", loaded[false])}. If VR still does not start, turn them off for GRID under System.";
        return $"VR did not start{(name is null ? $": {OpenXrRuntimes.Label(runtime)} did not load" : $" with {name}")} ({why}). GRID ran on the monitor only.{hint}";
    }

    // GRID ends itself when it finds a cheating tool open or its own program code changed. It closes as on
    // any other quit; the renderer's log says so (src/quit_watch.cpp).
    internal static string? QuitNote(string[] lines)
    {
        bool Says(string what) => lines.Any(line => line.Contains("quit: GRID quits, for its check " + what, StringComparison.Ordinal));
        return NoPicture(lines) ? "GRID lost its picture, so GRID 1 VR closed it. What GRID had saved is kept. Launch it again. If this happens again, report it and attach proxy.log from Open logs."
            : Says("for cheating tools") ? "GRID closed itself: it looks for cheating tools while it runs, and one was open on this PC, such as Cheat Engine. Close that, then launch again."
            : Says("of its own program code") ? "GRID closed itself: something changed its program code while it ran, such as a trainer. Close that, then launch again. GRID 1 VR leaves the code as it is."
            : null;
    }

    // Direct3D failed for good (src/device_hooks.cpp).
    private static bool NoPicture(string[] lines) => lines.Any(line => line.Contains("GRID cannot draw any more:", StringComparison.Ordinal));

    // Windows ended GRID with an error the renderer's crash watch does not get to see, such as a fast fail
    // (0xC0000409): no crash report. Not when a program was told to end (0xC000013A).
    internal static string? ErrorNote(int code, string[] lines) => unchecked((uint)code) is >= 0xC0000000 and < 0xD0000000 and not 0xC000013A
        ? $"GRID stopped with the error 0x{code:X8}, which leaves no crash report.{LittleMemory(lines)} If it happens again, report it and attach proxy.log from Open logs."
        : null;

    // A 32-bit game has 2 GB of address space; the renderer's log says how much was free last (src/memory_watch.cpp).
    private static string LittleMemory(string[] lines) =>
        lines.Select(line => Regex.Match(line, @"address space: (\d+) MB free")).LastOrDefault(match => match.Success) is { } last && int.Parse(last.Groups[1].Value, CultureInfo.InvariantCulture) is < 200 and var left
            ? $" It had {left} MB left of the 2 GB a 32-bit game can use, which may be why. Start GRID again after a few races, and try a lower VR quality." : "";

    // The renderer writes GRID-<pid>.dmp into the session's log folder when GRID crashes.
    internal static string? CrashNote(string logFolder)
    {
        var dump = Directory.Exists(logFolder) ? Directory.GetFiles(logFolder, "GRID-*.dmp").FirstOrDefault() : null;
        if (dump is null) return null;
        var lines = ProxyLog(logFolder);
        var note = $"GRID crashed.{LittleMemory(lines)} The crash report is {dump}, with proxy.log beside it; attach both when you report the problem.";
        if (lines.Any(line => line.Contains("CRASH: unhandled exception", StringComparison.Ordinal) &&
                new[] { "(RuntimeIPCServiceClient_32.dll", "(LibOVRRT" }.Any(module => line.Contains(module, StringComparison.OrdinalIgnoreCase))))
            return "GRID crashed inside Meta's 32-bit OpenXR runtime (Meta Horizon Link) as VR started, before GRID 1 VR drew anything. "
                + "Choose SteamVR as the VR runtime: it runs the headset over Quest Link or Air Link too. " + note;
        // 887a0005: the driver took the graphics card away; its reason 887a0006: it had stopped responding.
        if (!lines.Any(line => line.Contains("GPU stopped:", StringComparison.Ordinal) || line.Contains("failed (887a0005)", StringComparison.Ordinal))) return note;
        return (lines.Any(line => line.Contains("(reason 887a0006", StringComparison.Ordinal))
            ? "The graphics driver reset the graphics card because it had stopped responding, and GRID could not go on. Try a lower headset resolution, antialiasing or VR quality, and check that the card is not overclocked. "
            : "The graphics driver stopped the graphics card first, and GRID could not go on. Most often the card has run out of its own memory: try a lower headset resolution, antialiasing or VR quality. ") + note;
    }
}
