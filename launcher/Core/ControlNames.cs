using System.Globalization;
using System.Runtime.InteropServices;

namespace GRID1VR;

// GRID's own names for keys, buttons and axes (ActionMap\*.xml), and what the player is told instead.
internal static class ControlNames
{
    // GRID's names for its two kinds of device that are not known by their own.
    public const string Keyboard = "Keyboard", Xbox = "win_xinput";

    // How an axis is read: a pedal, resting at its low or at its high end, or one side of an axis with a middle.
    public const string Pedal = "uniDirectionalPositive", PedalInverted = "uniDirectionalNegative", LowSide = "biDirectionalLower", HighSide = "biDirectionalUpper";
    public static readonly string[] Reads = [Pedal, PedalInverted, LowSide, HighSide];

    // The axes and an Xbox controller's buttons, in the order the reader gives them (tools/driving-input).
    private static readonly (string Name, string Label)[] axes =
    [
        ("win_con_di_axisX", "X axis"), ("win_con_di_axisY", "Y axis"), ("win_con_di_axisZ", "Z axis"), ("win_con_di_axisRx", "X rotation"),
        ("win_con_di_axisRy", "Y rotation"), ("win_con_di_axisRz", "Z rotation"), ("win_con_di_axisSlider0", "Slider 1"), ("win_con_di_axisSlider1", "Slider 2"),
    ];
    private static readonly (string Name, string Label)[] xboxAxes =
    [
        ("win_con_xi_analogLeftStickX", "Left stick, sideways"), ("win_con_xi_analogLeftStickY", "Left stick, up and down"), ("win_con_xi_analogRightStickX", "Right stick, sideways"),
        ("win_con_xi_analogRightStickY", "Right stick, up and down"), ("win_con_xi_buttonLeftTrigger", "Left trigger"), ("win_con_xi_buttonRightTrigger", "Right trigger"),
    ];
    private static readonly (string Name, string Label)[] xboxButtons =
    [
        ("DPadUp", "D-pad up"), ("DPadDown", "D-pad down"), ("DPadLeft", "D-pad left"), ("DPadRight", "D-pad right"), ("Start", "Menu"), ("Back", "View"), ("LeftStick", "Left stick click"),
        ("RightStick", "Right stick click"), ("LeftShoulder", "LB"), ("RightShoulder", "RB"), ("", ""), ("", ""), ("A", "A"), ("B", "B"), ("X", "X"), ("Y", "Y"),
    ];
    private static readonly string[] directions = ["up", "right", "down", "left"];
    private const string button = "win_con_di_button", hat = "win_con_di_axisDPad", xboxButton = "win_con_xi_button", key = "win_key_";

    public const int FirstTrigger = 4; // of an Xbox controller's axes
    public static int AxisCount(bool xbox) => (xbox ? xboxAxes : axes).Length;
    public static string Axis(bool xbox, int index) => (xbox ? xboxAxes : axes)[index].Name;
    public static string AxisLabel(bool xbox, int index) => (xbox ? xboxAxes : axes)[index].Label;
    public static int AxisIndex(bool xbox, string input) => Array.FindIndex(xbox ? xboxAxes : axes, axis => axis.Name == input);
    public static bool IsAxis(string input) => AxisIndex(false, input) >= 0 || AxisIndex(true, input) >= 0;

    // Null for a bit of an Xbox controller that is no button.
    public static string? Button(bool xbox, int index) => !xbox ? index is >= 0 and < 128 ? button + index.ToString(CultureInfo.InvariantCulture) : null
        : index >= 0 && index < xboxButtons.Length && xboxButtons[index].Name.Length > 0 ? xboxButton + xboxButtons[index].Name : null;
    public static int ButtonIndex(bool xbox, string input) =>
        xbox ? input.StartsWith(xboxButton, StringComparison.Ordinal) && input.Length > xboxButton.Length ? Array.FindIndex(xboxButtons, b => b.Name == input[xboxButton.Length..]) : -1
        : input.StartsWith(button, StringComparison.Ordinal) && int.TryParse(input[button.Length..], NumberStyles.None, CultureInfo.InvariantCulture, out var index) && index < 128 ? index : -1;

    // Direction: 0 up, 1 right, 2 down, 3 left.
    public static string Hat(int index, int direction) => hat + index.ToString(CultureInfo.InvariantCulture) + directions[direction];
    public static (int Index, int Direction)? HatOf(string input) =>
        input.StartsWith(hat, StringComparison.Ordinal) && input.Length > hat.Length + 1 && input[hat.Length] is >= '0' and <= '3' and var index
        && Array.IndexOf(directions, input[(hat.Length + 1)..]) is >= 0 and var direction ? (index - '0', direction) : null;

    // GRID reads the keyboard by the keys' places (DirectInput's scan codes, 0x80 added for the
    // extended ones), whatever is printed on them: its "y" is the key marked Z on a QWERTZ keyboard.
    private static readonly Dictionary<int, string> places = new()
    {
        [0x01] = "escape", [0x02] = "1", [0x03] = "2", [0x04] = "3", [0x05] = "4", [0x06] = "5", [0x07] = "6", [0x08] = "7", [0x09] = "8", [0x0A] = "9", [0x0B] = "0",
        [0x0C] = "minus", [0x0D] = "equals", [0x0E] = "backspace", [0x0F] = "tab", [0x10] = "q", [0x11] = "w", [0x12] = "e", [0x13] = "r", [0x14] = "t", [0x15] = "y",
        [0x16] = "u", [0x17] = "i", [0x18] = "o", [0x19] = "p", [0x1A] = "lBracket", [0x1B] = "rBracket", [0x1C] = "return", [0x1D] = "lControl", [0x1E] = "a", [0x1F] = "s",
        [0x20] = "d", [0x21] = "f", [0x22] = "g", [0x23] = "h", [0x24] = "j", [0x25] = "k", [0x26] = "l", [0x27] = "semicolon", [0x28] = "apostrophe", [0x29] = "grave",
        [0x2A] = "lShift", [0x2B] = "backslash", [0x2C] = "z", [0x2D] = "x", [0x2E] = "c", [0x2F] = "v", [0x30] = "b", [0x31] = "n", [0x32] = "m", [0x33] = "comma",
        [0x34] = "period", [0x35] = "slash", [0x36] = "rShift", [0x37] = "multiply", [0x38] = "lMenu", [0x39] = "space", [0x3A] = "capsLock", [0x3B] = "f1", [0x3C] = "f2",
        [0x3D] = "f3", [0x3E] = "f4", [0x3F] = "f5", [0x40] = "f6", [0x41] = "f7", [0x42] = "f8", [0x43] = "f9", [0x44] = "f10", [0x47] = "numpad7", [0x48] = "numpad8",
        [0x49] = "numpad9", [0x4A] = "subtract", [0x4B] = "numpad4", [0x4C] = "numpad5", [0x4D] = "numpad6", [0x4E] = "add", [0x4F] = "numpad1", [0x50] = "numpad2",
        [0x51] = "numpad3", [0x52] = "numpad0", [0x53] = "decimal", [0x56] = "oem_102", [0x57] = "f11", [0x58] = "f12", [0x9C] = "numpadEnter", [0x9D] = "rControl",
        [0xB5] = "divide", [0xB8] = "rMenu", [0xC7] = "home", [0xC8] = "up", [0xC9] = "prior", [0xCB] = "left", [0xCD] = "right", [0xCF] = "end", [0xD0] = "down",
        [0xD1] = "next", [0xD2] = "insert", [0xD3] = "delete",
    };

    [DllImport("user32.dll")] private static extern uint MapVirtualKeyW(uint code, uint type);
    private const uint ToPlace = 4, ToKey = 3; // MAPVK_VK_TO_VSC_EX, MAPVK_VSC_TO_VK_EX

    // The place of a Windows key code on this keyboard, 0 when it has none.
    public static int Place(int virtualKey)
    {
        // Windows gives the numpad's place for these unless it is told which of the two keys was meant.
        var scan = MapVirtualKeyW((uint)virtualKey, ToPlace);
        var extended = (scan & 0xFF00) == 0xE000 || (VirtualKey)virtualKey is VirtualKey.Insert or VirtualKey.Delete or VirtualKey.Home or VirtualKey.End or VirtualKey.PageUp or VirtualKey.PageDown
            or VirtualKey.Left or VirtualKey.Right or VirtualKey.Up or VirtualKey.Down or VirtualKey.Divide or VirtualKey.RControlKey or VirtualKey.RMenu;
        return (int)(scan & 0x7F) | (extended && scan != 0 ? 0x80 : 0);
    }

    // Null for a key GRID cannot use. The Windows keys, and Print Screen and Pause, which send no usual scan code, are left out.
    public static string? Key(int place) => places.TryGetValue(place, out var name) ? key + name : null;

    // The Windows key code at a named place, 0 when the name is none of the keyboard's.
    public static int VirtualKeyOf(string input)
    {
        if (!input.StartsWith(key, StringComparison.Ordinal) || places.FirstOrDefault(p => p.Value == input[key.Length..]) is not { Value: not null } place) return 0;
        // The numpad's own keys: Windows would give what they are without Num Lock.
        if (place.Value.StartsWith("numpad", StringComparison.Ordinal) && place.Value.Length == 7) return (int)VirtualKey.NumPad0 + (place.Value[6] - '0');
        if (place.Key == 0x53) return (int)VirtualKey.Decimal;
        return (int)MapVirtualKeyW(place.Key < 0x80 ? (uint)place.Key : 0xE000u | (uint)(place.Key & 0x7F), ToKey);
    }

    // What the player reads for a binding's input, without the device.
    public static string Label(DrivingBinding binding)
    {
        if (binding.Keyboard) return binding.Input == key + "numpadEnter" ? "Numpad Enter" : VirtualKeyOf(binding.Input) is > 0 and var code ? Shortcut.KeyName(code) : binding.Input;
        var axis = AxisIndex(binding.Xbox, binding.Input);
        if (axis >= 0 && binding.Xbox && axis < FirstTrigger)
            return (axis < 2 ? "Left stick " : "Right stick ") + (axis % 2 == 0 ? binding.Reads == LowSide ? "left" : "right" : binding.Reads == LowSide ? "up" : "down");
        if (axis >= 0) return AxisLabel(binding.Xbox, axis) + (binding.Reads switch { LowSide => " −", HighSide => " +", _ => "" });
        if (HatOf(binding.Input) is { } place) return "D-pad " + (place.Index > 0 ? (place.Index + 1).ToString(CultureInfo.CurrentCulture) + " " : "") + directions[place.Direction];
        var index = ButtonIndex(binding.Xbox, binding.Input);
        return index < 0 ? binding.Input : binding.Xbox ? xboxButtons[index].Label : "Button " + (index + 1).ToString(CultureInfo.CurrentCulture); // from 1, as Windows counts them
    }

    public static string DeviceLabel(string device) => device == Xbox ? "Xbox controller" : device;
}
