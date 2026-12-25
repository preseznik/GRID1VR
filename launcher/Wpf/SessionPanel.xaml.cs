using System.Globalization;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;

namespace GRID1VR.Wpf;

// What the next launch will do, how a launch is going, the last drive's frame rate on the dial, and
// the actions on a running session.
internal sealed partial class SessionPanel : UserControl
{
    internal static readonly Choice[] Runtimes = [.. OpenXrRuntimes.Choices.Select(choice => new Choice(choice, OpenXrRuntimes.Label(choice)))];
    private Shell shell = null!;
    private bool showing;

    public SessionPanel()
    {
        showing = true;
        InitializeComponent();
        Runtime.ItemsSource = Runtimes;
        showing = false;
        Ui.Tip(Runtime, "The software that runs your headset. OpenXR (system default) uses the one Windows is set to; the others are used for GRID only.");
        Ui.Tip(AllowFolder, "Lets your Windows account change the files in GRID's folder. Windows asks you to confirm it.");
        Ui.Tip(LaunchMonitor, "Starts GRID on the monitor, without VR.");
        Ui.Tip(RestoreFiles, "Puts back what the last session changed. Launching does this first, too.");
        Ui.Tip(Toggle3D, "Shows the race in 3D or on the flat screen, like the key in the game.");
        Ui.Tip(StopVr, "Lets the headset go. GRID goes on on the monitor.");
        Ui.Tip(EndSession, "Closes GRID and puts the original files back. Quitting in the game does the same.");
        Ui.Tip(OpenLogs, "The log folder of the newest session, for a bug report.");
    }

    internal void Attach(Shell owner) => shell = owner;

    // How things stand: the lamp, a headline and what it means.
    internal static (LampState Lamp, string Headline, string Text) Describe(LauncherNow now)
    {
        if (now.Steps is { Cancelled: true, Starting: true }) return (LampState.Warn, "Cancelling", "The original files are put back.");
        if (now.Steps is { Starting: true } steps) return (LampState.Warn, steps.Vr ? "Starting VR" : "Starting GRID", steps.Text);
        if (now.Restoring) return (LampState.Warn, "Finishing", "The original files are put back.");
        if (now is { Running: true, VrEnded: { } why }) return (LampState.Warn, "GRID runs without VR", why.Length > 0 ? why : "The headset is let go. Quit the game as usual to finish.");
        if (now.Running) return (LampState.Good, now.VrRunning ? "GRID is running in VR" : "GRID is running", "Quit the game as usual to finish. You can close this window meanwhile.");
        if (!now.Looked) return (LampState.Off, "Looking for GRID", "");
        return now.Game switch
        {
            { State: GameState.Missing } => (LampState.Bad, "GRID not found", now.Game.Text),
            { State: GameState.Unreadable } => (LampState.Bad, "GRID cannot be read", now.Game.Text),
            { Running: true } => (LampState.Warn, "GRID is already running", "It was not started from here. Close it before you launch."),
            { Elsewhere: SessionStage.Starting } => (LampState.Warn, "GRID is starting", "It was launched without this window."),
            { Elsewhere: SessionStage.Running } => (LampState.Warn, "GRID is already running", "It runs from another folder. Close it before you launch."),
            { Elsewhere: not null } => (LampState.Warn, "Finishing", "The original files are put back."),
            { Foreign: true } => (LampState.Bad, "Another mod is in the way", "The game folder has a d3d9.dll that is not GRID 1 VR's. Move it out of the folder, then launch."),
            _ when now.Locked => (LampState.Warn, "GRID's folder is protected", "GRID 1 VR has to put its renderer there while you play. Click Allow, and Windows asks you to confirm it. Once is enough."),
            { State: GameState.OtherVersion } => (LampState.Warn, "VR needs GRID 1.30", now.Game.Text),
            { Pending: true } => (LampState.Warn, "The last session did not finish", now.Game.Left),
            _ when now.RuntimeProblem.Length > 0 => (LampState.Warn, "Check your headset", now.Game.Text),
            _ => (LampState.Good, "Ready to race", now.Game.Text),
        };
    }

    internal void Show(LauncherNow now)
    {
        showing = true;
        try
        {
            var value = shell.Settings;
            var (_, headline, text) = Describe(now);
            Ui.Set(Headline, headline);
            Ui.Show(Status, text);
            ShowDial(now);
            Lights.Visibility = Ui.Shown(now.Starting);
            if (now.Starting && (Lights.ItemsSource is not IEnumerable<LaunchStep> old || !old.SequenceEqual(now.Steps!.Lights))) Lights.ItemsSource = now.Steps!.Lights;
            Facts.Visibility = Ui.Shown(now.Idle);
            Runtime.SelectedItem = Runtimes.FirstOrDefault(r => r.Id == value.Runtime);
            Ui.Show(RuntimeProblem, now.RuntimeProblem);
            var race = value.StartInRace ? shell.Races.Choose(value) : null;
            RaceLabel.Visibility = Ui.Shown(race is not null);
            Ui.Show(RaceText, race is null ? "" : $"{race.Kind.Name}, {race.Route.Track}");
            Ui.Set(EyeText, EyeSize(shell.HeadsetSize, value) is { } size ? $"{size}, {value.EyePercent}%" : $"{value.EyePercent}% of the headset's size");
            Ui.Set(QualityText, (GraphicsQuality.Find(value.VrQuality)?.Label ?? "GRID's own") + value.Msaa switch { < 0 => "", 0 => ", no antialiasing", _ => $", {value.Msaa}× MSAA" });
            Ui.Set(RecentreText, new Shortcut(value.RecenterKey, value.RecenterMods) + (value.Recenter is { } button ? $" or {button}" : ""));

            Ui.Show(Notice, shell.Notice);
            AllowFolder.Visibility = Ui.Shown(now.Locked);
            LaunchPart.Visibility = Ui.Shown(now.Idle);
            LaunchVr.IsEnabled = now.CanLaunchVr;
            LaunchMonitor.IsEnabled = now.CanLaunch;
            RestoreFiles.Visibility = Ui.Shown(now.CanRestore);
            CancelLaunch.Visibility = Ui.Shown(now.Starting);
            CancelLaunch.IsEnabled = now.Steps is { Cancelled: false };
            RunningPart.Visibility = Ui.Shown(now.Running);
            Toggle3D.Visibility = StopVr.Visibility = Ui.Shown(now.VrRunning);
        }
        finally { showing = false; }
    }

    // The pixels GRID draws for each eye, once a session has told what the headset asks for.
    internal static string? EyeSize((int Width, int Height)? headset, LauncherSettings value)
    {
        if (headset is not { } size) return null;
        var (wide, tall) = (Math.Clamp(value.EyePercent, 50, 150), Math.Clamp(value.EyePercent, 50, 150) * Math.Clamp(value.FovPercent, 70, 100) / 100); // as vr_screen.cpp counts
        static int Scaled(int full, int percent) => percent == 100 ? full : (int)Math.Round(full * percent / 100.0, MidpointRounding.AwayFromZero) & ~1;
        return $"{Scaled(size.Width, value.FovFullWidth ? wide : tall)} × {Scaled(size.Height, tall)}";
    }

    // While starting: the seconds. In VR and between drives: the frame rate against the headset's own.
    internal void ShowDial(LauncherNow now)
    {
        var culture = CultureInfo.CurrentCulture;
        var report = shell.Report is { Usable: true } usable ? usable : null;
        Dial.Lamp = Describe(now).Lamp;
        string figure, caption, note = "";
        double low = double.NaN, share = 0;
        if (now.Steps is { Starting: true } starting) (figure, caption, share) = (starting.Elapsed, "since launch", starting.Share);
        else if (now.Running && (!now.VrRunning || report is null))
            (figure, caption, note) = (now.Steps?.Elapsed ?? "", now.VrRunning ? "in VR" : "on the monitor", now.VrRunning ? "The frame rate shows here after ten seconds of driving in 3D." : "");
        else if (report is null) (figure, caption, note) = ("--", "FPS in VR", "Your last VR drive shows here.");
        else
        {
            (figure, caption) = (report.Median.ToString("0", culture), $"of {report.Target.ToString("0", culture)} FPS");
            (share, low) = (report.Median / report.Target, report.Low / report.Target);
            note = (now.Running ? "This drive" : $"Last VR drive, {report.When.ToString("d MMM", culture)}") + $": {report.LimitText}. Lowest {report.Low.ToString("0", culture)} FPS.";
        }
        (Dial.Maximum, Dial.Low, Dial.Figure, Dial.Caption) = (1, low, figure, caption);
        Dial.Turn(Math.Clamp(share, 0, 1));
        AutomationProperties.SetName(Dial, $"{figure.Replace("--", "")} {caption}".Trim());
        Ui.Show(DialNote, note);
    }

    // The bar of a narrow window has these buttons already.
    internal void ShowActions(bool value) => Actions.Visibility = Ui.Shown(value);

    private void RuntimeChanged(object sender, SelectionChangedEventArgs e) { if (!showing && Runtime.SelectedItem is Choice item) shell.ChooseRuntime(item.Id); }
    private void AllowClick(object sender, RoutedEventArgs e) => shell.AllowFolder();
    private void LaunchClick(object sender, RoutedEventArgs e) => shell.Launch(false);
    private void LaunchVrClick(object sender, RoutedEventArgs e) => shell.Launch(true);
    private void RestoreClick(object sender, RoutedEventArgs e) => shell.Restore();
    private void CancelClick(object sender, RoutedEventArgs e) => shell.Cancel();
    private void ToggleClick(object sender, RoutedEventArgs e) => shell.Toggle3D();
    private void StopClick(object sender, RoutedEventArgs e) => shell.StopVr();
    private void EndClick(object sender, RoutedEventArgs e) => shell.EndSession();
    private void LogsClick(object sender, RoutedEventArgs e) => shell.OpenLogs();
}
