<p align="center">
  <img src="logo.png" alt="GRID 1 VR" width="320">
</p>

# GRID 1 VR

Play Race Driver: GRID (2008) in your VR headset. You sit in the car with the race around you in 3D, and in replays you stand beside the track. Menus and chase cameras are on a big screen in front of you, or in 3D as well if you like.

**[Download the newest version](https://github.com/preseznik/GRID1VR/releases)**

It is Experimental: so far it has only been tested with a simulated headset.

## What you need

- Race Driver: GRID, version 1.30. If yours is older, install the official patch 1.3.
- 64-bit Windows 11, or Windows 10 from version 2004 on
- A graphics card with Direct3D 12
- A headset connected through Virtual Desktop, SteamVR or Meta Quest Link

GRID from Steam is tested, and a player races in VR with a copy that is not from Steam. If yours does not work, please [tell me](https://github.com/preseznik/GRID1VR/issues).

## Get started

1. Run the installer, or unpack the ZIP into any folder.
2. Connect your headset to the PC.
3. Open GRID 1 VR and click **Launch VR**.
4. Choose a race as you always do. In the car, look straight ahead and press **Ctrl+Delete** to centre the view.

If you take the headset off during a race, the race waits for you.

Quit GRID as usual. The launcher then puts the original files back.

## More in the launcher

- **Drive**: go straight into a race, without GRID's menus.
- **Graphics**: after your first drive, let **Recommend for this PC** find the right settings.
- **Cockpit**: place the seat, the race HUD and the menu screen.
- **Controls**: set up wheels, pedals and shifters that GRID does not know, force feedback and keys.
- **Career**: keep several careers side by side.

**Help** in the launcher explains every page.

## Keys

| Key | What it does |
| --- | --- |
| Ctrl+Delete | Centre the view |
| Tab (Xbox controller: press the right stick) | Move the seat, the race HUD and the menu screen |
| F9 | Switch between 3D and the flat screen |
| Ctrl+F | Show the frame rate |
| Ctrl+F12 | Take a 3D photo, saved in `Pictures\GRID 1 VR` |

You can change them on the **Controls** page.

## If something goes wrong

| What happens | What to do |
| --- | --- |
| GRID is only on the monitor | Connect the headset, then launch again. If that does not help, choose your headset's software on the **System** page. |
| It stutters | On the **Graphics** page, lower the resolution first, then the antialiasing. |
| VR stops during a race | The PC lost the headset, and the race waits. Press Esc to go on without VR, or quit GRID and launch again. |
| GRID closes by itself | Close Cheat Engine and similar tools. GRID quits when it finds one. |
| Another mod is in the way | Move its `d3d9.dll` out of GRID's folder while you play in VR. |
| The PC crashed while you played | Click **Restore original files**, or just launch again. |
| The launcher's window does not open | Open it again. The second time it works without the graphics card. |

Something else? [Report it](https://github.com/preseznik/GRID1VR/issues). Click **Open logs** and attach `launcher.log` and `proxy.log`, after a crash the `.dmp` file too.

## What it changes on your PC

- **GRID's folder** has two extra files while you play, and some graphics settings are set for VR. All of it is undone when GRID closes. `grid.exe` is never changed. If GRID is in Program Files, the launcher asks you once to let it write there.
- **Your saves** are only touched if you switch careers in the launcher, and you can undo that.
- **SteamVR**: its theater screen stays off while you play, and its dashboard is closed once when GRID appears.
- **NVIDIA**: GRID's shader cache is deleted when it gets too large for the game. The driver makes a new one.
- **Settings and logs** are in `%LOCALAPPDATA%\GRID1VR`.

## Build

You need Visual Studio with the C++ x86 tools, Python 3 and the .NET 10 SDK. `pwsh -File tools\build.ps1` builds everything, and `tools\package.ps1` makes the installer and the ZIP with Inno Setup 7.

## Licences

Made by fans, with no connection to Codemasters or EA. The game is not included. GRID 1 VR uses the OpenXR loader, MinHook, JsonCpp and .NET; their licences are in the `licenses` folder.
