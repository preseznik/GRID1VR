using System.Globalization;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;

namespace GRID1VR.Wpf;

// Where you sit, and what is around you.
internal sealed partial class CockpitPage : SettingsPage
{
    private static readonly LauncherSettings usual = new();
    internal static readonly Choice[] rotations = [.. new[] { 180, 240, 270, 360, 450, 540, 720, 900, 1080, 1440, 1800, 2520 }.Select(degrees => new Choice(degrees.ToString(CultureInfo.InvariantCulture), degrees.ToString(CultureInfo.CurrentCulture) + "°"))];
    private bool vrWas;

    public CockpitPage(Shell shell)
    {
        InitializeComponent();
        Attach(shell);
        Bind(CockpitStart, s => s.CockpitStart, (s, v) => s.CockpitStart = v);
        Bind(SteadyCockpit, s => s.SteadyCockpit, (s, v) => s.SteadyCockpit = v);
        Bind(LevelHorizon, s => s.LevelHorizon, (s, v) => s.LevelHorizon = v);
        Bind(HideDriver, s => s.HideDriver, (s, v) => s.HideDriver = v);
        Bind(StereoReplays, s => s.StereoReplays, (s, v) => s.StereoReplays = v);
        Bind(StereoMenus, s => s.StereoMenus, (s, v) => s.StereoMenus = v);
        Bind(StereoOutside, s => s.StereoOutside, (s, v) => s.StereoOutside = v);
        Bind(WheelFollows, s => s.WheelFollows, (s, v) => s.WheelFollows = v);
        Bind(WheelRotation, rotations, s => s.WheelRotation.ToString(CultureInfo.InvariantCulture), (s, v) => s.WheelRotation = int.Parse(v, CultureInfo.InvariantCulture));
        Bind(HudDistance, s => s.HudDistanceCm, (s, v) => s.HudDistanceCm = v);
        Bind(HudWidth, s => s.HudWidthCm, (s, v) => s.HudWidthCm = v);
        Bind(HudHeight, s => s.HudHeightCm, (s, v) => s.HudHeightCm = v);
        Bind(HudSide, s => s.HudSideCm, (s, v) => s.HudSideCm = v);
        Bind(HudFollow, s => s.HudFollow, (s, v) => s.HudFollow = v);
        Bind(HudDial, s => s.HudDial, (s, v) => s.HudDial = v);
        Bind(HudMap, s => s.HudMap, (s, v) => s.HudMap = v);
        Bind(HudPosition, s => s.HudPosition, (s, v) => s.HudPosition = v);
        Bind(HudLaps, s => s.HudLaps, (s, v) => s.HudLaps = v);
        Bind(HudNames, s => s.HudNames, (s, v) => s.HudNames = v);
        Bind(ScreenDistance, s => s.ScreenDistanceCm, (s, v) => s.ScreenDistanceCm = v);
        Bind(ScreenWidth, s => s.ScreenWidthCm, (s, v) => s.ScreenWidthCm = v);
        Bind(ScreenHeight, s => s.ScreenHeightCm, (s, v) => s.ScreenHeightCm = v);
        Bind(ScreenCurve, s => s.ScreenCurvePercent, (s, v) => s.ScreenCurvePercent = v);
        Bind(ScreenFollow, s => s.ScreenFollow, (s, v) => s.ScreenFollow = v);
        Bind(HeadSound, s => s.HeadSound, (s, v) => s.HeadSound = v);
        Bind(FpsDisplay, s => s.FpsDisplay, (s, v) => s.FpsDisplay = v);
        Bind(FpsFixed, s => s.FpsFixed, (s, v) => s.FpsFixed = v);
        Ui.Tip(WheelRotation, "The same number as in your wheel's own software.");
        Ui.Tip(ScreenCurve, "0% is flat. 100% bends the screen around you.");
    }

    protected override void Draw(LauncherNow now)
    {
        var value = Value;
        string Cm(int number) => number.ToString(CultureInfo.CurrentCulture) + " cm";
        HudSection.Summary = $"{Cm(value.HudDistanceCm)} away, {Cm(value.HudWidthCm)} wide";
        ScreenSection.Summary = $"{Cm(value.ScreenDistanceCm)} away, {Cm(value.ScreenWidthCm)} wide";
        SoundSection.Summary = value.HeadSound ? "Stays in place" : "Turns with your head";
        RateSection.Summary = value.FpsDisplay ? "On" : "Off";
        CameraSection.Summary = value.CockpitStart ? "Cockpit" : "GRID's own camera";
        WheelRotation.IsEnabled = value.WheelFollows;
        WheelSection.Summary = value.WheelFollows ? "Like yours, " + value.WheelRotation.ToString(CultureInfo.CurrentCulture) + "°" : "As GRID turns it";
        Ui.Set(WheelText, value.HideDriver ? "It turns all the way round, as the driver is hidden." : "It stops at GRID's own full lock, so that the driver's arms stay right. To see it turn all the way round, hide the driver under View.");
        HudReset.IsEnabled = Hud(value) != Hud(usual);
        ScreenReset.IsEnabled = Screen(value) != Screen(usual);
        if (vrWas && !now.VrRunning) Opened(); // seats moved during the drive
        vrWas = now.VrRunning;
    }
    private static (int, int, int, int, bool) Hud(LauncherSettings s) => (s.HudDistanceCm, s.HudWidthCm, s.HudHeightCm, s.HudSideCm, s.HudFollow);
    private static (int, int, int, int, bool) Screen(LauncherSettings s) => (s.ScreenDistanceCm, s.ScreenWidthCm, s.ScreenHeightCm, s.ScreenCurvePercent, s.ScreenFollow);

    // The seats saved in the game, each with a way back.
    public override void Opened()
    {
        var (seats, error) = LauncherState.Seats(Shell.GameFolder);
        var keys = $"You set it from the driving seat, for each car: hold Ctrl and press the numpad, or open the panel with {new Shortcut(Value.PanelKey, 0)}.";
        Ui.Set(SeatText, error ?? (seats.Count == 0 ? keys + " Cars you moved show here." : keys));
        Seats.Children.Clear();
        SeatSection.Summary = seats.Count == 0 ? "GRID's own place" : LauncherState.Count(seats.Count, "seat") + " moved";
        foreach (var (seat, name) in seats)
        {
            var row = new DockPanel { Margin = new Thickness(0, 0, 0, 4), LastChildFill = true };
            var reset = new Button { Content = "Reset", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(16, 0, 0, 0) };
            reset.SetResourceReference(StyleProperty, "Link");
            AutomationProperties.SetName(reset, "Reset " + name);
            reset.Click += (_, _) => { Shell.Try(() => SeatPositions.Reset([seat.Car])); Opened(); };
            DockPanel.SetDock(reset, Dock.Right);
            row.Children.Add(reset);
            var text = new TextBlock { Text = $"{name}: {seat.Place}", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0) };
            text.SetResourceReference(StyleProperty, "Text");
            row.Children.Add(text);
            Seats.Children.Add(row);
        }
    }

    private void HudResetClick(object sender, RoutedEventArgs e) => Shell.Edit(s => (s.HudDistanceCm, s.HudWidthCm, s.HudHeightCm, s.HudSideCm, s.HudFollow) = Hud(usual));
    private void ScreenResetClick(object sender, RoutedEventArgs e) =>
        Shell.Edit(s => (s.ScreenDistanceCm, s.ScreenWidthCm, s.ScreenHeightCm, s.ScreenCurvePercent, s.ScreenFollow) = Screen(usual));
}
