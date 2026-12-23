using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Documents;

namespace GRID1VR.Wpf;

// The instructions, what is new, and what this is.
internal sealed partial class HelpPage : UserControl, IPage
{
    private readonly Shell shell;
    private string shown = "";

    public HelpPage(Shell owner)
    {
        shell = owner;
        InitializeComponent();
        Topics.ItemsSource = TopicBox.ItemsSource = HelpTopics.All;
        Topics.SelectedIndex = 0;
    }

    public void Show(LauncherNow now)
    {
        Back.Content = "Back to " + shell.HelpFrom;
        Read(); // the keys in the text are the player's own
    }
    public void Opened() { }
    public void Select(string topic) => Topics.SelectedItem = HelpTopics.All.FirstOrDefault(t => t.Id == topic) ?? HelpTopics.All[0];

    private void Read()
    {
        if (Topics.SelectedItem is not HelpTopic topic) return;
        var text = topic.Text(shell.Settings);
        if (shown == topic.Id + text) return;
        shown = topic.Id + text;
        Ui.Set(TopicTitle, topic.Title);
        AutomationProperties.SetName(Reading, topic.Title);
        Reading.Document = Document(text);
        Links.Visibility = Ui.Shown(topic.Id is "About" or "Trouble");
    }

    // A few signs of Markdown: "## " a heading, "- " a point, "**" and "`" strong; an indented line goes on.
    internal static FlowDocument Document(string text)
    {
        var document = new FlowDocument { PagePadding = new Thickness(0), LineHeight = 21, TextAlignment = TextAlignment.Left };
        List? points = null;
        var lines = Regex.Replace(text.Replace("\r\n", "\n"), @"\n[ \t]+(?=\S)", " ").Split('\n');
        foreach (var line in lines)
        {
            if (line.StartsWith("- ", StringComparison.Ordinal))
            {
                if (points is null) document.Blocks.Add(points = new List { MarkerStyle = TextMarkerStyle.Disc, Margin = new Thickness(0, 0, 0, 12), Padding = new Thickness(20, 0, 0, 0) });
                points.ListItems.Add(new ListItem(Words(line[2..], new Paragraph { Margin = new Thickness(0, 0, 0, 5) })));
                continue;
            }
            points = null;
            if (line.Length == 0) continue;
            var heading = line.TrimStart('#');
            if (heading.Length == line.Length) { document.Blocks.Add(Words(line, new Paragraph { Margin = new Thickness(0, 0, 0, 12) })); continue; }
            var title = Words(heading.Trim(), new Paragraph { Margin = new Thickness(0, 10, 0, 6), FontSize = 16, FontWeight = FontWeights.SemiBold });
            title.SetResourceReference(TextElement.FontFamilyProperty, "Head");
            document.Blocks.Add(title);
        }
        return document;
    }
    private static Paragraph Words(string line, Paragraph into)
    {
        var parts = Regex.Split(line, @"\*\*|`");
        for (var i = 0; i < parts.Length; i++) if (parts[i].Length > 0) into.Inlines.Add(new Run(parts[i]) { FontWeight = i % 2 == 1 ? FontWeights.SemiBold : into.FontWeight });
        return into;
    }

    // Narrow: the topics are a list to open, above the text.
    private void Resized(object sender, SizeChangedEventArgs e)
    {
        var narrow = e.NewSize.Width < 540;
        TopicColumn.Width = new GridLength(narrow ? 0 : 184);
        Topics.Visibility = Ui.Shown(!narrow);
        TopicBox.Visibility = Ui.Shown(narrow);
        Grid.SetRow(Pane, narrow ? 1 : 0);
        Pane.Margin = narrow ? new Thickness(0, 20, 0, 0) : new Thickness(26, 0, 0, 0);
    }

    private void TopicChosen(object sender, SelectionChangedEventArgs e) { if (IsInitialized) Read(); }
    private void BackClick(object sender, RoutedEventArgs e) => shell.CloseHelp();
    private void ProjectClick(object sender, RoutedEventArgs e) => shell.Browse(LauncherState.ProjectPage);
    private void LogsClick(object sender, RoutedEventArgs e) => shell.OpenLogs();
}
