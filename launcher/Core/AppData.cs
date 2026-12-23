namespace GRID1VR;

// Where GRID 1 VR keeps its own data: %LOCALAPPDATA%\GRID1VR (settings, logs, session journals,
// downloaded updates, profiles). GRID1VR_DATA_DIR: another folder, for tests (the player's data
// is then never read or changed).
internal static class AppData
{
    private static string? Other => Environment.GetEnvironmentVariable("GRID1VR_DATA_DIR") is { Length: > 0 } other ? Path.GetFullPath(other) : null;
    public static bool Testing => Other is not null;
    public static string Root => Other ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "GRID1VR");
}
