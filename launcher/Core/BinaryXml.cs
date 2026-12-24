using System.Buffers.Binary;
using System.Text;
using System.Xml.Linq;

namespace GRID1VR;

// The engine's binary XML ("\x1A\"Rr"): chunks of a kind, "\"Rr" and a size, some inside others. 0x1D has
// the texts and 0x1E where each starts; 0x1B the elements (name, value, count and first of its attributes,
// count and first of its children) and 0x1C the attributes (name, value), all by their number.
internal static class BinaryXml
{
    public static XElement Read(byte[] data)
    {
        if (!Chunk(data, 0)) throw new InvalidDataException("This is not one of GRID's binary XML files.");
        var parts = new Dictionary<byte, (int At, int Size)>();
        void Walk(int at, int end)
        {
            while (at + 8 <= end)
            {
                if (!Chunk(data, at)) { at++; continue; }
                int body = at + 8, size = Number(data, at + 4);
                if (size < 0 || body + size > data.Length) return;
                if (Chunk(data, body)) Walk(body, body + size);
                else parts.TryAdd(data[at], (body, size));
                at = body + size;
            }
        }
        Walk(8, data.Length);
        (int At, int Size) Part(byte kind) => parts.TryGetValue(kind, out var part) ? part : throw new InvalidDataException("One of GRID's binary XML files is cut short.");
        var (texts, places, elements, attributes) = (Part(0x1D), Part(0x1E), Part(0x1B), parts.GetValueOrDefault((byte)0x1C));
        string Name(int number)
        {
            if (number < 0 || number * 4 + 4 > places.Size) return "";
            var from = texts.At + Number(data, places.At + number * 4);
            var length = data.AsSpan(from, texts.At + texts.Size - from).IndexOf((byte)0);
            return Encoding.UTF8.GetString(data, from, Math.Max(length, 0));
        }
        XElement Element(int number, int depth)
        {
            if (depth > 100 || number < 0 || number * 24 + 24 > elements.Size) throw new InvalidDataException("One of GRID's binary XML files is damaged.");
            int Value(int i) => Number(data, elements.At + number * 24 + i * 4);
            var element = new XElement(Name(Value(0)));
            for (var i = Value(3); i < Value(3) + Value(2) && i * 8 + 8 <= attributes.Size; i++)
                element.SetAttributeValue(Name(Number(data, attributes.At + i * 8)), Name(Number(data, attributes.At + i * 8 + 4)));
            if (Value(4) == 0) element.Value = Name(Value(1));
            for (var i = Value(5); i < Value(5) + Value(4); i++) element.Add(Element(i, depth + 1));
            return element;
        }
        return Element(0, 0);
    }

    private static bool Chunk(byte[] data, int at) => at + 8 <= data.Length && data[at] is >= 0x17 and <= 0x1E && data.AsSpan(at + 1, 3).SequenceEqual("\"Rr"u8);
    private static int Number(byte[] data, int at) => BinaryPrimitives.ReadInt32LittleEndian(data.AsSpan(at));
}
