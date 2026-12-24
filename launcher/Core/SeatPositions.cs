using System.Globalization;
using System.Text;

namespace GRID1VR;

// %LOCALAPPDATA%\GRID1VR\seats.txt, written by the renderer (vr_screen.cpp): one line per car,
// "<car> <right> <up> <back>" in centimetres from the game's camera; car "*" is the seat for all
// cars without their own. The launcher lists them and resets (removes) them.
internal sealed record SeatPosition(string Car, double RightCm, double UpCm, double BackCm)
{
    public const string AllCars = "*";

    public string Name(GameLists lists) => Car == AllCars ? "Cars without their own" : lists.Car(Car);

    // Where the seat is from the game's own camera, in words.
    public string Place
    {
        get
        {
            var parts = new[] { (RightCm, "right", "left"), (UpCm, "up", "down"), (BackCm, "back", "forward") }
                .Where(move => Math.Abs(move.Item1) >= 0.05)
                .Select(move => $"{Math.Abs(move.Item1).ToString("0.0", CultureInfo.CurrentCulture)} cm {(move.Item1 > 0 ? move.Item2 : move.Item3)}");
            return string.Join(", ", parts) is { Length: > 0 } place ? place : "at GRID's own place";
        }
    }
}

internal static class SeatPositions
{
    public static string PathName => Path.Combine(AppData.Root, "seats.txt");
    private static string LegacyPath => Path.Combine(Path.GetDirectoryName(PathName)!, "seat.txt");
    private const string Header = "# GRID 1 VR seat positions: car, then cm right, up, back of the game's camera. Car * is for all cars.";

    public static List<SeatPosition> Load()
    {
        var seats = new List<SeatPosition>();
        if (File.Exists(PathName))
        {
            foreach (var line in SessionJournal.Patiently(() => File.ReadAllLines(PathName)))
            {
                var parts = line.Split(' ', StringSplitOptions.RemoveEmptyEntries);
                if (line.StartsWith('#') || parts.Length != 4) continue;
                if (double.TryParse(parts[1], NumberStyles.Float, CultureInfo.InvariantCulture, out var x) &&
                    double.TryParse(parts[2], NumberStyles.Float, CultureInfo.InvariantCulture, out var y) &&
                    double.TryParse(parts[3], NumberStyles.Float, CultureInfo.InvariantCulture, out var z))
                    seats.Add(new SeatPosition(parts[0], x, y, z));
            }
        }
        else if (File.Exists(LegacyPath))
        {
            var parts = File.ReadAllText(LegacyPath).Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
            if (parts.Length >= 3 &&
                double.TryParse(parts[0], NumberStyles.Float, CultureInfo.InvariantCulture, out var x) &&
                double.TryParse(parts[1], NumberStyles.Float, CultureInfo.InvariantCulture, out var y) &&
                double.TryParse(parts[2], NumberStyles.Float, CultureInfo.InvariantCulture, out var z))
                seats.Add(new SeatPosition(SeatPosition.AllCars, x, y, z));
        }
        return seats;
    }

    // Removes these cars' seats (they then use the seat for all cars, or the game's camera).
    public static void Reset(IEnumerable<string> cars)
    {
        var remove = new HashSet<string>(cars, StringComparer.OrdinalIgnoreCase);
        var kept = Load().Where(seat => !remove.Contains(seat.Car)).ToList();
        var lines = kept.Select(seat => string.Create(CultureInfo.InvariantCulture, $"{seat.Car} {seat.RightCm:0.0} {seat.UpCm:0.0} {seat.BackCm:0.0}")).Prepend(Header);
        SessionJournal.WriteAtomically(PathName, Encoding.UTF8.GetBytes(string.Concat(lines.Select(line => line + "\r\n"))));
        if (remove.Contains(SeatPosition.AllCars) && File.Exists(LegacyPath)) File.Delete(LegacyPath);
    }
}
