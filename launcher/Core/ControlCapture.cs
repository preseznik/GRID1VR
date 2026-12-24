namespace GRID1VR;

// Waits for the input the player means on one controller: it learns the controller at rest, wants a
// deliberate movement and then its release. A switch that is on, a pedal that trembles and a
// controller that is pulled out never bind anything.
internal sealed class ControlCapture(Controller device, string action, CaptureKind kind)
{
    private const long StillFor = 600, ReleasedFor = 160, MovedFor = 100; // milliseconds
    private readonly bool steers = action.StartsWith("Steer ", StringComparison.Ordinal);
    private readonly long[] still = new long[8]; // since when each axis has not moved
    private ControllerSample? rest;
    private uint axes; // the controller's; rest.Axes: those that have been still long enough
    private long since, released = -1;

    public Controller Device => device;
    // Pressed or moved now, and bound once it is let go; Done: it was.
    public DrivingBinding? Found { get; private set; }
    public bool Held { get; private set; }
    public bool Done { get; private set; }
    public bool AxesReady => rest is { Axes: not 0 };

    public void Reset() { (rest, Found, Held, Done, released) = (null, null, false, false, -1); }

    public void Update(ControllerSample now, long time)
    {
        if (now.Connected == 0) { Reset(); return; }
        if (Done) return;
        if (rest is null || axes != now.Axes)
        {
            Reset();
            rest = now.Copy();
            axes = now.Axes;
            rest.Axes = 0;
            Array.Fill(still, time);
            return;
        }
        if (kind != CaptureKind.Button)
            for (var i = 0; i < 8; ++i)
            {
                if ((axes & ~rest.Axes & 1u << i) == 0 || !float.IsFinite(now.Values[i])) continue;
                // An Xbox controller's sticks rest in the middle and its triggers at zero.
                if (!(Math.Abs(now.Values[i] - rest.Values[i]) <= .06f) || device.Xbox && Math.Abs(now.Values[i]) > (i < ControlNames.FirstTrigger ? .25f : .15f)) (rest.Values[i], still[i]) = (now.Values[i], time);
                if (time - still[i] >= StillFor) rest.Axes |= 1u << i;
            }
        // What was held at the start counts once it was let go.
        for (var i = 0; i < 128; ++i) if (now.Buttons[i] == 0) rest.Buttons[i] = 0;
        for (var i = 0; i < 4; ++i) if (now.InMiddle(i)) rest.Hats[i] = uint.MaxValue;

        if (Held && Found is { } held && ControlNames.HatOf(held.Input) is null && kind != CaptureKind.Axis)
        {
            // A button takes over from an axis that is still away from its rest, and a hat from a gear that stays in.
            if (Pressed(now) is { } pressed && (ControlNames.IsAxis(held.Input) || ControlNames.HatOf(pressed.Input) is not null)) (Found, released) = (pressed, -1);
        }
        if (!Held)
        {
            var found = (kind != CaptureKind.Axis ? Pressed(now) : null) ?? (kind != CaptureKind.Button ? Moved(now) : null);
            if (found is null) { Found = null; return; }
            if (Found != found) (Found, since) = (found, time);
            if (ControlNames.IsAxis(found.Input) && time - since < MovedFor) return;
            Held = true;
        }
        if (!LetGo(Found!, now)) { released = -1; return; }
        if (released < 0) released = time;
        Done = time - released >= ReleasedFor;
    }

    private DrivingBinding Bound(string input, string reads = ControlNames.Pedal) => new() { Action = action, Device = device.GridName, Input = input, Reads = reads };

    private DrivingBinding? Pressed(ControllerSample now)
    {
        // The hat first: a gear lever's button may stay down beside it.
        if (!device.Xbox)
            for (var i = 0; i < 4; ++i)
                if (rest!.InMiddle(i) && now.Direction(i) is >= 0 and var direction) return Bound(ControlNames.Hat(i, direction));
        for (var i = 0; i < 128; ++i)
            if (now.Buttons[i] != 0 && rest!.Buttons[i] == 0 && ControlNames.Button(device.Xbox, i) is { } input) return Bound(input);
        return null;
    }

    // The axis that moved most, and far enough to be meant.
    private DrivingBinding? Moved(ControllerSample now)
    {
        DrivingBinding? found = null;
        var most = 0f;
        for (var i = 0; i < ControlNames.AxisCount(device.Xbox); ++i)
        {
            if (!rest!.Has(i) || !now.Has(i)) continue;
            float from = rest.Values[i], to = now.Values[i], way = Math.Abs(to - from);
            bool trigger = device.Xbox && i >= ControlNames.FirstTrigger, middle = !trigger && (device.Xbox || Math.Abs(from) < .35f);
            if (steers && !middle || way <= most) continue;
            // A wheel need not be turned far; a pedal has to go down almost half of its way.
            if (way < (trigger ? .4f : !middle ? .9f : steers && !device.Xbox ? .15f : .55f) || steers && Math.Abs(to) < .15f) continue;
            most = way;
            found = Bound(ControlNames.Axis(device.Xbox, i), middle ? to < 0 ? ControlNames.LowSide : ControlNames.HighSide : to < from ? ControlNames.PedalInverted : ControlNames.Pedal);
        }
        return found;
    }

    private bool LetGo(DrivingBinding found, ControllerSample now)
    {
        if (ControlNames.AxisIndex(device.Xbox, found.Input) is >= 0 and var axis) return Math.Abs(now.Values[axis] - rest!.Values[axis]) < .12f;
        if (ControlNames.HatOf(found.Input) is { } hat) return now.InMiddle(hat.Index);
        return now.Buttons[ControlNames.ButtonIndex(device.Xbox, found.Input)] == 0;
    }

    // Among all controllers: a hat, then a button, then an axis; the one that was first stays.
    public static ControlCapture? Choose(IReadOnlyCollection<ControlCapture> all, ControlCapture? current)
    {
        static int Rank(ControlCapture? capture) => capture is not { Held: true, Found: { } found } ? 0 : ControlNames.HatOf(found.Input) is not null ? 3 : ControlNames.IsAxis(found.Input) ? 1 : 2;
        var best = all.MaxBy(Rank);
        return Rank(best) > Rank(current) ? best : Rank(current) > 0 ? current : null;
    }
}

internal enum CaptureKind { Any, Button, Axis }

// What a binding dialog listens to: keys and all controllers, only keys, or one controller by its id.
internal sealed record CaptureSource(string? Device = null, bool KeysOnly = false, CaptureKind Kind = CaptureKind.Any);

// The steps of a binding dialog: the actions of one or more groups. Before every group but the first
// it asks whether to go on; a group that was left out, or not finished, keeps its bindings.
internal sealed class BindingSteps(IReadOnlyList<DrivingGroup> groups)
{
    private readonly List<DrivingBinding> kept = [];
    private readonly DrivingBinding?[] now = new DrivingBinding?[groups.Max(g => g.Actions.Length)];

    public IReadOnlyList<DrivingGroup> Groups => groups;
    public int GroupIndex { get; private set; }
    public int Step { get; private set; }
    public bool Asking { get; private set; }
    public bool Done { get; private set; }
    public DrivingGroup Group => groups[GroupIndex];
    public string? Action => Asking || Done ? null : Group.Actions[Step];
    public IReadOnlyList<DrivingBinding> Bindings => kept;
    public bool CanGoBack => Action is not null && Step > 0;

    // null: this action keeps what it has.
    public void Record(DrivingBinding? binding)
    {
        if (Action is null) return;
        now[Step] = binding;
        if (++Step < Group.Actions.Length) return;
        kept.AddRange(now[..Step].OfType<DrivingBinding>());
        NextGroup();
    }
    public void Back() { if (CanGoBack) --Step; }
    public void GoOn() => Asking = false;
    public void LeaveOut() { if (Asking) NextGroup(); }
    public void Finish() => (Asking, Done) = (false, true);
    private void NextGroup()
    {
        Step = 0;
        if (GroupIndex + 1 < groups.Count) (GroupIndex, Asking) = (GroupIndex + 1, true);
        else Finish();
    }
}

// One run of a binding dialog. It decides which input the player means and what to tell them; the
// dialog shows it, and passes on keys and time.
internal sealed class BindingRun
{
    private readonly Dictionary<string, ControlCapture> captures = [];
    private ControlCapture? active;
    private DrivingBinding? key;   // the key that is down now, bound when it is let go
    private int keyDown;           // its Windows code
    private long keySince, keyUp = -1, notice; // notice: until when a message stays

    public BindingSteps Steps { get; }
    public CaptureSource Source { get; private set; } = new();
    public string Status { get; private set; } = "";
    // Pressed or moved now, and bound once it is let go.
    public DrivingBinding? Found => key ?? active?.Found;
    // What the step before was bound to, so that a wrong one is noticed; null when it was left as it is.
    public DrivingBinding? Last { get; private set; }
    public event Action? Began, Ended;

    public BindingRun(IReadOnlyList<DrivingGroup> groups) => Steps = new(groups);

    public bool TakesKeys => Source.KeysOnly || Source.Device is null && Source.Kind != CaptureKind.Axis;
    public void Listen(CaptureSource source) { Source = source; Begin(); }

    // Learns the controllers at rest again: nothing pressed before this counts.
    public void Begin()
    {
        captures.Clear();
        (active, key, keyDown, keyUp) = (null, null, 0, -1);
        if (Steps.Done) return;
        if (!Steps.Asking) Status = Waiting;
        Began?.Invoke();
    }
    public void Next(DrivingBinding? binding)
    {
        Last = binding;
        Steps.Record(binding);
        if (Steps.Done) Ended?.Invoke(); else Begin();
    }
    public void Back() { Last = null; Steps.Back(); Begin(); }
    public void GoOn() { Last = null; Steps.GoOn(); Begin(); }
    public void LeaveOut() { Steps.LeaveOut(); if (Steps.Done) Ended?.Invoke(); else Begin(); }
    public void End() { Steps.Finish(); Ended?.Invoke(); }

    private string Pressable => TakesKeys ? "key or button" : "button";
    private string Waiting => Source.KeysOnly || Source.Kind == CaptureKind.Button ? "Ready."
        : Source.Kind == CaptureKind.Axis ? "Keep everything still for a moment…" : $"Ready for a {Pressable}. For wheel, pedals and sticks in a moment…";

    public string Instruction => Steps.Asking ? "What you have set so far is kept, also when you stop here."
        : Source.KeysOnly ? "Press a key, then let go."
        : Steps.Action is { } action && action.StartsWith("Gear ", StringComparison.Ordinal) && action is not ("Gear Up" or "Gear Down")
            ? "Start in neutral, put the lever into this gear, then back into neutral. Skip a gear your shifter does not have."
        : Steps.Action is "Steer Left" or "Steer Right" ? $"Turn the wheel {(Steps.Action == "Steer Left" ? "left" : "right")} a little and let it come back, or push a stick, or press a {Pressable}."
        : Source.Kind == CaptureKind.Button ? $"Press a {Pressable}, then let go."
        : Source.Kind == CaptureKind.Axis ? "Move the pedal, lever or stick, then let it come back."
        : $"Press a {Pressable}, or move a pedal, lever or stick, then let go.";

    // A key went down: its Windows code and its place on the keyboard. False leaves it to the dialog.
    public bool Key(int code, int place, long time)
    {
        if (!TakesKeys || Steps.Action is not { } action) return false;
        // Tab moves through the dialog, and Alt+F4 closes it.
        if ((VirtualKey)code == VirtualKey.Tab || (VirtualKey)code == VirtualKey.F4 && (VirtualKey)keyDown is VirtualKey.LMenu or VirtualKey.RMenu) { (key, keyDown) = (null, 0); return false; }
        // Some wheels and shifters send a key with a button: the button is what the player pressed.
        if (active?.Found is { } pressed && !ControlNames.IsAxis(pressed.Input)) return true;
        // AltGr arrives as the left Ctrl and the right Alt together.
        if (keyDown != 0 && !((VirtualKey)keyDown == VirtualKey.LControlKey && (VirtualKey)code == VirtualKey.RMenu && time - keySince <= 50)) return true;
        if (ControlNames.Key(place) is not { } input)
        {
            Status = "GRID cannot use that key. Press another.";
            notice = time + 2000;
            return true;
        }
        key = new() { Action = action, Device = ControlNames.Keyboard, Input = input };
        (keyDown, keySince, keyUp) = (code, time, -1);
        return true;
    }

    // Reads the controllers; the dialog calls this about 30 times a second while it is in front.
    public void Poll(IControllers? controllers, long time, Func<int, bool> isDown)
    {
        if (Steps.Action is not { } action) return;
        var devices = Source.KeysOnly ? [] : controllers?.Devices.Where(d => Source.Device is null || d.Id == Source.Device).ToList() ?? [];
        var gone = false;
        foreach (var device in devices)
        {
            if (!captures.TryGetValue(device.Id, out var capture)) captures[device.Id] = capture = new(device, action, Source.Kind);
            var sample = controllers!.Read(device);
            gone |= sample.Connected == 0 && capture == active;
            capture.Update(sample, time);
        }
        if (gone)
        {
            Begin();
            Status = "The controller was disconnected.";
            notice = time + 2000;
            return;
        }
        // Every controller first: a button that is pressed wins over a pedal that moves with it.
        active = ControlCapture.Choose(captures.Values, active);
        if (keyDown != 0)
        {
            if (active?.Found is not { } pressed || ControlNames.IsAxis(pressed.Input))
            {
                active = null; // a key is as deliberate as a button
                if (isDown(keyDown)) keyUp = -1;
                else if (keyUp < 0) keyUp = time;
                else if (time - keyUp >= 160) Next(key);
                return;
            }
            (key, keyDown) = (null, 0);
        }
        if (active is { Done: true }) { Next(active.Found); return; }
        if (active is not null || time < notice) return;
        Status = Source.KeysOnly ? Waiting : devices.Count == 0 ? (TakesKeys ? "Ready for a key. " : "") + "No wheel or controller is connected."
            : captures.Values.Any(c => c.AxesReady) ? "Ready." : Waiting;
    }
}
