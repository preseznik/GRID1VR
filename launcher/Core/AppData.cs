using System.Text.Json;

namespace GRID1VR;

// Where GRID 1 VR keeps its own data: %LOCALAPPDATA%\GRID1VR (settings, logs, session journals,
// downloaded updates, profiles). GRID1VR_DATA_DIR: another folder, for tests (the player's data
// is then never read or changed).
internal static class AppData
{
    private static string? Other => Environment.GetEnvironmentVariable("GRID1VR_DATA_DIR") is { Length: > 0 } other ? Path.GetFullPath(other) : null;
    public static bool Testing => Other is not null;
    public static string Root => Other ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "GRID1VR");

    // For files that may come from anywhere: a null where there has to be a value makes them unreadable.
    public static readonly JsonSerializerOptions Strict = new() { RespectNullableAnnotations = true };

    // What one of its files holds; null when there is none. One that makes no sense is kept beside it (.unreadable), so
    // what the player set is not lost when a new one takes its place. One that cannot be opened is an IOException: taken
    // for none, it would be written over next.
    public static T? Read<T>(string file) where T : class
    {
        try { return File.Exists(file) ? JsonSerializer.Deserialize<T>(SessionJournal.Patiently(() => File.ReadAllText(file)), Strict) : null; }
        catch (JsonException)
        {
            try { File.Copy(file, file + ".unreadable", true); }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
            return null;
        }
        catch (UnauthorizedAccessException error) { throw new IOException(error.Message, error); }
    }
}
