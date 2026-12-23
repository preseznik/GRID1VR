using System.Globalization;
using System.Windows;
using System.Windows.Automation.Peers;
using System.Windows.Documents;
using System.Windows.Media;

namespace GRID1VR.Wpf;

// A wide, square-shouldered letter set in the manner of GRID's HUD numerals, drawn here from strokes:
// the launcher needs no font for it. Capitals, figures and a few signs.
internal static class WideLetters
{
    // Each letter: its width (of the cap height, between the middles of its outer strokes) and its
    // strokes on the middle line, "x,y" from the top left (0,0) to the bottom right (1,1). "~" rounds a
    // corner, "z" closes a stroke, "*" is a dot. Points beyond the box are cut off square at its edge.
    private static readonly Dictionary<char, (double Width, string Strokes)> set = new()
    {
        ['A'] = (1.12, "-.06,1.14 .5,-.02 1.06,1.14; .17,.7 .83,.7"),
        ['B'] = (1.06, "0,0 .95,0~ .95,.48~ 0,.48; 0,0 0,1 1,1~ 1,.48~ 0,.48"),
        ['C'] = (1.08, "1,.3 1,0~ 0,0~ 0,1~ 1,1~ 1,.7"),
        ['D'] = (1.1, "0,0 1,0~ 1,1~ 0,1 z"),
        ['E'] = (.98, "1.08,0 0,0 0,1 1.08,1; 0,.5 1,.5"),
        ['F'] = (.96, "1.08,0 0,0 0,1.2; 0,.52 .96,.52"),
        ['G'] = (1.1, "1,.27 1,0~ 0,0~ 0,1~ 1,1~ 1,.52 .54,.52"),
        ['H'] = (1.08, "0,-.2 0,1.2; 1,-.2 1,1.2; 0,.5 1,.5"),
        ['I'] = (0, "0,-.2 0,1.2"),
        ['J'] = (.9, "1,-.2 1,1~ 0,1~ 0,.66"),
        ['K'] = (1.02, "0,-.2 0,1.2; 0,.5 .3,.5; 1.08,-.12 .3,.5 1.08,1.12"),
        ['L'] = (.92, "0,-.2 0,1 1.08,1"),
        ['M'] = (1.36, "0,1.2 0,0 .5,.7 1,0 1,1.2"),
        ['N'] = (1.12, "0,1.2 0,0 1,1 1,-.2"),
        ['O'] = (1.12, "0,0~ 1,0~ 1,1~ 0,1~ z"),
        ['P'] = (1.04, "0,1.2 0,0 1,0~ 1,.58~ 0,.58"),
        ['Q'] = (1.12, "0,0~ 1,0~ 1,1~ 0,1~ z; .62,.66 1.04,1.1"),
        ['R'] = (1.06, "0,1.2 0,0 1,0~ 1,.56~ 0,.56; .46,.56 1.06,1.14"),
        ['S'] = (1.06, "1,.27 1,0~ 0,0~ 0,.5~ 1,.5~ 1,1~ 0,1~ 0,.73"),
        ['T'] = (1.02, "-.08,0 1.08,0; .5,0 .5,1.2"),
        ['U'] = (1.1, "0,-.2 0,1~ 1,1~ 1,-.2"),
        ['V'] = (1.12, "-.06,-.14 .5,1.02 1.06,-.14"),
        ['W'] = (1.66, "-.03,-.14 .25,1.02 .5,.1 .75,1.02 1.03,-.14"),
        ['X'] = (1.08, "-.1,-.12 1.1,1.12; 1.1,-.12 -.1,1.12"),
        ['Y'] = (1.08, "-.08,-.14 .5,.56 1.08,-.14; .5,.5 .5,1.2"),
        ['Z'] = (1.04, "-.06,0 1,0 0,1 1.08,1"),
        ['0'] = (1.02, "0,0~ 1,0~ 1,1~ 0,1~ z"),
        ['1'] = (.42, "-.1,.22 1,0; 1,-.2 1,1.2"),
        ['2'] = (1.0, "0,.27 0,0~ 1,0~ 1,.5~ 0,.5~ 0,1 1.08,1"),
        ['3'] = (1.0, "0,.24 0,0~ 1,0~ 1,.49~ .26,.49; .26,.49 1,.49~ 1,1~ 0,1~ 0,.76"),
        ['4'] = (1.04, ".76,1.2 .76,0 0,.7 1.08,.7"),
        ['5'] = (1.0, "1.06,0 0,0 0,.42 1,.42~ 1,1~ 0,1~ 0,.75"),
        ['6'] = (1.02, "1,.25 1,0~ 0,0~ 0,1~ 1,1~ 1,.45~ 0,.45"),
        ['7'] = (.98, "-.08,0 1,0 .36,1.16"),
        ['8'] = (1.02, ".03,0~ .97,0~ .97,.48~ .03,.48~ z; 0,.48~ 1,.48~ 1,1~ 0,1~ z"),
        ['9'] = (1.02, "0,.75 0,1~ 1,1~ 1,0~ 0,0~ 0,.55~ 1,.55"),
        ['-'] = (.42, "0,.52 1,.52"),
        ['+'] = (.62, "0,.52 1,.52; .5,.14 .5,.9"),
        ['/'] = (.5, "-.12,1.14 1.12,-.14"),
        ['.'] = (0, "0,1 *"),
        [':'] = (0, "0,.22 *; 0,.86 *"),
        ['\''] = (0, "0,-.2 0,.24"),
    };

    public static bool Has(string text) => text.All(c => c == ' ' || set.ContainsKey(char.ToUpperInvariant(c)));

    // The outline of a line of text with its top left at 0,0, and its width. height: of the capitals.
    public static (Geometry Outline, double Width) Draw(string text, double height, double weight = .175, double spacing = .2)
    {
        double stroke = height * weight, inner = height - stroke, x = 0;
        var group = new GeometryGroup { FillRule = FillRule.Nonzero };
        var pen = new Pen(Brushes.Black, stroke) { LineJoin = PenLineJoin.Miter, MiterLimit = 4, StartLineCap = PenLineCap.Flat, EndLineCap = PenLineCap.Flat };
        foreach (var letter in text.ToUpperInvariant())
        {
            if (letter == ' ') { x += height * .55; continue; }
            var (width, strokes) = set[letter];
            var path = new StreamGeometry();
            using (var draw = path.Open())
                foreach (var part in strokes.Split(';', StringSplitOptions.TrimEntries)) Trace(draw, part, new(x + stroke / 2, stroke / 2), width * height, inner, height * .33, stroke);
            var box = new RectangleGeometry(new Rect(x, 0, width * height + stroke, height));
            group.Children.Add(Geometry.Combine(path.GetWidenedPathGeometry(pen, height / 400, ToleranceType.Absolute), box, GeometryCombineMode.Intersect, null, height / 400, ToleranceType.Absolute));
            x += width * height + stroke + height * spacing;
        }
        group.Freeze();
        return (group, Math.Max(0, x - height * spacing));
    }

    private static void Trace(StreamGeometryContext draw, string part, Point origin, double width, double height, double radius, double stroke)
    {
        var tokens = part.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        var points = new List<(Point At, bool Round)>();
        bool closed = false, dot = false;
        foreach (var token in tokens)
        {
            if (token == "z") { closed = true; continue; }
            if (token == "*") { dot = true; continue; }
            var numbers = token.TrimEnd('~').Split(',');
            points.Add((new(origin.X + width * double.Parse(numbers[0], CultureInfo.InvariantCulture), origin.Y + height * double.Parse(numbers[1], CultureInfo.InvariantCulture)), token.EndsWith('~')));
        }
        if (dot)
        {
            draw.BeginFigure(new(points[0].At.X - stroke / 2, points[0].At.Y), false, false);
            draw.LineTo(new(points[0].At.X + stroke / 2, points[0].At.Y), true, false);
            return;
        }
        // Where the line leaves a corner on the way to the next point; a rounded corner is cut back.
        Point Leave(int from, int to)
        {
            var (at, round) = points[from];
            var way = points[to].At - at;
            var length = way.Length;
            if (!round || length == 0) return at;
            way.Normalize();
            return at + way * Math.Min(radius, length / 2);
        }
        var count = points.Count;
        draw.BeginFigure(closed ? Leave(0, 1) : points[0].At, false, closed);
        for (var i = 1; i < (closed ? count + 1 : count); ++i)
        {
            var now = i % count;
            var (at, round) = points[now];
            if (!round || !closed && i == count - 1) { draw.LineTo(at, true, true); continue; }
            Point enter = Leave(now, i - 1), leave = Leave(now, (now + 1) % count);
            draw.LineTo(enter, true, true);
            // Fuller than a circle, as the HUD's figures are.
            draw.BezierTo(enter + (at - enter) * .72, leave + (at - leave) * .72, leave, true, true);
        }
    }
}

// A line of wide letters in the text colour around it. Size is the height of the capitals.
public sealed class WideText : FrameworkElement
{
    public static readonly DependencyProperty TextProperty = DependencyProperty.Register(nameof(Text), typeof(string), typeof(WideText),
        new FrameworkPropertyMetadata("", FrameworkPropertyMetadataOptions.AffectsMeasure | FrameworkPropertyMetadataOptions.AffectsRender));
    public static readonly DependencyProperty SizeProperty = DependencyProperty.Register(nameof(Size), typeof(double), typeof(WideText),
        new FrameworkPropertyMetadata(18d, FrameworkPropertyMetadataOptions.AffectsMeasure | FrameworkPropertyMetadataOptions.AffectsRender));
    public static readonly DependencyProperty ForegroundProperty = TextElement.ForegroundProperty.AddOwner(typeof(WideText));

    public string Text { get => (string)GetValue(TextProperty); set => SetValue(TextProperty, value); }
    public double Size { get => (double)GetValue(SizeProperty); set => SetValue(SizeProperty, value); }
    public Brush Foreground { get => (Brush)GetValue(ForegroundProperty); set => SetValue(ForegroundProperty, value); }

    private (string Text, double Size, Geometry Outline, double Width) drawn = ("", 0, Geometry.Empty, 0);
    private (Geometry Outline, double Width) Letters()
    {
        if (drawn.Text != Text || drawn.Size != Size)
        {
            var (outline, width) = WideLetters.Draw(Text, Size);
            drawn = (Text, Size, outline, width);
        }
        return (drawn.Outline, drawn.Width);
    }

    protected override Size MeasureOverride(Size available) => new(Math.Ceiling(Letters().Width), Math.Ceiling(Size));
    protected override void OnRender(DrawingContext dc) => dc.DrawGeometry(Foreground, null, Letters().Outline);

    protected override AutomationPeer OnCreateAutomationPeer() => new Peer(this);
    private sealed class Peer(WideText owner) : FrameworkElementAutomationPeer(owner)
    {
        protected override AutomationControlType GetAutomationControlTypeCore() => AutomationControlType.Text;
        protected override string GetNameCore() => base.GetNameCore() is { Length: > 0 } name ? name : owner.Text;
        protected override string GetClassNameCore() => nameof(WideText);
        protected override bool IsControlElementCore() => true;
    }
}
