using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Windows;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using Microsoft.Win32;

namespace GRID1VR.Wpf;

// The launcher as a program: one window at a time, and errors kept for a bug report.
internal static class LauncherApp
{
    public static string ErrorFile => Path.Combine(AppData.Root, "launcher-error.txt");

    public static int Run(string[] args)
    {
        // Opened a second time: the window that is open comes to the front.
        var place = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(AppData.Root.ToUpperInvariant())))[..8];
        using var front = new EventWaitHandle(false, EventResetMode.AutoReset, "GRID1VR.Launcher.Front." + place, out var first);
        if (!first) { AllowSetForegroundWindow(-1); front.Set(); return 0; }
        // An error on another thread ends the launcher whatever is done about it. At least it says why.
        AppDomain.CurrentDomain.UnhandledException += (_, e) => { if (e.ExceptionObject is Exception error) Tell("The launcher has to close", error); };
        try
        {
            var settings = LauncherSettings.Load();
            Theme.Chosen = settings.Theme;
            var (plain, ended) = Opening();
            if (plain) RenderOptions.ProcessRenderMode = RenderMode.SoftwareOnly;
            if (ended) settings.LauncherPage = "";
            var app = new Application { ShutdownMode = ShutdownMode.OnMainWindowClose };
            // The page it opens on reads things in the background, and goes on here with what it found. WPF sees to that
            // only once the window runs: until then it would go on on another thread, and end the launcher.
            SynchronizationContext.SetSynchronizationContext(new DispatcherSynchronizationContext(app.Dispatcher));
            Theme.Apply(app.Resources);
            var window = new ShellWindow(new Shell(settings));
            app.SessionEnding += (_, _) => window.Leave();
            app.DispatcherUnhandledException += (_, e) => { e.Handled = true; Keep(e.Exception); window.Shell.Failed(e.Exception); };
            window.ContentRendered += Start;
            var waiting = ThreadPool.RegisterWaitForSingleObject(front, (_, _) => app.Dispatcher.BeginInvoke(window.Front), null, Timeout.Infinite, false);
            try
            {
                var code = app.Run(window);
                Closed(plain);
                return code;
            }
            finally { waiting.Unregister(null); }

            async void Start(object? sender, EventArgs e) { window.ContentRendered -= Start; Opened(plain); await window.Shell.Start(); }
        }
        catch (Exception error) when (!Debugger.IsAttached) { Tell("The launcher could not open", error); return 1; }
    }

    // A driver, the graphics card's or a wheel's, can end the launcher with no error to catch. Only this file tells: it
    // says how far the launcher got, and goes when it is closed. After such an end it opens on its first page, so that
    // the page it ended on cannot keep the player out. If its window had not come up yet, that is drawn without the
    // graphics card, until the next version.
    internal static string OpeningFile => Path.Combine(AppData.Root, "launcher-opening.txt");
    private static string Opens => "The window opens: " + Updates.CurrentVersion; // 0.1.0 and 0.1.1 wrote no number
    private static string Plain => "Drawn without the graphics card: " + Updates.CurrentVersion;
    // Before the window is made. Ended: the last one was not closed.
    private static (bool Plain, bool Ended) Opening()
    {
        var text = "";
        try { if (File.Exists(OpeningFile)) text = File.ReadAllText(OpeningFile); }
        catch (Exception problem) when (problem is IOException or UnauthorizedAccessException) { }
        Write(OpeningFile, Opens);
        return (text == Opens || text.EndsWith(Plain, StringComparison.Ordinal), text.StartsWith("The ", StringComparison.Ordinal));
    }
    // It is on the screen.
    private static void Opened(bool plain) => Write(OpeningFile, "The launcher is open. " + (plain ? Plain : ""));
    private static void Closed(bool plain)
    {
        if (plain) { Write(OpeningFile, Plain); return; }
        try { File.Delete(OpeningFile); }
        catch (Exception problem) when (problem is IOException or UnauthorizedAccessException) { }
    }

    private static void Tell(string what, Exception error)
    {
        Keep(error);
        MessageBox.Show($"{what}: {error.Message}\n\nThe details are in {ErrorFile}.", LauncherState.Title, MessageBoxButton.OK, MessageBoxImage.Error);
    }
    private static void Keep(Exception error) =>
        Write(ErrorFile, $"GRID 1 VR {Updates.CurrentVersion} {Updates.Commit}, {DateTime.Now:yyyy-MM-dd HH:mm:ss}, {Environment.OSVersion}\r\n\r\n{error}\r\n");
    private static void Write(string file, string text)
    {
        try { Directory.CreateDirectory(AppData.Root); File.WriteAllText(file, text); }
        catch (Exception problem) when (problem is IOException or UnauthorizedAccessException) { }
    }

    [DllImport("user32.dll")] private static extern bool AllowSetForegroundWindow(int process);
}

// The window around the shell: its size, title bar, Windows' colours and closing.
internal sealed class ShellWindow : Window
{
    private bool restored, leaving;
    public Shell Shell { get; }

    public ShellWindow(Shell shell)
    {
        Shell = shell;
        Title = LauncherState.Title;
        Icon = BitmapFrame.Create(new Uri("pack://application:,,,/GRID1VR;component/assets/GRID1VR.ico"));
        UseLayoutRounding = true;
        SetResourceReference(BackgroundProperty, "Surface");
        Content = shell;
        // The size of the content: the frame around it differs between Windows versions.
        var settings = shell.Settings;
        (shell.Width, shell.Height) = settings is { WindowWidth: > 0, WindowHeight: > 0 } ? (settings.WindowWidth, settings.WindowHeight) : (1180, 820);
        SizeToContent = SizeToContent.WidthAndHeight;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        shell.Updating.Leave = () => Dispatcher.BeginInvoke(Leave); // the update's installer has started
        SourceInitialized += (_, _) => Theme.TitleBar(this);
        Loaded += (_, _) => Restore();
        Activated += async (_, _) => await Shell.ReadRuntime();
        KeyDown += (_, e) => { if (e.Key == Key.F1) { e.Handled = true; Shell.ShowHelp(); } };
        SystemEvents.UserPreferenceChanged += PreferencesChanged;
        Closed += (_, _) => { SystemEvents.UserPreferenceChanged -= PreferencesChanged; Shell.Close(); };
    }

    // From here the window's own size counts, kept within the monitor it opened on.
    private void Restore()
    {
        SizeToContent = SizeToContent.Manual;
        Shell.Width = Shell.Height = double.NaN;
        (MinWidth, MinHeight) = (476, 560);
        var info = new MonitorInfo { Size = Marshal.SizeOf<MonitorInfo>() };
        if (GetMonitorInfoW(MonitorFromWindow(new WindowInteropHelper(this).Handle, 2), ref info))
        {
            var scale = VisualTreeHelper.GetDpi(this);
            Rect work = new(info.WorkLeft / scale.DpiScaleX, info.WorkTop / scale.DpiScaleY, (info.WorkRight - info.WorkLeft) / scale.DpiScaleX, (info.WorkBottom - info.WorkTop) / scale.DpiScaleY);
            (MinWidth, MinHeight) = (Math.Min(MinWidth, work.Width), Math.Min(MinHeight, work.Height));
            if (ActualWidth > work.Width) Width = work.Width;
            if (ActualHeight > work.Height) Height = work.Height;
            Left = Math.Clamp(Left, work.Left, Math.Max(work.Left, work.Right - Math.Min(ActualWidth, work.Width)));
            Top = Math.Clamp(Top, work.Top, Math.Max(work.Top, work.Bottom - Math.Min(ActualHeight, work.Height)));
        }
        if (Shell.Settings.WindowMaximized) WindowState = WindowState.Maximized;
        restored = true;
    }

    public void Front()
    {
        if (WindowState == WindowState.Minimized) WindowState = WindowState.Normal;
        Activate();
    }

    // Closes without waiting: Windows is shutting down, or an update takes over. The guard restores.
    public void Leave() { leaving = true; Close(); }

    protected override void OnClosing(CancelEventArgs e)
    {
        base.OnClosing(e);
        if (e.Cancel) return;
        if (!leaving && !Shell.MayClose(Leave)) { e.Cancel = true; return; }
        if (restored) Shell.KeepWindow(WindowState == WindowState.Normal ? new Size(Shell.ActualWidth, Shell.ActualHeight) : null, WindowState == WindowState.Maximized);
    }

    private void PreferencesChanged(object sender, UserPreferenceChangedEventArgs e)
    {
        if (e.Category is UserPreferenceCategory.Color or UserPreferenceCategory.VisualStyle or UserPreferenceCategory.Accessibility or UserPreferenceCategory.General)
            Dispatcher.BeginInvoke(Shell.ApplyTheme);
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct MonitorInfo { public int Size, Left, Top, Right, Bottom, WorkLeft, WorkTop, WorkRight, WorkBottom, Flags; }
    [DllImport("user32.dll")] private static extern IntPtr MonitorFromWindow(IntPtr window, int flags);
    [DllImport("user32.dll")] private static extern bool GetMonitorInfoW(IntPtr monitor, ref MonitorInfo info);
}
