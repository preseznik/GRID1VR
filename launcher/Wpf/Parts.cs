using System.Windows;
using System.Windows.Automation;
using System.Windows.Automation.Peers;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Animation;

namespace GRID1VR.Wpf;

// Something drawn with the launcher's colours. It draws itself again when they change.
public abstract class Drawn : FrameworkElement
{
    private static readonly DependencyProperty Colours = DependencyProperty.Register("Colours", typeof(Brush), typeof(Drawn), new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.AffectsRender));
    protected Drawn() => SetResourceReference(Colours, "Ink");
    protected Brush Colour(string name) => (Brush)FindResource(name);
    protected static DependencyProperty Property<TOwner, T>(string name, T value) =>
        DependencyProperty.Register(name, typeof(T), typeof(TOwner), new FrameworkPropertyMetadata(value, FrameworkPropertyMetadataOptions.AffectsRender));
}

// A lamp of the dashboard: off, or lit green, amber or red. It always stands beside the words it goes with.
public enum LampState { Off, Good, Warn, Bad }

public sealed class Lamp : Drawn
{
    public static readonly DependencyProperty StateProperty = Property<Lamp, LampState>(nameof(State), LampState.Off);
    public LampState State { get => (LampState)GetValue(StateProperty); set => SetValue(StateProperty, value); }
    protected override Size MeasureOverride(Size s) => new(16, 16);
    protected override void OnRender(DrawingContext dc) => Draw(dc, new(ActualWidth / 2, ActualHeight / 2), 5, State, Colour);

    internal static void Draw(DrawingContext dc, Point at, double radius, LampState state, Func<string, Brush> colour)
    {
        if (state == LampState.Off) { dc.DrawEllipse(colour("LampOff"), new Pen(colour("Edge"), 1), at, radius, radius); return; }
        var brush = colour(state.ToString());
        if (!Theme.HighContrast && brush is SolidColorBrush { Color: var c })
        {
            var glow = new RadialGradientBrush(Color.FromArgb(120, c.R, c.G, c.B), Color.FromArgb(0, c.R, c.G, c.B));
            glow.Freeze();
            dc.DrawEllipse(glow, null, at, radius * 2, radius * 2);
        }
        dc.DrawEllipse(brush, null, at, radius, radius);
    }
}

// GRID's HUD instrument: a graphite disc with one square corner, which holds a lamp; a ring of amber
// ticks, filled up to Value of Maximum, and a wide figure in the middle.
public sealed class Dial : Drawn
{
    public static readonly DependencyProperty ValueProperty = Property<Dial, double>(nameof(Value), 0d), MaximumProperty = Property<Dial, double>(nameof(Maximum), 90d),
        LowProperty = Property<Dial, double>(nameof(Low), double.NaN), FigureProperty = Property<Dial, string>(nameof(Figure), ""),
        CaptionProperty = Property<Dial, string>(nameof(Caption), ""), LampProperty = Property<Dial, LampState>(nameof(Lamp), LampState.Off);
    public double Value { get => (double)GetValue(ValueProperty); set => SetValue(ValueProperty, value); }
    public double Maximum { get => (double)GetValue(MaximumProperty); set => SetValue(MaximumProperty, value); }
    // A second mark on the ring (the slow moments), NaN for none.
    public double Low { get => (double)GetValue(LowProperty); set => SetValue(LowProperty, value); }
    public string Figure { get => (string)GetValue(FigureProperty); set => SetValue(FigureProperty, value); }
    public string Caption { get => (string)GetValue(CaptionProperty); set => SetValue(CaptionProperty, value); }
    public LampState Lamp { get => (LampState)GetValue(LampProperty); set => SetValue(LampProperty, value); }

    // The ring runs from the lower left over the top to the lower right, where the square corner is.
    private const double From = 140, Sweep = 260;

    // The needle's way to a new value, unless Windows is set to show no animations.
    public void Turn(double value)
    {
        if (Math.Abs(value - Value) < .01 && !HasAnimatedProperties) return;
        if (!SystemParameters.ClientAreaAnimation || !IsVisible) { BeginAnimation(ValueProperty, null); Value = value; return; }
        BeginAnimation(ValueProperty, new DoubleAnimation(value, TimeSpan.FromMilliseconds(450)) { EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut } });
    }

    protected override Size MeasureOverride(Size s) { var side = Math.Min(double.IsInfinity(s.Width) ? 196 : s.Width, 196); return new(side, side); }

    protected override void OnRender(DrawingContext dc)
    {
        double side = Math.Min(ActualWidth, ActualHeight), r = side / 2 - 1;
        if (r < 20) return;
        Point c = new(side / 2, side / 2);
        var disc = new StreamGeometry();
        using (var g = disc.Open())
        {
            const double corner = 7;
            g.BeginFigure(new(c.X + r, c.Y), true, true);
            g.LineTo(new(c.X + r, c.Y + r - corner), true, true);
            g.ArcTo(new(c.X + r - corner, c.Y + r), new(corner, corner), 0, false, SweepDirection.Clockwise, true, true);
            g.LineTo(new(c.X, c.Y + r), true, true);
            g.ArcTo(new(c.X + r, c.Y), new(r, r), 0, true, SweepDirection.Clockwise, true, true);
        }
        dc.DrawGeometry(Colour("Dial"), new Pen(Colour("DialEdge"), 1.5), disc);
        if (!Theme.HighContrast)
        {
            // Light from above, as on the car's glass.
            var shine = new LinearGradientBrush(Color.FromArgb(26, 255, 255, 240), Color.FromArgb(40, 0, 0, 0), 90);
            shine.Freeze();
            dc.DrawGeometry(shine, null, disc);
        }

        double ring = r * .84, reach = Math.Clamp(Maximum > 0 ? Value / Maximum : 0, 0, 1);
        Point On(double share, double radius) { var a = (From + Sweep * share) * Math.PI / 180; return new(c.X + radius * Math.Cos(a), c.Y + radius * Math.Sin(a)); }
        void Arc(double from, double to, Pen pen)
        {
            if (to - from < .001) return;
            var arc = new StreamGeometry();
            using (var g = arc.Open()) { g.BeginFigure(On(from, ring), false, false); g.ArcTo(On(to, ring), new(ring, ring), 0, (to - from) * Sweep > 180, SweepDirection.Clockwise, true, false); }
            dc.DrawGeometry(null, pen, arc);
        }
        Arc(0, 1, new Pen(Colour("DialLine"), 2));
        const int ticks = 36;
        for (var i = 0; i <= ticks; ++i)
        {
            var share = (double)i / ticks;
            var major = i % 6 == 0;
            dc.DrawLine(new Pen(Colour(share <= reach && reach > 0 ? "DialMark" : "DialLine"), major ? 2.5 : 1.25), On(share, ring - 5), On(share, ring - (major ? 14 : 10)));
        }
        Arc(0, reach, new Pen(Colour("DialMark"), 5));
        if (!double.IsNaN(Low) && Maximum > 0) dc.DrawLine(new Pen(Colour("DialInk"), 3), On(Math.Clamp(Low / Maximum, 0, 1), ring - 6), On(Math.Clamp(Low / Maximum, 0, 1), ring + 5));

        var text = Text(Caption, 12.5, Colour("DialMuted"));
        var space = r * 1.16;
        if (Figure.Length > 0 && WideLetters.Has(Figure))
        {
            var height = r * .42;
            var (figure, width) = WideLetters.Draw(Figure, height);
            if (width > space) { height *= space / width; (figure, width) = WideLetters.Draw(Figure, height); }
            dc.PushTransform(new TranslateTransform(c.X - width / 2, c.Y - height / 2 - 5));
            dc.DrawGeometry(Colour("DialInk"), null, figure);
            dc.Pop();
            dc.DrawText(text, new(c.X, c.Y + height / 2 + 5));
        }
        else dc.DrawText(text, new(c.X, c.Y - text.Height / 2));
        Wpf.Lamp.Draw(dc, new(c.X + r - 17, c.Y + r - 17), 6, Lamp, Colour);

        FormattedText Text(string value, double size, Brush brush) => new(value, System.Globalization.CultureInfo.CurrentUICulture, FlowDirection.LeftToRight,
            new Typeface((FontFamily)FindResource("Head"), FontStyles.Normal, FontWeights.Normal, FontStretches.Normal), size, brush, VisualTreeHelper.GetDpi(this).PixelsPerDip)
            { TextAlignment = TextAlignment.Center, MaxTextWidth = 0 };
    }

    // For a screen reader the dial is a picture whose name says what it shows.
    protected override AutomationPeer OnCreateAutomationPeer() => new Peer(this);
    private sealed class Peer(Dial owner) : FrameworkElementAutomationPeer(owner)
    {
        protected override AutomationControlType GetAutomationControlTypeCore() => AutomationControlType.Image;
        protected override string GetNameCore() => base.GetNameCore() is { Length: > 0 } name ? name : $"{owner.Figure} {owner.Caption}".Trim();
        protected override string GetClassNameCore() => nameof(Dial);
    }
}

// A small number plate, as the classes at Le Mans carry on the car's side.
public sealed class ClassPlate : ContentControl
{
    public static readonly DependencyProperty ClassProperty = DependencyProperty.Register(nameof(Class), typeof(string), typeof(ClassPlate), new PropertyMetadata("Yellow"));
    // Yellow, Blue, Green or Red.
    public string Class { get => (string)GetValue(ClassProperty); set => SetValue(ClassProperty, value); }
    public ClassPlate() { Focusable = false; }
}

// Equal columns while each stays at least MinColumn wide, otherwise fewer and more rows.
public sealed class Columns : Panel
{
    public double MinColumn { get; set; } = 150;
    public double Gap { get; set; } = 18;
    public double RowGap { get; set; } = 14;

    private double Lay(double width, Action<UIElement, Rect>? place)
    {
        var shown = InternalChildren.Cast<UIElement>().Where(c => c.Visibility != Visibility.Collapsed).ToArray();
        if (shown.Length == 0) return 0;
        var count = Math.Clamp((int)((width + Gap) / (MinColumn + Gap)), 1, shown.Length);
        var column = Math.Max(0, (width - Gap * (count - 1)) / count);
        double top = 0;
        foreach (var row in shown.Chunk(count))
        {
            if (place is null) foreach (var child in row) child.Measure(new Size(column, double.PositiveInfinity));
            var height = row.Max(c => c.DesiredSize.Height);
            if (place is not null) for (var i = 0; i < row.Length; i++) place(row[i], new Rect(i * (column + Gap), top, column, height));
            top += height + RowGap;
        }
        return top - RowGap;
    }
    protected override Size MeasureOverride(Size available)
    {
        var width = double.IsInfinity(available.Width) ? 600 : available.Width;
        return new Size(width, Lay(width, null));
    }
    protected override Size ArrangeOverride(Size final) { Lay(final.Width, (child, area) => child.Arrange(area)); return final; }
}

internal static class Ui
{
    public static Visibility Shown(bool value) => value ? Visibility.Visible : Visibility.Collapsed;

    // Assigning the same text again would make a screen reader repeat it.
    public static void Set(TextBlock box, string text) { if (box.Text != text) box.Text = text; }
    public static void Show(TextBlock box, string text) { Set(box, text); box.Visibility = Shown(text.Length > 0); }
    public static void Show(TextBox box, string text) { if (box.Text != text) box.Text = text; box.Visibility = Shown(text.Length > 0); }

    // A tooltip, also as the control's help text for a screen reader.
    public static void Tip(FrameworkElement element, string? text)
    {
        if (string.IsNullOrEmpty(text)) { element.ToolTip = null; return; }
        if (Equals(element.ToolTip, text)) return;
        element.ToolTip = text;
        AutomationProperties.SetHelpText(element, text);
        ToolTipService.SetInitialShowDelay(element, 450);
        ToolTipService.SetShowDuration(element, 20000);
        ToolTipService.SetShowOnDisabled(element, true);
    }
}
