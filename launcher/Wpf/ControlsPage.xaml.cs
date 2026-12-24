using System.Globalization;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;

namespace GRID1VR.Wpf;

// The keys and buttons that work while GRID runs in VR, force feedback, and the driving controls
// (ControlsPage.Driving.cs).
internal sealed partial class ControlsPage : SettingsPage
{
    // One thing a key does. Single: without Ctrl, Alt or Shift. Button: it can have one on a wheel or controller too.
    private sealed record Row(string Id, string Label, string Note, Func<LauncherSettings, Shortcut> Read, Action<LauncherSettings, Shortcut> Write, bool Single = false,
        Func<LauncherSettings, DeviceButton?>? ReadButton = null, Action<LauncherSettings, DeviceButton?>? WriteButton = null);
    private static readonly Row[] rows =
    [
        new("Recentre", "Recentre", "Puts the seat, or the menu screen, where you look.", s => new(s.RecenterKey, s.RecenterMods), (s, k) => (s.RecenterKey, s.RecenterMods) = (k.Key, k.Mods),
            ReadButton: s => s.Recenter, WriteButton: (s, b) => (s.RecenterDevice, s.RecenterButton) = (b?.Device, b?.Button ?? 0)),
        new("Panel", "Settings panel", "Seat, race HUD and menu screen, in the headset.", s => new(s.PanelKey, 0), (s, k) => s.PanelKey = k.Key, Single: true),
        new("Switch", "3D or flat screen", "Switches the race between the two.", s => new(s.VrKey, s.VrMods), (s, k) => (s.VrKey, s.VrMods) = (k.Key, k.Mods),
            ReadButton: s => s.VrSwitch, WriteButton: (s, b) => (s.VrDevice, s.VrButton) = (b?.Device, b?.Button ?? 0)),
        new("Rate", "Frame rate", "Shows or hides it.", s => new(s.FpsKey, s.FpsMods), (s, k) => (s.FpsKey, s.FpsMods) = (k.Key, k.Mods)),
        new("Shot", "3D screenshot", "Both eyes, side by side.", s => new(s.ShotKey, s.ShotMods), (s, k) => (s.ShotKey, s.ShotMods) = (k.Key, k.Mods)),
    ];
    private static readonly Choice[] pads = [.. LauncherState.PanelPadButtons.Select(b => new Choice(b.Mask.ToString(CultureInfo.InvariantCulture), b.Mask == 0 ? "No button" : b.Name))];

    private readonly List<Action<LauncherSettings>> write = [];
    private Button? waiting; // for a key
    private CancellationTokenSource? listening; // for a button

    public ControlsPage(Shell shell)
    {
        InitializeComponent();
        Attach(shell);
        Bind(FfbWeight, s => s.FfbWeight, (s, v) => s.FfbWeight = v);
        Bind(FfbEffects, s => s.FfbEffects, (s, v) => s.FfbEffects = v);
        Bind(Rumble, s => s.RumblePercent, (s, v) => s.RumblePercent = v);
        Bind(RumbleEngine, s => s.RumbleEngine, (s, v) => s.RumbleEngine = v);
        Bind(RumbleBraking, s => s.RumbleBraking, (s, v) => s.RumbleBraking = v);
        Ui.Tip(FfbWeight, "How hard the wheel pulls and how heavy it turns.");
        Ui.Tip(FfbEffects, "Kerbs, bumps, gear changes and impacts.");
        AttachDriving();
        AttachTelemetry();
        Ui.Tip(Rumble, "GRID's rumble is weak on many controllers. Above 100% the weak parts grow, and full rumble stays full.");
        Ui.Tip(RumbleEngine, "On the controller you drive with: stronger as the engine revs, with a pulse at the limiter, a kick at each gear change and a flutter when the wheels spin.");
        Ui.Tip(RumbleBraking, "On the controller you drive with: stronger with the brake and the speed, and a fast pulse when a wheel locks.");
        foreach (var row in rows)
        {
            var what = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            what.Children.Add(new TextBlock { Text = row.Label });
            var note = new TextBlock { Text = row.Note };
            note.SetResourceReference(StyleProperty, "Hint");
            what.Children.Add(note);
            var keys = new Columns { MinColumn = 150, Gap = 10, RowGap = 6, VerticalAlignment = VerticalAlignment.Center };
            keys.Children.Add(Key(row));
            if (row.Id == "Panel") keys.Children.Add(Pad());
            else if (row.ReadButton is not null) keys.Children.Add(Button(row));
            Rows.Children.Add(new Columns { MinColumn = 270, Gap = 20, RowGap = 6, Margin = new Thickness(0, 0, 0, 16), Children = { what, keys } });
        }
    }

    // A button that shows what is set, and beside it one that takes it away.
    private (Button Set, Button Clear, DockPanel Both) Pair(string name, string label)
    {
        var clear = new Button { Name = name + "Clear", Content = "\uE711", Padding = new Thickness(0), Width = 34, FontSize = 11, Margin = new Thickness(4, 0, 0, 0) };
        clear.SetResourceReference(FontFamilyProperty, "Icons");
        AutomationProperties.SetName(clear, "Remove " + label);
        Ui.Tip(clear, "Remove");
        DockPanel.SetDock(clear, Dock.Right);
        var set = new Button { Name = name, Padding = new Thickness(10, 0, 10, 0) };
        set.SetResourceReference(FontFamilyProperty, "Head");
        return (set, clear, new DockPanel { Children = { clear, set } });
    }

    private DockPanel Key(Row row)
    {
        var (set, clear, both) = Pair(row.Id + "Key", "the key for " + row.Label);
        set.Click += (_, _) => { waiting = set; Shell.Refresh(); };
        // Tab, Enter and the arrows are keys like any other while it waits.
        set.PreviewKeyDown += (_, e) =>
        {
            if (waiting != set) return;
            e.Handled = true;
            var key = e.Key == System.Windows.Input.Key.System ? e.SystemKey : e.Key;
            if (key is System.Windows.Input.Key.LeftCtrl or System.Windows.Input.Key.RightCtrl or System.Windows.Input.Key.LeftAlt or System.Windows.Input.Key.RightAlt
                or System.Windows.Input.Key.LeftShift or System.Windows.Input.Key.RightShift or System.Windows.Input.Key.LWin or System.Windows.Input.Key.RWin || e.IsRepeat) return;
            waiting = null;
            if (key == System.Windows.Input.Key.Escape) { Shell.Refresh(); return; }
            var held = Keyboard.Modifiers;
            Shell.Edit(s => row.Write(s, Shortcut(key, held, row.Single)));
        };
        set.LostKeyboardFocus += (_, _) => { if (waiting == set) { waiting = null; Shell.Refresh(); } };
        clear.Click += (_, _) => Shell.Edit(s => row.Write(s, GRID1VR.Shortcut.None));
        write.Add(s =>
        {
            var text = waiting == set ? "Press a key…" : row.Read(s) is { Key: not 0 } key ? key.ToString() : "No key";
            set.Content = text;
            AutomationProperties.SetName(set, $"Key for {row.Label}: {text}");
            clear.IsEnabled = row.Read(s).Key != 0;
        });
        return both;
    }

    internal static Shortcut Shortcut(Key key, ModifierKeys held, bool single) =>
        new(KeyInterop.VirtualKeyFromKey(key), single ? 0 : (held.HasFlag(ModifierKeys.Control) ? 1 : 0) | (held.HasFlag(ModifierKeys.Alt) ? 2 : 0) | (held.HasFlag(ModifierKeys.Shift) ? 4 : 0));

    private DockPanel Button(Row row)
    {
        var (set, clear, both) = Pair(row.Id + "Button", "the button for " + row.Label);
        var here = false;
        Ui.Tip(set, "A button on your wheel or controller that does the same.");
        set.Click += async (_, _) =>
        {
            if (here) { listening?.Cancel(); return; }
            listening?.Cancel();
            using var mine = listening = new CancellationTokenSource();
            here = true;
            Shell.Refresh();
            DeviceButton? pressed = null;
            try { pressed = await Joysticks.Capture(Shell.Work.Joysticks, TimeSpan.FromSeconds(8), mine.Token); }
            catch (OperationCanceledException) { }
            here = false;
            if (listening == mine) listening = null;
            if (pressed is null) Shell.Refresh();
            else Shell.Edit(s => row.WriteButton!(s, pressed));
        };
        clear.Click += (_, _) => { listening?.Cancel(); Shell.Edit(s => row.WriteButton!(s, null)); };
        write.Add(s =>
        {
            var now = row.ReadButton!(s);
            set.Content = new TextBlock { Text = here ? "Press a button…" : now is null ? "No button" : $"{now.Device} {now.Button}", TextTrimming = TextTrimming.CharacterEllipsis };
            AutomationProperties.SetName(set, $"Button for {row.Label}: " + (here ? "press a button" : now?.ToString() ?? "none"));
            clear.IsEnabled = now is not null;
        });
        return both;
    }

    private ComboBox Pad()
    {
        var box = new ComboBox { Name = "PanelPad" };
        AutomationProperties.SetName(box, "Controller button for the settings panel");
        Ui.Tip(box, "On an Xbox controller. In VR, GRID does not get this button: View starts a Flashback in GRID, LB and RB change gear or the camera. The panel shows what the other buttons do in it.");
        Bind(box, pads, s => s.PanelPadButton.ToString(CultureInfo.InvariantCulture), (s, v) => s.PanelPadButton = int.Parse(v, CultureInfo.InvariantCulture));
        return box;
    }

    protected override void Draw(LauncherNow now)
    {
        var value = Value;
        foreach (var item in write) item(value);
        Ui.Show(Doubles, string.Join("\n", Twice(value)));
        ShortcutSection.Summary = $"{rows[0].Read(value)} to recentre";
        string Percent(int number) => number == 0 ? "off" : number.ToString(CultureInfo.CurrentCulture) + "%";
        var own = Feel(value) == grids;
        FeelReset.IsEnabled = !own;
        DrawDriving(now);
        DrawTelemetry();
        FeelSection.Summary = own ? "GRID's own" : string.Join(", ", new[] { ("Weight", value.FfbWeight, 100), ("vibration", value.FfbEffects, 100), ("rumble", value.RumblePercent, 100), ("engine", value.RumbleEngine, 0), ("braking", value.RumbleBraking, 0) }
            .Where(part => part.Item2 != part.Item3).Select((part, i) => (i == 0 ? char.ToUpper(part.Item1[0], CultureInfo.InvariantCulture) + part.Item1[1..] : part.Item1) + " " + Percent(part.Item2)));
    }
    private static readonly (int, int, int, int, int) grids = (100, 100, 100, 0, 0);
    private static (int, int, int, int, int) Feel(LauncherSettings s) => (s.FfbWeight, s.FfbEffects, s.RumblePercent, s.RumbleEngine, s.RumbleBraking);
    private void FeelResetClick(object sender, RoutedEventArgs e) => Shell.Edit(s => (s.FfbWeight, s.FfbEffects, s.RumblePercent, s.RumbleEngine, s.RumbleBraking) = grids);

    // ---- Telemetry

    private void AttachTelemetry()
    {
        Bind(Telemetry, s => s.Telemetry, (s, v) => s.Telemetry = v);
        Bind(TelemetryDetail, [new("full", "All"), new("basic", "Basic")], s => s.TelemetryFull ? "full" : "basic", (s, v) => s.TelemetryFull = v == "full");
        // Kept as soon as it is right; what is not, is told below, and put back once the box is left.
        TelemetryAddress.TextChanged += (_, _) => { if (!Showing) Typed(LauncherSettings.Address(TelemetryAddress.Text) is { } address && address != Value.TelemetryAddress ? s => s.TelemetryAddress = address : null); };
        TelemetryPort.TextChanged += (_, _) => { if (!Showing) Typed(Port(TelemetryPort.Text) is { } port && port != Value.TelemetryPort ? s => s.TelemetryPort = port : null); };
        foreach (var box in new[] { TelemetryAddress, TelemetryPort }) box.LostKeyboardFocus += (_, _) => Shell.Refresh();
    }
    private void Typed(Action<LauncherSettings>? change) { if (change is null) Shell.Refresh(); else Shell.Edit(change); }
    private static int? Port(string text) => int.TryParse(text.Trim(), NumberStyles.None, CultureInfo.InvariantCulture, out var port) && port is >= 1 and <= 65535 ? port : null;

    private void DrawTelemetry()
    {
        var value = Value;
        var port = value.TelemetryPort.ToString(CultureInfo.InvariantCulture);
        if (!TelemetryAddress.IsKeyboardFocused && TelemetryAddress.Text != value.TelemetryAddress) TelemetryAddress.Text = value.TelemetryAddress;
        if (!TelemetryPort.IsKeyboardFocused && TelemetryPort.Text != port) TelemetryPort.Text = port;
        Ui.Show(TelemetryProblem, LauncherSettings.Address(TelemetryAddress.Text) is null ? $"“{TelemetryAddress.Text}” is not an address: four numbers from 0 to 255, with dots."
            : Port(TelemetryPort.Text) is null ? $"“{TelemetryPort.Text}” is not a port: a number from 1 to 65535." : "");
        TelemetryPart.IsEnabled = value.Telemetry;
        TelemetrySection.Summary = value.Telemetry ? $"To {(value.TelemetryAddress == "127.0.0.1" ? "this PC" : value.TelemetryAddress)}, port {port}" : "Off";
    }

    // Two things on one key or button, and keys the seat uses.
    internal static IEnumerable<string> Twice(LauncherSettings s)
    {
        foreach (var same in rows.Where(r => r.Read(s).Key != 0).GroupBy(r => r.Read(s)).Where(g => g.Count() > 1))
            yield return $"{same.Key} is used for more than one: {string.Join(", ", same.Select(r => r.Label))}.";
        foreach (var same in rows.Where(r => r.ReadButton?.Invoke(s) is not null).GroupBy(r => r.ReadButton!(s)!).Where(g => g.Count() > 1))
            yield return $"{same.Key} is used for more than one: {string.Join(", ", same.Select(r => r.Label))}.";
        foreach (var seat in rows.Where(r => r.Read(s) is { Mods: 1, Key: >= (int)VirtualKey.NumPad2 and <= (int)VirtualKey.NumPad9 and not (int)VirtualKey.NumPad7 }))
            yield return $"{seat.Read(s)} also moves the seat.";
    }
}
