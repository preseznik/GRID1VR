using System.Windows;
using System.Windows.Automation;
using System.Windows.Automation.Peers;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;

namespace GRID1VR.Wpf;

// One entry of a list of choices.
internal sealed record Choice(string Id, string Label)
{
    public override string ToString() => Label;
}

// A page of the launcher. Show brings it in line with the settings and the session.
internal interface IPage
{
    void Show(LauncherNow now);
    // The player came to this page: read what changes outside the launcher.
    void Opened() { }
}

// A page of settings. Each control is tied to one setting once: how to read it and how to change it.
internal abstract class SettingsPage : UserControl, IPage
{
    private readonly List<Action<LauncherNow>> draw = [];
    private readonly List<Section> sections = [];
    private TextBlock? more;
    protected bool Showing { get; private set; }
    protected Shell Shell { get; private set; } = null!;
    protected LauncherSettings Value => Shell.Settings;

    // After InitializeComponent: remembers which of the page's sections are folded, and hides the
    // advanced ones in the simple view.
    protected void Attach(Shell owner)
    {
        Shell = owner;
        Focusable = false;
        Find(this);
        foreach (var section in sections)
        {
            section.IsExpanded = !Shell.Folded(section.Name) && (!section.Closed || Shell.Settings.CollapsedSections.Contains("+" + section.Name));
            section.Expanded += (_, e) => { if (e.OriginalSource == section) Shell.Fold(section.Name, false, section.Closed); };
            section.Collapsed += (_, e) => { if (e.OriginalSource == section) Shell.Fold(section.Name, true, section.Closed); };
        }
        if (sections.Any(s => s.Advanced) && Content is Panel page)
        {
            more = new TextBlock { Text = "Simple view shows the main settings. Tick Advanced, at the lower left, for all of them.", Margin = new Thickness(0, 6, 0, 0) };
            more.SetResourceReference(StyleProperty, "Hint");
            page.Children.Add(more);
        }
    }

    private void Find(DependencyObject from)
    {
        foreach (var child in LogicalTreeHelper.GetChildren(from).OfType<DependencyObject>())
        {
            if (child is Section section) sections.Add(section);
            Find(child);
        }
    }

    public void Show(LauncherNow now)
    {
        Showing = true;
        try
        {
            foreach (var section in sections) section.Visibility = Ui.Shown(now.Advanced || !section.Advanced);
            if (more is not null) more.Visibility = Ui.Shown(!now.Advanced);
            foreach (var item in draw) item(now);
            Draw(now);
        }
        finally { Showing = false; }
    }
    // What does not follow from a single setting.
    protected virtual void Draw(LauncherNow now) { }
    public virtual void Opened() { }

    protected void Bind(Option box, Func<LauncherSettings, bool> read, Action<LauncherSettings, bool> change)
    {
        box.Ticked += value => { if (!Showing) Shell.Edit(s => change(s, value)); };
        draw.Add(_ => box.IsChecked = read(Value));
    }
    protected void Bind(Segments box, IReadOnlyList<Choice> items, Func<LauncherSettings, string> read, Action<LauncherSettings, string> change)
    {
        box.Fill(items);
        box.Chosen += id => { if (!Showing) Shell.Edit(s => change(s, id)); };
        draw.Add(_ => box.Show(read(Value)));
    }
    protected void Bind(SliderField box, Func<LauncherSettings, int> read, Action<LauncherSettings, int> change)
    {
        box.Moved += value => { if (!Showing) Shell.Edit(s => change(s, (int)Math.Round(value))); };
        draw.Add(_ => box.Show(read(Value)));
    }
    protected void Bind(ComboBox box, IReadOnlyList<Choice> items, Func<LauncherSettings, string> read, Action<LauncherSettings, string> change)
    {
        box.ItemsSource = items;
        box.SelectionChanged += (_, _) => { if (!Showing && box.SelectedItem is Choice item) Shell.Edit(s => change(s, item.Id)); };
        draw.Add(_ => Select(box, items, read(Value)));
    }
    // A value the list does not have (another monitor, a hand-edited file) shows as itself.
    protected static void Select(ComboBox box, IReadOnlyList<Choice> items, string id)
    {
        if (items.FirstOrDefault(i => i.Id == id) is { } known) { if (box.ItemsSource != items) box.ItemsSource = items; box.SelectedItem = known; return; }
        var own = new Choice(id, id);
        box.ItemsSource = items.Prepend(own).ToList();
        box.SelectedItem = own;
    }
}

// A page's name in wide letters, and the way to its instructions.
public sealed class PageHead : DockPanel
{
    private readonly WideText title = new() { Size = 19, VerticalAlignment = VerticalAlignment.Center };
    private readonly HelpLink help = new() { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(16, 0, 0, 0), Visibility = Visibility.Collapsed };
    public PageHead()
    {
        LastChildFill = false;
        Margin = new Thickness(0, 2, 0, 20);
        MinHeight = 26;
        AutomationProperties.SetHeadingLevel(title, AutomationHeadingLevel.Level1);
        SetDock(help, Dock.Right);
        Children.Add(help);
        Children.Add(title);
    }
    public string Title { get => title.Text; set { title.Text = value; AutomationProperties.SetName(title, value); AutomationProperties.SetName(help, "Instructions for " + value); } }
    // The topic in Help.
    public string Topic { get => help.Topic; set { help.Topic = value; help.Visibility = Visibility.Visible; } }
}

// Opens a topic of Help. The shell answers the click.
public sealed class HelpLink : Button
{
    public string Topic { get; set; } = "";
    public HelpLink() { Content = "Instructions"; SetResourceReference(StyleProperty, "Link"); }
}

// A part of a page that folds. Summary: what it is set to, shown while it is folded. Advanced: only in
// the advanced view. Closed: folded until the player opens it.
public sealed class Section : Expander
{
    public static readonly DependencyProperty SummaryProperty = DependencyProperty.Register(nameof(Summary), typeof(string), typeof(Section), new(""));
    public string Summary { get => (string)GetValue(SummaryProperty); set => SetValue(SummaryProperty, value); }
    public bool Advanced { get; set; }
    public bool Closed { get; set; }
}

// A setting that is on or off, with a short line about it.
public sealed class Option : CheckBox
{
    public static readonly DependencyProperty NoteProperty = DependencyProperty.Register(nameof(Note), typeof(string), typeof(Option), new(""));
    public string Note { get => (string)GetValue(NoteProperty); set => SetValue(NoteProperty, value); }
    // Not Click: screen readers and voice control change a box without one.
    public event Action<bool>? Ticked;
    protected override void OnChecked(RoutedEventArgs e) { base.OnChecked(e); Ticked?.Invoke(true); }
    protected override void OnUnchecked(RoutedEventArgs e) { base.OnUnchecked(e); Ticked?.Invoke(false); }
}

// A labelled slider with its value.
public sealed class SliderField : StackPanel
{
    private readonly TextBlock label = new() { VerticalAlignment = VerticalAlignment.Bottom, FontSize = 14 }, number = new() { VerticalAlignment = VerticalAlignment.Bottom, Margin = new Thickness(12, 0, 0, 0) };
    private string suffix = "";
    private bool signed;
    public Slider Slider { get; } = new();
    public event Action<double>? Moved;

    public SliderField()
    {
        number.SetResourceReference(StyleProperty, "Value");
        var head = new DockPanel { LastChildFill = false, Margin = new Thickness(0, 0, 0, 2) };
        DockPanel.SetDock(number, Dock.Right);
        head.Children.Add(number);
        head.Children.Add(label);
        Children.Add(head);
        Children.Add(Slider);
        Slider.ValueChanged += (_, e) => { Write(); Moved?.Invoke(e.NewValue); };
    }

    public string Label { get => label.Text; set { label.Text = value; AutomationProperties.SetName(Slider, value); } }
    public double Minimum { get => Slider.Minimum; set => Slider.Minimum = value; }
    public double Maximum { get => Slider.Maximum; set => Slider.Maximum = value; }
    public double Step { get => Slider.TickFrequency; set => Slider.TickFrequency = Slider.SmallChange = Slider.LargeChange = value; }
    public string Suffix { get => suffix; set { suffix = value; Write(); } }
    // Offsets show their sign.
    public bool Signed { get => signed; set { signed = value; Write(); } }
    // Words for some values, such as "GRID's own" at the end of the scale.
    public Func<double, string?>? Words { get; set; }

    public void Show(double value) { if (Slider.Value != value) Slider.Value = value; Write(); }
    private void Write() => number.Text = Words?.Invoke(Slider.Value) ?? (Signed && Slider.Value > 0 ? "+" : "") + Slider.Value.ToString("0.#", System.Globalization.CultureInfo.CurrentCulture) + Suffix;
}

// The line behind a slider's thumb, filled from zero or from the start.
public sealed class SliderTrack : Drawn
{
    public static readonly DependencyProperty ValueProperty = Property<SliderTrack, double>(nameof(Value), 0), MinimumProperty = Property<SliderTrack, double>(nameof(Minimum), 0), MaximumProperty = Property<SliderTrack, double>(nameof(Maximum), 1);
    public double Value { get => (double)GetValue(ValueProperty); set => SetValue(ValueProperty, value); }
    public double Minimum { get => (double)GetValue(MinimumProperty); set => SetValue(MinimumProperty, value); }
    public double Maximum { get => (double)GetValue(MaximumProperty); set => SetValue(MaximumProperty, value); }
    private const double Thumb = 12;
    protected override void OnRender(DrawingContext dc)
    {
        double Place(double value) => Thumb / 2 + Math.Max(0, ActualWidth - Thumb) * (value - Minimum) / Math.Max(1e-9, Maximum - Minimum);
        double top = Math.Round(ActualHeight / 2) - 2, now = Place(Value), from = Minimum < 0 ? Place(0) : 0;
        dc.DrawRoundedRectangle(Colour("Line"), null, new(0, top, ActualWidth, 4), 2, 2);
        dc.DrawRoundedRectangle(Colour("Accent"), null, new(Math.Min(from, now), top, Math.Abs(now - from), 4), 2, 2);
        if (Minimum < 0) dc.DrawRectangle(Colour("Edge"), null, new(from - 1, top - 5, 2, 14));
    }
}

// Joined boxes in one row, each as wide as its words need and an equal share of the rest. Where that
// is too wide: in more rows of even numbers, each with the shape of a whole one.
internal sealed class Strip : Panel
{
    private const double RowGap = 4;
    private double[] needed = [];
    private double high;
    private int rows = 1;

    private IEnumerable<(int From, int To)> Rows()
    {
        for (int row = 0, from = 0; row < rows; row++)
        {
            var to = from + needed.Length / rows + (row < needed.Length % rows ? 1 : 0);
            yield return (from, to);
            from = to;
        }
    }
    private double Needed((int From, int To) row) => needed[row.From..row.To].Sum();

    protected override Size MeasureOverride(Size available)
    {
        var boxes = InternalChildren.Cast<UIElement>().ToArray();
        void Ask() { foreach (var box in boxes) box.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity)); }
        Ask();
        needed = [.. boxes.Select(b => b.DesiredSize.Width)];
        high = boxes.Length == 0 ? 0 : boxes.Max(b => b.DesiredSize.Height);
        var width = double.IsInfinity(available.Width) ? needed.Sum() : available.Width;
        rows = 1;
        while (rows < needed.Length && Rows().Any(row => Needed(row) > width)) rows++;
        foreach (var (from, to) in Rows())
            for (var i = from; i < to; i++) Segments.SetShape(boxes[i], new CornerRadius(i == from ? 9 : 0, i == to - 1 ? 9 : 0, 0, i == from ? 9 : 0));
        Ask();
        return new Size(width, rows * high + (rows - 1) * RowGap);
    }
    protected override Size ArrangeOverride(Size final)
    {
        double top = 0;
        foreach (var row in Rows())
        {
            double left = 0, spare = Math.Max(0, final.Width - Needed(row)) / Math.Max(1, row.To - row.From);
            for (var i = row.From; i < row.To; i++)
            {
                InternalChildren[i].Arrange(new Rect(left, top, needed[i] + spare, high));
                left += needed[i] + spare;
            }
            top += high + RowGap;
        }
        return final;
    }
}

// One choice from a few, as joined boxes.
public sealed class Segments : ContentControl
{
    // The corners of each box: round at both ends of a row, square at its lower right.
    public static readonly DependencyProperty ShapeProperty = DependencyProperty.RegisterAttached("Shape", typeof(CornerRadius), typeof(Segments), new(default(CornerRadius)));
    public static CornerRadius GetShape(DependencyObject of) => (CornerRadius)of.GetValue(ShapeProperty);
    public static void SetShape(DependencyObject of, CornerRadius value) => of.SetValue(ShapeProperty, value);

    private bool showing;
    public event Action<string>? Chosen;
    public Segments() { Focusable = false; }

    internal void Fill(IReadOnlyList<Choice> items)
    {
        var panel = new Strip();
        ChoiceKeys.Attach(panel);
        foreach (var item in items)
        {
            var button = new RadioButton { Name = Name + (item.Id.Length > 0 ? item.Id.Replace("-", "minus") : "Own"), Content = item.Label, Tag = item.Id };
            button.SetResourceReference(StyleProperty, "Segment");
            button.Checked += (_, _) => { if (!showing) Chosen?.Invoke(item.Id); };
            panel.Children.Add(button);
        }
        Content = panel;
    }
    internal void Show(string id)
    {
        showing = true;
        try { foreach (RadioButton item in ((Panel)Content).Children) item.IsChecked = (string)item.Tag == id; }
        finally { showing = false; }
    }
    protected override AutomationPeer OnCreateAutomationPeer() => new Peer(this);
    private sealed class Peer(Segments owner) : FrameworkElementAutomationPeer(owner)
    {
        protected override AutomationControlType GetAutomationControlTypeCore() => AutomationControlType.Group;
        protected override string GetClassNameCore() => nameof(Segments);
    }
}

// The keys in a row of choices: Tab stops once, on the chosen one, and the arrows choose. WPF by
// itself would stop on the first one, and the arrows would only move the focus.
internal static class ChoiceKeys
{
    public static void Attach(Panel panel)
    {
        KeyboardNavigation.SetDirectionalNavigation(panel, KeyboardNavigationMode.Cycle);
        KeyboardNavigation.SetTabNavigation(panel, KeyboardNavigationMode.Once);
        panel.GotKeyboardFocus += (_, e) =>
        {
            if (InputManager.Current.MostRecentInputDevice is not KeyboardDevice || e.NewFocus is not RadioButton item) return;
            if (e.OldFocus is RadioButton from && panel.Children.Contains(from)) item.IsChecked = true;
            else if (panel.Children.OfType<RadioButton>().FirstOrDefault(choice => choice.IsChecked == true) is { } chosen && chosen != item) chosen.Focus();
        };
    }
}

// Text the player types. Hint shows while it is empty.
public sealed class Input : TextBox
{
    public string Hint { get; set; } = "";
}
