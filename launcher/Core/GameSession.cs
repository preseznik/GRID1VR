using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

namespace GRID1VR;

internal sealed record SessionRequest(string Game, bool Vr, string Runtime, IReadOnlyDictionary<string, string> Renderer, string VrQuality, int Msaa)
{
    public MonitorVideoChoice? Monitor { get; init; } // monitor sessions: what to write into GRID's own settings first

    public static SessionRequest From(LauncherSettings settings, string game, bool vr, string? runtime = null) =>
        new(game, vr, runtime ?? settings.Runtime, vr ? settings.RendererEnvironment() : settings.SharedEnvironment(), settings.VrQuality, settings.Msaa)
        {
            Monitor = vr ? null : MonitorVideoChoice.From(settings),
        };
}

// Where a launch stands; the launcher shows the steps up to Running with the time each took.
internal enum SessionStage { Checking, Steam, Headset, Files, Starting, Running, Restoring }
internal sealed record SessionProgress(SessionStage Stage, string Text);

// How a session ended. VrProblem: why there was no VR; Crash: a sentence naming the crash report;
// Kept: what could not be put back.
internal sealed record SessionResult(int ExitCode, string? VrProblem, string? Crash, IReadOnlyList<string> Kept)
{
    public bool Fine => VrProblem is null && Crash is null && Kept.Count == 0;

    public string Outcome => string.Join(" ", new[]
    {
        VrProblem, Crash, Kept.Count > 0 ? string.Join(" ", Kept) : "The original files are back.",
    }.Where(part => part is not null));
}

// One play session: put the renderer into the game folder, start grid.exe with the renderer's
// settings, wait for it to close, and take everything out again. The journal is written before each
// change, so a crash, a power cut or a killed launcher can always be undone (SessionJournal.cs).
internal static class GameSession
{
    public const string ProxyName = "d3d9.dll";
    // The renderer's settings once more, next to grid.exe: SteamStub can hand a start back to Steam,
    // and the game Steam then starts has none of this launcher's environment (src/session_file.cpp).
    public const string EnvironmentFile = "GRID1VR_Session.env";
    private const string LauncherExe = "GRID1VR.exe"; // the only name session_file.cpp accepts as the file's writer

    // A start that ends within this time was handed to Steam; Steam's own start gets this long.
    private static readonly TimeSpan HandOffWindow = TimeSpan.FromSeconds(8);
    private static readonly TimeSpan SteamStartWait = TimeSpan.FromSeconds(60);

    // What a VR session needs of GRID's own settings: its picture is copied to the headset from a
    // window, and the monitor's refresh must not hold the headset's back.
    internal static readonly IReadOnlyDictionary<string, string> VrValues = new Dictionary<string, string>
    {
        ["resolution@fullscreen"] = "false", ["resolution@vsync"] = "0",
    };

    public static string LogDirectory => Path.Combine(AppData.Root, "logs");

    // The renderer shipped next to the launcher (renderer\d3d9.dll), or null.
    public static string? ProxySource()
    {
        var path = Path.Combine(AppContext.BaseDirectory, "renderer", ProxyName);
        return File.Exists(path) ? path : null;
    }

    public static bool Pending(string game) => File.Exists(SessionJournal.PathFor(game));

    // Puts back what an earlier session left (crash, killed launcher). False when nothing was pending.
    public static bool Recover(string game, out IReadOnlyList<string> kept, List<string>? notes = null)
    {
        kept = [];
        var journal = SessionJournal.Load(game);
        if (journal is null) return false;
        if (GameInstall.IsRunning(game)) throw new IOException("GRID is still running from this folder. Close it first, then restore the original files.");
        kept = journal.Restore(notes);
        if (kept.Count == 0) SessionJournal.Delete(game);
        return true;
    }

    // The log folder of the VR session this launcher runs now (null: none).
    public static string? RunningVr { get; private set; }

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
    public static async Task<bool> EndAsync(string game, TimeSpan grace)
    {
        SessionJournal? journal;
        try { journal = SessionJournal.Load(game); }
        catch (Exception error) when (error is IOException or System.Text.Json.JsonException) { return false; }
        if (journal is not { ProcessId: > 0 } || GameInstall.RunningProcess(game) != journal.ProcessId) return false;
        try
        {
            using var process = Process.GetProcessById(journal.ProcessId);
            process.CloseMainWindow();
            using var timeout = new CancellationTokenSource(grace);
            try { await process.WaitForExitAsync(timeout.Token); }
            catch (OperationCanceledException) { process.Kill(); }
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
        if (Recover(game, out var leftovers, notes))
        {
            note("Restored what an earlier session left first.");
            foreach (var line in notes.Concat(leftovers)) note("  " + line);
        }
        var build = await Task.Run(() => (Known: GameInstall.KnownBuild(game, out var hash), Hash: hash), cancel);
        note($"{GameInstall.ExeName} sha256 {build.Hash}: {build.Known?.Name ?? "unknown build"}");
        if (build.Known is null && request.Vr) throw new IOException(GameInstall.UnknownBuildText);
        var target = SessionJournal.CheckRelative(game, ProxyName);
        if (File.Exists(target))
            throw new IOException($"Another {ProxyName} is in the game folder, probably from another mod. Move {target} out of the folder, then launch again.");

        if (build.Known?.Steam ?? GameInstall.InSteamLibrary(game))
        {
            report(SessionStage.Steam, "Checking Steam…");
            if (await Task.Run(() => SteamClient.Ensure(note, text => report(SessionStage.Steam, text), cancel)) is { } steamProblem) throw new IOException(steamProblem);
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
        // An oversized NVIDIA shader cache closes the 32-bit game while it loads (ShaderCache.cs).
        if (ShaderCache.Clear(ShaderCache.Folders()) is var cleared and > 0)
            note($"Removed {cleared} oversized NVIDIA shader cache file(s) of GRID (512 MB or more); the driver builds it again.");

        // The renderer's settings: in the game's environment, and in the file for a game Steam starts.
        var environment = SessionEnvironment(request, logFolder);
        var file = EnvironmentBytes(environment, Environment.ProcessId);
        var files = new List<JournalFile> { new(ProxyName, GameInstall.Sha256(proxy)), new(EnvironmentFile, Hash(file)) };
        var changes = request.Vr ? VrSettings(request, game, note) : [];
        var settings = HardwareSettings.Load();
        if (settings is null) note($"GRID has not written its settings yet ({HardwareSettings.DefaultPath}): it starts with its own.");
        // Monitor video: written as if chosen in GRID's options, so it stays after the session.
        if (!request.Vr && settings is not null && request.Monitor is { } monitor) ApplyMonitorVideo(settings, game, monitor, note);
        var originals = settings?.Read(changes.Keys) ?? [];
        var journal = new SessionJournal(game, DateTime.UtcNow, request.Vr, logFolder, files, originals, originals.Count > 0 ? HardwareSettings.DefaultPath : null);
        journal.Save(); // before the files, so a crash in between is still undone
        var restored = false;
        async Task<IReadOnlyList<string>> Restore()
        {
            restored = true;
            return await RestoreAsync(journal, report, note);
        }
        try
        {
            try
            {
                File.Copy(proxy, target);
                SessionJournal.WriteAtomically(SessionJournal.CheckRelative(game, EnvironmentFile), file);
            }
            catch (UnauthorizedAccessException error)
            {
                note(error.Message);
                throw new IOException($"Windows does not let GRID 1 VR write into the game folder, {game}. Controlled folder access or the folder's permissions stop it: allow GRID1VR.exe there, then launch again.");
            }
            note($"Placed {ProxyName} and {EnvironmentFile}.");
            if (settings is not null && originals.Count > 0)
            {
                foreach (var key in originals.Keys) settings.Set(key, changes[key]);
                settings.Save();
                note("GRID's settings for this session: " + string.Join(", ",
                    originals.Where(o => o.Value != changes[o.Key]).Select(o => $"{o.Key} {o.Value} -> {changes[o.Key]}").DefaultIfEmpty("already right")));
            }
            foreach (var key in settings is null ? [] : changes.Keys.Except(originals.Keys)) note($"GRID's settings file has no {key}: left out.");
            cancel.ThrowIfCancellationRequested();

            report(SessionStage.Starting, "Starting GRID…");
            var process = Process.Start(StartInfo(game, environment)) ?? throw new IOException("GRID did not start.");
            try
            {
                var clock = Stopwatch.StartNew();
                note($"Started {GameInstall.ExeName}, process {process.Id}.");
                journal = journal with { ProcessId = process.Id };
                journal.Save();
                StartGuard(game, journal.StartedUtc, logFolder, note);
                if (request.Vr) RunningVr = logFolder;
                report(SessionStage.Running, "GRID is running. Quit the game as usual to finish.");
                await process.WaitForExitAsync(CancellationToken.None);
                note($"GRID exited with code {process.ExitCode} after {clock.Elapsed.TotalSeconds:0} s.");
                if (clock.Elapsed < HandOffWindow && !GameReached(logFolder))
                {
                    note("GRID closed at once, as when SteamStub hands the start to Steam; waiting for the GRID Steam starts.");
                    report(SessionStage.Starting, "Steam is starting GRID…");
                    if (await WaitForSteamStart(game, process.Id, cancel) is not { } handedOver)
                        throw new IOException($"GRID closed at once (exit code {process.ExitCode}) and Steam did not start it. Start GRID once from Steam, then launch again. Open logs has the details.");
                    process.Dispose();
                    process = handedOver;
                    note($"Steam started GRID as process {process.Id}.");
                    journal = journal with { ProcessId = process.Id };
                    journal.Save();
                    report(SessionStage.Running, "GRID is running. Quit the game as usual to finish.");
                    await process.WaitForExitAsync(CancellationToken.None);
                    note("GRID exited.");
                }
                var problem = Problem(request, logFolder, target);
                if (problem is not null) note(problem);
                var crash = CrashNote(logFolder);
                if (crash is not null) note(crash);
                return new SessionResult(ExitCode(process), problem, crash, await Restore());
            }
            finally
            {
                RunningVr = null;
                process.Dispose();
            }
        }
        finally
        {
            if (!restored) await Restore(); // a failed or cancelled start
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

    // A process that Steam started may not be ours to ask.
    private static int ExitCode(Process process)
    {
        try { return process.ExitCode; }
        catch (InvalidOperationException) { return 0; }
    }

    private static async Task<IReadOnlyList<string>> RestoreAsync(SessionJournal journal, Action<SessionStage, string> report, Action<string> note)
    {
        report(SessionStage.Restoring, "Restoring the original files…");
        for (var i = 0; i < 50 && GameInstall.IsRunning(journal.Game); ++i) await Task.Delay(200); // a second process for a moment while it shuts down
        var notes = new List<string>();
        var kept = journal.Restore(notes);
        foreach (var line in notes.Concat(kept)) note(line);
        if (kept.Count == 0) SessionJournal.Delete(journal.Game);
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
        // GRID then leaves the motion blur's pass out; the renderer (src/picture_effects.cpp) sees to the
        // rest of the blur, and to a GRID that has no settings file yet.
        if (request.Renderer.GetValueOrDefault("GRID1VR_NO_POST_BLUR") == "1") values["postprocess@blur"] = "false";
        foreach (var (key, value) in VrValues) values[key] = value;
        return values;
    }

    private static void ApplyMonitorVideo(HardwareSettings settings, string game, MonitorVideoChoice choice, Action<string> note)
    {
        try
        {
            var lines = new List<string>();
            foreach (var (key, value) in MonitorVideo.Values(game, choice, lines))
                if (!settings.Set(key, value)) lines.Add($"GRID's settings file has no {key}: left out.");
            settings.Save();
            foreach (var line in lines) note("Monitor video: " + line);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Xml.XmlException)
        {
            note("Monitor video settings not applied, GRID's own are used: " + error.Message);
        }
    }

    // The renderer's settings for this session: everything in VR, only what every session has on the monitor.
    internal static Dictionary<string, string> SessionEnvironment(SessionRequest request, string logFolder)
    {
        var environment = new Dictionary<string, string>(request.Renderer);
        if (request.Vr)
        {
            environment["GRID1VR_VR"] = "1";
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

    // The GRID that Steam starts from this folder after a hand-off, or null.
    private static async Task<Process?> WaitForSteamStart(string game, int handedOff, CancellationToken cancel)
    {
        for (var clock = Stopwatch.StartNew(); clock.Elapsed < SteamStartWait && !cancel.IsCancellationRequested; await Task.Delay(250, CancellationToken.None))
        {
            var id = GameInstall.RunningProcess(game, except: handedOff) ?? 0;
            if (id == 0) continue;
            try { return Process.GetProcessById(id); }
            catch (ArgumentException) { } // gone again
        }
        return null;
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
            catch (Exception error) when (error is IOException or System.Text.Json.JsonException) { return true; } // being written just now
        }
        try
        {
            using var launcher = Process.GetProcessById(launcherPid);
            while (!launcher.HasExited && Ours()) Thread.Sleep(1000); // the launcher restores by itself
        }
        catch (ArgumentException) { } // already gone
        while (Ours() && GameInstall.IsRunning(game)) Thread.Sleep(1000);
        if (!Ours()) return 0;
        try
        {
            Note("GRID exited after the launcher closed; the restore guard puts the original files back.");
            var notes = new List<string>();
            if (!Recover(game, out var kept, notes)) return 0;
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
                ? $"The renderer ({ProxyName}) did not load into GRID, so the game ran without it. An antivirus may have blocked it: allow {ProxyName} from the GRID1VR folder, then launch again."
                : $"The renderer ({ProxyName}) was removed from the game folder while GRID ran, often by an antivirus. Allow it there, then launch again.";
        return request.Vr ? VrProblem(ProxyLog(logFolder), request.Runtime, request.Renderer) : null;
    }

    // The renderer logs "VR disabled: <why>" when OpenXR did not start; the game then ran on the monitor only.
    // addons: the OpenXR add-ons on this PC (looked up when not given).
    internal static string? VrProblem(string[] lines, string runtime, IReadOnlyDictionary<string, string> environment, IReadOnlyList<VrApiLayer>? addons = null)
    {
        static string Text(string line) => line.IndexOf("] ", StringComparison.Ordinal) is var at and >= 0 ? line[(at + 2)..].Trim() : line.Trim();
        if (lines.FirstOrDefault(line => line.Contains("VR disabled:", StringComparison.Ordinal)) is not { } disabled) return null;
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

    // The renderer writes GRID-<pid>.dmp into the session's log folder when GRID crashes.
    internal static string? CrashNote(string logFolder)
    {
        var dump = Directory.Exists(logFolder) ? Directory.GetFiles(logFolder, "GRID-*.dmp").FirstOrDefault() : null;
        if (dump is null) return null;
        var note = $"GRID crashed. The crash report is {dump}, with proxy.log beside it; attach both when you report the problem.";
        var lines = ProxyLog(logFolder);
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
