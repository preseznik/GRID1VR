using System.Globalization;
using System.Windows;
using System.Windows.Controls;

namespace GRID1VR.Wpf;

// A career as a line of the list.
internal sealed record CareerRow(Career Career)
{
    public string Name => Career.Name;
    public Visibility Lamp => Ui.Shown(Career.InUse);
    public string Line => Career switch
    {
        { Problem: { } problem } => "Cannot be read: " + problem,
        { Save: null, InUse: true } => "Starts with your next drive",
        { Save: null } => "Not started yet",
        { Save: var save } => string.Join("  ·  ", new[] { save.Driver == Name ? "" : save.Driver, save.Progress, "saved " + save.Saved.ToString("d MMM yyyy HH:mm", CultureInfo.CurrentCulture) }.Where(part => part.Length > 0)),
    };
    // What a screen reader says.
    public override string ToString() => $"{Name}{(Career.InUse ? ", in GRID" : "")}, {Line}";
}

// Several careers side by side (Core's Careers). Everything here is done at once, not at the next launch.
internal sealed partial class CareerPage : SettingsPage
{
    private bool working;

    public CareerPage(Shell shell)
    {
        InitializeComponent();
        Attach(shell);
        Ui.Set(CareerFiles, $"GRID has one career at a time, in {Careers.Live}. The others wait with GRID 1 VR's own files. Before GRID's save changes here, it is copied to the backups; the newest {Careers.BackupsKept} stay.");
        Ui.Tip(UndoCareer, "GRID gets the save it had before the last change here. What you drove since is kept in its own career.");
    }

    public override void Opened() => Read(null);

    // choose: the id of the career to select, null for the one selected now.
    private void Read(string? choose)
    {
        List<Career> careers = [];
        Shell.Try(() => careers = Careers.List());
        choose ??= Chosen?.Id;
        var rows = careers.Select(career => new CareerRow(career)).ToList();
        CareerList.ItemsSource = rows;
        CareerList.SelectedItem = rows.FirstOrDefault(row => row.Career.Id == choose) ?? rows.FirstOrDefault();
        Shell.Refresh();
    }
    private IReadOnlyList<CareerRow> Rows => CareerList.ItemsSource as IReadOnlyList<CareerRow> ?? [];
    private Career? Chosen => (CareerList.SelectedItem as CareerRow)?.Career;

    protected override void Draw(LauncherNow now)
    {
        var closed = now.Idle && !now.Game.Running;
        var free = closed && !working;
        CareersSection.Summary = Rows.FirstOrDefault(row => row.Career.InUse)?.Name ?? "";
        Ui.Set(CareerText, !closed ? "GRID keeps its save open while it runs. Close it to change careers."
            : Rows.Count == 0 ? "GRID has no career yet. It starts one with your first drive."
            : "The one with the green lamp is the career GRID goes on with. Choose another one to change over; no progress is lost.");
        CareerList.Visibility = Ui.Shown(Rows.Count > 0);
        UseCareer.IsEnabled = free && Chosen is { InUse: false, Problem: null };
        NewCareer.IsEnabled = !working;
        CopyCareer.IsEnabled = !working && Chosen is { Save: not null, InUse: var used } && (closed || !used);
        RenameCareer.IsEnabled = !working && Chosen is { Id: var id } && (closed || id.Length > 0);
        DeleteCareer.IsEnabled = !working && Chosen is { InUse: false };
        CopyCareer.Visibility = RenameCareer.Visibility = DeleteCareer.Visibility = Ui.Shown(Rows.Count > 0);
        var before = Careers.Before();
        UndoCareer.Visibility = Ui.Shown(before is not null);
        UndoCareer.Content = $"Undo: back to {before}";
        UndoCareer.IsEnabled = free;
        OpenCareers.IsEnabled = Directory.Exists(Careers.Root);
        OpenBackups.IsEnabled = Directory.Exists(Careers.Backups);
    }

    // Copying a save can take a moment on a slow disk. what: returns the line for the player, or null.
    private async void Do(Func<string?> what, string? choose = null)
    {
        if (working) return;
        working = true;
        Shell.Refresh();
        try { if (await Task.Run(what) is { } said) Shell.Say(said); }
        catch (Exception error) when (LauncherWork.Expected(error)) { Shell.Say(error.Message); }
        finally { working = false; Read(choose); }
    }

    // Asks for a name; null when the player cancels. except: the id of the career that has the name now.
    private string? AskName(string title, string heading, string text, string name, string answer, string? except = null)
    {
        var ask = new NameView(title, heading, text, name, answer, typed => !Careers.ValidName(typed) ? "" : Rows.Any(row => row.Career.Id != except && row.Career.Name.Equals(typed, StringComparison.CurrentCultureIgnoreCase)) ? "That name is taken." : null);
        Shell.Present(ask);
        return ask.Answer;
    }

    private void CareerChosen(object sender, SelectionChangedEventArgs e) { if (!Showing) Shell.Refresh(); }
    private void UseClick(object sender, RoutedEventArgs e) { if (Chosen is { } career) Do(() => Careers.Use(career), career.Id); }
    private void NewClick(object sender, RoutedEventArgs e)
    {
        if (AskName("New career", "Start a new career", "GRID asks for the driver and the team when you first drive it. The career you have now stays.", "", "Add") is not { } name) return;
        var id = "";
        Do(() => { id = Careers.New(name); Dispatcher.Invoke(() => Read(id)); return $"\"{name}\" is in the list. Choose Use this career to start it."; });
    }
    private void CopyClick(object sender, RoutedEventArgs e)
    {
        if (Chosen is not { } career || AskName("Copy", $"Copy \"{career.Name}\"", "The copy keeps what was reached so far. The two go their own ways from here.", "", "Copy") is not { } name) return;
        Do(() => { Careers.Copy(career, name); return $"\"{name}\" is a copy of \"{career.Name}\"."; }, career.Id);
    }
    private void RenameClick(object sender, RoutedEventArgs e)
    {
        if (Chosen is not { } career || AskName("Rename", $"Rename \"{career.Name}\"", "The name is the launcher's. The driver's name in GRID stays.", career.Name, "Rename", career.Id) is not { } name || name == career.Name) return;
        Do(() => { Careers.Rename(career, name); return null; });
    }
    private void DeleteClick(object sender, RoutedEventArgs e)
    {
        if (Chosen is not { InUse: false } career || !Shell.Ask("Delete", $"Delete \"{career.Name}\"?", $"{new CareerRow(career).Line}. It goes to the Recycle Bin, and GRID's own save stays as it is.", "Delete")) return;
        Do(() => { Careers.Delete(career); return $"\"{career.Name}\" is in the Recycle Bin."; });
    }
    private void UndoClick(object sender, RoutedEventArgs e) => Do(Careers.Undo);
    private void OpenCareersClick(object sender, RoutedEventArgs e) => Shell.Try(() => LauncherState.OpenFolder(Careers.Root));
    private void OpenBackupsClick(object sender, RoutedEventArgs e) => Shell.Try(() => LauncherState.OpenFolder(Careers.Backups));
}
