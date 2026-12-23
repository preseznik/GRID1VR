namespace GRID1VR;

// Session log folders (logs\<yyyyMMdd-HHmmss>-vr|flat): before a session starts, the oldest are
// removed. The newest 5 always stay; older ones stay for 30 days, at most 20 folders in all.
internal static class LogCleanup
{
    public const int KeepNewest = 5, KeepAtMost = 20, KeepDumps = 3;
    public static readonly TimeSpan KeepFor = TimeSpan.FromDays(30);

    // The folders removed (for the session log).
    public static List<string> Prune(string root, DateTime now)
    {
        var removed = new List<string>();
        if (!Directory.Exists(root)) return removed;
        var sessions = new DirectoryInfo(root).GetDirectories()
            // Only the launcher's own session folders, and none holding a link (junction, symbolic link).
            .Where(folder => Cleanup.IsSessionFolder(folder.Name) && !folder.Attributes.HasFlag(FileAttributes.ReparsePoint) &&
                !folder.EnumerateFileSystemInfos("*", new EnumerationOptions { RecurseSubdirectories = true, AttributesToSkip = 0 })
                    .Any(entry => entry.Attributes.HasFlag(FileAttributes.ReparsePoint)))
            .OrderByDescending(folder => folder.Name, StringComparer.Ordinal)
            .ToList();
        for (var i = KeepNewest; i < sessions.Count; ++i)
        {
            var folder = sessions[i];
            if (i < KeepAtMost && now - folder.LastWriteTime < KeepFor) continue;
            try
            {
                folder.Delete(recursive: true);
                removed.Add(folder.Name);
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
        }
        // Crash dumps are large: only the newest KeepDumps stay, in whichever folders are left.
        foreach (var dump in sessions.Where(folder => folder.Exists).SelectMany(folder => folder.GetFiles("*.dmp"))
                     .OrderByDescending(file => file.LastWriteTimeUtc).Skip(KeepDumps))
        {
            try
            {
                dump.Delete();
                removed.Add($"{dump.Directory?.Name}\\{dump.Name}");
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
        }
        return removed;
    }
}
