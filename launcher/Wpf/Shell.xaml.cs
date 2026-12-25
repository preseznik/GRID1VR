using System.Diagnostics;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;

namespace GRID1VR.Wpf;

// The window's state in one place: what the pages and the session panel draw.
internal sealed record LauncherNow
{
    public GameCheck Game { get; init; } = new(GameState.Missing, "");
    public bool Looked { get; init; } // the game folder has been looked at
    public bool Advanced { get; init; }
    public LaunchSteps? Steps { get; init; } // a session this launcher runs, until its files are back
    public bool VrRunning { get; init; } // GRID runs with the headset, started here or by an earlier launcher
    public string? VrEnded { get; init; } // it was started for the headset and goes on without: why, "" after Stop VR
    public string RuntimeProblem { get; init; } = "";

    public bool Starting => Steps is { Starting: true };
    // GRID runs in a session of ours; the launcher may have been opened again meanwhile.
    public bool Running => Steps is { Running: true } || Steps is null && Game is { Running: true, Pending: true };
    public bool Restoring => Steps is { Stage: SessionStage.Restoring };
    public bool Idle => Steps is null && !Running && Game.Elsewhere is null;
    public bool CanLaunch => Looked && Idle && Game.CanLaunch;
    public bool CanLaunchVr => Looked && Idle && Game.CanLaunchVr;
    public bool CanRestore => Looked && Idle && Game is { Pending: true, Running: false };
    public bool Locked => Looked && Idle && Game is { Locked: true, Running: false, Foreign: false, State: GameState.Ready or GameState.OtherVersion };
}

// Everything inside the launcher window: navigation, the current page and the session panel. The
// rules, the settings and the session itself are in Core. Kept apart from the window so that tests
// can draw it without opening one.
internal sealed partial class Shell : UserControl
{
    private sealed record PageInfo(string Id, string Label, string Icon, Func<Shell, FrameworkElement> Make);
    private static readonly PageInfo[] pages =
    [
        new("Drive", "Drive", "\uE804", s => new DrivePage(s)),
        new("Career", "Career", "\uE7C1", s => new CareerPage(s)),
        new("Graphics", "Graphics", "\uE7F4", s => new GraphicsPage(s)),
        new("Cockpit", "Cockpit", "\uEC4A", s => new CockpitPage(s)),
        new("Controls", "Controls", "\uE7FC", s => new ControlsPage(s)),
        new("System", "System", "\uE713", s => new SystemPage(s)),
        new("Help", "Help", "\uE897", s => new HelpPage(s)),
    ];
    public static IEnumerable<string> PageIds => pages.Select(p => p.Id);

    private readonly List<(PageInfo Page, RadioButton Item)> navigation = [];
    private readonly Dictionary<string, FrameworkElement> made = [];
    private readonly DispatcherTimer look = new() { Interval = TimeSpan.FromSeconds(2) }, clock = new() { Interval = TimeSpan.FromSeconds(1) },
        save = new() { Interval = TimeSpan.FromMilliseconds(600) };
    private CancellationTokenSource? cancel;
    private Action? whenDone;
    private bool closed, refreshing, looked, vrRunning;
    private string? vrEnded;
    private readonly SemaphoreSlim looks = new(1, 1); // one Look at a time
    private string page = "Drive", helpFrom = "Drive";
    private double helpFromOffset;
    private int layout = -1;

    public LauncherWork Work { get; }
    public LauncherSettings Settings { get; }
    public UpdateFlow Updating { get; }
    public GameCheck Game { get; private set; } = new(GameState.Missing, "");
    public IReadOnlyList<string> Installs { get; private set; } = [];
    // What a session can start with, in the career GRID has now.
    public RaceDay Races { get; private set; } = RaceDay.None;
    public LaunchSteps? Steps { get; private set; }
    // The running VR session as measured so far, otherwise the newest one that was measured.
    public VrReport? Report { get; private set; }
    public (int Width, int Height)? HeadsetSize { get; private set; }
    public string RuntimeProblem { get; private set; } = "";
    public string Notice { get; private set; } = "";
    public string GameFolder => Settings.GameFolder ?? "";
    // The VR quality and resolution from before the last recommendation.
    public (string Quality, int EyePercent)? Undo { get; set; }

    // Opens a dialog and returns when it closes. Tests answer it themselves.
    internal Action<DialogView> Present { get; set; }

    public Shell(LauncherSettings settings, LauncherWork? work = null)
    {
        Settings = settings;
        Work = work ?? new LauncherWork();
        Present = view => view.Show(this);
        Updating = new UpdateFlow(Work, () => Settings, () => GameFolder);
        Updating.Changed += Refresh;
        OpenXrRuntimes.OtherManifest = settings.OtherRuntimeManifest;
        InitializeComponent();
        VersionText.Text = Updates.CurrentVersion;
        if (pages.Any(p => p.Id == settings.LauncherPage)) page = settings.LauncherPage;
        foreach (var info in pages)
        {
            var item = new RadioButton { Name = "Nav" + info.Id, Content = info.Label, Tag = info.Icon, GroupName = "Pages", IsChecked = info.Id == page };
            AutomationProperties.SetName(item, info.Label);
            item.SetResourceReference(StyleProperty, "Nav");
            item.Checked += (_, _) => Open(info.Id);
            if (info.Id == "Help") HelpSlot.Child = item; // at the bottom, apart from the settings
            else Nav.Children.Add(item);
            navigation.Add((info, item));
        }
        ChoiceKeys.Attach(Nav);
        Session.Attach(this);
        Ui.Tip(AdvancedView, "Shows every setting. Switching never changes one.");
        AdvancedView.Ticked += value => { if (!refreshing) Edit(s => s.SimpleView = !value); };
        AddHandler(ButtonBase.ClickEvent, new RoutedEventHandler((_, e) => { if (e.OriginalSource is HelpLink link) ShowHelp(link.Topic); }));
        look.Tick += async (_, _) => { if (looks.CurrentCount > 0) await Look(); };
        clock.Tick += (_, _) => Session.ShowDial(Now);
        save.Tick += (_, _) => SaveNow();
        SizeChanged += (_, e) => Arrange(e.NewSize.Width);
        ShowPage();
        Refresh();
    }

    // --- Life of the window ---

    public async Task Start()
    {
        Try(Careers.Recover);
        await Look(everything: true);
        if (closed) return;
        look.Start();
        if (Settings.CheckUpdatesAtStartup) await Updating.Check(quiet: true);
    }

    // GRID and the restore guard keep running.
    public void Close()
    {
        if (closed) return;
        SaveNow();
        closed = true;
        look.Stop();
        clock.Stop();
        Updating.Dispose();
    }

    // True when the window may close now. A session that is still starting is cancelled, and one that
    // is putting files back is waited for; then when is called. A running one goes on: its guard
    // puts the files back once GRID closes.
    public bool MayClose(Action when)
    {
        if (Steps is null or { Running: true }) return true;
        whenDone = when;
        Cancel();
        return false;
    }

    // Reads what changes outside the launcher. everything: also what only changes with a session. Asked for
    // during another, it follows that one, which may have read what is no longer so.
    internal async Task Look(bool everything = false)
    {
        await looks.WaitAsync();
        var ended = false;
        try
        {
            if (closed) return;
            var folder = GameFolder;
            var runtime = Settings.Runtime;
            var seen = await Task.Run(() =>
            {
                var installs = everything ? Work.Installs() : null;
                if (folder.Length == 0 && installs is { Count: > 0 }) folder = installs[0];
                var vr = folder.Length > 0 ? Work.VrFolder(folder) : null;
                return (Folder: folder, Installs: installs, Game: Work.Check(folder), Races: Work.Races(folder), Vr: vr,
                    Live: vr is null ? null : Work.Report(vr), VrEnded: vr is null ? null : Work.VrEnded(vr, runtime), Last: everything ? Work.Report(null) : null, Size: everything ? Work.HeadsetSize() : null,
                    Problem: everything ? Work.RuntimeProblem(runtime) : null);
            });
            if (closed) return;
            if (Work.MergePanel(Settings)) SaveSoon(); // what the panel in the headset saved, while the session goes on
            if (GameFolder.Length == 0 && seen.Folder.Length > 0) { Settings.GameFolder = seen.Folder; SaveSoon(); }
            else if (!string.Equals(GameFolder, seen.Folder, StringComparison.OrdinalIgnoreCase)) return; // chosen anew meanwhile
            looked = true;
            (Game, Races) = (seen.Game, seen.Races);
            ended = vrRunning && seen.Vr is null;
            (vrRunning, vrEnded) = (seen.Vr is not null, seen.VrEnded);
            if (seen.Installs is not null) Installs = seen.Installs;
            if (everything) (Report, HeadsetSize) = (seen.Last, seen.Size);
            if (vrRunning) Report = seen.Live;
            if (seen.Problem is not null && Settings.Runtime == runtime) RuntimeProblem = seen.Problem;
            Refresh();
        }
        catch (Exception error) when (LauncherWork.Expected(error)) { if (!closed) Say(error.Message); }
        finally { looks.Release(); }
        if (ended && Steps is null) await Look(everything: true); // an earlier launcher's session has just ended
    }

    // --- Drawing the current state ---

    public LauncherNow Now => new()
    {
        Game = Game, Looked = looked, Advanced = !Settings.SimpleView, Steps = Steps, RuntimeProblem = RuntimeProblem,
        VrRunning = vrEnded is null && (vrRunning || Steps is { Running: true, Vr: true }), VrEnded = vrEnded,
    };

    // Every change ends here: the whole window is brought in line with the state.
    public void Refresh()
    {
        if (closed || refreshing) return;
        refreshing = true;
        try
        {
            var now = Now;
            AdvancedView.IsChecked = now.Advanced;
            (Page.Content as IPage)?.Show(now);
            Session.Show(now);
            ShowBar(now);
            UpdateAvailable.Visibility = Ui.Shown(Updating.Release is not null);
            if (Updating.Release is { } release) Ui.Tip(UpdateAvailable, $"Version {release.Tag} is out.");
        }
        finally { refreshing = false; }
    }

    private void ShowBar(LauncherNow now)
    {
        var (lamp, headline, _) = SessionPanel.Describe(now);
        BarLamp.State = lamp;
        Ui.Set(BarTitle, headline);
        Ui.Show(BarNotice, SessionToggle.IsChecked == true ? "" : Notice); // the panel shows it itself
        BarLaunch.Visibility = Ui.Shown(now.Idle);
        BarRunning.Visibility = Ui.Shown(!now.Idle);
        BarLaunchVr.IsEnabled = now.CanLaunchVr;
        BarLaunchMonitor.IsEnabled = now.CanLaunch;
        BarCancel.Visibility = Ui.Shown(now.Starting);
        BarCancel.IsEnabled = Steps is { Cancelled: false };
        BarStopVr.Visibility = Ui.Shown(now is { Running: true, VrRunning: true });
        BarEnd.Visibility = Ui.Shown(now.Running);
    }

    // Wide: named pages and the panel. Medium: page icons and the panel. Narrow: icons, and a bar at
    // the bottom whose Session button shows the panel in place of the page.
    private void Arrange(double width)
    {
        var next = width >= 1060 ? 2 : width >= 780 ? 1 : 0;
        if (next == layout) return;
        layout = next;
        bool names = next == 2, narrow = next == 0;
        NavColumn.Width = new GridLength(names ? 204 : 64);
        NavPane.Padding = names ? new Thickness(14, 24, 14, 14) : new Thickness(6, 18, 6, 10);
        Wordmark.Orientation = names ? Orientation.Horizontal : Orientation.Vertical;
        Wordmark.Margin = names ? new Thickness(15, 0, 0, 24) : new Thickness(3, 0, 0, 16);
        WordmarkText.Size = names ? 21 : 9;
        WordmarkPlate.Margin = names ? new Thickness(10, 0, 0, 0) : new Thickness(3, 6, 0, 0);
        foreach (var (info, item) in navigation)
        {
            item.Content = names ? info.Label : null;
            Ui.Tip(item, names ? null : info.Label);
        }
        UpdateAvailable.Content = names ? "New version" : null;
        AutomationProperties.SetName(UpdateAvailable, "New version");
        AdvancedView.Content = names ? "Advanced" : "";
        AutomationProperties.SetName(AdvancedView, "Advanced view");
        AdvancedLabel.Visibility = Ui.Shown(!names);
        VersionText.Visibility = Ui.Shown(names);
        Page.Margin = narrow ? new Thickness(20, 18, 20, 18) : new Thickness(32, 24, 32, 24);
        Bar.Visibility = Ui.Shown(narrow);
        ShowPanel();
    }

    private void ShowPanel()
    {
        var narrow = layout == 0;
        var instead = narrow && SessionToggle.IsChecked == true;
        PanelColumn.Width = new GridLength(narrow ? 0 : 316);
        Grid.SetColumn(PanelPane, narrow ? 1 : 2);
        PanelPane.Visibility = Ui.Shown(!narrow || instead);
        PageScroll.Visibility = Ui.Shown(!instead);
        Session.ShowActions(!narrow);
    }

    internal void Open(string id)
    {
        if (id == "Help" && page != "Help") (helpFrom, helpFromOffset) = (page, PageScroll.VerticalOffset);
        SessionToggle.IsChecked = false;
        if (page != id) { page = id; Settings.LauncherPage = id; SaveSoon(); }
        ShowPage();
        foreach (var (info, item) in navigation) item.IsChecked = info.Id == id;
        PageScroll.ScrollToTop();
    }

    private void ShowPage()
    {
        if (!made.TryGetValue(page, out var view)) view = made[page] = pages.Single(p => p.Id == page).Make(this);
        if (Page.Content == view) return;
        Page.Content = view;
        (view as IPage)?.Opened();
        Refresh();
    }

    // --- Settings ---

    // Every change is kept at once. It answers the last message, so that goes away.
    public void Edit(Action<LauncherSettings> change)
    {
        change(Settings);
        Notice = "";
        SaveSoon();
        Refresh();
    }
    public bool Folded(string section) => Settings.CollapsedSections.Contains(section);
    // closed: the section starts folded, and it is remembered when the player opened it.
    public void Fold(string section, bool folded, bool closed)
    {
        var (name, listed) = closed ? ("+" + section, !folded) : (section, folded);
        if (listed == Settings.CollapsedSections.Contains(name)) return;
        if (listed) Settings.CollapsedSections.Add(name);
        else Settings.CollapsedSections.Remove(name);
        SaveSoon();
    }

    // size: null while the window fills the screen; the size from before stays.
    public void KeepWindow(Size? size, bool maximized)
    {
        if (size is { Width: > 0, Height: > 0 } now) (Settings.WindowWidth, Settings.WindowHeight) = ((int)Math.Round(now.Width), (int)Math.Round(now.Height));
        Settings.WindowMaximized = maximized;
        SaveSoon();
    }
    // The theme that is chosen here, or Windows' own.
    public void ApplyTheme()
    {
        Theme.Chosen = Settings.Theme;
        Theme.Apply(Application.Current.Resources);
        if (Window.GetWindow(this) is { } window) Theme.TitleBar(window);
    }

    private void SaveSoon() { save.Stop(); save.Start(); }
    public bool SaveNow()
    {
        if (!save.IsEnabled || closed) return true;
        save.Stop();
        try { Work.Save(Settings); return true; }
        catch (Exception error) when (LauncherWork.Expected(error)) { Say("Your settings could not be saved. " + error.Message); return false; }
    }

    public async void ChooseRuntime(string runtime)
    {
        if (runtime == OpenXrRuntimes.Other && Settings.OtherRuntimeManifest is null && !PickManifest()) { Refresh(); return; }
        Edit(s => s.Runtime = runtime);
        await ReadRuntime();
    }
    public async void ChooseManifest() { if (PickManifest()) { Edit(s => s.Runtime = OpenXrRuntimes.Other); await ReadRuntime(); } }
    private bool PickManifest()
    {
        var pick = new Microsoft.Win32.OpenFileDialog { Title = "Choose the OpenXR runtime's .json file", Filter = "OpenXR runtime (*.json)|*.json" };
        if (pick.ShowDialog(Window.GetWindow(this)) != true) return false;
        Settings.OtherRuntimeManifest = OpenXrRuntimes.OtherManifest = pick.FileName;
        return true;
    }
    public async Task ReadRuntime()
    {
        var runtime = Settings.Runtime;
        var problem = await Task.Run(() => Work.RuntimeProblem(runtime));
        if (closed || Settings.Runtime != runtime) return;
        RuntimeProblem = problem;
        Refresh();
    }

    public async void ChooseGame(string folder)
    {
        if (folder == GameFolder) return;
        Edit(s => s.GameFolder = folder);
        (looked, vrRunning, vrEnded) = (false, false, null);
        Refresh();
        await Look();
    }

    // --- The session ---

    public async void Launch(bool vr)
    {
        if (Steps is not null || closed || !SaveNow()) return;
        var steps = Steps = new LaunchSteps(vr);
        cancel = new CancellationTokenSource();
        (Notice, vrEnded) = ("", null);
        clock.Start();
        Refresh();
        var outcome = "";
        var setUp = false;
        try
        {
            var progress = new Progress<SessionProgress>(update => { steps.Report(update); Refresh(); });
            var request = SessionRequest.From(Settings, GameFolder, vr);
            (var start, setUp) = await ControllersReady(request.Controls);
            if (start) outcome = (await Work.Run(request, progress, cancel.Token)).Outcome;
        }
        catch (OperationCanceledException) { outcome = "Launch cancelled. The original files are back."; }
        catch (Exception error) when (LauncherWork.Expected(error)) { outcome = error.Message; }
        finally
        {
            cancel.Dispose();
            cancel = null;
            Steps = null;
            clock.Stop();
        }
        if (closed) return;
        if (Work.MergePanel(Settings)) { SaveSoon(); SaveNow(); } // what the panel in the headset changed
        Say(outcome);
        if (whenDone is { } done) { whenDone = null; done(); return; }
        if (setUp) { Open("Controls"); ((ControlsPage)made["Controls"]).SetUp(); }
        await Look(everything: true);
    }

    // Asks before a controller would do nothing in GRID: one that is set up here and not connected now, or a
    // wheel GRID does not know. Start: the session may begin. SetUp: the player wants to set the wheel up first.
    private async Task<(bool Start, bool SetUp)> ControllersReady(DrivingControls controls)
    {
        var window = Window.GetWindow(this) is { } shown ? new WindowInteropHelper(shown).Handle : 0;
        var game = GameFolder;
        List<string> missing;
        string unknown;
        try
        {
            (missing, unknown) = await Task.Run(() =>
            {
                using var connected = Work.Controllers(window);
                return (controls.Enabled ? controls.Missing(connected.Devices) : [], controls.Unknown(connected.Devices, Work.KnownToGrid(game)));
            });
        }
        catch (Exception error) when (LauncherWork.Expected(error)) { return (true, false); } // it cannot be told
        if (missing.Count > 0)
            return (Ask("Start GRID", $"Not connected: {string.Join(", ", missing)}", "The controls you set for GRID need it. Connect it first, or start without it: those controls then do nothing.", "Start without it"), false);
        if (unknown.Length == 0 || unknown == Settings.WheelLeftOut) return (true, false);
        var ask = new QuestionView("Start GRID", $"GRID does not know your {unknown}", "It does nothing in the game until it is set up. The launcher asks for one control after the other, and GRID gets them for each session.",
            ["Set it up", "Start without it"]);
        Present(ask);
        if (ask.Answer == 1) Edit(s => s.WheelLeftOut = unknown); // not asked again
        return (ask.Answer == 1, ask.Answer == 0);
    }

    public void Cancel()
    {
        if (Steps is not { Starting: true, Cancelled: false } steps) return;
        steps.Cancelled = true;
        cancel?.Cancel();
        Refresh();
    }
    public void Toggle3D() { if (!Work.Request(GameFolder, "vr-toggle")) Say("No VR session is running."); }
    public void StopVr() => Say(Work.Request(GameFolder, "vr-stop") ? "The headset is let go. GRID goes on on the monitor." : "No VR session is running.");
    public async void EndSession()
    {
        if (!Ask("End session", "End this session?", "GRID closes. What you have not finished in it is lost, the same as when you close its window.", "End session")) return;
        Say("Closing GRID…");
        if (!await Work.End(GameFolder)) Say("GRID could not be closed from here. Quit it in the game.");
        else if (Steps is null) Say("GRID is closed. The original files are put back."); // by the restore guard
    }
    public async void Restore()
    {
        Say(await Task.Run(() => Work.Restore(GameFolder)));
        await Look();
    }

    // Windows asks the player whether GRID's folder may be opened to them.
    public async void AllowFolder()
    {
        Say(await Task.Run(() => Work.OpenFolder(GameFolder)) ?? "");
        await Look();
    }

    // --- Messages ---

    public void Say(string text) { if (closed) return; Notice = text.Trim(); Refresh(); }
    internal void Failed(Exception error) => Say("Something went wrong: " + error.Message);
    public bool Ask(string title, string heading, string text, string answer)
    {
        var ask = new QuestionView(title, heading, text, [answer]);
        Present(ask);
        return ask.Answer == 0;
    }
    // Runs something that can fail for reasons the player should read.
    public void Try(Action action)
    {
        try { action(); }
        catch (Exception error) when (LauncherWork.Expected(error)) { Say(error.Message); }
    }
    public void OpenLogs() => Try(() => { if (LauncherState.OpenLogs() is { } none) Say(none); });
    public void Browse(string address) => Try(() => LauncherState.OpenUrl(address));

    // --- Help and updates ---

    // Without a topic: the one about the page in front.
    public void ShowHelp(string topic = "")
    {
        if (topic.Length == 0 && page == "Help") return;
        if (topic.Length == 0) topic = page;
        Open("Help");
        ((HelpPage)made["Help"]).Select(topic);
    }
    public string HelpFrom => pages.Single(p => p.Id == helpFrom).Label;
    public void CloseHelp()
    {
        var offset = helpFromOffset;
        Open(helpFrom);
        Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => PageScroll.ScrollToVerticalOffset(offset));
    }
    internal void ScrollTo(UIElement part) => PageScroll.ScrollToVerticalOffset(PageScroll.VerticalOffset + part.TranslatePoint(new(0, 0), PageScroll).Y - 20);
    private void UpdateClick(object sender, RoutedEventArgs e)
    {
        Open("System");
        ((SystemPage)made["System"]).ShowUpdates();
    }

    private void SessionToggled(object sender, RoutedEventArgs e) { ShowPanel(); Refresh(); }
    private void LaunchClick(object sender, RoutedEventArgs e) => Launch(false);
    private void LaunchVrClick(object sender, RoutedEventArgs e) => Launch(true);
    private void CancelClick(object sender, RoutedEventArgs e) => Cancel();
    private void StopClick(object sender, RoutedEventArgs e) => StopVr();
    private void EndClick(object sender, RoutedEventArgs e) => EndSession();

    // The wheel scrolls: it never changes a closed list, and a list at its end passes it to the page.
    private void PageWheel(object sender, MouseWheelEventArgs e)
    {
        var inside = false;
        for (var item = e.OriginalSource as DependencyObject; item is not null && item != this; item = item is Visual ? VisualTreeHelper.GetParent(item) : LogicalTreeHelper.GetParent(item))
        {
            if (item is ComboBox { IsDropDownOpen: true } or Popup) return;
            if (item is ComboBox) inside = true;
            if (item is not ScrollViewer view) continue;
            if (!(e.Delta > 0 ? view.VerticalOffset > 0 : view.VerticalOffset < view.ScrollableHeight)) { inside = true; continue; }
            if (!inside) return; // the innermost scroller has room: WPF does the rest
            view.RaiseEvent(new MouseWheelEventArgs(e.MouseDevice, e.Timestamp, e.Delta) { RoutedEvent = MouseWheelEvent, Source = view });
            break;
        }
        e.Handled = true;
    }
}
