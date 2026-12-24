using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;

namespace GRID1VR.Wpf;

// The headset's software, profiles, updates, the launcher's look, and repair.
internal sealed partial class SystemPage : SettingsPage
{
    private static readonly Choice[] themes = [new("", "As in Windows"), new("dark", "Dark"), new("light", "Light")];
    private IReadOnlyList<Choice> profiles = [];
    private string runtimeText = "", runtimeFor = "";
    private bool cleaning;

    public SystemPage(Shell shell)
    {
        InitializeComponent();
        Runtime.ItemsSource = SessionPanel.Runtimes;
        Attach(shell);
        Bind(CheckAtStart, s => s.CheckUpdatesAtStartup, (s, v) => s.CheckUpdatesAtStartup = v);
        Bind(Experimental, s => s.ExperimentalUpdates, (s, v) => s.ExperimentalUpdates = v);
        Bind(Diagnostics, s => s.Diagnostics, (s, v) => s.Diagnostics = v);
        Bind(ThemeChoice, themes, s => s.Theme, (s, v) => { s.Theme = v; Shell.ApplyTheme(); });
        Ui.Tip(ImportProfile, "Adds a profile from a file that was exported here.");
        Ui.Tip(ExportProfile, "Saves the chosen profile as a file, to share or to keep.");
        Ui.Tip(InstallUpdate, "Downloads the installer from GitHub, checks it against the release and starts it.");
    }

    public override void Opened()
    {
        ReadProfiles(null);
        ReadRuntime();
        var layers = Shell.Work.Layers();
        Layers.Children.Clear();
        foreach (var layer in layers)
        {
            var box = new Option { Content = layer.DisplayName, Note = LauncherState.LayerNote(layer), IsChecked = !Value.DisabledLayers.Contains(layer.Name) };
            box.Ticked += on => Shell.Edit(s => { s.DisabledLayers.RemoveAll(name => name == layer.Name); if (!on) s.DisabledLayers.Add(layer.Name); });
            Layers.Children.Add(box);
        }
        NoLayers.Visibility = Ui.Shown(layers.Count == 0);
    }

    protected override void Draw(LauncherNow now)
    {
        var value = Value;
        Runtime.SelectedItem = SessionPanel.Runtimes.FirstOrDefault(r => r.Id == value.Runtime);
        ChooseManifest.Visibility = Ui.Shown(value.Runtime == OpenXrRuntimes.Other);
        Runtime.IsEnabled = ChooseManifest.IsEnabled = now.Idle;
        if (runtimeFor != value.Runtime + value.OtherRuntimeManifest) ReadRuntime();
        RuntimeSection.Summary = OpenXrRuntimes.Label(value.Runtime);

        OwnProfiles.Visibility = ExportProfile.Visibility = DeleteProfile.Visibility = Ui.Shown(profiles.Count > 0);
        ProfileSection.Summary = profiles.Count == 0 ? "" : LauncherState.Count(profiles.Count, "profile");
        SaveProfile.IsEnabled = SettingsProfiles.ValidName(ProfileName.Text.Trim());

        var update = Shell.Updating;
        Ui.Set(UpdateText, update.Status.Length > 0 ? update.Status : $"This is version {Updates.CurrentVersion}.");
        UpdateSection.Summary = update.Release is { } release ? $"Version {release.Tag} is out" : Updates.CurrentVersion;
        CheckUpdates.Visibility = Ui.Shown(!update.Busy && !update.CanInstall);
        InstallUpdate.Visibility = Ui.Shown(update.CanInstall);
        InstallUpdate.IsEnabled = now.Idle && !now.Game.Running;
        CancelUpdate.Visibility = Ui.Shown(update.Progress is not null);
        UpdateProgress.Visibility = Ui.Shown(update.Progress is not null);
        UpdateProgress.Value = update.Progress ?? 0;

        ThemeSection.Summary = themes.FirstOrDefault(t => t.Id == value.Theme)?.Label ?? "";
        RestoreFiles.IsEnabled = now.CanRestore;
        Ui.Set(RestoreText, now.CanRestore ? "The last session did not finish. This puts back what it changed."
            : now.Running || now.Starting || now.Game.Elsewhere is not null ? "GRID runs from here. Its files are put back when it closes." : "The game folder is as it was. There is nothing to restore.");
        CleanUp.IsEnabled = now.Idle && !cleaning;
        Defaults.IsEnabled = now.Idle;
    }

    // --- Headset software ---

    private async void ReadRuntime()
    {
        var runtime = Value.Runtime;
        runtimeFor = runtime + Value.OtherRuntimeManifest;
        runtimeText = await Task.Run(() => Shell.Work.Describe(runtime));
        if (Value.Runtime == runtime) Ui.Set(RuntimeText, runtimeText);
    }
    private void RuntimeChanged(object sender, SelectionChangedEventArgs e) { if (!Showing && Runtime.SelectedItem is Choice item) Shell.ChooseRuntime(item.Id); }
    private void ManifestClick(object sender, RoutedEventArgs e) => Shell.ChooseManifest();

    // --- Profiles ---

    private void ReadProfiles(string? choose)
    {
        profiles = [.. SettingsProfiles.Names().Select(name => new Choice(name, name))];
        var before = choose ?? (Profiles.SelectedItem as Choice)?.Id;
        Profiles.ItemsSource = profiles;
        Profiles.SelectedItem = profiles.FirstOrDefault(p => p.Id == before) ?? profiles.FirstOrDefault();
    }
    private string? Chosen => (Profiles.SelectedItem as Choice)?.Id;
    private void NameTyped(object sender, TextChangedEventArgs e) { if (Shell is not null) SaveProfile.IsEnabled = SettingsProfiles.ValidName(ProfileName.Text.Trim()); }

    private void SaveProfileClick(object sender, RoutedEventArgs e) => Shell.Try(() =>
    {
        var name = ProfileName.Text.Trim();
        if (profiles.Any(p => p.Id.Equals(name, StringComparison.OrdinalIgnoreCase)) &&
            !Shell.Ask("Settings profiles", $"Replace \"{name}\"?", "A profile of that name is there already. It gets the settings as they are now.", "Replace")) return;
        SettingsProfiles.Save(name, Value);
        ProfileName.Text = "";
        ReadProfiles(name);
        Shell.Say($"Saved as \"{name}\".");
    });
    private void LoadProfileClick(object sender, RoutedEventArgs e) => Shell.Try(() =>
    {
        if (Chosen is not { } name) return;
        var profile = SettingsProfiles.Load(name);
        Shell.Edit(s => s.CopyVrSettings(profile));
        Shell.Say($"Using the settings of \"{name}\".");
    });
    private void DeleteClick(object sender, RoutedEventArgs e) => Shell.Try(() =>
    {
        if (Chosen is not { } name || !Shell.Ask("Settings profiles", $"Delete \"{name}\"?", "The settings in use now stay as they are.", "Delete")) return;
        SettingsProfiles.Delete(name);
        ReadProfiles(null);
        Shell.Refresh();
    });
    private void ImportClick(object sender, RoutedEventArgs e)
    {
        var pick = new Microsoft.Win32.OpenFileDialog { Title = "Import a settings profile", Filter = "Settings profile (*.json)|*.json" };
        if (pick.ShowDialog(Window.GetWindow(this)) == true) Shell.Try(() => { var name = SettingsProfiles.Import(pick.FileName); ReadProfiles(name); Shell.Say($"Added \"{name}\". Choose Use to drive with it."); });
    }
    private void ExportClick(object sender, RoutedEventArgs e)
    {
        if (Chosen is not { } name) return;
        var pick = new Microsoft.Win32.SaveFileDialog { Title = "Export the settings profile", Filter = "Settings profile (*.json)|*.json", FileName = name + ".json" };
        if (pick.ShowDialog(Window.GetWindow(this)) == true) Shell.Try(() => { SettingsProfiles.Export(name, pick.FileName); Shell.Say($"Saved {pick.FileName}."); });
    }

    // --- Updates ---

    public void ShowUpdates()
    {
        UpdateSection.IsExpanded = true;
        Dispatcher.BeginInvoke(System.Windows.Threading.DispatcherPriority.Loaded, () => Shell.ScrollTo(UpdateSection));
    }
    private async void CheckClick(object sender, RoutedEventArgs e) => await Shell.Updating.Check();
    private async void InstallClick(object sender, RoutedEventArgs e) => await Shell.Updating.Install();
    private void CancelUpdateClick(object sender, RoutedEventArgs e) => Shell.Updating.Cancel();
    private void ReleaseClick(object sender, RoutedEventArgs e) => Shell.Browse(Shell.Updating.Release?.Page.AbsoluteUri ?? Updates.Repository + "/releases");

    // --- Files ---

    private void RestoreClick(object sender, RoutedEventArgs e) => Shell.Restore();
    private void LogsClick(object sender, RoutedEventArgs e) => Shell.OpenLogs();
    private async void CleanUpClick(object sender, RoutedEventArgs e)
    {
        var game = Shell.GameFolder;
        cleaning = true;
        Shell.Refresh();
        try
        {
            var view = new CleanupView(await Task.Run(() => Shell.Work.Leftovers(game)));
            Shell.Present(view);
            if (!view.Confirmed) return;
            var chosen = view.Chosen;
            Shell.Say(LauncherState.CleanupDone(await Task.Run(() => Shell.Work.Clean(chosen, game))));
        }
        catch (Exception error) when (LauncherWork.Expected(error)) { Shell.Say(error.Message); }
        finally { cleaning = false; Shell.Refresh(); }
    }
    private void DefaultsClick(object sender, RoutedEventArgs e)
    {
        if (!Shell.Ask("Restore defaults", "Restore every setting?", "Graphics, cockpit, keys and the monitor's settings go back to how they were at first. Saved profiles stay.", "Restore")) return;
        Shell.Edit(s => s.RestoreDefaults());
        Shell.Say("The settings are back to their defaults.");
    }
}
