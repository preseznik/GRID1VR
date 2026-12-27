using System.Globalization;
using System.Windows;
using System.Windows.Controls;

namespace GRID1VR.Wpf;

// Where GRID is, what it starts with, the keys for the drive, and the game's picture on the monitor.
internal sealed partial class DrivePage : SettingsPage
{
    internal static readonly Choice[] Antialiasing = [new("-1", "GRID's own"), new("0", "Off"), new("2", "2×"), new("4", "4×"), new("8", "8×")];
    private static readonly Choice[] starts = [new("menus", "GRID's menus"), new("race", "Straight in a race")];
    private static readonly Choice[] displays = [new("", "GRID's own"), new("fullscreen", "Fullscreen"), new("window", "Window")],
        vsyncs = [new("", "GRID's own"), new("on", "On"), new("off", "Off")],
        qualities = [.. MonitorVideo.Qualities.Select(q => new Choice(q.Id, q.Id.Length == 0 ? "GRID's own" : q.Label))];
    private readonly List<(string Size, List<int> Rates)> modes;
    private IReadOnlyList<Choice> folders = [], rates = [];
    private string? ratesFor;

    public DrivePage(Shell shell)
    {
        InitializeComponent();
        Attach(shell);
        modes = shell.Work.Modes();
        Bind(Resolution, [new("", "GRID's own"), .. modes.Select(m => new Choice(m.Size, m.Size.Replace("x", " × ")))], s => s.MonitorResolution, (s, size) =>
        {
            s.MonitorResolution = size;
            if (!Rates(size).Contains(s.MonitorRefresh)) s.MonitorRefresh = 0;
        });
        Bind(Display, displays, s => s.MonitorDisplay, (s, v) => s.MonitorDisplay = v);
        Bind(Vsync, vsyncs, s => s.MonitorVsync, (s, v) => s.MonitorVsync = v);
        Bind(Quality, qualities, s => s.MonitorQuality, (s, v) => s.MonitorQuality = v);
        Bind(Msaa, Antialiasing, s => s.MonitorMsaa.ToString(CultureInfo.InvariantCulture), (s, v) => s.MonitorMsaa = int.Parse(v, CultureInfo.InvariantCulture));
        Bind(Start, starts, s => s.StartInRace ? "race" : "menus", (s, v) => s.StartInRace = v == "race");
        Bind(RaceLaps, s => s.RaceLaps, (s, v) => s.RaceLaps = v);
        Bind(RaceOpponents, s => s.RaceOpponents, (s, v) => s.RaceOpponents = v);
        RaceOpponents.Words = value => value == 0 ? "none, you are alone" : null;
        List(RaceKind, (s, id) => s.RaceKind = Number(id));
        List(RaceCar, (s, id) => s.RaceCar = Number(id));
        List(RaceLivery, (s, id) => s.RaceLivery = Number(id));
        List(RaceTrack, (s, track) => s.RaceRoute = Shell.Races.Choose(s)!.Car.Routes.First(r => r.Track == track).Id);
        List(RaceRoute, (s, id) => s.RaceRoute = Number(id));
        List(RaceTime, (s, id) => s.RaceMinutes = Number(id));
        List(RaceDifficulty, (s, id) => s.RaceDifficulty = Number(id));
        Bind(SkipIntro, s => s.SkipIntro, (s, v) => s.SkipIntro = v);
        Bind(BackgroundPlay, s => s.BackgroundPlay, (s, v) => s.BackgroundPlay = v);
        Bind(HeadsetPause, s => s.HeadsetPause, (s, v) => s.HeadsetPause = v);
        Ui.Tip(Folder, "The folder with grid.exe in it. The list has every GRID found on this PC.");
        Ui.Tip(Vsync, "On holds the frame rate to the monitor's, without tearing.");
        Ui.Tip(OpenPhotos, LauncherState.PhotosFolder);
        Ui.Tip(RaceDifficulty, "What you choose here stays set in GRID, as if you had chosen it there.");
    }

    private static int Number(string id) => int.Parse(id, CultureInfo.InvariantCulture);
    private static string Text(int id) => id.ToString(CultureInfo.InvariantCulture);
    private void List(ComboBox box, Action<LauncherSettings, string> change) =>
        box.SelectionChanged += (_, _) => { if (!Showing && box.SelectedItem is Choice item) Shell.Edit(s => change(s, item.Id)); };
    // A list whose entries depend on the choices before it.
    private static void Fill(ComboBox box, IEnumerable<Choice> items, string chosen)
    {
        var list = items.ToList();
        if (box.ItemsSource is not IEnumerable<Choice> shown || !shown.SequenceEqual(list)) box.ItemsSource = list;
        box.SelectedItem = list.FirstOrDefault(item => item.Id == chosen);
    }

    private void DrawRace(LauncherNow now)
    {
        var race = Value.StartInRace ? Shell.Races.Choose(Value) : null;
        Ui.Show(StartText, !Value.StartInRace ? "GRID opens on its title screen, as it always does."
            : race is not null ? "GRID goes from its loading screen into this race of its Race Day. Pausing, Flashbacks and the results are as always, and when you leave the race GRID closes."
            : now.Looked && now.Game.State != GameState.Missing ? "GRID starts at its menus until you have a career: it asks for your name first. Drive once, then choose a race here." : "");
        RacePart.Visibility = Ui.Shown(race is not null);
        StartSection.Summary = race is null ? "At its menus" : $"{race.Kind.Name}, {race.Car.Name}, {race.Route.Track}, {race.Length}";
        if (race is null) return;
        Fill(RaceKind, Shell.Races.Kinds.Select(k => new Choice(Text(k.Id), k.Name)), Text(race.Kind.Id));
        Fill(RaceCar, race.Kind.Cars.Select(c => new Choice(Text(c.Id), c.Name)), Text(race.Car.Id));
        Fill(RaceLivery, race.Car.Liveries.Select(l => new Choice(Text(l.Id), l.Name)), Text(race.Livery.Id));
        Fill(RaceTrack, race.Car.Routes.Select(r => r.Track).Distinct().Select(track => new Choice(track, track)), race.Route.Track);
        Fill(RaceRoute, race.Car.Routes.Where(r => r.Track == race.Route.Track).Select(r => new Choice(Text(r.Id), r.Kilometres > 0 ? $"{r.Name}, {r.Kilometres.ToString("0.0", CultureInfo.CurrentCulture)} km" : r.Name)), Text(race.Route.Id));
        Fill(RaceTime, race.Kind.Minutes.Select(m => new Choice(Text(m), Race.Time(m))), Text(race.Minutes));
        Fill(RaceDifficulty, Shell.Races.Difficulties.Select((name, i) => new Choice(Text(i + 1), name)).Prepend(new("0", "As in GRID")), Text(race.Difficulty));
        RaceTimePart.Visibility = Ui.Shown(race.Minutes > 0);
        RaceLaps.Visibility = Ui.Shown(race.Minutes == 0 && race.Route.Laps > 1);
        RaceOpponents.Visibility = Ui.Shown(race.Kind.Opponents && race.Route.Cars > 1);
        RaceOpponents.Maximum = race.Route.Cars - 1;
        RaceMore.Visibility = Ui.Shown(Shell.Races.More);
    }

    // The refresh rates of a size; without one, all that the monitor has.
    private IEnumerable<int> Rates(string size) => modes.Where(m => size.Length == 0 || m.Size == size).SelectMany(m => m.Rates).Distinct().OrderDescending();

    protected override void Draw(LauncherNow now)
    {
        var found = Shell.Installs.Append(Shell.GameFolder).Where(folder => folder.Length > 0).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        if (!found.SequenceEqual(folders.Select(f => f.Id))) folders = [.. found.Select(folder => new Choice(folder, folder))];
        if (folders.Count > 0) Select(Folder, folders, folders.First(f => f.Id.Equals(Shell.GameFolder, StringComparison.OrdinalIgnoreCase) || Shell.GameFolder.Length == 0).Id);
        Folder.IsEnabled = folders.Count > 0 && now.Idle;
        ChooseFolder.IsEnabled = now.Idle;
        OpenFolder.Visibility = Ui.Shown(now.Game.State != GameState.Missing);
        GameLamp.State = !now.Looked ? LampState.Off : now.Game switch
        {
            { State: GameState.OtherVersion } or { State: GameState.Ready, Vr: VrSupport.Unsure } => LampState.Warn,
            { State: GameState.Ready } => LampState.Good,
            _ => LampState.Bad,
        };
        Ui.Set(GameText, !now.Looked ? "Looking for GRID…" : now.Game.State != GameState.Ready ? now.Game.Text : now.Game.Text + now.Game.Vr switch
        {
            VrSupport.Tested => ". This version works in VR.",
            VrSupport.Expected => ". VR should work with it, but it is only tested with GRID from Steam.",
            _ => ". VR needs version 1.30. Launch VR to see whether it is that one.",
        });

        var value = Value;
        if (ratesFor != value.MonitorResolution)
        {
            ratesFor = value.MonitorResolution;
            rates = [new("0", "GRID's own"), .. Rates(ratesFor).Select(rate => new Choice(rate.ToString(CultureInfo.InvariantCulture), rate.ToString(CultureInfo.CurrentCulture) + " Hz"))];
        }
        Select(Refresh, rates, value.MonitorRefresh.ToString(CultureInfo.InvariantCulture));
        var chosen = new[]
        {
            value.MonitorResolution.Replace("x", " × "), value.MonitorRefresh > 0 ? value.MonitorRefresh.ToString(CultureInfo.CurrentCulture) + " Hz" : "",
            value.MonitorDisplay.Length > 0 ? displays.FirstOrDefault(d => d.Id == value.MonitorDisplay)?.Label.ToLowerInvariant() : "",
            value.MonitorQuality.Length > 0 ? qualities.FirstOrDefault(q => q.Id == value.MonitorQuality)?.Label + " quality" : "",
        };
        MonitorSection.Summary = string.Join(", ", chosen.Where(part => !string.IsNullOrEmpty(part))) is { Length: > 0 } text ? text : "GRID's own settings";

        DrawRace(now);
        var shot = new Shortcut(value.ShotKey, value.ShotMods);
        Ui.Set(PhotosText, shot.Key == 0 ? "The key for 3D screenshots is off. Choose one under Controls." : $"{shot} in the cockpit saves what both eyes see, side by side, for viewers and players that show 3D pictures.");
        var keys = Keys(value);
        if (KeyList.ItemsSource is not IEnumerable<Choice> shown || !shown.SequenceEqual(keys)) KeyList.ItemsSource = keys;
    }

    // The player's own keys and what they do, for this page.
    private static List<Choice> Keys(LauncherSettings s)
    {
        var keys = new List<Choice>();
        void Add(int key, int mods, string text) { if (key != 0) keys.Add(new(new Shortcut(key, mods).ToString(), text)); }
        Add(s.RecenterKey, s.RecenterMods, "Recentre. Sit as you drive, look straight ahead and press it.");
        Add(s.PanelKey, 0, "Settings panel: move the seat, the race HUD and the menu screen without taking the headset off.");
        keys.Add(new("Ctrl+Numpad", "Move the seat: 8 and 2 forward and back, 4 and 6 to the sides, 9 and 3 up and down. 5 puts it back."));
        Add(s.VrKey, s.VrMods, "Show the race in 3D or on the flat screen.");
        Add(s.FpsKey, s.FpsMods, "Show the frame rate.");
        return keys;
    }

    private void FolderChanged(object sender, SelectionChangedEventArgs e) { if (!Showing && Folder.SelectedItem is Choice item) Shell.ChooseGame(item.Id); }
    private void RefreshChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!Showing && Refresh.SelectedItem is Choice item) Shell.Edit(s => s.MonitorRefresh = int.Parse(item.Id, CultureInfo.InvariantCulture));
    }
    private void ChooseClick(object sender, RoutedEventArgs e)
    {
        var pick = new Microsoft.Win32.OpenFolderDialog { Title = "Choose the folder with grid.exe in it", InitialDirectory = Directory.Exists(Shell.GameFolder) ? Shell.GameFolder : "" };
        if (pick.ShowDialog(Window.GetWindow(this)) == true) Shell.ChooseGame(pick.FolderName);
    }
    private void OpenFolderClick(object sender, RoutedEventArgs e) => Shell.Try(() => LauncherState.OpenFolder(Shell.GameFolder));
    private void PhotosClick(object sender, RoutedEventArgs e) => Shell.Try(LauncherState.OpenPhotos);
    private void KeysClick(object sender, RoutedEventArgs e) => Shell.Open("Controls");
}
