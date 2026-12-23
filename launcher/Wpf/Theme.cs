using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Microsoft.Win32;

namespace GRID1VR.Wpf;

// The launcher's colours, from GRID's own menus and HUD: bone letters on black tarmac, graphite dials
// and amber marks; in the light theme the same on bone paper, where the dial stays graphite. It
// follows Windows unless the player chose one. High contrast uses only the colours chosen in Windows.
internal static class Theme
{
    public static bool HighContrast => SystemParameters.HighContrast;

    // "dark", "light", or "" for the one Windows uses for apps.
    public static string Chosen { get; set; } = "";

    public static bool Dark => Chosen switch
    {
        "dark" => true,
        "light" => false,
        _ => Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize", "AppsUseLightTheme", 1) is 0,
    };

    // Loads the styles and the current colours. Calling it again only replaces the colours.
    public static void Apply(ResourceDictionary target) => Apply(target, Dark, HighContrast);

    internal static void Apply(ResourceDictionary target, bool dark, bool contrast)
    {
        var colours = new ResourceDictionary { ["OffOpacity"] = contrast ? 1d : .5, ["Grain"] = contrast ? Brushes.Transparent : Grain(dark) };
        foreach (var (name, colour) in Colours(dark, contrast))
        {
            var brush = new SolidColorBrush(colour);
            brush.Freeze();
            colours[name] = brush;
        }
        if (target.MergedDictionaries.Count == 0)
        {
            target.MergedDictionaries.Add(colours);
            target.MergedDictionaries.Add(new ResourceDictionary { Source = new Uri("pack://application:,,,/GRID1VR;component/Wpf/Theme.xaml") });
        }
        else target.MergedDictionaries[0] = colours;
    }

    // The contrast theme chosen in Windows. Tests draw with those Windows comes with.
    internal static Func<(Color Back, Color Text, Color Mark, Color OnMark, Color Off)> Contrast { get; set; } =
        () => (SystemColors.WindowColor, SystemColors.WindowTextColor, SystemColors.HighlightColor, SystemColors.HighlightTextColor, SystemColors.GrayTextColor);

    // Accent: letters and lines; Fill with FillEdge and OnFill: something chosen; Go: Launch VR. The Dial colours
    // are the instruments', the same in both themes. Good, Warn and Bad: the lamps, always beside words.
    internal static Dictionary<string, Color> Colours(bool dark, bool contrast)
    {
        static Color H(int rgb) => Color.FromRgb((byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb);
        if (contrast)
        {
            var (back, text, mark, onMark, off) = Contrast();
            return new()
            {
                ["Surface"] = back, ["Cell"] = back, ["Side"] = back, ["Tint"] = back, ["Ink"] = text, ["Muted"] = text, ["Line"] = text, ["Edge"] = text,
                ["Accent"] = mark, ["Fill"] = mark, ["FillEdge"] = mark, ["OnFill"] = onMark, ["Go"] = mark, ["GoHover"] = mark, ["OnGo"] = onMark, ["Off"] = off, ["Divider"] = text,
                ["Dial"] = back, ["DialEdge"] = text, ["DialInk"] = text, ["DialMuted"] = text, ["DialLine"] = text, ["DialMark"] = mark,
                ["Good"] = mark, ["Warn"] = mark, ["Bad"] = mark, ["LampOff"] = back,
                ["PlateYellow"] = back, ["OnPlateYellow"] = text, ["PlateBlue"] = back, ["PlateGreen"] = back, ["PlateRed"] = back, ["OnPlate"] = text, ["PlateEdge"] = text,
            };
        }
        var colours = new Dictionary<string, Color>
        {
            ["Dial"] = H(0x262722), ["DialEdge"] = H(0x55574A), ["DialInk"] = H(0xF3F6DA), ["DialMuted"] = H(0xB5B797), ["DialLine"] = H(0x5E5738), ["DialMark"] = H(0xF2B31B),
            ["Fill"] = H(0xF2B31B), ["FillEdge"] = H(dark ? 0xF2B31B : 0x855600), ["OnFill"] = H(0x1A1608), ["Go"] = H(0xF2B31B), ["GoHover"] = H(dark ? 0xFFCB4D : 0xE3A20D), ["OnGo"] = H(0x1A1608),
            ["Good"] = H(0x86D65A), ["Warn"] = H(0xF2B31B), ["Bad"] = H(0xF0543C), ["LampOff"] = H(0x45473A),
            ["PlateYellow"] = H(0xF4D21F), ["OnPlateYellow"] = H(0x14150F), ["PlateBlue"] = H(0x1F5FA8), ["PlateGreen"] = H(0x2C7A3A), ["PlateRed"] = H(0xB3271E), ["OnPlate"] = H(0xFFFFFF),
            ["PlateEdge"] = H(dark ? 0xF3F6DA : 0x55574A),
            ["Divider"] = Colors.Transparent, // the areas differ in tone; in high contrast only a line separates them
        };
        foreach (var (name, night, day) in new[]
        {
            ("Surface", 0x171812, 0xEEF0DD), ("Cell", 0x23241D, 0xFAFBF0), ("Side", 0x10110C, 0xE0E3CB), ("Ink", 0xE9EDC7, 0x1E1F18), ("Muted", 0xB1B392, 0x565846),
            ("Line", 0x45473A, 0xC5C8AF), ("Edge", 0x7D7F68, 0x7C7E67), ("Accent", 0xF2B31B, 0x855600), ("Tint", 0x37301A, 0xF7E7BF), ("Off", 0xB1B392, 0x565846),
        }) colours[name] = H(dark ? night : day);
        return colours;
    }

    // Worn tarmac: fine speckles, tiled over the navigation and the session panel.
    private static ImageBrush Grain(bool dark)
    {
        const int size = 192;
        var random = new Random(12750);
        var pixels = new byte[size * size * 4];
        for (var i = 0; i < pixels.Length; i += 4)
        {
            var roll = random.NextDouble();
            var alpha = roll < .10 ? random.Next(6, 17) : roll < .45 ? random.Next(0, 7) : 0;
            var shade = (byte)(dark && random.NextDouble() < .7 ? alpha : 0); // premultiplied: light or black specks
            (pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]) = (shade, shade, shade, (byte)alpha);
        }
        var image = BitmapSource.Create(size, size, 96, 96, PixelFormats.Pbgra32, null, pixels, size * 4);
        image.Freeze();
        var brush = new ImageBrush(image) { TileMode = TileMode.Tile, ViewportUnits = BrushMappingMode.Absolute, Viewport = new Rect(0, 0, size, size), Stretch = Stretch.None };
        brush.Freeze();
        return brush;
    }

    [DllImport("dwmapi.dll")] private static extern int DwmSetWindowAttribute(IntPtr window, int attribute, ref int value, int size);

    // The title bar follows the same choice; older Windows versions ignore this.
    public static void TitleBar(Window window)
    {
        var handle = new WindowInteropHelper(window).Handle;
        var dark = Dark ? 1 : 0;
        if (handle != IntPtr.Zero) _ = DwmSetWindowAttribute(handle, 20, ref dark, sizeof(int));
    }
}
