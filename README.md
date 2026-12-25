# GRID 1 VR

Race Driver: GRID (Codemasters, 2008) in a VR headset, through OpenXR.

In the car the race is around you in 3D, and you look around by turning your head. GRID's menus, its chase cameras and replays are on a large flat screen in front of you.

This is the first version. It has been tested with a simulated headset, not with a real one yet.

## What you need

- Race Driver: GRID from Steam, version 1.30, unmodified. The game is not included.
- 64-bit Windows 11, or Windows 10 from version 2004 on, and a graphics card with Direct3D 12.
- A headset whose OpenXR software has a 32-bit part: Virtual Desktop, SteamVR or Meta Quest Link.

## Install

Download the newest version from [Releases](https://github.com/preseznik/GRID1VR/releases). Run `GRID1VR-<version>-Setup.exe`, or unpack `GRID1VR-<version>.zip` into any folder. Neither touches the game's folder.

## Drive

1. Start your headset's software on the PC and connect the headset.
2. Open GRID 1 VR and click **Launch VR**. It starts GRID through Steam, and Steam too if it is not running.
3. Choose a race as you always do. It starts in the cockpit, and straight ahead is where you look at that moment.
4. Sit as you drive, look straight ahead and press **Ctrl+Delete** to centre the view again. If you sit too low or too far back, press **Tab** and move the seat.
5. Quit GRID as usual. The launcher then puts the original files back.

To skip the menus, choose **Straight in a race** under **Drive** in the launcher, and then the discipline, car, track, laps, opponents and difficulty. GRID goes straight into that race of its Race Day, and closes when you leave it.

**Launch on the monitor** starts GRID without VR.

## Keys

| Key | What it does |
| --- | --- |
| Ctrl+Delete | Recentre: the seat in the car, the menu screen everywhere else |
| Tab, or the right stick pressed on an Xbox controller | Settings panel for the seat, the race HUD and the menu screen. The race waits while it is open, except a race against people online. |
| Ctrl with the numpad | Move the seat: 8 and 2 forward and back, 4 and 6 to the sides, 9 and 3 up and down, 5 back to its usual place |
| F9 | The race in 3D or on the flat screen |
| Ctrl+F | Frame rate |
| Ctrl+F12 | 3D screenshot, both eyes side by side, saved in `Pictures\GRID 1 VR` |

You can change all but the numpad under **Controls**, and give recentring and F9 a button on your wheel or controller.

## Settings

- **Graphics**: resolution per eye, quality and antialiasing in VR. After a first drive, **Recommend for this PC** sets them by how it ran.
- **Cockpit**: a seat for each car, a steady camera, the race HUD and the parts of it you want to see, the menu screen, and GRID's steering wheel turning as far as your own. Sounds stay in place when you turn your head; turn that off if you listen through loudspeakers in the room.
- **Controls**: keys, force feedback and rumble, telemetry, and wheels, pedals and shifters that GRID does not know, several devices together too.
- **Career**: several GRID careers side by side.
- **System**: which headset software to use, OpenXR add-ons to keep out of GRID, settings profiles.

**Help** in the launcher explains each page.

## If something goes wrong

- **GRID runs on the monitor only.** The launcher says why. Most often the headset was not connected. If it was, choose your headset's software by name under **System**.
- **VR ends in the middle of a race.** If the headset's software closes or loses the headset, GRID goes on on the monitor. Quit it and launch again for VR.
- **It does not run smoothly.** Lower the resolution per eye first, then the antialiasing.
- **GRID closes by itself.** It does that when a cheating tool such as Cheat Engine is open on the PC. Close it before you play.
- **Another mod has its own `d3d9.dll` in the game's folder.** GRID 1 VR needs that place and does not overwrite the file. Move it out while you play in VR.
- **After a crash or a power cut**, click **Restore original files**, or launch again, which does it first.
- **The launcher's window does not open.** Open it again. If the graphics driver was the reason, it now draws the window without the graphics card.

For a bug report, **Open logs** has the newest session. Attach `launcher.log`, `proxy.log` and, after a crash, the `.dmp` file. If GRID stutters or looks wrong, tick **Write more into the logs** under **System** first, then drive once more.

## What it changes on your PC

While GRID runs from here, the game's folder has two more files, `d3d9.dll` and `GRID1VR_Session.env`, and a few of GRID's graphics settings are set for VR. With SteamVR, its theater screen for games is off too, because SteamVR would open it for GRID. All of this is undone when GRID closes, also when you close the launcher first. If SteamVR's dashboard is open as GRID appears in the headset, the launcher closes it once; you can open it again at any time. `grid.exe` is never changed. Your saves are left alone unless you change careers on the Career page, and every such change can be undone.

With an NVIDIA card there is one more thing. The driver keeps a file with GRID's shaders, and once that has grown too large, GRID has no room left for a race. The launcher then deletes it before GRID starts, and the driver makes it anew.

GRID 1 VR keeps its own settings and logs in `%LOCALAPPDATA%\GRID1VR`.

## Build

Needs Visual Studio with the C++ x86 tools, Python 3 and the .NET 10 SDK.

```powershell
pwsh -File tools\build.ps1
```

This builds the 32-bit renderer (`d3d9.dll`) and the launcher, `launcher\bin\Release\net10.0-windows\win-x64\GRID1VR.exe`. `tools\package.ps1` makes the installer and the zip.

The renderer runs the game's Direct3D 9 on Windows' Direct3D 12 and hands the pictures to the headset through OpenXR. It draws the race once for each eye, from the same moment of the game. It attaches to GRID through the tables of functions the game's engine calls, so no byte of the game's code changes. In a `grid.exe` it does not know it does none of this.

## Licences

GRID 1 VR uses the OpenXR loader, MinHook, JsonCpp and .NET; their licences are in the `licenses` folder. It is made by fans, and has nothing to do with Codemasters or EA.
