using System.ComponentModel;
using System.Diagnostics;
using System.Net.Http;
using System.Text.Json;

namespace GRID1VR.Wpf;

// What the window asks of the rest of the launcher: the disk, the game, GitHub. Tests answer it themselves.
internal class LauncherWork
{
    public virtual GameCheck Check(string? game) => LauncherState.Check(game);
    public virtual List<string> Installs() => GameInstall.DetectAll();
    public virtual void Save(LauncherSettings settings) => settings.Save();
    public virtual RaceDay Races(string game) => RaceDay.For(game);
    public virtual bool MergePanel(LauncherSettings settings) => settings.MergePanel();
    public virtual string RuntimeProblem(string runtime) => OpenXrRuntimes.Problem(runtime) ?? "";
    // folder: the running session's; null for the newest one that measured something.
    public virtual VrReport? Report(string? folder) => LauncherState.LastVr(folder);
    public virtual (int Width, int Height)? HeadsetSize() => LauncherState.HeadsetSize();
    public virtual string? VrFolder(string game) => GameSession.VrFolder(game);
    // Null while the session that writes its logs there has VR, else why not.
    public virtual string? VrEnded(string folder, string runtime) => GameSession.VrEnded(folder, runtime);
    public virtual Task<SessionResult> Run(SessionRequest request, IProgress<SessionProgress> progress, CancellationToken cancel) =>
        Task.Run(() => GameSession.RunAsync(request, progress, cancel), CancellationToken.None);
    public virtual bool Request(string game, string what) => GameSession.Request(game, what);
    public virtual Task<bool> End(string game) => GameSession.EndAsync(game, TimeSpan.FromSeconds(15));
    public virtual string Restore(string game) => LauncherState.Restore(game);
    public virtual string? OpenFolder(string game) => FolderAccess.Open(game);
    public virtual Task<AppRelease?> NewRelease(HttpClient http, bool experimental, CancellationToken cancel) => new Updates(http).Check(experimental, cancel);
    public virtual List<(string Name, uint Buttons)> Joysticks() => GRID1VR.Joysticks.Read();
    // window: one of the launcher's own.
    public virtual IControllers Controllers(nint window) => new Controllers(window);
    public virtual IReadOnlyCollection<string> KnownToGrid(string game) => DrivingControls.KnownToGrid(game);
    public virtual List<(string Size, List<int> Rates)> Modes() => MonitorVideo.Modes();
    public virtual string Describe(string runtime) => OpenXrRuntimes.Describe(runtime);
    public virtual List<VrApiLayer> Layers() => VrApiLayers.Installed32();
    public virtual CleanupPlan Leftovers(string game) => Cleanup.Plan(game);
    public virtual Cleanup.Result Clean(IReadOnlyList<CleanupItem> items, string game) => Cleanup.Run(items, game);

    // Errors the player is told about; anything else is a bug and goes to the log.
    public static bool Expected(Exception error) => error is IOException or InvalidDataException or UnauthorizedAccessException or Win32Exception or JsonException or InvalidOperationException or HttpRequestException;
}

// A session from Launch until its files are back: the step it is at and how long it has taken.
internal sealed class LaunchSteps(bool vr)
{
    private static readonly (SessionStage Stage, string Label)[] all =
    [
        (SessionStage.Checking, "Game"), (SessionStage.Steam, "Steam"), (SessionStage.Headset, "Headset software"), (SessionStage.Files, "Game folder"), (SessionStage.Starting, "GRID"),
    ];
    private readonly Stopwatch watch = Stopwatch.StartNew();
    private readonly HashSet<SessionStage> reached = [SessionStage.Checking];

    public bool Vr => vr;
    public SessionStage Stage { get; private set; } = SessionStage.Checking;
    public string Text { get; private set; } = "Checking the game…";
    public bool Cancelled { get; set; }
    public bool Starting => Stage < SessionStage.Running;
    public bool Running => Stage == SessionStage.Running;
    public string Elapsed => watch.Elapsed.TotalHours >= 1 ? watch.Elapsed.ToString(@"h\:mm\:ss") : watch.Elapsed.ToString(@"m\:ss");

    public void Report(SessionProgress progress)
    {
        // The minutes on the dial are the drive's own.
        if (progress.Stage == SessionStage.Running && !Running) watch.Restart();
        (Stage, Text) = (progress.Stage, progress.Text);
        reached.Add(progress.Stage);
    }

    // The start lights: green behind, amber for the step now, dark ahead. A step that was not needed is left out.
    public IReadOnlyList<LaunchStep> Lights => [.. all
        .Where(step => (vr || step.Stage != SessionStage.Headset) && (step.Stage >= Stage || reached.Contains(step.Stage)))
        .Select(step => new LaunchStep(step.Label, step.Stage < Stage ? LampState.Good : step.Stage == Stage ? LampState.Warn : LampState.Off))];
    public double Share => Starting ? Lights.Count(light => light.Lamp == LampState.Good) / (double)Lights.Count : 1;
}

internal sealed record LaunchStep(string Label, LampState Lamp)
{
    // For a screen reader, which does not see the lamp.
    public string Name => Label + (Lamp switch { LampState.Good => ": ready", LampState.Warn => ": now", _ => ": to come" });
}

// Looks for a newer release on GitHub; downloads its installer (Core checks its size and SHA-256) and
// starts it when the player asks for it.
internal sealed class UpdateFlow(LauncherWork work, Func<LauncherSettings> settings, Func<string> game) : IDisposable
{
    private readonly HttpClient http = Updates.CreateClient();
    private CancellationTokenSource? operation;

    public AppRelease? Release { get; private set; }
    public string Status { get; private set; } = "";
    public int? Progress { get; private set; }
    public bool Busy => operation is not null;
    public bool CanInstall => !Busy && Release?.Installer is not null;
    public event Action? Changed;
    // The installer has started: the launcher makes way for it.
    public Action? Leave { get; set; }

    // quiet: the check at the start, which says nothing when GitHub cannot be reached.
    public Task Check(bool quiet = false) => Run(async cancel =>
    {
        Tell("Checking GitHub…");
        try
        {
            Release = await work.NewRelease(http, settings().ExperimentalUpdates, cancel);
            Tell(Release is null ? $"You have the newest version, {Updates.CurrentVersion}."
                : Release.Installer is null ? $"Version {Release.Tag} is out, but its installer cannot be checked. Get it from the release page."
                : $"Version {Release.Tag} is ready to download.");
        }
        catch (Exception error) when (quiet && (LauncherWork.Expected(error) || error is OperationCanceledException)) { Tell(""); }
        catch (OperationCanceledException) when (!cancel.IsCancellationRequested) { throw new IOException("GitHub did not answer in time. Try again later."); }
    });

    public Task Install() => Run(async cancel =>
    {
        if (Release?.Installer is not { } installer) return;
        Progress = 0;
        Tell($"Downloading version {Release.Tag}…");
        var file = await new Updates(http).Download(installer, new Progress<int>(percent => { if (Progress is not null) { Progress = percent; Changed?.Invoke(); } }), cancel);
        Updates.Install(file, installer, game());
        Leave?.Invoke();
    });

    public void Cancel() => operation?.Cancel();

    private async Task Run(Func<CancellationToken, Task> action)
    {
        if (Busy) return;
        operation = new();
        try { await action(operation.Token); }
        catch (OperationCanceledException) { Tell("The download was cancelled."); }
        catch (Exception error) when (LauncherWork.Expected(error)) { Tell(error.Message); }
        finally
        {
            operation.Dispose();
            operation = null;
            Progress = null;
            Changed?.Invoke();
        }
    }
    private void Tell(string text) { Status = text; Changed?.Invoke(); }
    public void Dispose() { operation?.Cancel(); http.Dispose(); }
}
