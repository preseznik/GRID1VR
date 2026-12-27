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
            - Click **Launch VR**. If your GRID is from Steam, Steam starts by itself.
            - GRID's menus are on a large screen ahead of you, or around you if you turn on **Menus in 3D** on the Cockpit page. Use them as you always do.
            - In the car the race is in 3D around you. As it starts, straight ahead is where you look at that moment. To set it again, sit as you drive, look straight ahead and press {Recentre(s)}.
            - If the seat is not right, open the settings panel with {Panel(s)} and move it.
            - Quit GRID as usual. The launcher then puts the original files back.

            ## What GRID 1 VR changes
            While GRID runs from here, the game folder has two more files: the renderer, `d3d9.dll`, and its settings for this session. A few of GRID's graphics settings are changed for a VR session too. All of it is undone when GRID closes, also when you close the launcher first.
            Your saves are left alone, unless you change careers on the Career page yourself. GRID started without GRID 1 VR is the game as it always was.
            """),
        new("Drive", "Drive", s => $"""
            **Race Driver: GRID** is where the game is on this PC. The launcher looks in your Steam libraries and where GRID's own setup puts it. If it is somewhere else, choose the folder.

            VR needs version 1.30. An older one becomes that with the official patch 1.3. VR is tested with GRID from Steam; a copy from a disc or another store should work too.

            **Where GRID starts**: at its menus, or straight in a race of its Race Day, in VR and on the monitor. The lists have what your career has opened there, by GRID's own names. **As in GRID** leaves the difficulty as you last set it in the game. When you leave the race, GRID closes.

            **In the headset** lists your keys.

            **While GRID runs** is for every start from here, in VR and on the monitor. With **Pause when you take the headset off** a race in VR waits for you, and goes on three seconds after you have the headset on again. To drive on without it, press your pause button, **Esc** on the keyboard. A race against people online does not wait.

            **On the monitor** is for playing without a headset. Launch on the monitor starts GRID on the monitor, and what you choose here is written into GRID's own settings first. As long as you drive, with a wheel or a controller too, Windows does not turn the monitor off.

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
            - Limited by the graphics card: lower the resolution per eye, then the antialiasing. With **Advanced** on, a smaller **Field of view** helps too.
            - Limited by the processor: lower the graphics quality, and race against fewer cars. A lower resolution does not help here.

            ## For VR only
            These settings are used in a VR session and do not change how GRID looks on the monitor.
            """),
        new("Cockpit", "Cockpit", s => $"""
            ## What is in 3D
            The race from the cockpit, the bonnet and the bumper, and replays: there you stand beside the track or ride on the car, as GRID changes its cameras. The rest is on the flat screen. {Switch(s)} puts everything there, and back.

            Under **View** you choose what else is in 3D:
            - **Menus in 3D**: you are in GRID's garage. A page near you comes to you. For one farther away it is dark for a moment, and you are there.
            - **Chase cameras in 3D too**: they move without you, which can be uncomfortable.

            GRID's films are always on the flat screen.

            ## Seat
            Look straight ahead and press {Recentre(s)}. If you sit too low, too far back or to one side after that, hold **Ctrl** and use the numpad: 8 and 2 move you forward and back, 4 and 6 to the sides, 9 and 3 up and down, and 5 puts the seat back. The settings panel, {Panel(s)}, does the same.
            Each car keeps its own seat. A car you never moved uses the last one you set for all cars, or GRID's.

            ## Steering wheel
            GRID's steering wheel turns less than most real ones. **Turns as far as your own wheel** makes it stand as yours does, degree for degree: set the rotation to what your wheel's own software says. With a controller it turns as GRID turns it.

            ## If you feel unwell
            Leave **Steady camera** and **Keep the horizon level** on, and **Chase cameras in 3D too** off. If it happens in replays or menus, turn **Replays in 3D** or **Menus in 3D** off as well. Take a break as soon as you notice it. It gets easier over the first days.

            ## Race HUD and menu screen
            Both are panels in the room around you. Set their distance and size here, or in the settings panel while you look at them. Parts of the race HUD you do not need can be left out in VR; on the monitor it stays whole.

            ## Sound
            **Sounds stay in place** is for headphones, the headset's own too: they turn with your head, and what you hear would turn along. Loudspeakers in the room do not. If you listen through those, turn it off, or the sounds move the wrong way.
            """),
        new("Controls", "Controls", s => $"""
            The keys here work while GRID runs in VR. Click one and press the key you want for it. Recentre and the switch between 3D and the flat screen can have a button on your wheel or controller as well.

            ## The settings panel
            Open it with {Panel(s)}, or with a button on an Xbox controller. It has a page for the seat, one for the race HUD and one for the menu screen, and shows the keys it uses:
            - The arrow keys move the seat up, down, back and forward, with **Shift** to the sides. On the other pages they move the HUD or the screen, and **−** and **+** make it smaller and larger.
            - **H** turns to the next page. **Enter** saves, **Esc** puts everything back.
            - On a controller it is the D-pad, LB and RB, and LT and RT. X turns the page, A saves, B puts everything back.

            GRID does not get these keys while the panel is open.

            ## Force feedback and rumble
            **Wheel weight** is how hard your wheel pulls and how heavy it turns, **Wheel vibration** the kerbs, bumps and impacts. If the wheel's own software clips the strongest forces, set the weight lower. **Controller rumble** makes the weak parts of GRID's rumble stronger. GRID's own setting for vibration has to be on.

            **Engine rumble** and **Braking rumble** are extra, on the controller you drive with: the engine's revs and gear changes, the brakes and locking wheels. A controller you have not touched for 20 seconds stays still, so it does not buzz on the table while you drive with a wheel.

            ## Wheel, pedals and shifter
            GRID knows the wheels of 2008. If yours is newer, or your pedals or shifter are devices of their own, set them up here. The launcher asks before it starts GRID with a wheel that would do nothing.
            1. Click **Set up step by step** and do what it asks: turn the wheel, press a pedal, pull a paddle. What you leave out stays as GRID has it.
            2. Tick **Drive with the controls set here**. GRID gets them for every session, in VR and on the monitor.
            3. Set the steering: **Full lock in GRID after** is how far you turn your wheel for GRID's full lock. Less is quicker.

            Click a single key or input to change only that one. The button beside an axis sets its dead zone and travel, and shows where it stands now. In a race these count, not the dead zones in GRID's own options. If the setup picks up the wrong device, click **Picks up the wrong one?** and choose yours. The lamps light up while a control is used.

            Change your controls here while this is on: what you change in GRID's own options then lasts for that session only. The controls in your GRID career stay as they were.

            A shifter with a place for every gear works when GRID's gears are set to manual.

            ## Telemetry
            GRID can tell other programs how fast you go, the gear, the pedals and the forces on the car: for a motion seat, a dashboard on a second screen or shakers under the seat. It does not send the engine's revs. With **Advanced** on, tick **Send telemetry while GRID runs** on this page and choose GRID or a Codemasters game in the other program. If that program runs on another PC or a phone, enter that device's address. GRID sends to one place only: with a D-BOX seat that GRID itself moves, leave this off.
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
            The launcher says why. Most often the headset was not connected, or its software was not running. Then try another headset software under System. VR also needs GRID 1.30: the Drive page says what yours is.

            ## VR ends in the middle of a race
            If the headset's software closes or loses the headset, the race waits. Press your pause button, **Esc** on the keyboard, to go on without VR. To get VR back, quit GRID and launch again.

            ## The picture is off to one side
            Look straight ahead and press {Recentre(s)}.

            ## GRID closes or looks wrong
            Under System, turn off the OpenXR add-ons for GRID. Then lower the resolution and antialiasing under Graphics: when the graphics card runs out of memory, GRID closes.

            ## GRID closes by itself after a while
            GRID looks for cheating tools while it runs, and closes when one is open on the PC, such as Cheat Engine. Close it before you play. The launcher says so when that was the reason.

            ## Another mod is in the way
            GRID 1 VR needs the place of `d3d9.dll` in the game folder. If another mod has put its own there, move that file out while you play in VR.

            ## After a crash or a power cut
            Click **Restore original files**, or launch again, which does it first.

            ## The launcher's window does not open
            Open it again. If the graphics driver was the reason, it now draws the window without the graphics card.

            ## Reporting a problem
            Open logs shows the newest session. Attach `launcher.log`, `proxy.log` and, after a crash, the `.dmp` file. If GRID stutters or looks wrong, tick **Write more into the logs** under System first, then drive once more.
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
