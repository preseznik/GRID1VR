using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Interop;

namespace GRID1VR.Wpf;

// What a dialog shows. Its window is made only when it opens, so tests can draw and answer it.
internal abstract class DialogView : UserControl
{
    private readonly WrapPanel buttons = new() { HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 24, 0, 0) };
    protected StackPanel Body { get; } = new();
    public string Title { get; }
    // The button that has the focus at first.
    protected Button? First { get; set; }
    public event Action? Finished;

    protected DialogView(string title)
    {
        Title = title;
        Focusable = false;
        (MinWidth, MaxWidth, FontSize) = (380, 580, 14);
        SetResourceReference(BackgroundProperty, "Surface");
        SetResourceReference(ForegroundProperty, "Ink");
        SetResourceReference(FontFamilyProperty, "Body");
        Content = new StackPanel { Margin = new Thickness(26, 22, 26, 22), Children = { Body, buttons } };
    }

    protected TextBlock Text(string text, string style, double below = 0)
    {
        var block = new TextBlock { Text = text, Margin = new Thickness(0, 0, 0, below) };
        block.SetResourceReference(StyleProperty, style);
        Body.Children.Add(block);
        return block;
    }
    protected Button Button(string label, string name, Action press, bool cancels = false)
    {
        var button = new Button { Content = label, Name = name, IsCancel = cancels, MinWidth = 96, Margin = new Thickness(10, 0, 0, 0) };
        button.Click += (_, _) => press();
        buttons.Children.Add(button);
        return button;
    }
    protected void Finish() => Finished?.Invoke();

    // Its window, 0 while there is none.
    protected nint Handle { get; private set; }
    // The window is there; it came to the front or is no longer there; it is gone.
    internal virtual void Opened() { }
    internal virtual void Front(bool now) { }
    internal virtual void Closed() { }

    public void Show(DependencyObject over)
    {
        var owner = Window.GetWindow(over);
        var window = new Window
        {
            Title = Title, Content = this, Owner = owner, SizeToContent = SizeToContent.WidthAndHeight, ResizeMode = ResizeMode.NoResize, ShowInTaskbar = false, UseLayoutRounding = true,
            WindowStartupLocation = owner is null ? WindowStartupLocation.CenterScreen : WindowStartupLocation.CenterOwner, MaxHeight = SystemParameters.WorkArea.Height,
        };
        window.SetResourceReference(BackgroundProperty, "Surface");
        var opened = false;
        window.SourceInitialized += (_, _) => { Theme.TitleBar(window); Handle = new WindowInteropHelper(window).Handle; };
        window.ContentRendered += (_, _) =>
        {
            First?.Focus();
            if (opened) return;
            opened = true;
            Opened();
            Front(window.IsActive);
        };
        window.Activated += (_, _) => { if (opened) Front(true); };
        window.Deactivated += (_, _) => { if (opened) Front(false); };
        window.Closed += (_, _) => Closed();
        Finished += window.Close;
        window.ShowDialog();
    }
}

// A question with named answers. Answer stays -1 when the player cancels. Without answers it only informs.
internal sealed class QuestionView : DialogView
{
    public int Answer { get; private set; } = -1;
    public QuestionView(string title, string heading, string text, string[] answers) : base(title)
    {
        AutomationProperties.SetHeadingLevel(Text(heading, "Heading", 10), AutomationHeadingLevel.Level1);
        if (text.Length > 0) Text(text, "Text");
        for (var i = 0; i < answers.Length; i++)
        {
            var answer = i;
            Button(answers[i], "Answer" + i, () => { Answer = answer; Finish(); });
        }
        First = Button(answers.Length == 0 ? "OK" : "Cancel", "CancelDialog", Finish, cancels: true); // Enter alone never does it
    }
}

// Asks for a name. problem: null for a name that will do, otherwise what is wrong with it. Answer stays
// null when the player cancels.
internal sealed class NameView : DialogView
{
    public string? Answer { get; private set; }
    public NameView(string title, string heading, string text, string name, string answer, Func<string, string?> problem) : base(title)
    {
        AutomationProperties.SetHeadingLevel(Text(heading, "Heading", 10), AutomationHeadingLevel.Level1);
        Text(text, "Text", 16);
        var box = new Input { Name = "NewName", Text = name, MaxLength = Careers.MaxName, Hint = "Name" };
        AutomationProperties.SetName(box, "Name");
        Body.Children.Add(box);
        var why = Text("", "Hint");
        (why.Margin, why.MinHeight) = (new Thickness(0, 8, 0, 0), 18);
        AutomationProperties.SetLiveSetting(why, AutomationLiveSetting.Polite);
        var use = Button(answer, "UseName", () => { Answer = box.Text.Trim(); Finish(); });
        use.IsDefault = true;
        Button("Cancel", "CancelDialog", Finish, cancels: true);
        box.TextChanged += (_, _) => Check();
        Loaded += (_, _) => { box.Focus(); box.SelectAll(); };
        Check();

        void Check()
        {
            var wrong = problem(box.Text.Trim());
            Ui.Set(why, wrong ?? "");
            use.IsEnabled = wrong is null;
        }
    }
}

// What Clean up found. Only what is ticked goes to the Recycle Bin.
internal sealed class CleanupView : DialogView
{
    private readonly List<(CleanupItem Item, Option Box)> rows = [];
    public bool Confirmed { get; private set; }
    public IReadOnlyList<CleanupItem> Chosen => [.. rows.Where(row => row.Box.IsChecked == true).Select(row => row.Item)];

    public CleanupView(CleanupPlan plan) : base("Clean up")
    {
        MinWidth = 520;
        AutomationProperties.SetHeadingLevel(Text(plan.Items.Count == 0 ? "Nothing to clean up" : "Left behind by GRID 1 VR", "Heading", 10), AutomationHeadingLevel.Level1);
        Text(plan.Items.Count == 0 ? "Old logs, downloaded installers and leftovers of a session are listed here when there are any."
            : "What you tick goes to the Recycle Bin. Saves, careers, settings, seats and profiles are never listed.", "Text", 16);
        var list = new StackPanel { Margin = new Thickness(2, 0, 12, 0) };
        if (plan.Items.Count > 0) Body.Children.Add(new ScrollViewer { Content = list, MaxHeight = 330, VerticalScrollBarVisibility = ScrollBarVisibility.Auto, Focusable = false });
        foreach (var note in plan.Notes) Text(note, "Hint").Margin = new Thickness(0, 10, 0, 0);
        if (plan.Items.Count == 0) { First = Button("OK", "CancelDialog", Finish, cancels: true); return; }

        var total = Text("", "Value");
        total.Margin = new Thickness(0, 14, 0, 0);
        var move = Button("Move to the Recycle Bin", "MoveToBin", () => { Confirmed = true; Finish(); });
        First = Button("Cancel", "CancelDialog", Finish, cancels: true);
        foreach (var item in plan.Items)
        {
            var box = new Option { Content = item.What, Note = $"{item.Size}   {item.Path}", IsChecked = item.Ticked };
            box.Ticked += _ => Count();
            rows.Add((item, box));
            list.Children.Add(box);
        }
        Count();

        void Count()
        {
            Ui.Set(total, LauncherState.CleanupTotal(Chosen));
            move.IsEnabled = Chosen.Count > 0;
        }
    }
}
