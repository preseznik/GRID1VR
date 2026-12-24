using System.Runtime.InteropServices;
using System.Text;

namespace GRID1VR;

// A wheel, a pedal set, a shifter, a stick or an Xbox controller that is connected now. Wheel: it says so,
// or it has force feedback.
internal sealed record Controller(uint Index, string Id, string Name, bool Xbox, bool Wheel = false)
{
    public string GridName => Xbox ? ControlNames.Xbox : Name; // GRID knows no other difference between two of them
}

// What a controller reads now. Values: its axes, -1..1 (an Xbox controller's triggers 0..1), of which
// Axes has a bit for each it has. Hats: hundredths of a degree, all bits set in the middle.
[StructLayout(LayoutKind.Sequential)]
internal sealed class ControllerSample
{
    public uint Connected, Axes;
    [MarshalAs(UnmanagedType.ByValArray, SizeConst = 8)] public float[] Values = new float[8];
    [MarshalAs(UnmanagedType.ByValArray, SizeConst = 128)] public byte[] Buttons = new byte[128];
    [MarshalAs(UnmanagedType.ByValArray, SizeConst = 4)] public uint[] Hats = [uint.MaxValue, uint.MaxValue, uint.MaxValue, uint.MaxValue];

    public ControllerSample Copy() => new() { Connected = Connected, Axes = Axes, Values = [.. Values], Buttons = [.. Buttons], Hats = [.. Hats] };
    public bool Has(int axis) => (Axes & 1u << axis) != 0 && float.IsFinite(Values[axis]);

    // 0 up, 1 right, 2 down, 3 left; -1 in the middle and between two, so that one push never counts as two.
    public int Direction(int hat) => InMiddle(hat) ? -1 : Hats[hat] switch
    {
        <= 2250 or >= 33750 and < 36000 => 0, >= 6750 and <= 11250 => 1, >= 15750 and <= 20250 => 2, >= 24750 and <= 29250 => 3, _ => -1,
    };
    public bool InMiddle(int hat) => (Hats[hat] & 0xFFFF) == 0xFFFF;
}

// The controllers connected when it was opened. Tests bring their own.
internal interface IControllers : IDisposable
{
    IReadOnlyList<Controller> Devices { get; }
    ControllerSample Read(Controller device);
    // Shakes the wheel, or rumbles, for this time; 0 stops it. The line to show.
    string Shake(Controller device, int milliseconds);
}

// Reads them through driving_input.dll (tools/driving-input), beside every other program.
internal sealed class Controllers : IControllers
{
    private const string library = "driving_input.dll";
    [DllImport(library), DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)] private static extern nint ControllersOpen(nint window);
    [DllImport(library), DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)] private static extern void ControllersClose(nint reader);
    [DllImport(library), DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)] private static extern uint ControllersCount(nint reader);
    [DllImport(library, CharSet = CharSet.Unicode), DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
    private static extern int ControllersName(nint reader, uint index, StringBuilder id, uint idSize, StringBuilder name, uint nameSize);
    [DllImport(library), DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)] private static extern int ControllersRead(nint reader, uint index, [In, Out] ControllerSample sample);
    [DllImport(library), DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)] private static extern int ControllersShake(nint reader, uint index, uint milliseconds);

    private nint reader;
    public IReadOnlyList<Controller> Devices { get; }

    // window: one of this program's own, which DirectInput asks for.
    public Controllers(nint window)
    {
        try { reader = ControllersOpen(window); }
        catch (Exception error) when (error is DllNotFoundException or BadImageFormatException or EntryPointNotFoundException)
        {
            throw new IOException("Wheels and controllers cannot be read: driving_input.dll is missing or damaged. Reinstall GRID 1 VR.", error);
        }
        if (reader == 0) throw new IOException("Windows does not let GRID 1 VR read the controllers.");
        var devices = new List<Controller>();
        for (uint index = 0; index < ControllersCount(reader); ++index)
        {
            StringBuilder id = new(64), name = new(260);
            var kind = ControllersName(reader, index, id, 64, name, 260);
            if (kind != 0) devices.Add(new(index, id.ToString(), name.ToString(), kind == 2, kind == 3));
        }
        Devices = devices;
    }

    public ControllerSample Read(Controller device)
    {
        ObjectDisposedException.ThrowIf(reader == 0, this);
        var sample = new ControllerSample();
        ControllersRead(reader, device.Index, sample);
        return sample;
    }

    public string Shake(Controller device, int milliseconds)
    {
        ObjectDisposedException.ThrowIf(reader == 0, this);
        return ControllersShake(reader, device.Index, (uint)milliseconds) switch
        {
            0 => milliseconds == 0 ? "" : device.Xbox ? $"{device.Name} rumbles for a second." : $"{device.Name} shakes for a second.",
            1 => $"{device.Name} has no force feedback.",
            unchecked((int)0x80070005) or unchecked((int)0x80040205) => $"Another program holds {device.Name}. Close it, then try again.", // access denied, exclusively acquired
            var error => $"{device.Name} did not take the test (0x{error:X8}).",
        };
    }

    public void Dispose()
    {
        if (reader != 0) ControllersClose(reader);
        reader = 0;
    }
}

// Which bound controls are in use now, to light up their rows. A pedal rests where it stood when it
// was first read.
internal sealed class ControlsInUse
{
    private readonly Dictionary<string, ControllerSample> rests = [];

    public HashSet<string> Actions(IControllers controllers, IEnumerable<DrivingBinding> bindings)
    {
        var samples = new List<(Controller Device, ControllerSample Now)>();
        foreach (var device in controllers.Devices)
        {
            var now = controllers.Read(device);
            if (now.Connected == 0) continue;
            rests.TryAdd(device.Id, now.Copy());
            samples.Add((device, now));
        }
        return [.. bindings.Where(b => !b.Keyboard && samples.Any(s => s.Device.GridName == b.Device && Active(b, s.Now, rests[s.Device.Id]))).Select(b => b.Action)];
    }

    // How far a bound axis is moved, 0..1, before its dead zone; null when the controller has no such axis.
    internal static double? Position(DrivingBinding binding, ControllerSample now)
    {
        if (now.Connected == 0 || ControlNames.AxisIndex(binding.Xbox, binding.Input) is not (>= 0 and var axis) || !now.Has(axis)) return null;
        var value = (double)now.Values[axis];
        var whole = binding.Xbox && axis >= ControlNames.FirstTrigger ? value : (value + 1) / 2;
        return Math.Clamp(binding.Reads switch { ControlNames.LowSide => -value, ControlNames.HighSide => value, ControlNames.PedalInverted => 1 - whole, _ => whole }, 0, 1);
    }

    internal static bool Active(DrivingBinding binding, ControllerSample now, ControllerSample rest)
    {
        if (ControlNames.AxisIndex(binding.Xbox, binding.Input) is >= 0 and var axis)
        {
            if (!now.Has(axis)) return false;
            // A stick or a wheel rests in the middle, a pedal at either end.
            var from = binding.Reads is ControlNames.LowSide or ControlNames.HighSide ? 0 : rest.Has(axis) ? rest.Values[axis] : 0;
            var moved = now.Values[axis] - from;
            return binding.Reads is ControlNames.LowSide or ControlNames.PedalInverted ? moved < -.1f : moved > .1f;
        }
        if (ControlNames.HatOf(binding.Input) is { } hat) return now.Direction(hat.Index) == hat.Direction;
        return ControlNames.ButtonIndex(binding.Xbox, binding.Input) is >= 0 and var button && now.Buttons[button] != 0;
    }
}
