using System.Diagnostics;
using System.Globalization;
using System.Net.Http;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace GRID1VR;

// Updates from the GitHub releases of preseznik/GRID1VR (after GRID2VR's Updates.cs): the newest
// release newer than this one (Stable, or with Experimental also pre-releases) whose
// GRID1VR-<version>-Setup.exe asset carries a SHA-256 digest; downloaded, verified and started.
internal sealed record ReleaseVersion(int Major, int Minor, int Patch, string Pre) : IComparable<ReleaseVersion>
{
    public static ReleaseVersion? Parse(string text)
    {
        var m = Regex.Match(text, @"\Av?(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?(?:\+[0-9A-Za-z.-]+)?\z");
        if (!m.Success || !int.TryParse(m.Groups[1].Value, out var a) || !int.TryParse(m.Groups[2].Value, out var b) || !int.TryParse(m.Groups[3].Value, out var c)) return null;
        return new(a, b, c, m.Groups[4].Value);
    }

    public int CompareTo(ReleaseVersion? other)
    {
        if (other is null) return 1;
        foreach (var value in new[] { Major.CompareTo(other.Major), Minor.CompareTo(other.Minor), Patch.CompareTo(other.Patch) })
            if (value != 0) return value;
        if (Pre == other.Pre) return 0;
        if (Pre.Length == 0 || other.Pre.Length == 0) return Pre.Length == 0 ? 1 : -1;
        // Part by part: beta.10 comes after beta.9, numbers before words, and the shorter one first.
        var (mine, theirs) = (Pre.Split('.'), other.Pre.Split('.'));
        static int? Number(string part) => int.TryParse(part, NumberStyles.None, CultureInfo.InvariantCulture, out var number) ? number : null;
        foreach (var (one, two) in mine.Zip(theirs))
        {
            var order = (Number(one), Number(two)) switch { ({ } a, { } b) => a.CompareTo(b), ({ }, null) => -1, (null, { }) => 1, _ => string.CompareOrdinal(one, two) };
            if (order != 0) return order;
        }
        return mine.Length.CompareTo(theirs.Length);
    }
}

internal sealed record ReleaseInstaller(string Name, Uri Url, long Size, string Sha256);
internal sealed record AppRelease(string Tag, ReleaseVersion Version, Uri Page, ReleaseInstaller? Installer);

internal sealed class Updates(HttpClient http)
{
    public const string Repository = "https://github.com/preseznik/GRID1VR";
    public const string Feed = "https://api.github.com/repos/preseznik/GRID1VR/releases";
    public const long MaxInstaller = 512L * 1024 * 1024;

    private static string Informational =>
        // The launcher exe's version (this library is built into it): the one the installer and releases carry.
        (Assembly.GetEntryAssembly() ?? typeof(Updates).Assembly).GetCustomAttribute<AssemblyInformationalVersionAttribute>()?.InformationalVersion ?? "0.0.0";
    public static string CurrentVersion => Informational.Split('+')[0];
    // The commit the launcher was built from (the SDK's source revision), or "".
    public static string Commit => Informational.Contains('+') ? Informational.Split('+')[1] is var c && c.Length > 12 ? c[..12] : Informational.Split('+')[1] : "";
    public static string DownloadFolder => Path.Combine(AppData.Root, "updates");

    public static HttpClient CreateClient() => new() { Timeout = TimeSpan.FromMinutes(15) };

    private static HttpRequestMessage Request(Uri url)
    {
        var message = new HttpRequestMessage(HttpMethod.Get, url);
        message.Headers.UserAgent.ParseAdd("GRID1VR/" + CurrentVersion);
        if (url.Host == "api.github.com")
        {
            message.Headers.Accept.ParseAdd("application/vnd.github+json");
            message.Headers.Add("X-GitHub-Api-Version", "2022-11-28");
        }
        return message;
    }

    public static AppRelease? ReadRelease(JsonElement value, bool experimental)
    {
        if (value.GetProperty("draft").GetBoolean()) return null;
        var tag = value.GetProperty("tag_name").GetString() ?? "";
        var version = ReleaseVersion.Parse(tag);
        if (version is null || !experimental && (value.GetProperty("prerelease").GetBoolean() || version.Pre.Length != 0)) return null;
        var page = new Uri(Repository + "/releases/tag/" + Uri.EscapeDataString(tag));
        var expectedName = "GRID1VR-" + tag.TrimStart('v') + "-Setup.exe";
        ReleaseInstaller? installer = null;
        foreach (var asset in value.GetProperty("assets").EnumerateArray())
        {
            if (asset.GetProperty("name").GetString() != expectedName || asset.GetProperty("state").GetString() != "uploaded") continue;
            var size = asset.GetProperty("size").GetInt64();
            var digest = asset.TryGetProperty("digest", out var hash) && hash.ValueKind == JsonValueKind.String ? hash.GetString()! : "";
            var url = asset.GetProperty("browser_download_url").GetString();
            var expected = Repository + "/releases/download/" + Uri.EscapeDataString(tag) + "/" + Uri.EscapeDataString(expectedName);
            if (size is <= 0 or > MaxInstaller || !Regex.IsMatch(digest, @"\Asha256:[a-fA-F0-9]{64}\z") || url != expected) continue;
            installer = new(expectedName, new Uri(expected), size, digest[7..].ToLowerInvariant());
        }
        return new(tag, version, page, installer);
    }

    // The newest release newer than this launcher, or null.
    public async Task<AppRelease?> Check(bool experimental, CancellationToken cancellation)
    {
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellation);
        timeout.CancelAfter(TimeSpan.FromSeconds(30));
        var current = ReleaseVersion.Parse(CurrentVersion) ?? new ReleaseVersion(0, 0, 0, "");
        AppRelease? newest = null;
        for (var page = 1; page <= 5; page++)
        {
            using var request = Request(new Uri(Feed + $"?per_page=100&page={page}"));
            using var response = await http.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, timeout.Token);
            if (response.StatusCode == System.Net.HttpStatusCode.NotFound)
                throw new IOException("The GRID 1 VR release feed is not public yet. Look at the GitHub releases page.");
            response.EnsureSuccessStatusCode();
            var data = await response.Content.ReadAsByteArrayAsync(timeout.Token);
            if (data.Length > 4 * 1024 * 1024) throw new IOException("The release list is too large.");
            using var document = JsonDocument.Parse(data);
            var rows = document.RootElement;
            if (rows.ValueKind != JsonValueKind.Array) throw new IOException("Invalid release response.");
            foreach (var item in rows.EnumerateArray())
            {
                AppRelease? release;
                try { release = ReadRelease(item, experimental); }
                catch (Exception error) when (error is KeyNotFoundException or InvalidOperationException or FormatException) { continue; }
                if (release is not null && release.Version.CompareTo(current) > 0 && (newest is null || release.Version.CompareTo(newest.Version) > 0))
                    newest = release;
            }
            if (rows.GetArrayLength() < 100) break;
        }
        return newest;
    }

    // Downloads the installer into DownloadFolder and checks its size and SHA-256.
    public async Task<string> Download(ReleaseInstaller asset, IProgress<int>? progress, CancellationToken cancellation)
    {
        if (asset.Size is <= 0 or > MaxInstaller || Path.GetFileName(asset.Name) != asset.Name || !Regex.IsMatch(asset.Sha256, @"\A[0-9a-f]{64}\z") ||
            !asset.Url.AbsoluteUri.StartsWith(Repository + "/releases/download/", StringComparison.Ordinal))
            throw new IOException("Invalid download details.");
        Directory.CreateDirectory(DownloadFolder);
        var target = Path.Combine(DownloadFolder, asset.Name);
        var partial = target + "." + Guid.NewGuid().ToString("N") + ".part";
        try
        {
            using var request = Request(asset.Url);
            using var response = await http.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, cancellation);
            response.EnsureSuccessStatusCode();
            await using (var source = await response.Content.ReadAsStreamAsync(cancellation))
            await using (var output = new FileStream(partial, FileMode.CreateNew, FileAccess.Write, FileShare.None, 65536, true))
            using (var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256))
            {
                var buffer = new byte[65536];
                long total = 0;
                int count;
                while ((count = await source.ReadAsync(buffer, cancellation)) != 0)
                {
                    total += count;
                    if (total > asset.Size) throw new IOException("The download is larger than the release says.");
                    hash.AppendData(buffer, 0, count);
                    await output.WriteAsync(buffer.AsMemory(0, count), cancellation);
                    progress?.Report((int)(100 * total / asset.Size));
                }
                if (total != asset.Size || Convert.ToHexStringLower(hash.GetHashAndReset()) != asset.Sha256)
                    throw new IOException("The download does not match the release; it was discarded.");
            }
            File.Move(partial, target, true);
            // The receipt Clean up checks before it removes the installer (Cleanup.cs).
            File.WriteAllText(Cleanup.ReceiptFor(target), $"{asset.Sha256} {asset.Size}");
            return target;
        }
        finally
        {
            if (File.Exists(partial)) File.Delete(partial);
        }
    }

    // Starts the verified installer, unless GRID runs or a session is not finished.
    public static void Install(string path, ReleaseInstaller asset, string? gameFolder)
    {
        var processes = Process.GetProcessesByName("grid");
        try
        {
            if (processes.Length != 0) throw new IOException("Close GRID before installing the update.");
        }
        finally
        {
            foreach (var process in processes) process.Dispose();
        }
        if (gameFolder is not null && GameInstall.LooksLikeGame(gameFolder) && GameSession.Pending(gameFolder))
            throw new IOException("An earlier session did not finish: click Restore original files first.");
        using (var stream = File.OpenRead(path))
        {
            if (stream.Length != asset.Size || Convert.ToHexStringLower(SHA256.HashData(stream)) != asset.Sha256)
                throw new IOException("The installer changed after the download.");
        }
        var command = new ProcessStartInfo(path) { UseShellExecute = true };
        command.ArgumentList.Add("/NORESTART");
        using var installer = Process.Start(command) ?? throw new IOException("The installer did not start.");
    }
}
