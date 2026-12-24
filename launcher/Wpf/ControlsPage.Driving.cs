using System.Globalization;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Threading;

namespace GRID1VR.Wpf;

// The wheel, pedals and shifter: which key, button or axis does what in GRID. A lamp beside each
// control lights up while it is used.
internal sealed partial class ControlsPage
{
    private readonly DispatcherTimer watch = new() { Interval = TimeSpan.FromMilliseconds(80) };
    private readonly List<(string Action, Lamp Lamp, Action Draw)> controlRows = [];
    private DrivingControls controls = DrivingControls.Load();
    private DrivingGroup part = DrivingControls.Groups[0];
    private IControllers? watched;
    private ControlsInUse inUse = new();
    private DeviceChanges? devices;
    private IReadOnlyList<Controller>? seen; // the controllers that were connected at the last look; null: nobody could tell
    private IReadOnlyCollection<string> known = []; // and the ones GRID listens to without the launcher
    private bool look = true, opening, dialog;

    private void AttachDriving()
    {
        OwnControls.Ticked += value => { if (!Showing) Change(c => c.Enabled = value); };
        DrivingPart.Fill([.. DrivingControls.Groups.Select(g => new Choice(g.Name, g.Name))]);
        DrivingPart.Chosen += name => { part = DrivingControls.Groups.Single(g => g.Name == name); MakeRows(); Shell.Refresh(); };
        FullLock.Moved += value => { if (!Showing) Change(c => c.SetFullLock((int)Math.Round(value), Value.WheelRotation)); };
        Bind(OwnRotation, CockpitPage.rotations, s => s.WheelRotation.ToString(CultureInfo.InvariantCulture), (s, v) => s.WheelRotation = int.Parse(v, CultureInfo.InvariantCulture));
        Ui.Tip(OwnRotation, "The same number as in your wheel's own software.");
        Ui.Tip(LiveInput, "Every wheel, pedal set and controller that is connected, live, and a test of the force feedback.");
        Ui.Tip(SaveSet, "For another wheel, or another driver.");
        MakeRows();
        ReadSets(null);
        watch.Tick += (_, _) => Watch();
        IsVisibleChanged += (_, _) => Watch();
        Unloaded += (_, _) => StopWatching();
    }

    private void Change(Action<DrivingControls> change) => Shell.Try(() =>
    {
        change(controls);
        controls.Save();
        Shell.Refresh();
    });

    private void MakeRows()
    {
        DrivingRows.Children.Clear();
        controlRows.Clear();
        foreach (var action in part.Actions)
        {
            string label = DrivingControls.Label(action), name = action.Replace(" ", "");
            var lamp = new Lamp { Margin = new Thickness(0, 0, 8, 0), VerticalAlignment = VerticalAlignment.Center };
            DockPanel.SetDock(lamp, Dock.Left);
            var what = new DockPanel { Width = 134, Margin = new Thickness(0, 9, 8, 0), VerticalAlignment = VerticalAlignment.Top, Children = { lamp, new TextBlock { Text = label, VerticalAlignment = VerticalAlignment.Center } } };
            DockPanel.SetDock(what, Dock.Left);

            var (key, clearKey, keyBoth) = Pair(name + "Key", "the key for " + label);
            key.Click += (_, _) => Set(action, key: true);
            clearKey.Click += (_, _) => Change(c => c.Remove(action, keyboard: true));
            var (control, clearControl, controlBoth) = Pair(name + "Control", "the wheel or controller input for " + label);
            control.Click += (_, _) => Set(action, key: false);
            clearControl.Click += (_, _) => Change(c => c.Remove(action, keyboard: false));
            var adjust = new Button { Name = name + "Adjust", Content = "\uE9E9", Padding = new Thickness(0), Width = 34, FontSize = 14, Margin = new Thickness(4, 0, 0, 0) };
            adjust.SetResourceReference(FontFamilyProperty, "Icons");
            AutomationProperties.SetName(adjust, "Dead zone and travel of " + label);
            Ui.Tip(adjust, "Dead zone and travel");
            adjust.Click += (_, _) => Adjust(action);
            DockPanel.SetDock(adjust, Dock.Right);
            controlBoth.Children.Insert(1, adjust);

            var both = new Columns { MinColumn = 160, Gap = 10, RowGap = 6, Children = { keyBoth, controlBoth } };
            DrivingRows.Children.Add(new DockPanel { Margin = new Thickness(0, 0, 0, 8), Children = { what, both } });
            controlRows.Add((action, lamp, () =>
            {
                var keys = controls.Of(action, keyboard: true).ToList();
                var inputs = controls.Of(action, keyboard: false).ToList();
                Show(key, keys.Count == 0 ? "No key" : string.Join(", ", keys.Select(ControlNames.Label)), "Key for " + label);
                Show(control, inputs.Count == 0 ? "Not set" : string.Join(", ", inputs.Select(ControlNames.Label)), "Input for " + label);
                Ui.Tip(control, inputs.Count == 0 ? "On a wheel, a pedal, a shifter or a controller." : string.Join("\n", inputs.Select(DrivingControls.Describe)));
                clearKey.IsEnabled = keys.Count > 0;
                clearControl.IsEnabled = inputs.Count > 0;
                adjust.Visibility = Ui.Shown(inputs.Any(b => b.IsAxis));
            }));
        }
        static void Show(Button button, string text, string name)
        {
            button.Content = new TextBlock { Text = text, TextTrimming = TextTrimming.CharacterEllipsis };
            AutomationProperties.SetName(button, $"{name}: {text}");
        }
    }

    private void DrawDriving(LauncherNow now)
    {
        var any = controls.Bindings.Count > 0;
        OwnControls.IsChecked = controls.Enabled;
        DrivingPart.Show(part.Name);
        Ui.Show(PartAbout, part.About);
        foreach (var row in controlRows) row.Draw();
        var problems = controls.Problems().ToList();
        if (seen is not null && controls.Missing(seen) is { Count: > 0 } missing) problems.Add($"Not connected: {string.Join(", ", missing)}.");
        if (controls.Enabled && !any) problems.Add("Nothing is set yet, so GRID uses its own.");
        Ui.Show(DrivingProblems, string.Join("\n", problems));
        var unknown = seen is null ? "" : controls.Unknown(seen, known);
        Ui.Show(WheelUnknown, unknown.Length == 0 ? "" : $"GRID does not know your {unknown}. It does nothing in the game until " + (controls.Bindings.All(b => b.Keyboard) ? "you set it up here." : "you turn on the controls set here."));

        var wheel = part == DrivingControls.Groups[0] && controls.Wheel() is not null;
        LockPart.Visibility = Ui.Shown(wheel);
        if (wheel)
        {
            FullLock.Maximum = Math.Max(100, Value.WheelRotation);
            FullLock.Show(controls.FullLock(Value.WheelRotation));
        }
        ClearAll.IsEnabled = SaveSet.IsEnabled = any;
        DrivingSection.Summary = unknown.Length > 0 ? "Not set up" : !controls.Enabled || !any ? "As set in GRID" : controls.Bindings.Where(b => !b.Keyboard).Select(b => ControlNames.DeviceLabel(b.Device)).Distinct().ToList() switch
        {
            [] => "Your keys", [var one] => one, { Count: var count } => $"{count} devices",
        };
        Watch();
    }

    // --- Setting them ---

    private void Set(string action, bool key)
    {
        var other = key ? null : controls.Of(action, keyboard: false).LastOrDefault();
        var view = new BindingView([new(DrivingControls.Label(action), "", [action])], Shell.Work.Controllers, key, other);
        Ask(view);
        if (view.Bindings.Count > 0) Change(c => { foreach (var binding in view.Bindings) Take(c, binding, view.Keep); });
    }
    // The first control that is set also turns them on. An axis that only moved to another input keeps its adjustments.
    private static void Take(DrivingControls c, DrivingBinding binding, bool keep = false)
    {
        if (c.Bindings.Count == 0) c.Enabled = true;
        var before = c.Of(binding.Action, binding.Keyboard).LastOrDefault();
        if (binding.IsAxis && before is { IsAxis: true } && before.Device == binding.Device && before.Input == binding.Input) binding = binding with { DeadZone = before.DeadZone, Saturation = before.Saturation };
        c.Assign(binding, keep);
    }
    private void Adjust(string action)
    {
        if (controls.Of(action, keyboard: false).LastOrDefault(b => b.IsAxis) is not { } axis) return;
        var view = new CalibrationView(axis, Shell.Work.Controllers);
        Ask(view);
        if (view.Answer is { } changed) Change(c => c.Bindings[c.Bindings.IndexOf(axis)] = changed);
    }
    private void SetUpAllClick(object sender, RoutedEventArgs e) => SetUp();
    internal void SetUp()
    {
        DrivingSection.IsExpanded = true;
        var view = new BindingView(DrivingControls.Groups, Shell.Work.Controllers);
        Ask(view);
        if (view.Bindings.Count > 0) Change(c => { foreach (var binding in view.Bindings) Take(c, binding); c.Enabled = true; });
    }
    private void LiveInputClick(object sender, RoutedEventArgs e) => Ask(new LiveInputView(Shell.Work.Controllers, controls));
    private void ClearAllClick(object sender, RoutedEventArgs e)
    {
        if (Shell.Ask("Remove all controls", "Remove all controls set here?", "GRID then uses its own again. Saved sets stay.", "Remove")) Change(c => { c.Bindings.Clear(); c.Enabled = false; });
    }

    // --- Saved sets ---

    private string? ChosenSet => (Sets.SelectedItem as Choice)?.Id;
    private void ReadSets(string? choose)
    {
        var all = DrivingControls.Sets().Select(name => new Choice(name, name)).ToList();
        var before = choose ?? ChosenSet;
        Sets.ItemsSource = all;
        Sets.SelectedItem = all.FirstOrDefault(s => s.Id == before) ?? all.FirstOrDefault();
        SetsRow.Visibility = DeleteSet.Visibility = Ui.Shown(all.Count > 0);
    }
    private void SaveSetClick(object sender, RoutedEventArgs e)
    {
        var name = new NameView("Save the controls", "Save these controls", "A set of controls for a wheel or a driver.", ChosenSet ?? "", "Save",
            text => text.Length == 0 ? "" : SettingsProfiles.ValidName(text) ? null : "A name has up to 40 characters, and none of \\ / : * ? \" < > |");
        Shell.Present(name);
        if (name.Answer is not { } chosen) return;
        if (DrivingControls.Sets().Contains(chosen, StringComparer.OrdinalIgnoreCase) && !Shell.Ask("Save the controls", $"Replace \"{chosen}\"?", "There is a set of that name already.", "Replace")) return;
        Shell.Try(() => { controls.SaveSet(chosen); ReadSets(chosen); });
    }
    private void UseSetClick(object sender, RoutedEventArgs e) => Shell.Try(() =>
    {
        if (ChosenSet is not { } name) return;
        if (DrivingControls.LoadSet(name) is not { } set) { Shell.Say($"\"{name}\" could not be read."); return; }
        Change(c => (c.Bindings, c.Enabled) = (set.Bindings, true));
        Shell.Say($"GRID gets the controls of \"{name}\".");
    });
    private void DeleteSetClick(object sender, RoutedEventArgs e) => Shell.Try(() =>
    {
        if (ChosenSet is not { } name || !Shell.Ask("Delete a set", $"Delete \"{name}\"?", "The controls in use stay as they are.", "Delete")) return;
        DrivingControls.DeleteSet(name);
        ReadSets(null);
    });

    // --- The lamps ---

    // The controllers are only read while the player looks at these rows, and never while GRID runs. What is
    // connected is looked up when the page opens, and after a change.
    private bool Looking => IsVisible && !dialog && Shell.Now.Idle && (look || DrivingSection.IsExpanded && controls.Bindings.Any(b => !b.Keyboard)) && Window.GetWindow(this) is { IsActive: true };

    private async void Watch()
    {
        if (!Looking) { if (watched is not null) StopWatching(); if (IsVisible && !dialog) watch.Start(); else watch.Stop(); return; }
        watch.Start();
        if (watched is null)
        {
            if (opening) return;
            opening = true;
            var handle = new WindowInteropHelper(Window.GetWindow(this)!).Handle;
            var game = Shell.GameFolder;
            IReadOnlyCollection<string> listens;
            try
            {
                (watched, listens) = await Task.Run(() =>
                {
                    var heard = Shell.Work.KnownToGrid(game);
                    return (Shell.Work.Controllers(handle), heard); // some wheels take a second
                });
            }
            catch (Exception error) when (LauncherWork.Expected(error)) { (look, seen) = (false, null); watch.Stop(); return; }
            finally { opening = false; }
            inUse = new();
            devices ??= new(handle, () => { look = true; StopWatching(); Watch(); });
            look = false;
            var now = watched.Devices;
            if (!Looking) StopWatching();
            if (seen is null || !seen.SequenceEqual(now)) { Found(now, listens); return; } // which comes back here
            if (watched is null) return;
        }
        var used = inUse.Actions(watched, controls.Bindings);
        foreach (var row in controlRows) row.Lamp.State = used.Contains(row.Action) ? LampState.Good : LampState.Off;
    }
    internal void Found(IReadOnlyList<Controller> controllers, IReadOnlyCollection<string> knownToGrid)
    {
        (seen, known) = (controllers, knownToGrid);
        Shell.Refresh();
    }
    private void StopWatching()
    {
        watched?.Dispose();
        watched = null;
        foreach (var row in controlRows) row.Lamp.State = LampState.Off;
    }
    // A dialog reads the controllers itself.
    private void Ask(DialogView view)
    {
        dialog = true;
        StopWatching();
        try { Shell.Present(view); }
        finally { dialog = false; }
        Watch();
    }
}
