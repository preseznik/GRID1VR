using System.Globalization;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Xml;
using System.Xml.Linq;

namespace GRID1VR;

// One control set in the launcher, in GRID's own names (ControlNames.cs): what it does, the device it
// is on and its key, button or axis. An axis: how it is read, the share of its way that does nothing,
// and the share at which it is fully there.
internal sealed record DrivingBinding
{
    public string Action { get; init; } = "";
    public string Device { get; init; } = "";
    public string Input { get; init; } = "";
    public string Reads { get; init; } = ControlNames.Pedal;
    public decimal DeadZone { get; init; }
    public decimal Saturation { get; init; } = 1;
    [JsonIgnore] public bool Keyboard => Device == ControlNames.Keyboard;
    [JsonIgnore] public bool Xbox => Device == ControlNames.Xbox;
    [JsonIgnore] public bool IsAxis => !Keyboard && ControlNames.IsAxis(Input);
}

// Actions that are set together, and what the wizard says before it goes on to them.
internal sealed record DrivingGroup(string Name, string About, string[] Actions);

// The driving controls set in the launcher. GRID reads its controls from ActionMap\*.xml, a map for
// each kind of device it knew in 2008. A session gets copies of those files with these controls in
// them (SessionFiles); the game's own stay as they are.
internal sealed class DrivingControls
{
    public bool Enabled { get; set; }
    public List<DrivingBinding> Bindings { get; set; } = [];

    public static readonly DrivingGroup[] Groups =
    [
        new("Driving", "", ["Steer Left", "Steer Right", "Accelerate", "Brake", "Hand Brake", "Gear Up", "Gear Down"]),
        new("Shifter", "For a lever with a place for every gear. GRID drives with it when its gears are set to manual.", ["Gear 1", "Gear 2", "Gear 3", "Gear 4", "Gear 5", "Gear 6", "Gear Reverse"]),
        new("Views", "Change the camera, look around, Flashback and pause. In a replay, Flashback takes you back into the race, and the pedals rewind and fast forward.", ["Change View", "Look Back", "Look Left", "Look Right", "Instant Replay", "Pause"]),
        new("Menus", "GRID's menus from the wheel, so your hands stay on it. In a replay, Select pauses and Back leaves it.", ["Menu Up", "Menu Down", "Menu Left", "Menu Right", "Menu Select", "Menu Back", "Menu Button3", "Menu Button4"]),
    ];
    public static readonly string[] Actions = [.. Groups.SelectMany(g => g.Actions)];
    public static string Label(string action) => action switch
    {
        "Steer Left" => "Steer left", "Steer Right" => "Steer right", "Hand Brake" => "Handbrake", "Gear Up" => "Gear up", "Gear Down" => "Gear down",
        "Gear 1" => "1st gear", "Gear 2" => "2nd gear", "Gear 3" => "3rd gear", "Gear 4" => "4th gear", "Gear 5" => "5th gear", "Gear 6" => "6th gear", "Gear Reverse" => "Reverse gear",
        "Change View" => "Change camera", "Look Back" => "Look back", "Look Left" => "Look left", "Look Right" => "Look right", "Instant Replay" => "Flashback",
        "Menu Up" => "Up", "Menu Down" => "Down", "Menu Left" => "Left", "Menu Right" => "Right", "Menu Select" => "Select", "Menu Back" => "Back", "Menu Button3" => "X button", "Menu Button4" => "Y button",
        _ => action,
    };

    // ---- On disk

    private static readonly JsonSerializerOptions Json = new() { WriteIndented = true };
    private static string FilePath => Path.Combine(AppData.Root, "driving-controls.json");
    private static string SetsFolder => Path.Combine(AppData.Root, "driving-sets");

    public static DrivingControls Load() => Read(FilePath) ?? new();
    public void Save() => SessionJournal.WriteAtomically(FilePath, JsonSerializer.SerializeToUtf8Bytes(this, Json));

    private static DrivingControls? Read(string path)
    {
        if (AppData.Read<DrivingControls>(path) is not { } controls) return null;
        controls.Bindings = [.. controls.Bindings.Where(Valid)];
        return controls;
    }

    // Saved sets: one for each wheel or driver.
    public static List<string> Sets() => Directory.Exists(SetsFolder)
        ? [.. Directory.GetFiles(SetsFolder, "*.json").Select(f => Path.GetFileNameWithoutExtension(f)).Where(SettingsProfiles.ValidName).Order(StringComparer.CurrentCultureIgnoreCase)] : [];
    public void SaveSet(string name) => SessionJournal.WriteAtomically(SetPath(name), JsonSerializer.SerializeToUtf8Bytes(this, Json));
    public static DrivingControls? LoadSet(string name) => Read(SetPath(name));
    public static void DeleteSet(string name) => File.Delete(SetPath(name));
    private static string SetPath(string name) => SettingsProfiles.ValidName(name) ? Path.Combine(SetsFolder, name + ".json") : throw new IOException($"\"{name}\" is not a name for a set.");

    public static bool Valid(DrivingBinding? b)
    {
        if (b is null || !Actions.Contains(b.Action) || b.Device.Length is 0 or > 260 || b.Device.Any(char.IsControl) || !ControlNames.Reads.Contains(b.Reads) || AxisProblem(b) is not null) return false;
        return b.Keyboard ? ControlNames.VirtualKeyOf(b.Input) != 0
            : ControlNames.AxisIndex(b.Xbox, b.Input) >= 0 || ControlNames.ButtonIndex(b.Xbox, b.Input) >= 0 || !b.Xbox && ControlNames.HatOf(b.Input) is not null;
    }
    public static string? AxisProblem(DrivingBinding b) =>
        b.DeadZone is < 0 or > .9m ? "The dead zone can be up to 90%." : b.Saturation is < .1m or > 1 ? "Full can be reached from 10% on."
        : b.DeadZone >= b.Saturation ? "The dead zone has to end before full is reached." : null;

    // ---- The bindings

    public IEnumerable<DrivingBinding> Of(string action, bool keyboard) => Bindings.Where(b => b.Action == action && b.Keyboard == keyboard);

    // An action has one key and one input of a wheel or controller. keep: beside what it has already.
    public void Assign(DrivingBinding binding, bool keep = false)
    {
        Bindings.RemoveAll(b => b.Action == binding.Action && b.Keyboard == binding.Keyboard && (!keep || b.Device == binding.Device && b.Input == binding.Input && b.Reads == binding.Reads));
        Bindings.Add(binding);
    }
    public void Remove(string action, bool keyboard) => Bindings.RemoveAll(b => b.Action == action && b.Keyboard == keyboard);

    // What is wrong with them, for the player.
    public IEnumerable<string> Problems()
    {
        // In a race and in the menus an input may do two different things.
        foreach (var same in Bindings.GroupBy(b => (b.Device, b.Input, Side: b.IsAxis ? b.Reads : "", Menu: b.Action.StartsWith("Menu ", StringComparison.Ordinal))).Where(g => g.Select(b => b.Action).Distinct().Count() > 1))
            yield return $"{Describe(same.First())} is used for more than one: {string.Join(", ", same.Select(b => Label(b.Action)).Distinct())}.";
        foreach (var (one, other) in new[] { ("Steer Left", "Steer Right"), ("Steer Right", "Steer Left") })
            if (Bindings.Any(b => b.Action == one && b.IsAxis) && Bindings.All(b => b.Action != other)) yield return $"{Label(other)} is not set.";
    }

    public static string Describe(DrivingBinding b) => b.Keyboard ? ControlNames.Label(b) : $"{ControlNames.DeviceLabel(b.Device)}, {ControlNames.Label(b)}";

    // The devices they need that are not connected now. GRID knows a device by its name, whatever port it is in.
    public List<string> Missing(IEnumerable<Controller> connected)
    {
        var names = connected.Select(c => c.GridName).ToHashSet(StringComparer.OrdinalIgnoreCase);
        return [.. Bindings.Where(b => !b.Keyboard && !names.Contains(b.Device)).Select(b => ControlNames.DeviceLabel(b.Device)).Distinct()];
    }

    // The connected wheel that does nothing in GRID: GRID has no file for it, and it is set up neither here nor in
    // GRID's options. "" when there is none, or when GRID listens to another wheel. known: KnownToGrid.
    public string Unknown(IEnumerable<Controller> connected, IReadOnlyCollection<string> known)
    {
        var wheels = connected.Where(c => c.Wheel).Select(c => c.Name).ToList();
        return known.Count == 0 || Enabled && Bindings.Any(b => !b.Keyboard) || wheels.Any(w => known.Contains(w, StringComparer.OrdinalIgnoreCase)) ? "" : wheels.FirstOrDefault() ?? "";
    }
    // The devices GRID listens to without the launcher. None when its files cannot be read.
    public static IReadOnlyCollection<string> KnownToGrid(string game)
    {
        try
        {
            if (OwnScheme() is null && game.Length == 0) return []; // no folder chosen yet
            return OwnScheme() is { } own ? [.. own.Descendants("Axis").Select(a => (string?)a.Attribute("deviceName") ?? "").Distinct()] : [.. Maps(game, Load(game, PathsFile)).Select(m => DeviceOf(m.Map)).Distinct()];
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or XmlException or InvalidOperationException) { return []; }
    }

    // ---- The steering: GRID is at full lock at the saturation, a share of the wheel's way to one side

    // Both directions on one axis, which is a wheel's; null for a stick, buttons or keys.
    public (DrivingBinding Left, DrivingBinding Right)? Wheel()
    {
        var left = Bindings.LastOrDefault(b => b.Action == "Steer Left" && b is { IsAxis: true, Xbox: false });
        var right = Bindings.LastOrDefault(b => b.Action == "Steer Right" && b.Device == left?.Device && b.Input == left?.Input);
        return left is not null && right is not null ? (left, right) : null;
    }
    // In degrees from lock to lock of a wheel that turns this far.
    public int FullLock(int rotation) => Wheel() is { } wheel ? (int)Math.Round(wheel.Left.Saturation * rotation) : 0;
    public void SetFullLock(int degrees, int rotation)
    {
        if (Wheel() is not { } wheel) return;
        var share = Math.Clamp(Math.Round((decimal)degrees / rotation, 3), Math.Max(.1m, Math.Max(wheel.Left.DeadZone, wheel.Right.DeadZone) + .01m), 1);
        foreach (var binding in new[] { wheel.Left, wheel.Right }) Bindings[Bindings.IndexOf(binding)] = binding with { Saturation = share };
    }

    // The dead zones and saturations GRID does not take from its files with the controls: when a race starts it puts
    // those of the player's profile there, on every axis of these four. The renderer puts back what was set
    // here (src/wheel_input.cpp).
    public string FromProfile() => !Enabled ? "" : string.Join(";", Bindings.Where(b => Valid(b) && b.IsAxis && b.Action is "Steer Left" or "Steer Right" or "Accelerate" or "Brake")
        .Select(b => string.Join("|", b.Action, b.Device, b.Input, b.Reads, Share(b.DeadZone), Share(b.Saturation))));

    // ---- GRID's files for a session

    private const string Folder = "ActionMap", PathsFile = Folder + @"\actionMapPaths.xml", OwnMap = Folder + @"\grid1vr_controls.xml", SchemeFile = Folder + @"\grid1vr_scheme.xml";
    private const string Pattern = "Logitech G25 Racing Wheel USB"; // the fullest of GRID's wheel maps, the pattern for a wheel it does not know

    // The files, by their names in the game folder, and a line about each for the log. Null when these
    // controls are off or empty.
    public Dictionary<string, string>? SessionFiles(string game, List<string> notes)
    {
        var bindings = Bindings.Where(Valid).ToList();
        if (!Enabled || bindings.Count == 0) return null;
        var files = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var fits = true;
        try
        {
            var paths = Load(game, PathsFile);
            var maps = Maps(game, paths);
            var controllers = bindings.Where(b => !b.Keyboard).ToList();
            var steering = (controllers.FirstOrDefault(b => b.Action.StartsWith("Steer", StringComparison.Ordinal)) ?? controllers.FirstOrDefault())?.Device;

            // GRID takes from its files the keyboard's keys and what belongs to one controller, and only as long
            // as the player has not set controls in GRID's options. For more than that it gets a whole scheme
            // (src/own_controls.cpp): what it has without the launcher, with these controls in it.
            var own = OwnScheme();
            var devices = controllers.Select(b => b.Device).Distinct(StringComparer.OrdinalIgnoreCase).Count();
            if (own is not null || devices > 1)
            {
                var scheme = own ?? Usual(maps, steering);
                Fill(scheme, bindings);
                if (Compact(scheme) is { } text) files[SchemeFile] = text;
                else fits = false;
                notes.Add($"Controls: {bindings.Count} in a scheme for {devices} controller(s){(own is null ? "" : ", with the player's own from GRID's options")}.");
            }

            // The same in GRID's files, which it goes by until a career is loaded.
            foreach (var (file, map) in maps.Where(m => string.Equals(DeviceOf(m.Map), steering, StringComparison.OrdinalIgnoreCase)))
            {
                Fill(map, bindings);
                files[file] = Text(map);
                notes.Add($"Controls: {bindings.Count} in {file}, for {steering}.");
            }
            if (steering is not null && !maps.Any(m => string.Equals(DeviceOf(m.Map), steering, StringComparison.OrdinalIgnoreCase)))
            {
                var map = new XDocument(maps.First(m => DeviceOf(m.Map) == Pattern).Map);
                map.Root!.SetAttributeValue("deviceType", steering);
                map.Root.SetAttributeValue("schemeType", steering);
                foreach (var axis in map.Descendants("Axis").Where(a => (string?)a.Attribute("deviceName") != ControlNames.Keyboard).ToList())
                {
                    if (axis.ElementsBeforeSelf("Axis").Any() || axis.ElementsAfterSelf("Axis").Any()) { axis.Remove(); continue; }
                    axis.SetAttributeValue("axisName", "unmapped");
                    axis.SetAttributeValue("deviceName", steering);
                }
                Fill(map, bindings);
                files[OwnMap] = Text(map);
                var last = paths.Root!.Elements("xml").Last();
                last.AddAfterSelf(new XText("\r\n    "), new XElement(last.Name, last.Attributes().Select(a => a.Name == "filename" ? new XAttribute(a.Name, OwnMap.Replace('\\', '/').ToLowerInvariant()) : a)));
                files[PathsFile] = Text(paths);
                notes.Add($"Controls: {bindings.Count} in a map of their own for {steering}, which GRID has none for.");
            }
            var keys = bindings.Where(b => b.Keyboard).ToList();
            foreach (var (file, map) in maps.Where(m => keys.Count > 0 && DeviceOf(m.Map) == ControlNames.Keyboard))
            {
                Fill(map, keys);
                files[file] = Text(map);
                notes.Add($"Controls: {keys.Count} key(s) in {file}.");
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or XmlException or InvalidOperationException)
        {
            throw new IOException($"GRID's files with its controls could not be read ({error.Message}). Turn off the launcher's own controls, or repair GRID's files (Steam can check them).", error);
        }
        if (!fits) throw new IOException("GRID has no room for so many controls. Take some of them out under Controls.");
        return files.Count > 0 ? files : null;
    }

    // GRID's own, one for each device it knows.
    private static List<(string File, XDocument Map)> Maps(string game, XDocument paths)
    {
        var maps = new List<(string File, XDocument Map)>();
        foreach (var file in paths.Root!.Elements("xml").Select(e => ((string?)e.Attribute("filename") ?? "").Replace('/', '\\')))
            if (file.Length > 0 && File.Exists(SessionJournal.CheckRelative(game, file)) && Load(game, file) is { Root.Name.LocalName: "ActionMap" } map) maps.Add((file, map));
        return maps;
    }
    private static string DeviceOf(XDocument map) => (string?)map.Root!.Attribute("deviceType") ?? "";

    // The scheme the player made in GRID's options, if it is the one in use there. A record of GRID's save has
    // it as XML, and after that the name of the scheme in use.
    private const string SchemeRecord = "GTEHXOSJZ", OwnName = "customScheme";
    private const int SchemeRoom = 0x4400, NameRoom = 0x20;
    private static XDocument? OwnScheme()
    {
        try
        {
            if (!Directory.Exists(Careers.Live) || new DirectoryInfo(Careers.Live).GetFiles(SchemeRecord, SearchOption.AllDirectories).MaxBy(file => file.LastWriteTimeUtc) is not { } record) return null;
            var content = CareerSave.Content(File.ReadAllBytes(record.FullName), SchemeRoom + NameRoom);
            static string Until0(ReadOnlySpan<byte> text) => Encoding.UTF8.GetString(text.IndexOf((byte)0) is >= 0 and var end ? text[..end] : text);
            if (content.Length < SchemeRoom + NameRoom || Until0(content.AsSpan(SchemeRoom, NameRoom)) != OwnName) return null;
            return XDocument.Parse(Until0(content.AsSpan(0, SchemeRoom))) is { Root.Name.LocalName: "ActionMap" } scheme ? scheme : null;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException or XmlException) { return null; }
    }

    // What GRID puts together from its files: the keyboard's map, and what is the controller's in its own.
    private static XDocument Usual(List<(string File, XDocument Map)> maps, string? steering)
    {
        var scheme = new XDocument(maps.First(m => DeviceOf(m.Map) == ControlNames.Keyboard).Map);
        foreach (var action in maps.FirstOrDefault(m => string.Equals(DeviceOf(m.Map), steering, StringComparison.OrdinalIgnoreCase)).Map?.Root!.Elements("Action") ?? [])
        {
            var name = (string?)action.Attribute("actionName");
            var place = scheme.Root!.Elements("Action").FirstOrDefault(a => (string?)a.Attribute("actionName") == name);
            if (place is null) scheme.Root.Add(place = new XElement("Action", new XAttribute("actionName", name ?? "")));
            place.Add(action.Elements("Axis").Where(axis => (string?)axis.Attribute("deviceName") != ControlNames.Keyboard).Select(axis => new XElement(axis)));
        }
        return scheme;
    }

    // All that GRID knows, in its order.
    private static readonly string[] AllActions =
    [
        "Accelerate", "Brake", "Hand Brake", "Steer Left", "Steer Right", "Change View", "Gear Up", "Gear Down", "Look Left", "Look Right", "Look Up", "Look Down", "Look Back", "Pause", "Boost", "Instant Replay",
        "Gear 1", "Gear 2", "Gear 3", "Gear 4", "Gear 5", "Gear 6", "Gear Reverse",
        "Replay Rewind", "Replay Fast Forward", "Replay Pause", "Replay Next Camera", "Replay Prev Camera", "Replay Jump In", "Replay Next Lap", "Replay Previous Lap", "Replay Save", "Replay Exit",
        "Menu Left", "Menu Right", "Menu Up", "Menu Down", "Menu Select", "Menu Back", "Menu Button3", "Menu Button4", "Menu Start Button", "Menu Back Button",
        "Fe View Tweak Left", "Fe View Tweak Right", "Fe View Tweak Up", "Fe View Tweak Down", "Temp Left Shoulder", "Temp Right Shoulder",
    ];

    // The garage's camera, then a replay's: GRID can be played without them, or from its menus.
    private static readonly string[][] Spare =
    [
        ["Fe View Tweak Left", "Fe View Tweak Right", "Fe View Tweak Up", "Fe View Tweak Down", "Temp Left Shoulder", "Temp Right Shoulder"],
        ["Replay Next Lap", "Replay Previous Lap", "Replay Save"], ["Replay Next Camera", "Replay Prev Camera"], ["Replay Rewind", "Replay Fast Forward", "Replay Pause"], ["Replay Jump In"], ["Replay Exit"],
    ];

    // A scheme the way GRID writes it into a save: every action, also one without a control. In a race GRID looks
    // each of them up and crashes over one that is not there. Null: it is longer than GRID has room for.
    private static string? Compact(XDocument scheme)
    {
        var actions = scheme.Root!.Elements("Action").ToLookup(a => (string?)a.Attribute("actionName"));
        XElement Action(string name, bool leaveOut)
        {
            var axes = actions[name].Elements("Axis").Where(axis => !leaveOut && (string?)axis.Attribute("axisName") is not (null or "unmapped")).ToList();
            if (axes.Count == 0) axes.Add(new XElement("Axis", new XAttribute("axisName", "unmapped"), new XAttribute("deviceName", ControlNames.Keyboard), new XAttribute("baseCalibration", ControlNames.Pedal)));
            return new XElement("Action", new XAttribute("actionName", name), axes);
        }
        // Too long: without what is missed least, one after the other. The way out of a replay goes last.
        for (var left = 0; left <= Spare.Length; ++left)
            if ("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>" + new XElement("ActionMap", AllActions.Select(name => Action(name, Spare[..left].Any(names => names.Contains(name))))).ToString(SaveOptions.DisableFormatting) is var text && Encoding.UTF8.GetByteCount(text) < SchemeRoom) return text;
        return null;
    }

    private static XDocument Load(string game, string file) => XDocument.Parse(File.ReadAllText(SessionJournal.CheckRelative(game, file)), LoadOptions.PreserveWhitespace);
    private static string Text(XDocument map) => (map.Declaration is { } line ? line + "\r\n" : "") + map.ToString(SaveOptions.DisableFormatting);

    // These controls in the place of the map's own; what they leave out stays, also a map's own keys
    // for an action that only got a button.
    private static void Fill(XDocument map, List<DrivingBinding> bindings)
    {
        var pedals = InReplays.Where(r => r.Pedal).ToDictionary(r => r.To, r => On(map, r.From).Select(axis => new XElement(axis)).ToList());
        foreach (var action in bindings.GroupBy(b => b.Action))
        {
            var element = map.Root!.Elements("Action").FirstOrDefault(a => (string?)a.Attribute("actionName") == action.Key);
            if (element is null) map.Root.Add(element = new XElement("Action", new XAttribute("actionName", action.Key)), new XText("\r\n"));
            var keys = action.Any(b => b.Keyboard) ? [] : element.Elements("Axis").Where(a => (string?)a.Attribute("deviceName") == ControlNames.Keyboard && (string?)a.Attribute("axisName") != "unmapped").ToList();
            var buttons = action.All(b => b.Keyboard) ? element.Elements("Axis").Where(a => (string?)a.Attribute("deviceName") != ControlNames.Keyboard).ToList() : [];
            element.ReplaceNodes(action.Select(Axis).Concat(buttons).Concat(keys).SelectMany(axis => new object[] { new XText("\r\n\t\t"), axis }).Append(new XText("\r\n\t")));
        }
        // What an input did before in the same place, in a race or in the menus, it does no longer.
        foreach (var element in map.Root!.Elements("Action"))
        {
            var name = (string?)element.Attribute("actionName") ?? "";
            foreach (var axis in element.Elements("Axis").Where(a => bindings.Any(b => b.Action != name && Place(b.Action) == Place(name) && Uses(a, b)) && !bindings.Any(b => b.Action == name && Uses(a, b))).ToList())
            {
                if (axis.ElementsBeforeSelf("Axis").Any() || axis.ElementsAfterSelf("Axis").Any()) axis.Remove();
                else axis.SetAttributeValue("axisName", "unmapped");
            }
        }
        FillReplays(map, pedals);
    }

    // In a replay and a Flashback GRID goes by actions of their own. For a wheel its files have only the F keys and Esc for
    // most of them, and the pedals only of the wheels it knows. So what is on a control in the race or in the menus is there
    // what fits it, unless that control does something else in a replay already. The first ones matter most.
    private static readonly (string From, string To, bool Pedal)[] InReplays =
    [
        ("Menu Back", "Replay Exit", false), ("Instant Replay", "Replay Jump In", false), ("Menu Select", "Replay Pause", false),
        ("Accelerate", "Replay Fast Forward", true), ("Brake", "Replay Rewind", true), ("Look Left", "Replay Prev Camera", false), ("Look Right", "Replay Next Camera", false),
    ];
    private const decimal PedalAtRest = .1m; // a pedal that does not come back all the way must not rewind the film
    // pedals: what was on the pedals before, for each action of a replay. GRID has the same there, and that goes with them.
    private static void FillReplays(XDocument map, Dictionary<string, List<XElement>> pedals)
    {
        foreach (var (from, to, _) in InReplays.Where(r => r.Pedal))
            foreach (var axis in On(map, to).Where(axis => pedals[to].Any(old => Same(axis, old) && !On(map, from).Any(now => Same(now, old)))).ToList()) axis.Remove();
        foreach (var (from, to, pedal) in InReplays)
        {
            var taken = map.Root!.Elements("Action").Select(a => (string?)a.Attribute("actionName") ?? "").Where(name => Place(name) == "Replay ").SelectMany(name => On(map, name)).ToList();
            var added = On(map, from).Where(axis => !taken.Any(other => Same(axis, other)) && (pedal || !ControlNames.IsAxis((string?)axis.Attribute("axisName") ?? ""))).Select(axis => new XElement(axis)).ToList(); // a stick is moved too easily for the others
            if (added.Count == 0) continue;
            foreach (var axis in added.Where(axis => axis.Attribute("deadZone") is not null))
                axis.SetAttributeValue("deadZone", Share(Math.Max(Share(axis, "deadZone", 0), Math.Min(PedalAtRest, Share(axis, "saturation", 1) / 2))));
            var action = map.Root!.Elements("Action").FirstOrDefault(a => (string?)a.Attribute("actionName") == to);
            if (action is null) map.Root.Add(action = new XElement("Action", new XAttribute("actionName", to)), new XText("\r\n"));
            action.ReplaceNodes(added.Concat(On(map, to, keys: true)).SelectMany(axis => new object[] { new XText("\r\n\t\t"), new XElement(axis) }).Append(new XText("\r\n\t")).ToList());
        }
    }
    // What is on an action, of the controllers or with the keyboard's keys.
    private static List<XElement> On(XDocument map, string action, bool keys = false) =>
        [.. map.Root!.Elements("Action").Where(a => (string?)a.Attribute("actionName") == action).Elements("Axis").Where(a => (string?)a.Attribute("axisName") is not (null or "unmapped") && (keys || (string?)a.Attribute("deviceName") != ControlNames.Keyboard))];
    private static bool Same(XElement one, XElement other) =>
        (string?)one.Attribute("axisName") == (string?)other.Attribute("axisName") && string.Equals((string?)one.Attribute("deviceName"), (string?)other.Attribute("deviceName"), StringComparison.OrdinalIgnoreCase)
        && SameSide((string?)one.Attribute("baseCalibration"), (string?)other.Attribute("baseCalibration"));
    private static decimal Share(XElement axis, string name, decimal usual) => decimal.TryParse((string?)axis.Attribute(name), NumberStyles.Float, CultureInfo.InvariantCulture, out var value) ? value : usual;
    private static string Place(string action) => new[] { "Menu ", "Replay ", "Text Entry ", "Fe ", "Temp " }.FirstOrDefault(p => action.StartsWith(p, StringComparison.Ordinal)) ?? "";
    // The two sides of an axis are two inputs; a pedal is all of it.
    private static bool Uses(XElement axis, DrivingBinding b) =>
        (string?)axis.Attribute("axisName") == b.Input && string.Equals((string?)axis.Attribute("deviceName"), b.Device, StringComparison.OrdinalIgnoreCase)
        && (!b.IsAxis || SameSide((string?)axis.Attribute("baseCalibration"), b.Reads));
    private static bool SameSide(string? one, string? other) => one == other || one is ControlNames.Pedal or ControlNames.PedalInverted || other is ControlNames.Pedal or ControlNames.PedalInverted;
    private static XElement Axis(DrivingBinding b)
    {
        var axis = new XElement("Axis", new XAttribute("axisName", b.Input), new XAttribute("deviceName", b.Device), new XAttribute("baseCalibration", b.Reads));
        if (b.IsAxis) axis.Add(new XAttribute("deadZone", Share(b.DeadZone)), new XAttribute("saturation", Share(b.Saturation)));
        return axis;
    }
    private static string Share(decimal value) => value.ToString("0.0##", CultureInfo.InvariantCulture);
}
