using System.Buffers.Binary;
using System.Diagnostics;
using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace GRID1VR;

// What a save folder says about its career: the driver, and the line GRID itself shows for it, in
// GRID's language ("Reputation: 0 pts, Season: 1").
internal sealed record CareerSave(string Driver, string Progress, DateTime Saved, int Files, long Bytes)
{
    // The record of a save slot (savegame\Autosave<n>\<RECORD>) with these texts. A record is 16 bytes
    // (the sum of all words after them, a version, two more words) and then parts of 4 + 1024 bytes:
    // the bytes used, and those bytes as AES-256 with the key Codemasters' games of those years share.
    public const string SummaryRecord = "QEHGIXXYKM";
    private const int Head = 16, Part = 1024;
    private static readonly byte[] key = Convert.FromHexString("BF238E52208261B11FB50901E78E45AC4660153565F09295305484E1F05166EC");

    public static CareerSave Read(string folder)
    {
        var files = new DirectoryInfo(folder).GetFiles("*", SearchOption.AllDirectories);
        string driver = "", progress = "";
        if (files.Where(f => f.Name == SummaryRecord).MaxBy(f => f.LastWriteTimeUtc) is { } summary)
        {
            try { (driver, progress) = Texts(File.ReadAllBytes(summary.FullName)); }
            catch (Exception error) when (error is IOException or InvalidDataException or UnauthorizedAccessException) { } // the save still counts, without its name
        }
        return new(driver, progress, files.Length > 0 ? files.Max(f => f.LastWriteTime) : Directory.GetLastWriteTime(folder), files.Length, files.Sum(f => f.Length));
    }

    // What GRID keeps in a record. length: how many bytes that is, for a record whose last part GRID leaves
    // unfinished; its sum then covers as many bytes of the file, and what follows them is of no account.
    internal static byte[] Content(byte[] record, int length = int.MaxValue)
    {
        if (record.Length < Head + 4 + Part || record.Length > 1 << 20 || (record.Length - Head) % (4 + Part) != 0) throw new InvalidDataException("The record has an unexpected length.");
        uint sum = 0;
        for (var at = Head; at < record.Length && at - Head < length; at += 4) sum = unchecked(sum + BinaryPrimitives.ReadUInt32LittleEndian(record.AsSpan(at)));
        if (sum != BinaryPrimitives.ReadUInt32LittleEndian(record)) throw new InvalidDataException("The record is damaged.");
        using var aes = Aes.Create();
        aes.Key = key;
        using var content = new MemoryStream(record.Length);
        for (var at = Head; at < record.Length; at += 4 + Part)
        {
            if (BinaryPrimitives.ReadInt32LittleEndian(record.AsSpan(at)) is not (>= 0 and <= Part and var used)) throw new InvalidDataException("The record is not as expected.");
            content.Write(aes.DecryptEcb(record.AsSpan(at + 4, Part), PaddingMode.None), 0, used);
        }
        return content.ToArray();
    }

    internal static (string Driver, string Progress) Texts(byte[] record)
    {
        var plain = Content(record);
        if (plain.Length < 12) throw new InvalidDataException("The record is too short.");
        // Four lengths, a word, then the slot, the game's title, the driver and the progress.
        var texts = new string[4];
        for (int i = 0, at = 12; i < texts.Length; i++)
        {
            int length = BinaryPrimitives.ReadUInt16LittleEndian(plain.AsSpan(i * 2));
            if (at + length > plain.Length) throw new InvalidDataException("The record's texts are too long.");
            texts[i] = string.Concat(Encoding.UTF8.GetString(plain, at, length).Where(c => !char.IsControl(c))).Trim();
            at += length;
        }
        return (texts[2], texts[3]);
    }
}

// Id: "" for the save GRID has while it was never kept under a name. Save: null for a career that has not
// started yet: GRID starts one when it finds no save.
internal sealed record Career(string Id, string Name, bool InUse, CareerSave? Save, string? Problem = null);

// Several careers side by side. GRID has one, the savegame folder in Documents\Codemasters\GRID. The
// others wait in %LOCALAPPDATA%\GRID1VR\careers\<id>\ (career.json and a copy of savegame).
//
// GRID's save is written only when the player asks for it here, only while GRID is closed, and only after
// it was copied to careers\backups\<time>\ and the copy compared; the newest 20 of those are kept.
// (Steam keeps no cloud copy of GRID's saves that could disagree.)
internal static class Careers
{
    public const int MaxName = 40, BackupsKept = 20;
    private const string SaveName = "savegame", InfoName = "career.json", Fresh = ".grid1vr-new", Old = ".grid1vr-old";
    private static readonly JsonSerializerOptions indented = new() { WriteIndented = true };

    private sealed record Info(string Name, DateTime Created);
    // GRID's save was replaced: what it was is in Backup, and it belonged to the career Before.
    private sealed record Change(DateTime When, string Backup, string? Before);
    // InUse: the career GRID's save belongs to. Doing: a change under way, written down before GRID's save
    // is touched (Settled); After, Empty: the career it then belongs to, and whether that has no save yet.
    private sealed record State(string? InUse, Change? Last, Change? Doing = null, string? After = null, bool Empty = false);

    public static string Root => Path.Combine(AppData.Root, "careers");
    public static string Backups => Path.Combine(Root, "backups");
    public static string Live => Path.Combine(HardwareSettings.GameFolder, SaveName);
    private static string StatePath => Path.Combine(Root, "state.json");
    private static string FolderOf(string id) => Path.Combine(Root, id);
    private static string SaveOf(string id) => Path.Combine(Root, id, SaveName);

    // GRID, from whichever folder: the save is the Windows user's. Tests answer it themselves.
    internal static Func<bool> Running { get; set; } = () =>
    {
        var processes = Process.GetProcessesByName(Path.GetFileNameWithoutExtension(GameInstall.ExeName));
        foreach (var process in processes) process.Dispose();
        return processes.Length > 0;
    };

    public static bool ValidName(string? name) => name is { Length: >= 1 and <= MaxName } && name.Trim() == name && !name.Any(char.IsControl);

    // The one GRID has first, then the others by name.
    public static List<Career> List()
    {
        var state = Settled();
        var list = Kept().Select(kept => Look(kept.Id, kept.Info.Name, Has(state, kept.Id))).ToList();
        if (!list.Any(c => c.InUse) && Directory.Exists(Live))
        {
            var own = Look("", "", true);
            list.Add(own with { Name = Unused(own.Save?.Driver) });
        }
        return [.. list.OrderByDescending(c => c.InUse).ThenBy(c => c.Name, StringComparer.CurrentCultureIgnoreCase)];
    }

    // A career that has not started. Returns its id.
    public static string New(string name) => Add(name, null);

    public static string Copy(Career career, string name)
    {
        var source = Place(career);
        if (!Directory.Exists(source)) throw new InvalidOperationException($"\"{career.Name}\" has not started yet: there is nothing to copy.");
        if (career.InUse) RequireClosed();
        return Add(name, source);
    }

    public static void Rename(Career career, string name)
    {
        CheckName(name, career.Id);
        if (career.Id.Length > 0) { WriteInfo(FolderOf(career.Id), new(name, ReadInfo(career.Id)?.Created ?? DateTime.Now)); return; }
        RequireClosed();
        var state = Settled();
        WriteState(state with { InUse = Add(name, Live) });
    }

    // To the Recycle Bin. The one GRID has stays: its save would be left without a name.
    public static void Delete(Career career)
    {
        if (career.InUse || Has(Settled(), career.Id)) throw new InvalidOperationException("GRID has this career now. Use another one first.");
        if (Directory.Exists(FolderOf(career.Id)) && Cleanup.Recycle([FolderOf(career.Id)]) is { } problem) throw new IOException($"\"{career.Name}\" {problem}.");
    }

    // GRID gets this career's save, and the one it has goes back to its own career.
    public static string Use(Career career)
    {
        RequireClosed();
        var state = Settled();
        if (career.Id.Length == 0 || Has(state, career.Id)) return $"GRID has \"{career.Name}\" already.";
        if (ReadInfo(career.Id) is null) throw new InvalidOperationException($"\"{career.Name}\" is gone.");
        var backup = Backup(state);
        state = Keep(state, backup, out var kept);
        var starts = !Directory.Exists(SaveOf(career.Id));
        Put(state, backup, starts ? null : SaveOf(career.Id), career.Id);
        return (starts ? $"GRID starts \"{career.Name}\" as a new career." : $"GRID has \"{career.Name}\" now.") + (kept is null ? "" : $" What it had is kept as \"{kept}\".");
    }

    // What the save was before the last change; null when there is nothing to undo.
    public static string? Before() => ReadState().Last is { } last && Directory.Exists(last.Backup)
        ? ReadInfo(last.Before) is { } info ? $"\"{info.Name}\"" : Directory.Exists(Path.Combine(last.Backup, SaveName)) ? $"the save of {last.When:g}" : "no save"
        : null;

    // GRID's save as it was before the last change. What was driven since goes to its own career first.
    public static string Undo()
    {
        RequireClosed();
        var state = Settled();
        if (state.Last is not { } last || Before() is not { } before) throw new InvalidOperationException("There is nothing to undo.");
        var source = Path.Combine(last.Backup, SaveName);
        var backup = Backup(state);
        state = Keep(state, backup, out _);
        Put(state, backup, Directory.Exists(source) ? source : null, ReadInfo(last.Before) is null ? null : last.Before);
        return $"GRID is back to {before}.";
    }

    // After a power cut in the middle of a change: finishes it, or leaves GRID's save as it was. Without
    // one it does nothing, so it runs whenever the launcher starts.
    public static void Recover() => Settled();

    // --- The steps of a change ---

    private static void RequireClosed()
    {
        if (Running()) throw new InvalidOperationException("Close GRID first: it keeps its save open while it runs.");
    }

    // Not when the player took GRID's save away by hand and this career has one here.
    private static bool Has(State state, string id) => id == state.InUse && (Directory.Exists(Live) || !Directory.Exists(SaveOf(id)));
    private static string Place(Career career) => career.InUse ? Live : SaveOf(career.Id);

    private static Career Look(string id, string name, bool inUse)
    {
        var save = inUse ? Live : SaveOf(id);
        try { return new(id, name, inUse, Directory.Exists(save) ? CareerSave.Read(save) : null); }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return new(id, name, inUse, null, error.Message); }
    }

    // GRID's save goes into the career it belongs to, or into a new one. kept: the new one's name.
    private static State Keep(State state, string backup, out string? kept)
    {
        kept = null;
        if (!Directory.Exists(Live)) return state;
        if (state.InUse is { } id && ReadInfo(id) is not null)
        {
            // Complete beside the older copy first; that one then goes to the backup.
            var save = SaveOf(id);
            if (Same(Live, save)) return state;
            Clear(save + Fresh);
            CopyAll(Live, save + Fresh);
            if (Directory.Exists(save)) Directory.Move(save, Path.Combine(backup, "replaced"));
            Directory.Move(save + Fresh, save);
            return state;
        }
        kept = Unused(Look("", "", true).Save?.Driver);
        state = state with { InUse = Add(kept, Live) };
        WriteState(state);
        return state;
    }

    // GRID's save becomes a copy of source (null: none, so GRID starts a new career).
    private static void Put(State state, string backup, string? source, string? owner)
    {
        var change = new Change(DateTime.Now, backup, state.InUse);
        string fresh = Live + Fresh, old = Live + Old;
        Clear(fresh);
        Clear(old);
        if (source is not null) CopyAll(source, fresh);
        WriteState(state with { Doing = change, After = owner, Empty = source is null });
        try
        {
            if (Directory.Exists(Live)) Directory.Move(Live, old);
            if (source is not null) Directory.Move(fresh, Live);
        }
        catch
        {
            if (Directory.Exists(old) && !Directory.Exists(Live)) Directory.Move(old, Live);
            WriteState(state); // first: as long as the new save is there, Settled knows that it never took its place
            Clear(fresh);
            throw;
        }
        WriteState(new(owner, change));
        Clear(old);
    }

    // The state, after a change that was cut off is finished or taken back.
    private static State Settled()
    {
        var state = ReadState();
        if (state.Doing is not { } change || Running()) return state;
        string fresh = Live + Fresh, old = Live + Old;
        // Done when the old save was moved away and the new one, if there is one, is in its place. If not,
        // the old one goes back; it is still there when it was never moved.
        var done = state.Empty ? Directory.Exists(old) : !Directory.Exists(fresh);
        if (!done && Directory.Exists(old) && !Directory.Exists(Live)) Directory.Move(old, Live);
        state = done ? new(state.After, change) : new(state.InUse, state.Last);
        WriteState(state);
        Clear(fresh);
        Clear(old);
        return state;
    }

    // A folder with GRID's save as it is now; without one it stays empty. The one that Undo goes back to is not
    // among the older ones that go.
    private static string Backup(State state)
    {
        var folder = Path.Combine(Backups, DateTime.Now.ToString("yyyyMMdd-HHmmss-fff", CultureInfo.InvariantCulture));
        Directory.CreateDirectory(folder);
        if (Directory.Exists(Live)) CopyAll(Live, Path.Combine(folder, SaveName));
        foreach (var older in Directory.GetDirectories(Backups).OrderByDescending(d => d, StringComparer.Ordinal).Skip(BackupsKept))
            if (older != folder && !older.Equals(state.Last?.Backup, StringComparison.OrdinalIgnoreCase)) Clear(older); // the new one can look older: a clock that was set back
        return folder;
    }

    // --- The careers that are kept ---

    private static IEnumerable<(string Id, Info Info)> Kept() => !Directory.Exists(Root) ? []
        : Directory.GetDirectories(Root).Select(folder => (Id: Path.GetFileName(folder), Info: ReadInfo(Path.GetFileName(folder)))).Where(kept => kept.Info is not null).Select(kept => (kept.Id, kept.Info!));

    private static string Add(string name, string? source)
    {
        CheckName(name, "");
        var id = DateTime.Now.ToString("yyyyMMdd-HHmmss", CultureInfo.InvariantCulture) + "-" + Guid.NewGuid().ToString("N")[..6];
        try
        {
            Directory.CreateDirectory(FolderOf(id));
            if (source is not null) CopyAll(source, SaveOf(id));
            WriteInfo(FolderOf(id), new(name, DateTime.Now)); // last: without it the folder is no career
        }
        catch { Clear(FolderOf(id)); throw; }
        return id;
    }

    private static bool Taken(string name, string except) => Kept().Any(kept => kept.Id != except && kept.Info.Name.Equals(name, StringComparison.CurrentCultureIgnoreCase));
    private static void CheckName(string name, string except)
    {
        if (!ValidName(name)) throw new InvalidOperationException($"A name has 1 to {MaxName} characters.");
        if (Taken(name, except)) throw new InvalidOperationException($"There is a career called \"{name}\" already.");
    }
    // The driver's name, with a number when it is taken.
    private static string Unused(string? driver)
    {
        var name = ValidName(driver) ? driver! : "My career";
        for (var i = 1; ; i++)
        {
            var end = i == 1 ? "" : " " + i;
            var one = name[..Math.Min(name.Length, MaxName - end.Length)].TrimEnd() + end;
            if (!Taken(one, "")) return one;
        }
    }

    // --- Files ---

    private static void CopyAll(string source, string target)
    {
        foreach (var folder in Directory.GetDirectories(source, "*", SearchOption.AllDirectories).Prepend(source))
            Directory.CreateDirectory(Path.Combine(target, Path.GetRelativePath(source, folder)));
        foreach (var file in Directory.GetFiles(source, "*", SearchOption.AllDirectories))
        {
            var copy = Path.Combine(target, Path.GetRelativePath(source, file));
            File.Copy(file, copy, true);
            File.SetAttributes(copy, File.GetAttributes(copy) & ~FileAttributes.ReadOnly);
            using var written = new FileStream(copy, FileMode.Open, FileAccess.ReadWrite);
            written.Flush(true); // on the disk before what it was copied from may go
        }
        if (!Same(source, target)) throw new IOException($"The copy of {source} did not come out right. GRID's save was not changed.");
    }

    internal static bool Same(string a, string b)
    {
        if (!Directory.Exists(a) || !Directory.Exists(b)) return false;
        static List<string> Files(string folder) => [.. Directory.GetFiles(folder, "*", SearchOption.AllDirectories).Select(f => Path.GetRelativePath(folder, f)).Order(StringComparer.OrdinalIgnoreCase)];
        var names = Files(a);
        return names.SequenceEqual(Files(b), StringComparer.OrdinalIgnoreCase) && names.All(name => File.ReadAllBytes(Path.Combine(a, name)).AsSpan().SequenceEqual(File.ReadAllBytes(Path.Combine(b, name))));
    }

    // Only copies of the launcher's own making.
    private static void Clear(string folder)
    {
        try { if (Directory.Exists(folder)) Directory.Delete(folder, true); }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { }
    }

    private static Info? ReadInfo(string? id) => id is { Length: > 0 } && AppData.Read<Info>(Path.Combine(FolderOf(id), InfoName)) is { Name.Length: > 0 } info ? info : null;
    private static void WriteInfo(string folder, Info info) => WriteJson(Path.Combine(folder, InfoName), info);
    private static State ReadState() => AppData.Read<State>(StatePath) ?? new(null, null);
    private static void WriteState(State state) => WriteJson(StatePath, state);

    private static void WriteJson<T>(string file, T value) => SessionJournal.WriteAtomically(file, JsonSerializer.SerializeToUtf8Bytes(value, indented));
}
