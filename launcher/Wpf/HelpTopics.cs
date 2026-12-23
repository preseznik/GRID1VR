namespace GRID1VR.Wpf;

internal sealed record HelpTopic(string Id, string Title, Func<LauncherSettings, string> Text)
{
    public override string ToString() => Title;
}

// The instructions. A topic named like a page is that page's.
internal static class HelpTopics
{
    private static string Key(int key, int mods) => key == 0 ? "the key you choose under Controls" : $"**{new Shortcut(key, mods)}**";
    private static string Recentre(LauncherSettings s) => Key(s.RecenterKey, s.RecenterMods);
    private static string Panel(LauncherSettings s) => Key(s.PanelKey, 0);
    private static string Switch(LauncherSettings s) => Key(s.VrKey, s.VrMods);
    private static string Rate(LauncherSettings s) => Key(s.FpsKey, s.FpsMods);
    private static string Shot(LauncherSettings s) => Key(s.ShotKey, s.ShotMods);

    public static readonly IReadOnlyList<HelpTopic> All =
    [
        new("Start", "First drive", s => $"""
            - Start your headset's software on the PC and put the headset where you can reach it.
            - Click **Launch VR**. Steam starts by itself if it is not running.
            - GRID's menus are on a large screen ahead of you. Use them as you always do.
            - In the car the race is in 3D around you. Sit as you drive, look straight ahead and press {Recentre(s)}.
            - If the seat is not right, open the settings panel with {Panel(s)} and move it.
            - Quit GRID as usual. The launcher then puts the original files back.

            ## What GRID 1 VR changes
            While GRID runs from here, the game folder has two more files: the renderer, `d3d9.dll`, and its settings for this session. A few of GRID's graphics settings are changed for a VR session too. All of it is undone when GRID closes, also when you close the launcher first.
            Your saves are left alone, unless you change careers on the Career page yourself. GRID started from Steam is the game as it always was.
            """),
        new("Drive", "Drive", s => $"""
            **Race Driver: GRID** is where the game is on this PC. The launcher finds it in your Steam libraries. VR needs version 1.30 from Steam.

            **In the headset** lists your keys.

            **While GRID runs** is for every start from here, in VR and on the monitor.

            **On the monitor** is for playing without a headset. Launch on the monitor starts GRID on the monitor, and what you choose here is written into GRID's own settings first.

            **3D photos** are taken with {Shot(s)} while the race is in 3D. Each has both eyes side by side.
            """),
        new("Career", "Career", _ => """
            GRID keeps one career. Here you can have several: one for each driver in the house, or a second try without giving up the first.

            - **New career** adds one that has not started. GRID starts it when you use it and drive.
            - **Copy** keeps where you are now, to come back to later.
            - **Use this career** gives it to GRID. The career GRID had goes back into the list with everything you reached.

            Close GRID first: it keeps its save open while it runs.

            ## If you want one back
            **Undo** takes the last change back. Before every change GRID's save is also copied to the backups, and the newest 20 stay: see **Where they are kept**. A deleted career is in the Recycle Bin.
            """),
        new("Graphics", "Graphics", s => $"""
            Start with **Recommend for this PC**. Drive in VR for a minute first, so that there is something to go by. It sets the resolution and quality from how that drive ran. Undo puts yours back.

            ## If it does not run smoothly
            Press {Rate(s)} in the car to see the frame rate. It should stay at your headset's own rate, 72, 80 or 90 for most.
            - Limited by the graphics card: lower the resolution per eye, then the antialiasing.
            - Limited by the processor: lower the graphics quality, and race against fewer cars. A lower resolution does not help here.

            ## For VR only
            These settings are used in a VR session and do not change how GRID looks on the monitor.
            """),
        new("Cockpit", "Cockpit", s => $"""
            ## Seat
            Look straight ahead and press {Recentre(s)}. If you sit too low, too far back or to one side after that, hold **Ctrl** and use the numpad: 8 and 2 move you forward and back, 4 and 6 to the sides, 9 and 3 up and down, and 5 puts the seat back. The settings panel, {Panel(s)}, does the same.
            Each car keeps its own seat. A car you never moved uses the last one you set for all cars, or GRID's.

            ## Steering wheel
            GRID's steering wheel turns less than most real ones. **Turns as far as your own wheel** matches the two: set the rotation to what your wheel's own software says. With a controller, leave it off.

            ## If you feel unwell
            Leave **Steady camera** and **Keep the horizon level** on, and **Outside cameras in 3D too** off. Take a break as soon as you notice it. It gets easier over the first days.

            ## Race HUD and menu screen
            Both are panels in the room around you. Set their distance and size here, or in the settings panel while you look at them. Parts of the race HUD you do not need can be left out in VR; on the monitor it stays whole.
            """),
        new("Controls", "Controls", s => $"""
            The keys here work while GRID runs in VR. Click one and press the key you want for it. Recentre and the switch between 3D and the flat screen can have a button on your wheel or controller as well.

            ## The settings panel
            Open it with {Panel(s)}, or with a button on an Xbox controller. The arrow keys or the D-pad choose a line and change it. Enter or A saves, Esc or B leaves it as it was.

            ## Force feedback and rumble
            **Wheel weight** is how hard your wheel pulls and how heavy it turns, **Wheel vibration** the kerbs, bumps and impacts. If the wheel's own software clips the strongest forces, set the weight lower. **Controller rumble** makes the weak parts of GRID's rumble stronger. GRID's own setting for vibration has to be on.

            ## Wheel, pedals and gears
            They are set up in GRID, under Options.
            """),
        new("System", "System", _ => """
            ## Headset software
            GRID is a 32-bit game and needs the 32-bit part of your headset's OpenXR software. **OpenXR (system default)** uses the one Windows is set to. If VR does not start with it, choose yours by name:
            - Virtual Desktop: VDXR
            - Quest with a cable or Air Link: Meta Quest Link, or SteamVR
            - Index, Vive, Pimax and Windows Mixed Reality: SteamVR

            ## OpenXR add-ons
            Tools such as ReShade or OBS Mirror load themselves into every VR program, and some of them stop older games. Untick one to keep it out of GRID. Other programs keep it.

            ## Settings profiles
            A profile keeps the settings of the Graphics, Cockpit and Controls pages, for another headset or another driver.
            """),
        new("Trouble", "If something goes wrong", s => $"""
            ## GRID runs on the monitor only
            The launcher says why when GRID closes. Most often the headset was not connected, or its software was not running. Then try another headset software under System.

            ## The picture is off to one side
            Look straight ahead and press {Recentre(s)}.

            ## GRID closes or looks wrong
            Under System, turn off the OpenXR add-ons for GRID. Then lower the resolution and antialiasing under Graphics: when the graphics card runs out of memory, GRID closes.

            ## Another mod is in the way
            GRID 1 VR needs the place of `d3d9.dll` in the game folder. If another mod has put its own there, move that file out while you play in VR.

            ## After a crash or a power cut
            Click **Restore original files**, or launch again, which does it first.

            ## Reporting a problem
            Open logs shows the newest session. Attach `launcher.log`, `proxy.log` and, after a crash, the `.dmp` file.
            """),
        new("New", "What's new", _ => Changelog.Read() is { } text ? Trimmed(text) : "The list of changes is missing next to GRID1VR.exe."),
        new("About", "About", _ => $"""
            GRID 1 VR {Updates.CurrentVersion}{(Updates.Commit.Length > 0 ? $" ({Updates.Commit})" : "")}

            Plays Race Driver: GRID (Codemasters, 2008) in a VR headset. It is a free mod by fans, and has nothing to do with Codemasters or EA. You need your own copy of the game.

            It uses the OpenXR loader by the Khronos Group (Apache License 2.0) and MinHook by Tsuda Kageyu (BSD 2-Clause License). Their licences are in the `licenses` folder next to GRID1VR.exe.
            """),
    ];

    // Without the file's own title.
    private static string Trimmed(string text) => text.StartsWith("# ", StringComparison.Ordinal) && text.IndexOf('\n') is var end and > 0 ? text[(end + 1)..].TrimStart() : text;
}
