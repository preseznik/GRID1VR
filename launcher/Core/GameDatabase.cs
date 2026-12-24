using System.Buffers.Binary;
using System.Text;

namespace GRID1VR;

// GRID's database (cars, tracks, events, teams), read without the game. schema.bin names the tables and
// their fields. database.bin holds them in the same order: "SBDN", then for each table its number, "LBT"
// and the count of its rows, and for each row "ITM", the table's number and the fields. A number, or true
// and false, takes four bytes; a text its size and a final 0, filled up to the next four bytes.
// dlc-database-a<pack>.bin has the same form and adds rows.
internal sealed class GameDatabase
{
    public sealed class Row(Dictionary<string, int> places, object[] values)
    {
        public int Number(string field) => places.TryGetValue(field, out var at) && values[at] is int number ? number : 0;
        public double Value(string field) => places.TryGetValue(field, out var at) ? values[at] switch { float value => value, int number => number, _ => 0 } : 0;
        public string Text(string field) => places.TryGetValue(field, out var at) ? values[at] as string ?? "" : "";
    }

    private sealed record Field(string Name, string Type, int Bytes);
    private readonly Dictionary<string, List<Row>> tables = new(StringComparer.Ordinal);

    public IReadOnlyList<Row> this[string table] => tables.TryGetValue(table, out var rows) ? rows : [];
    public Row? Find(string table, int id) => this[table].FirstOrDefault(row => row.Number("id") == id);

    public static GameDatabase Load(string game)
    {
        var folder = Path.Combine(game, "database");
        var schema = Schema(File.ReadAllBytes(Path.Combine(folder, "schema.bin")));
        var database = new GameDatabase();
        database.Add(schema, File.ReadAllBytes(Path.Combine(folder, "database.bin")));
        foreach (var pack in Directory.GetFiles(folder, "dlc-database-a*.bin").Order(StringComparer.OrdinalIgnoreCase)) database.Add(schema, File.ReadAllBytes(pack));
        return database;
    }

    private static List<(string Table, List<Field> Fields)> Schema(byte[] data) =>
        [.. BinaryXml.Read(data).Elements("table").Select(table => ((string)table.Attribute("name")!, table.Elements("field").Select(field =>
        {
            var type = (string)field.Attribute("type")!;
            return new Field((string)field.Attribute("name")!, type, type == "string" ? (((int)field.Attribute("size")! + 1) / 4 + 1) * 4 : 4);
        }).ToList()))];

    private void Add(List<(string Table, List<Field> Fields)> schema, byte[] data)
    {
        static InvalidDataException Wrong(string table) => new($"GRID's database is not as expected (at the table {table}).");
        if (!data.AsSpan().StartsWith("SBDN"u8)) throw Wrong("0");
        var at = 4;
        foreach (var ((table, fields), number) in schema.Select((entry, i) => (entry, (byte)i)))
        {
            if (at + 8 > data.Length || data[at] != number || !data.AsSpan(at + 1, 3).SequenceEqual("LBT"u8)) throw Wrong(table);
            var count = BinaryPrimitives.ReadInt32LittleEndian(data.AsSpan(at + 4));
            at += 8;
            var size = 4 + fields.Sum(field => field.Bytes);
            if (count < 0 || (long)at + (long)count * size > data.Length) throw Wrong(table);
            if (!tables.TryGetValue(table, out var rows)) tables[table] = rows = [];
            var places = fields.Select((field, i) => (field.Name, i)).ToDictionary(pair => pair.Name, pair => pair.i, StringComparer.Ordinal);
            for (var row = 0; row < count; row++)
            {
                if (!data.AsSpan(at, 3).SequenceEqual("ITM"u8) || data[at + 3] != number) throw Wrong(table);
                at += 4;
                var values = new object[fields.Count];
                for (var i = 0; i < fields.Count; at += fields[i++].Bytes)
                    values[i] = fields[i].Type switch
                    {
                        "string" => Text(data.AsSpan(at, fields[i].Bytes)),
                        "float" => BinaryPrimitives.ReadSingleLittleEndian(data.AsSpan(at)),
                        _ => BinaryPrimitives.ReadInt32LittleEndian(data.AsSpan(at)),
                    };
                rows.Add(new Row(places, values));
            }
        }
    }

    private static string Text(ReadOnlySpan<byte> bytes)
    {
        var end = bytes.IndexOf((byte)0);
        return Encoding.UTF8.GetString(end < 0 ? bytes : bytes[..end]);
    }
}
