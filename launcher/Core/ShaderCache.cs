namespace GRID1VR;

// NVIDIA's driver maps a game's whole DirectX shader cache file into the game. The file grows in steps: 1 MB,
// 16 MB, 256 MB, 1 GB. GRID is a 32-bit game with 2 GB for everything, so with a file of 256 MB or more a
// race in VR no longer fits and GRID closes while loading. Such a file often holds next to nothing: it keeps
// its size when the driver empties it. The driver builds the cache again, so a GRID cache file above 16 MB is
// removed before launch. Only files whose header names grid.exe are touched; other programs' caches are left
// alone. src/driver_cache.cpp keeps the file from growing so far while GRID runs.
internal static class ShaderCache
{
    public const long LimitBytes = 32L * 1024 * 1024;
    private static readonly byte[] Magic = "nvph"u8.ToArray();
    private static readonly byte[] GameName = "grid.exe\0"u8.ToArray();
    private const int NameOffset = 13;

    public static string[] Folders()
    {
        if (AppData.Testing) return [Path.Combine(AppData.Root, "DXCache")]; // never the player's caches
        var local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        return [Path.Combine(local, "NVIDIA", "DXCache"), Path.Combine(Path.GetDirectoryName(local) ?? local, "LocalLow", "NVIDIA", "DXCache")];
    }

    // The GRID 1 cache files at or above the limit. Unreadable files are skipped.
    public static List<string> Oversized(IEnumerable<string> folders, long limit = LimitBytes)
    {
        var result = new List<string>();
        foreach (var folder in folders)
        {
            if (!Directory.Exists(folder)) continue;
            foreach (var file in Directory.EnumerateFiles(folder, "*.nvph"))
            {
                try { if (new FileInfo(file).Length >= limit && IsGrid(file)) result.Add(file); }
                catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
            }
        }
        return result;
    }

    // "nvph", then the owning program's file name (lower case), NUL-terminated, at byte 13.
    public static bool IsGrid(string file)
    {
        var header = new byte[64];
        int count;
        using (var stream = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            count = stream.ReadAtLeast(header, header.Length, throwOnEndOfStream: false);
        return StartsAt(header, count, Magic, 0) && StartsAt(header, count, GameName, NameOffset, ignoreCase: true);
    }

    private static bool StartsAt(byte[] data, int count, byte[] value, int index, bool ignoreCase = false)
    {
        if (index + value.Length > count) return false;
        for (var i = 0; i < value.Length; ++i)
        {
            var b = data[index + i];
            if (ignoreCase && b is >= (byte)'A' and <= (byte)'Z') b = (byte)(b + 32);
            if (b != value[i]) return false;
        }
        return true;
    }

    // Removes the oversized GRID 1 cache files and returns how many. A file that cannot be removed
    // stops the launch with its location, since the game would close while loading anyway.
    public static int Clear(IEnumerable<string> folders, long limit = LimitBytes)
    {
        var files = Oversized(folders, limit);
        foreach (var file in files)
        {
            try { File.Delete(file); }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException)
            {
                throw new IOException($"NVIDIA's shader cache for GRID has grown too large, which can close the game while it loads, and GRID1VR could not remove it. Close GRID and delete {file}, or clear the shader cache with the NVIDIA app.", error);
            }
        }
        return files.Count;
    }
}
