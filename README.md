# GRID 1 VR

Race Driver: GRID (Codemasters, 2008) in a VR headset. In development: not playable in VR yet.

You need the game from Steam, version 1.30, and a headset with OpenXR software that has a 32-bit part (SteamVR, Virtual Desktop or Meta Quest Link).

## Build

Needs Windows, Visual Studio with the C++ x86 tools, Python 3 and the .NET 10 SDK.

```powershell
pwsh -File tools\build.ps1
```

This builds the 32-bit renderer (`d3d9.dll`) and the launcher, `launcher\bin\Release\net10.0-windows\win-x64\GRID1VR.exe`.

## How it works

The launcher puts `d3d9.dll` into the game folder for one session and takes it out again when GRID closes. The renderer runs the game's Direct3D 9 on Direct3D 12 and shows it in the headset through OpenXR. An unknown build of `grid.exe` runs without VR.

GRID 1 VR is made by fans and has nothing to do with Codemasters or EA.
