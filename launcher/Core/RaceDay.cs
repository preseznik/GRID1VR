using System.Buffers.Binary;
using System.Globalization;

namespace GRID1VR;

internal sealed record RaceLivery(int Id, string Name);
// Place: the route's row in GRID's list for the discipline. Cars and Laps: the most there can be.
internal sealed record RaceRoute(int Id, int Place, string Track, string Name, double Kilometres, int Cars, int Laps);
internal sealed record RaceCar(int Id, string Name, IReadOnlyList<RaceLivery> Liveries, IReadOnlyList<RaceRoute> Routes);
// Minutes: the lengths of a race against the clock, none for one over laps. Opponents: their number can be chosen.
internal sealed record RaceKind(int Id, string Name, IReadOnlyList<RaceCar> Cars, IReadOnlyList<int> Minutes, bool Opponents);

// A race to start GRID with. Difficulty: 1 for the easiest, 0 for the one set in GRID.
internal sealed record Race(RaceKind Kind, RaceCar Car, RaceLivery Livery, RaceRoute Route, int Laps, int Minutes, int Opponents, int Difficulty)
{
    // GRID1VR_RACE, as the renderer reads it (src/race_start.cpp).
    public string Environment => $"discipline={Kind.Id} car={Car.Id} livery={Livery.Id} route={Route.Id} pool={Route.Place} " + (Minutes > 0 ? $"minutes={Minutes}" : $"laps={Laps}") +
        (Kind.Opponents && Opponents + 1 < Route.Cars ? $" cars={Opponents + 1}" : "") + (Difficulty > 0 ? $" difficulty={Difficulty}" : "");

    public string Length => Minutes > 0 ? Time(Minutes) : Laps == 1 ? "1 lap" : $"{Laps} laps";
    public static string Time(int minutes) => minutes % 60 != 0 ? minutes == 1 ? "1 minute" : $"{minutes} minutes" : minutes == 60 ? "1 hour" : $"{minutes / 60} hours";
}

// GRID's Race Day, for a race started from here: what its screens offer in the career GRID has, by the names
// they show. Read from GRID's database, its texts and its save, with GRID closed or running.
internal sealed class RaceDay
{
    public static readonly RaceDay None = new();

    // The disciplines, in Race Day's order. Empty without a career: a new driver has to go through GRID's menus first.
    public IReadOnlyList<RaceKind> Kinds { get; init; } = [];
    // GRID has more cars for the disciplines, which wait for a licence.
    public bool More { get; init; }
    public IReadOnlyList<string> Difficulties { get; init; } = []; // the easiest first

    private const int MostLaps = 50;
    private static readonly Dictionary<string, (string State, RaceDay Day)> known = new(StringComparer.OrdinalIgnoreCase);

    // The race the settings ask for. What this career does not have gives way to the first it has.
    public Race? Choose(LauncherSettings settings)
    {
        if (Kinds.Count == 0) return null;
        var kind = Kinds.FirstOrDefault(k => k.Id == settings.RaceKind) ?? Kinds[0];
        var car = kind.Cars.FirstOrDefault(c => c.Id == settings.RaceCar) ?? kind.Cars[0];
        var livery = car.Liveries.FirstOrDefault(l => l.Id == settings.RaceLivery) ?? car.Liveries[0];
        var route = car.Routes.FirstOrDefault(r => r.Id == settings.RaceRoute) ?? car.Routes[0];
        var minutes = kind.Minutes.Count == 0 ? 0 : kind.Minutes.MinBy(m => Math.Abs(m - settings.RaceMinutes));
        return new(kind, car, livery, route, Math.Clamp(settings.RaceLaps, 1, route.Laps), minutes, Math.Clamp(settings.RaceOpponents, 0, route.Cars - 1),
            Math.Clamp(settings.RaceDifficulty, 0, Difficulties.Count));
    }

    // None when there is no game, no career, or its files cannot be read.
    public static RaceDay For(string? game)
    {
        if (string.IsNullOrWhiteSpace(game) || RaceLicences.Files(Careers.Live) is not { Length: > 0 } save) return None;
        try
        {
            var language = GameLists.Language();
            var state = language + string.Join('|', save.Append(Path.Combine(game, "database", "database.bin")).Select(file => File.GetLastWriteTimeUtc(file).Ticks));
            lock (known)
            {
                if (known.TryGetValue(game, out var before) && before.State == state) return before.Day;
                var day = Read(game, language, RaceLicences.Read(save));
                known[game] = (state, day);
                return day;
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException or System.Xml.XmlException or ArgumentException or NullReferenceException or FormatException) { return None; }
    }

    internal static RaceDay Read(string game, string language, RaceLicences licences)
    {
        var database = GameDatabase.Load(game);
        var lists = GameLists.Read(game, language);
        var texts = GameLists.Texts(game, language);
        string Text(string name) => texts.TryGetValue(name, out var text) ? text.Trim() : "";

        // The routes of a discipline are rows of the same name.
        var pools = new Dictionary<string, List<RaceRoute>>(StringComparer.Ordinal);
        foreach (var row in database["free_race_track_pool"])
        {
            if (lists.Routes.FirstOrDefault(r => r.Id == row.Number("track_model_id")) is not { } route) continue;
            if (!pools.TryGetValue(row.Text("name"), out var routes)) pools[row.Text("name")] = routes = [];
            var name = Text("db_" + database.Find("track_model", route.Id)?.Text("name_string_id"));
            if (routes.Any(r => r.Track == route.Track && r.Name == name)) name = route.Route; // with its number
            routes.Add(new(route.Id, row.Number("id"), route.Track, name, route.Kilometres, Math.Max(1, row.Number("max_cars")), route.Kind == "point_to_point" ? 1 : MostLaps));
        }
        foreach (var name in pools.Keys.ToList())
            pools[name] = [.. pools[name].OrderBy(r => r.Track, StringComparer.CurrentCulture).ThenBy(r => r.Name, StringComparer.CurrentCulture)];

        var more = false;
        var kinds = new List<RaceKind>();
        foreach (var discipline in database["free_race_discipline"].OrderBy(row => row.Number("sort_order")))
        {
            var (id, key) = (discipline.Number("id"), discipline.Text("name_string_id"));
            var endurance = key is "Le_Mans" or "le_mans_series"; // these have cars and liveries of their own
            var cars = new List<RaceCar>();
            foreach (var row in database["free_race_restrictions"].Where(row => row.Number("free_race_discipline_id") == id))
            {
                if (database.Find("vehicle", row.Number("vehicle_id")) is not { } vehicle) continue;
                // Those that do not count for GRID's collection are presents of shops and magazines: Race Day has them
                // in the endurance races only, and only for who got one.
                var present = vehicle.Number("count_towards_achievement") == 0;
                if (present && !endurance) continue;
                if (!licences.Has(database, row, present)) { more |= !present; continue; }
                if (lists.Cars.FirstOrDefault(c => c.Folder.Equals(vehicle.Text("file_string"), StringComparison.OrdinalIgnoreCase)) is not { } car ||
                    database.Find("free_race_track_pool", row.Number("free_race_track_pool_id")) is not { } pool || !pools.TryGetValue(pool.Text("name"), out var routes)) continue;
                // GRID's own rule for liveries. The one of the player's team is left out: it depends on the team.
                var all = database["vehicle_livery"].Where(l => l.Number("vehicle_id") == vehicle.Number("id") && !l.Text("file_string").Contains("_user", StringComparison.Ordinal)).ToList();
                var fit = all.Where(l => l.Number("limit_to_free_race_discipline") is var only && (only == id || only <= 0 && !endurance)).ToList();
                var liveries = (fit.Count > 0 ? fit : all.Take(1)).Select((l, i) => new RaceLivery(l.Number("id"), Text("db_" + l.Text("livery_name_string_id")) is { Length: > 0 } name ? name : $"Livery {i + 1}")).ToList();
                if (liveries.Count > 0) cars.Add(new(vehicle.Number("id"), present ? $"{car.Name}, {liveries[0].Name}" : car.Name, liveries, routes));
            }
            if (cars.Count == 0) continue;
            var format = database.Find("competition_format", discipline.Number("competition_format_id"))?.Text("format");
            kinds.Add(new(id, Text("db_" + key) is { Length: > 0 } called ? called : key, [.. cars.OrderBy(c => c.Name, StringComparer.CurrentCulture)],
                [.. database["free_race_times"].Where(row => row.Number("free_race_discipline_id") == id).Select(row => row.Number("minutes")).Order()], format == "single_race" && !endurance));
        }
        // The sixth, Ninja, has to be earned in GRID. Who has it sets it there.
        return new() { Kinds = kinds, More = more, Difficulties = [.. Enumerable.Range(1, 5).Select(i => Text($"difficulty_{i}")).TakeWhile(name => name.Length > 0)] };
    }
}

// What a career has opened in Race Day: its licences, which come with reputation, and the cars and bonuses
// the player has. Points: the reputation in Europe, the United States and Japan, worldwide and at Le Mans.
internal sealed record RaceLicences(int[] Points, IReadOnlySet<int> Cars, IReadOnlySet<int> Bonuses)
{
    public static readonly RaceLicences Beginner = new(new int[5], new HashSet<int>(), new HashSet<int>());

    // Records of GRID's save: the career, and what the player owns.
    private const string CareerRecord = "AGGRIC CZVKEKG WOM MIWC", OwnedRecord = "STABGVK";

    // Those two of the save in this folder, the newest of each. None: no career yet.
    public static string[] Files(string save)
    {
        try
        {
            if (!Directory.Exists(save)) return [];
            var files = new DirectoryInfo(save).GetFiles("*", SearchOption.AllDirectories);
            FileInfo? Newest(string name) => files.Where(file => file.Name == name).MaxBy(file => file.LastWriteTimeUtc);
            return Newest(CareerRecord) is { } career ? Newest(OwnedRecord) is { } owned ? [career.FullName, owned.FullName] : [career.FullName] : [];
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return []; }
    }

    // A record that cannot be read counts as a beginner's.
    public static RaceLicences Read(string[] files)
    {
        var points = Beginner.Points;
        HashSet<int> cars = [], bonuses = [];
        try
        {
            if (files.Length > 0) points = Reputation(CareerSave.Content(File.ReadAllBytes(files[0])));
            if (files.Length > 1) (cars, bonuses) = Owned(CareerSave.Content(File.ReadAllBytes(files[1])));
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException) { }
        return new(points, cars, bonuses);
    }

    // Reads numbers one after the other.
    private ref struct Reader(ReadOnlySpan<byte> data)
    {
        private ReadOnlySpan<byte> rest = data;
        public int Number() { var value = BinaryPrimitives.ReadInt32LittleEndian(Skip(4)); return value; }
        public int Count() => Number() is >= 0 and < 10000 and var count ? count : throw new InvalidDataException("GRID's save is not as expected.");
        public ReadOnlySpan<byte> Skip(int bytes)
        {
            if (bytes > rest.Length) throw new InvalidDataException("GRID's save is shorter than expected.");
            var part = rest[..bytes];
            rest = rest[bytes..];
            return part;
        }
    }

    // The career begins with its drivers, sponsors and events, each a list with its length before it. The
    // season (0 for the first) and the points come after them.
    internal static int[] Reputation(ReadOnlySpan<byte> career)
    {
        var at = new Reader(career);
        at.Skip(4 * at.Count());
        var ids = at.Count();
        at.Skip(8 * at.Count());
        at.Skip(4 * ids + 4);
        at.Skip(5 * at.Count());
        at.Skip(8 * 8);
        at.Skip(8 * at.Count());
        at.Skip(4 * 9 + 8);
        at.Count(); // the season
        var points = new int[5];
        foreach (ref var value in points.AsSpan()) value = at.Number() is >= 0 and < 1_000_000_000 and var number ? number : throw new InvalidDataException("GRID's save is not as expected.");
        return points;
    }

    // Each car with its state (1 and 2: the player has it) and a number, then each bonus with its state (2: in use).
    internal static (HashSet<int> Cars, HashSet<int> Bonuses) Owned(ReadOnlySpan<byte> owned)
    {
        var at = new Reader(owned);
        HashSet<int> cars = [], bonuses = [];
        for (var left = at.Count(); left > 0; left--)
        {
            var (car, state) = (at.Number(), at.Number());
            at.Skip(4);
            if (state is 1 or 2) cars.Add(car);
        }
        for (var left = at.Count(); left > 0; left--)
            if ((at.Number(), at.Number()) is (var bonus, 2)) bonuses.Add(bonus);
        return (cars, bonuses);
    }

    // GRID's own rule: a car of a discipline is there with its licence, or when the player owns it or has it from a bonus.
    internal bool Has(GameDatabase database, GameDatabase.Row row, bool present)
    {
        int car = row.Number("vehicle_id"), wanted = row.Number("career_rank_id") - 1;
        if (Cars.Contains(car) || database["bonus_vehicle_unlock"].Any(b => b.Number("vehicle_id") == car && Bonuses.Contains(b.Number("bonus_unlock_id")))) return true;
        if (present) return false;
        return database["bonus_unlock"].Any(b => b.Text("description_string") == "all_race_day" && Bonuses.Contains(b.Number("id")))
            || Rank(database, database.Find("career_region", row.Number("career_region_id"))?.Text("name_string_id") ?? "") >= wanted || Rank(database, "international") >= wanted;
    }

    // 0 for a rookie, 1 pro, 2 expert; 3 with a name in the whole world, which counts all points together.
    private int Rank(GameDatabase database, string region)
    {
        int Needed(int rank) => database.Find("career_rank", rank + 1)?.Number("reputation_to_unlock") ?? int.MaxValue;
        if (region == "international") return Points.Sum(p => (long)p) >= Needed(3) ? 3 : 0;
        var points = region switch { "europe" => Points[0], "united_states" => Points[1], "japan" => Points[2], _ => 0 };
        return points >= Needed(2) ? 2 : points >= Needed(1) ? 1 : 0;
    }
}
