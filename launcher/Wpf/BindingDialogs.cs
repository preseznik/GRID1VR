using System.Globalization;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;

namespace GRID1VR.Wpf;

// Waits for the key, button or axis of one action, or of one group after another (the step-by-step
// setup). It listens to the keyboard and every controller at once; one of them can be chosen when
// another gets in the way.
internal sealed class BindingView : DialogView
{
    private static readonly Choice[] kinds = [new("Any", "Anything"), new("Button", "Keys and buttons"), new("Axis", "Pedals and axes")];
    [DllImport("user32.dll")] private static extern short GetAsyncKeyState(int key);

    private readonly BindingRun run;
    private readonly Func<nint, IControllers> open;
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(30) };
    private readonly TextBlock where, how, last;
    private readonly TextBlock heading = new() { Name = "BindingAction", FontSize = 23, TextWrapping = TextWrapping.Wrap };
    private readonly TextBlock status = new() { Name = "BindingStatus", FontSize = 14, LineHeight = 20, TextWrapping = TextWrapping.Wrap, MinHeight = 42, Margin = new Thickness(0, 8, 26, 0) };
    private readonly Lamp lamp = new() { HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Bottom };
    private readonly Border panel;
    private readonly Button narrow = new() { Name = "BindingNarrow", Content = "Picks up the wrong one?", HorizontalAlignment = HorizontalAlignment.Left, Margin = new Thickness(0, 12, 0, 0) };
    private readonly StackPanel choices = new() { Margin = new Thickness(0, 14, 0, 0), Visibility = Visibility.Collapsed };
    private readonly ComboBox devices = new() { Name = "BindingDevices" };
    private readonly Segments kind = new() { Name = "BindingKind", Margin = new Thickness(0, 10, 0, 0) };
    private readonly Option? keep;
    private readonly Button finish, leaveOut, goOn, back, skip, again, cancel;
    private readonly bool many;
    private IControllers? controllers;
    private DeviceChanges? changes;
    private string? problem;
    private string listen; // to: "", "Keyboard" or a controller's id
    private bool showing, choosing, front, away;

    // Those of every group that was finished, also when the player stopped after it.
    public IReadOnlyList<DrivingBinding> Bindings => run.Steps.Bindings;
    // The new one goes beside what the action has already.
    public bool Keep => keep?.IsChecked == true;

    // key: a key is wanted. other: what a single action is on now, on a wheel or controller.
    public BindingView(IReadOnlyList<DrivingGroup> groups, Func<nint, IControllers> open, bool key = false, DrivingBinding? other = null) : base(groups.Count > 1 ? "Set up step by step" : "Set a control")
    {
        this.open = open;
        listen = key ? "Keyboard" : "";
        run = new BindingRun(groups);
        many = groups.Count > 1 || groups[0].Actions.Length > 1;
        Width = 540;
        where = Text("", "Label", 8);

        // Keys are taken while this panel has the keyboard. Tab leaves it for the buttons, where they work as usual.
        AutomationProperties.SetLiveSetting(status, AutomationLiveSetting.Polite);
        panel = new Border
        {
            Name = "BindingPanel", Focusable = true, FocusVisualStyle = null, BorderThickness = new Thickness(2), CornerRadius = new CornerRadius(16, 16, 0, 16), Padding = new Thickness(20, 16, 14, 12),
            Child = new Grid { Children = { new StackPanel { Children = { heading, status } }, lamp } },
        };
        panel.SetResourceReference(Border.BackgroundProperty, "Dial");
        panel.SetResourceReference(Border.BorderBrushProperty, "DialEdge");
        heading.SetResourceReference(TextBlock.FontFamilyProperty, "Head");
        heading.SetResourceReference(TextBlock.ForegroundProperty, "DialInk");
        status.SetResourceReference(TextBlock.ForegroundProperty, "DialMuted");
        AutomationProperties.SetName(panel, "Waiting for an input");
        panel.PreviewKeyDown += KeyPressed;
        panel.MouseLeftButtonDown += (_, _) => panel.Focus();
        panel.GotKeyboardFocus += (_, _) => { away = false; panel.SetResourceReference(Border.BorderBrushProperty, "DialMark"); ShowStatus(); };
        panel.LostKeyboardFocus += (_, _) => { away = true; panel.SetResourceReference(Border.BorderBrushProperty, "DialEdge"); ShowStatus(); };
        Body.Children.Add(panel);

        how = Text("", "Text");
        (how.Margin, how.MinHeight) = (new Thickness(0, 14, 0, 0), 40);
        last = Text("", "Hint");
        last.Margin = new Thickness(0, 8, 0, 0);
        if (other is not null)
        {
            keep = new Option { Name = "BindingKeep", Content = $"Keep {DrivingControls.Describe(other)} too", Note = "Paddles and a shifter, for example, can both change gear.", Margin = new Thickness(0, 12, 0, 0) };
            Body.Children.Add(keep);
        }

        kind.Fill(kinds);
        AutomationProperties.SetName(kind, "Wait for");
        AutomationProperties.SetName(devices, "Listen to");
        kind.Chosen += id => { if (!showing) Listen(Enum.Parse<CaptureKind>(id)); };
        devices.SelectionChanged += (_, _) => { if (showing || devices.SelectedItem is not Choice chosen) return; listen = chosen.Id; Listen(run.Source.Kind); };
        narrow.SetResourceReference(StyleProperty, "Link");
        narrow.Click += (_, _) => { choosing = true; ShowStep(); devices.Focus(); };
        choices.Children.Add(devices);
        choices.Children.Add(kind);
        Body.Children.Add(narrow);
        Body.Children.Add(choices);

        finish = Button("Stop here", "BindingFinish", run.End);
        leaveOut = Button("Leave out", "BindingLeaveOut", run.LeaveOut);
        goOn = Button("Set up", "BindingGoOn", run.GoOn);
        back = Button("Back", "BindingBack", run.Back);
        skip = Button("Skip", "BindingSkip", () => run.Next(null));
        again = Button("Try again", "BindingAgain", run.Begin);
        cancel = Button("Cancel", "BindingCancel", run.End); // not for Esc, which can be a control
        run.Began += ShowStep;
        run.Ended += Finish;
        timer.Tick += (_, _) => Poll(Environment.TickCount64, key => GetAsyncKeyState(key) < 0);
        run.Begin();
    }

    internal override void Opened()
    {
        Connect();
        timer.Start();
        // Opening the controllers again starts the step anew, so what is held right now is finished first.
        changes = new(Handle, () => { if (run.Found is null) Connect(); else changes!.Wait(); });
    }
    // What was pressed for another window is not meant for this one.
    internal override void Front(bool now) { front = now; if (!run.Steps.Done) run.Begin(); }
    internal override void Closed()
    {
        timer.Stop();
        changes?.Dispose();
        controllers?.Dispose();
        controllers = null;
    }

    private void Connect()
    {
        controllers?.Dispose();
        (controllers, problem) = (null, null);
        try { controllers = open(Handle); }
        catch (Exception error) when (LauncherWork.Expected(error)) { problem = error.Message; }
        Choice[] all = [new("", "Keyboard and all controllers"), new("Keyboard", "Keyboard only"), .. controllers?.Devices.Select(d => new Choice(d.Id, d.Name)) ?? []];
        showing = true;
        devices.ItemsSource = all;
        var chosen = all.FirstOrDefault(d => d.Id == listen) ?? all[0]; // one that is gone does not leave the dialog deaf
        (devices.SelectedItem, listen) = (chosen, chosen.Id);
        showing = false;
        Listen(run.Source.Kind);
    }
    private void Listen(CaptureKind wanted) => run.Listen(new(listen is "" or "Keyboard" ? null : listen, listen == "Keyboard", wanted));

    private void KeyPressed(object sender, KeyEventArgs e)
    {
        var key = e.Key switch { Key.System => e.SystemKey, Key.ImeProcessed => e.ImeProcessedKey, Key.DeadCharProcessed => e.DeadCharProcessedKey, _ => e.Key };
        var code = KeyInterop.VirtualKeyFromKey(key);
        // The key's place as the keyboard sent it: Windows' code alone does not tell Enter from the numpad's.
        var message = ComponentDispatcher.CurrentKeyboardMessage;
        var data = message.lParam.ToInt64();
        var place = message.message is 0x100 or 0x104 && (data >> 16 & 0x7F) != 0 ? (int)(data >> 16 & 0x7F | (data >> 24 & 1) << 7) : ControlNames.Place(code);
        if (Press(code, place, Environment.TickCount64, e.IsRepeat)) e.Handled = true;
    }
    // False leaves the key to the window.
    internal bool Press(int code, int place, long time, bool repeat = false)
    {
        // A key still held from the step before is no answer to this one.
        if (repeat) return run.TakesKeys && (VirtualKey)code != VirtualKey.Tab;
        var used = run.Key(code, place, time);
        ShowStatus();
        return used;
    }
    internal void Poll(long time, Func<int, bool> isDown)
    {
        if (!front) return;
        run.Poll(controllers, time, isDown);
        ShowStatus();
    }

    private void ShowStep()
    {
        var steps = run.Steps;
        var asking = steps.Asking;
        showing = true;
        kind.Show(run.Source.Kind.ToString());
        kind.IsEnabled = !run.Source.KeysOnly;
        showing = false;
        Ui.Show(where, !many ? "" : asking ? $"Part {steps.GroupIndex + 1} of {steps.Groups.Count}" : (steps.Groups.Count > 1 ? steps.Group.Name + ", " : "") + $"{steps.Step + 1} of {steps.Group.Actions.Length}");
        Ui.Set(heading, asking ? steps.Group.Name + "?" : steps.Action is { } action ? DrivingControls.Label(action) : "");
        Ui.Set(how, run.Instruction);
        Ui.Show(last, run.Last is { } done ? $"{DrivingControls.Label(done.Action)} is on {DrivingControls.Describe(done)}." : "");
        narrow.Visibility = Ui.Shown(!asking && !choosing);
        choices.Visibility = Ui.Shown(!asking && choosing);
        panel.Focusable = !asking;
        back.IsEnabled = steps.CanGoBack;
        foreach (var button in new[] { again, cancel }) button.Visibility = Ui.Shown(!asking);
        foreach (var button in new[] { back, skip }) button.Visibility = Ui.Shown(!asking && many);
        foreach (var button in new[] { finish, leaveOut, goOn }) button.Visibility = Ui.Shown(asking);
        ShowStatus();
        // The arrows go through the choices one by one, so the keyboard stays there.
        if (asking) goOn.Focus();
        else if (!choices.IsKeyboardFocusWithin || InputManager.Current.MostRecentInputDevice is not KeyboardDevice) panel.Focus();
    }
    private void ShowStatus()
    {
        var found = run.Found;
        bool asking = run.Steps.Asking, deaf = run.TakesKeys && away && front;
        Ui.Set(status, asking ? run.Steps.Group.About : found is not null ? DrivingControls.Describe(found) + ". Let go to finish."
            : (problem is not null && !run.Source.KeysOnly ? problem + (run.TakesKeys ? " Keys can still be set." : "") : run.Status) + (deaf ? " Click here to press a key." : ""));
        lamp.State = found is not null ? LampState.Good : asking || !front ? LampState.Off : LampState.Warn;
    }
}

// Tells when Windows adds or removes a device. A wheel arrives as several, so it waits for the last.
internal sealed class DeviceChanges : IDisposable
{
    private readonly HwndSource? window;
    private readonly DispatcherTimer settled = new() { Interval = TimeSpan.FromMilliseconds(700) };

    public DeviceChanges(nint handle, Action changed)
    {
        window = handle == 0 ? null : HwndSource.FromHwnd(handle);
        window?.AddHook(Heard);
        settled.Tick += (_, _) => { settled.Stop(); changed(); };
    }
    private nint Heard(nint _, int message, nint kind, nint data, ref bool handled)
    {
        if (message == 0x219 && kind == 7) Wait(); // WM_DEVICECHANGE, DBT_DEVNODES_CHANGED
        return 0;
    }
    public void Wait() { settled.Stop(); settled.Start(); }
    public void Dispose() { settled.Stop(); window?.RemoveHook(Heard); }
}

// How GRID reads one axis: which way, from where and up to where. The dot on the curve is where the
// control stands now.
internal sealed class CalibrationView : DialogView
{
    private static readonly Choice[] ways =
    [
        new(ControlNames.Pedal, "A pedal or lever"), new(ControlNames.PedalInverted, "A pedal or lever, the other way round"),
        new(ControlNames.LowSide, "One side of a wheel or stick: left or up"), new(ControlNames.HighSide, "One side of a wheel or stick: right or down"),
    ];
    private readonly DrivingBinding original;
    private readonly Func<nint, IControllers> open;
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(30) };
    private readonly ComboBox way = new() { Name = "AxisWay", ItemsSource = ways };
    private readonly SliderField dead = new() { Name = "AxisDead", Label = "Dead zone", Minimum = 0, Maximum = 90, Step = 1, Suffix = "%" };
    private readonly SliderField full = new() { Name = "AxisFull", Label = "Fully there at", Minimum = 10, Maximum = 100, Step = 1, Suffix = "%", Margin = new Thickness(0, 16, 0, 0) };
    private readonly Curve curve = new();
    private readonly TextBlock problem;
    private readonly Button use;
    private IControllers? controllers;

    // Null when the player cancelled.
    public DrivingBinding? Answer { get; private set; }
    private DrivingBinding Now => original with { Reads = ((Choice)way.SelectedItem).Id, DeadZone = (decimal)dead.Slider.Value / 100, Saturation = (decimal)full.Slider.Value / 100 };

    public CalibrationView(DrivingBinding binding, Func<nint, IControllers> open) : base("Adjust " + DrivingControls.Label(binding.Action).ToLower(CultureInfo.CurrentCulture))
    {
        (original, this.open) = (binding, open);
        MinWidth = 500;
        AutomationProperties.SetHeadingLevel(Text(DrivingControls.Label(binding.Action), "Heading", 2), AutomationHeadingLevel.Level1);
        Text(DrivingControls.Describe(binding), "Hint", 18);
        Text("It is", "Field");
        AutomationProperties.SetName(way, "What the axis is");
        way.SelectedItem = ways.Single(w => w.Id == binding.Reads);
        Body.Children.Add(way);
        dead.Show((double)(binding.DeadZone * 100));
        full.Show((double)(binding.Saturation * 100));
        Body.Children.Add(new Columns { MinColumn = 220, Gap = 28, Margin = new Thickness(0, 20, 0, 0), Children = { new StackPanel { Children = { dead, full } }, curve } });
        Text("Nothing happens within the dead zone. When it is fully there sooner, the control is more sensitive.", "Hint").Margin = new Thickness(0, 14, 0, 0);
        problem = Text("", "Text");
        problem.SetResourceReference(TextBlock.ForegroundProperty, "Accent");
        (problem.Margin, problem.MinHeight) = (new Thickness(0, 8, 0, 0), 20);
        AutomationProperties.SetLiveSetting(problem, AutomationLiveSetting.Polite);
        Button("Reset", "AxisReset", () => { dead.Slider.Value = 0; full.Slider.Value = 100; });
        use = Button("Use", "AxisUse", () => { Answer = Now; Finish(); });
        use.IsDefault = true;
        First = Button("Cancel", "CancelDialog", Finish, cancels: true);
        way.SelectionChanged += (_, _) => Check();
        dead.Moved += _ => Check();
        full.Moved += _ => Check();
        timer.Tick += (_, _) => Poll();
        Check();
    }
    private void Check()
    {
        var why = DrivingControls.AxisProblem(Now);
        Ui.Set(problem, why ?? "");
        use.IsEnabled = why is null;
        curve.Show(dead.Slider.Value / 100, full.Slider.Value / 100);
    }

    internal override void Opened()
    {
        try { controllers = open(Handle); }
        catch (Exception error) when (LauncherWork.Expected(error)) { return; } // it works without the dot too
        Poll();
        timer.Start();
    }
    internal override void Closed() { timer.Stop(); controllers?.Dispose(); controllers = null; }
    internal void Poll()
    {
        var device = controllers?.Devices.FirstOrDefault(d => d.GridName.Equals(original.Device, StringComparison.OrdinalIgnoreCase));
        curve.Stand(device is null ? null : ControlsInUse.Position(Now, controllers!.Read(device)));
    }

    // What GRID gets, upwards, for how far the control is moved, sideways.
    private sealed class Curve : Drawn
    {
        private double from, to = 1;
        private double? at;
        public void Show(double dead, double full) { if ((from, to) == (dead, full)) return; (from, to) = (dead, full); InvalidateVisual(); }
        public void Stand(double? now) { if (at == now) return; at = now; InvalidateVisual(); }
        protected override Size MeasureOverride(Size s) => new(double.IsInfinity(s.Width) ? 200 : s.Width, 124);
        protected override void OnRender(DrawingContext dc)
        {
            double w = ActualWidth - 2, h = ActualHeight - 2;
            if (w < 20) return;
            Point On(double x, double y) => new(5 + (w - 8) * x, 5 + (h - 8) * (1 - y));
            dc.DrawRoundedRectangle(Colour("Dial"), new Pen(Colour("DialEdge"), 1), new(1, 1, w, h), 6, 6);
            var guide = new Pen(Colour("DialLine"), 1);
            foreach (var i in new[] { .25, .5, .75 }) { dc.DrawLine(guide, On(i, 0), On(i, 1)); dc.DrawLine(guide, On(0, i), On(1, i)); }
            var line = new Pen(Colour("DialMark"), 2.5) { LineJoin = PenLineJoin.Round };
            var top = Math.Max(from, to);
            dc.DrawLine(line, On(0, 0), On(from, 0));
            dc.DrawLine(line, On(from, 0), On(top, 1));
            dc.DrawLine(line, On(top, 1), On(1, 1));
            if (at is { } now) dc.DrawEllipse(Colour("DialInk"), null, On(now, now <= from ? 0 : now >= top ? 1 : (now - from) / (top - from)), 5, 5);
        }
    }
}

// What every controller sends now. Nothing is set here.
internal sealed class LiveInputView : DialogView
{
    private readonly Func<nint, IControllers> open;
    private readonly DrivingControls controls;
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(50) }, shake = new() { Interval = TimeSpan.FromSeconds(1) };
    private readonly TextBlock status, answer;
    private readonly StackPanel list = new() { Name = "LiveDevices", Margin = new Thickness(0, 0, 10, 0) };
    private readonly List<DevicePart> parts = [];
    private IControllers? controllers;
    private Controller? shaking;
    private DeviceChanges? changes;

    public LiveInputView(Func<nint, IControllers> open, DrivingControls controls) : base("What the controls send")
    {
        (this.open, this.controls) = (open, controls);
        (MinWidth, MaxWidth, Width) = (440, 720, 660);
        AutomationProperties.SetHeadingLevel(Text("What the controls send", "Heading", 6), AutomationHeadingLevel.Level1);
        status = Text("", "Text", 14);
        status.Name = "LiveStatus";
        AutomationProperties.SetLiveSetting(status, AutomationLiveSetting.Polite);
        Body.Children.Add(new ScrollViewer { Content = list, MaxHeight = 480, VerticalScrollBarVisibility = ScrollBarVisibility.Auto, Focusable = false });
        answer = Text("", "Hint");
        (answer.Name, answer.Margin, answer.MinHeight) = ("ShakeStatus", new Thickness(0, 10, 0, 0), 18);
        AutomationProperties.SetLiveSetting(answer, AutomationLiveSetting.Polite);
        First = Button("Close", "CancelDialog", Finish, cancels: true);
        timer.Tick += (_, _) => Poll();
        shake.Tick += (_, _) => Still();
    }

    internal override void Opened()
    {
        Connect();
        changes = new(Handle, Connect);
    }
    internal override void Front(bool now)
    {
        if (now) { Poll(); timer.Start(); return; }
        timer.Stop();
        Still();
    }
    internal override void Closed()
    {
        timer.Stop();
        Still();
        changes?.Dispose();
        controllers?.Dispose();
        controllers = null;
    }

    private void Connect()
    {
        Still();
        controllers?.Dispose();
        controllers = null;
        parts.Clear();
        list.Children.Clear();
        try { controllers = open(Handle); }
        catch (Exception error) when (LauncherWork.Expected(error)) { Ui.Set(status, error.Message); return; }
        foreach (var device in controllers.Devices)
        {
            var part = new DevicePart(device, Shake);
            parts.Add(part);
            list.Children.Add(part);
        }
        var missing = controls.Missing(controllers.Devices);
        Ui.Set(status, (parts.Count == 0 ? "No wheel or controller is connected." : "Move or press something. A pedal that is up may stand at either end.")
            + (missing.Count > 0 ? $" Not connected, but used by your controls: {string.Join(", ", missing)}." : ""));
        Poll();
    }
    internal void Poll() { if (controllers is not null) foreach (var part in parts) part.Show(controllers.Read(part.Device)); }

    private void Shake(Controller device)
    {
        if (controllers is null) return;
        Still();
        Ui.Set(answer, controllers.Shake(device, 1000));
        shaking = device;
        shake.Start();
    }
    private void Still()
    {
        shake.Stop();
        if (shaking is not null) controllers?.Shake(shaking, 0);
        shaking = null;
    }

    private sealed class DevicePart : Border
    {
        private readonly (StackPanel Row, TextBlock Number, AxisBar Bar)[] axes;
        private readonly TextBlock pressed = new() { Margin = new Thickness(0, 10, 0, 0), MinHeight = 20 };
        private readonly Lamp lamp = new() { Margin = new Thickness(0, 0, 8, 0), VerticalAlignment = VerticalAlignment.Center };
        public Controller Device { get; }

        public DevicePart(Controller device, Action<Controller> shake)
        {
            Device = device;
            pressed.SetResourceReference(StyleProperty, "Text");
            var name = new TextBlock { Text = device.Name, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis };
            name.SetResourceReference(StyleProperty, "Value");
            var test = new Button { Content = device.Xbox ? "Rumble" : "Test force feedback", Margin = new Thickness(12, 0, 0, 0) };
            AutomationProperties.SetName(test, $"{test.Content}: {device.Name}");
            test.Click += (_, _) => shake(device);
            DockPanel.SetDock(lamp, Dock.Left);
            DockPanel.SetDock(test, Dock.Right);
            var bars = new Columns { MinColumn = 210, Gap = 24, RowGap = 8, Margin = new Thickness(0, 10, 0, 0) };
            axes = [.. Enumerable.Range(0, ControlNames.AxisCount(device.Xbox)).Select(i =>
            {
                TextBlock label = new() { Text = ControlNames.AxisLabel(device.Xbox, i) }, number = new() { HorizontalAlignment = HorizontalAlignment.Right };
                label.SetResourceReference(StyleProperty, "Label");
                number.SetResourceReference(StyleProperty, "Label");
                var bar = new AxisBar { From = device.Xbox && i >= ControlNames.FirstTrigger ? 0 : -1 };
                var row = new StackPanel { Children = { new Grid { Children = { label, number } }, bar } };
                bars.Children.Add(row);
                return (row, number, bar);
            })];
            Child = new StackPanel { Children = { new DockPanel { Children = { lamp, test, name } }, bars, pressed } };
            (BorderThickness, CornerRadius, Padding, Margin) = (new Thickness(1), new CornerRadius(12, 12, 0, 12), new Thickness(16, 12, 16, 14), new Thickness(0, 0, 0, 12));
            SetResourceReference(BorderBrushProperty, "Line");
            SetResourceReference(BackgroundProperty, "Cell");
        }

        public void Show(ControllerSample now)
        {
            var on = now.Connected != 0;
            lamp.State = on ? LampState.Good : LampState.Bad;
            for (var i = 0; i < axes.Length; ++i)
            {
                axes[i].Row.Visibility = Ui.Shown(on && now.Has(i)); // those it does not have are left out
                if (!on || !now.Has(i)) continue;
                axes[i].Bar.Value = now.Values[i];
                Ui.Set(axes[i].Number, Math.Round(now.Values[i] * 100).ToString("0", CultureInfo.CurrentCulture) + "%");
            }
            Ui.Set(pressed, on ? string.Join(", ", Held(now)) : "Not connected.");
        }
        private IEnumerable<string> Held(ControllerSample now)
        {
            for (var i = 0; i < now.Buttons.Length; ++i)
                if (now.Buttons[i] != 0 && ControlNames.Button(Device.Xbox, i) is { } input) yield return ControlNames.Label(new DrivingBinding { Device = Device.GridName, Input = input });
            for (var i = 0; !Device.Xbox && i < now.Hats.Length; ++i)
                if (now.Direction(i) is >= 0 and var direction) yield return ControlNames.Label(new DrivingBinding { Device = Device.GridName, Input = ControlNames.Hat(i, direction) });
        }
    }
}

// Where an axis stands, from its middle or from its start.
public sealed class AxisBar : Drawn
{
    public static readonly DependencyProperty ValueProperty = Property<AxisBar, double>(nameof(Value), 0);
    public double Value { get => (double)GetValue(ValueProperty); set => SetValue(ValueProperty, value); }
    public double From { get; set; } = -1;
    protected override Size MeasureOverride(Size s) => new(double.IsInfinity(s.Width) ? 200 : s.Width, 16);
    protected override void OnRender(DrawingContext dc)
    {
        double On(double value) => ActualWidth * (Math.Clamp(value, From, 1) - From) / (1 - From);
        double zero = On(0), now = On(Value);
        dc.DrawRoundedRectangle(Colour("Line"), null, new(0, 6, ActualWidth, 4), 2, 2);
        dc.DrawRoundedRectangle(Colour("Accent"), null, new(Math.Min(zero, now), 6, Math.Abs(now - zero), 4), 2, 2);
        if (From < 0) dc.DrawRectangle(Colour("Edge"), null, new(zero - 1, 2, 2, 12));
        dc.DrawRectangle(Colour("Ink"), null, new(Math.Clamp(now - 1.5, 0, Math.Max(0, ActualWidth - 3)), 1, 3, 14));
    }
}
