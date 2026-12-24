using System.Buffers.Binary;
using System.Text;
using Microsoft.Win32;

namespace GRID1VR;

// A car as GRID shows it. Folder: its folder under cars\, which is also what the renderer calls it.
internal sealed record GameCar(int Id, string Folder, string Name, string Class, string Region);

// One route of a track. Folder: under tracks\. Kind: circuit, point_to_point, freestyle or demolition.
internal sealed record GameRoute(int Id, string Track, string Route, string Country, string Kind, double Kilometres, string Folder)
{
    public string Name => $"{Track}, {Route}";
}

// GRID's cars and routes by their names in the game, read from its database and language files, with
// GRID closed or running. A copy with more cars (downloaded ones) shows those too.
internal sealed class GameLists
{
    public IReadOnlyList<GameCar> Cars { get; private init; } = [];
    public IReadOnlyList<GameRoute> Routes { get; private init; } = [];

    // The car's name; its folder's in capitals when GRID does not know it.
    public string Car(string folder) => Cars.FirstOrDefault(car => car.Folder.Equals(folder, StringComparison.OrdinalIgnoreCase))?.Name ?? folder.ToUpperInvariant();

    private static readonly Dictionary<string, (string State, GameLists Lists)> known = new(StringComparer.OrdinalIgnoreCase);

    // Empty lists when there is no game or its files cannot be read.
    public static GameLists For(string? game)
    {
        if (string.IsNullOrWhiteSpace(game)) return new();
        try
        {
            var language = Language();
            var state = language + File.GetLastWriteTimeUtc(Path.Combine(game, "database", "database.bin")).Ticks;
            lock (known)
            {
                if (known.TryGetValue(game, out var before) && before.State == state) return before.Lists;
                var lists = Read(game, language);
                known[game] = (state, lists);
                return lists;
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException or System.Xml.XmlException or ArgumentException or NullReferenceException or FormatException) { return new(); }
    }

    internal static GameLists Read(string game, string language)
    {
        var database = GameDatabase.Load(game);
        var texts = Texts(game, language);
        // The database names a text without its "db_".
        string? Text(GameDatabase.Row? row, string field = "name_string_id") =>
            row is not null && texts.TryGetValue("db_" + row.Text(field), out var text) && text.Trim() is { Length: > 0 } trimmed && trimmed != "Ignore" && trimmed != "removed" ? trimmed : null;

        var cars = new List<GameCar>();
        foreach (var vehicle in database["vehicle"].OrderByDescending(row => row.Number("purchasable")).ThenBy(row => row.Number("id")))
        {
            var folder = vehicle.Text("file_string");
            var model = database.Find("vehicle_model", vehicle.Number("vehicle_model_id"));
            if (Text(model) is not { } name || folder.Length == 0 || cars.Any(car => car.Folder.Equals(folder, StringComparison.OrdinalIgnoreCase))) continue;
            if (!Directory.Exists(Path.Combine(game, "cars", folder))) continue;
            var make = Text(database.Find("manufacturer", model!.Number("manufacturer_id")));
            cars.Add(new(vehicle.Number("id"), folder, Calm(make is null ? name : make + " " + name), Text(database.Find("vehicle_class", vehicle.Number("vehicle_class_id")), "type_string_id") ?? "",
                Text(database.Find("career_region", vehicle.Number("career_region_id"))) ?? ""));
        }

        var routes = new List<GameRoute>();
        foreach (var model in database["track_model"])
        {
            var track = database.Find("track", model.Number("track_id"));
            var folder = Path.Combine(model.Text("folder_string"), model.Text("file_string"), model.Text("route_string"));
            if (Text(track) is not { } place || Text(model) is not { } route || !Directory.Exists(Path.Combine(game, "tracks", folder))) continue;
            routes.Add(new(model.Number("id"), place, route, Text(database.Find("country", track!.Number("country_id"))) ?? "", database.Find("track_type", model.Number("track_type_id"))?.Text("type") ?? "",
                model.Value("length"), folder));
        }
        // Two ways down the same mountain can have one name: the shorter first, and a number.
        routes = [.. routes.GroupBy(route => route.Name).SelectMany(same => same.OrderBy(route => route.Id).Select((route, i) => i == 0 ? route : route with { Route = $"{route.Route} {i + 1}" }))
            .OrderBy(route => route.Track, StringComparer.CurrentCulture).ThenBy(route => route.Route, StringComparer.CurrentCulture)];
        return new() { Cars = [.. cars.OrderBy(car => car.Name, StringComparer.CurrentCulture)], Routes = routes };
    }

    // GRID writes its cars in capitals. "FORD MUSTANG BOSS 302" becomes "Ford Mustang Boss 302"; short words,
    // words with figures and those without a vowel are names of their own (GTO, RX-7, CCXR).
    internal static string Calm(string name)
    {
        var text = new StringBuilder(name);
        for (var from = 0; from < text.Length;)
        {
            var to = from;
            while (to < text.Length && char.IsLetterOrDigit(text[to])) to++;
            var word = text.ToString(from, to - from);
            if (word.Length > 3 && word.All(char.IsUpper) && word.IndexOfAny([.. "AEIOUÄÖÜ"]) >= 0)
                for (var i = from + 1; i < to; i++) text[i] = char.ToLowerInvariant(text[i]);
            from = to + 1;
        }
        return text.ToString();
    }

    // The language GRID runs in: eng, fre, ger, ita, spa or use (US English), as its installer wrote it.
    internal static string Language()
    {
        try
        {
            using var root = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry32);
            using var key = root.OpenSubKey(@"SOFTWARE\Codemasters\GRID");
            return key?.GetValue("Language") as string is { Length: 3 } language && language.All(char.IsAsciiLetter) ? language.ToLowerInvariant() : "eng";
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Security.SecurityException) { return "eng"; }
    }

    // GRID's texts by their names, those of the patch and of downloaded cars over its first ones.
    internal static Dictionary<string, string> Texts(string game, string language)
    {
        var folder = Path.Combine(game, "language");
        if (!File.Exists(Path.Combine(folder, $"language_{language}.lng"))) language = "eng";
        var texts = Texts(File.ReadAllBytes(Path.Combine(folder, $"language_{language}.lng")));
        foreach (var more in Directory.GetFiles(folder, $"language_{language}_dlc_*.lng").Order(StringComparer.OrdinalIgnoreCase))
            foreach (var (name, text) in Texts(File.ReadAllBytes(more))) texts[name] = text;
        return texts;
    }

    // A language file: "LNGT" and a size, then parts of a four-letter name and a size, all numbers with the
    // high byte first. SIDA: a count (left out of its size) and as many pairs of places, of a name in SIDB
    // and of its text in LNGB.
    private static Dictionary<string, string> Texts(byte[] data)
    {
        var texts = new Dictionary<string, string>(StringComparer.Ordinal);
        if (!data.AsSpan().StartsWith("LNGT"u8)) return texts;
        int Number(long at) => at >= 0 && at + 4 <= data.Length ? BinaryPrimitives.ReadInt32BigEndian(data.AsSpan((int)at)) : 0;
        string Text(long at)
        {
            if (at < 0 || at >= data.Length) return "";
            var length = data.AsSpan((int)at).IndexOf((byte)0);
            return Encoding.UTF8.GetString(data, (int)at, length < 0 ? data.Length - (int)at : length);
        }
        var parts = new Dictionary<string, int>(StringComparer.Ordinal);
        for (var at = 8; at + 8 <= data.Length;)
        {
            var (name, size) = (Encoding.ASCII.GetString(data, at, 4), Number(at + 4));
            if (size < 0 || (long)at + 8 + size > data.Length) break;
            parts[name] = at + 8;
            at += 8 + size + (name == "SIDA" ? 4 : 0);
        }
        if (!parts.TryGetValue("SIDA", out var pairs) || !parts.TryGetValue("SIDB", out var names) || !parts.TryGetValue("LNGB", out var contents)) return texts;
        for (var i = 0; i < Number(pairs) && pairs + 12L + i * 8L <= data.Length; i++)
            if (Text((long)names + Number(pairs + 4L + i * 8L)) is { Length: > 0 } name) texts[name] = Text((long)contents + Number(pairs + 8L + i * 8L));
        return texts;
    }
}
