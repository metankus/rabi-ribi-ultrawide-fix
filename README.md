# Rabi-Ribi Ultrawide Fix

[![Download](https://img.shields.io/github/v/release/metankus/rabi-ribi-ultrawide-fix?label=download&style=flat-square)](https://github.com/metankus/rabi-ribi-ultrawide-fix/releases/latest) [![Downloads](https://img.shields.io/github/downloads/metankus/rabi-ribi-ultrawide-fix/total?style=flat-square)](https://github.com/metankus/rabi-ribi-ultrawide-fix/releases)

An **ultrawide / widescreen fix for Rabi-Ribi** on PC. The game only knows 16:9 pictures; this mod fills 21:9 screens (e.g. 3440x1440) without stretching: Hor+ view, backgrounds continued to the screen edges, HUD position options, menus and dialogues kept at their original size in the center.

**[Download the latest version](https://github.com/metankus/rabi-ribi-ultrawide-fix/releases/latest)** (the `.zip` under Assets) and extract it into the game folder. Details below.

![Rabi-Ribi Ultrawide Fix at 3440x1440](images/screenshot.png)

## What it does

- Gameplay: the picture is widened to your screen's aspect ratio (Hor+). You
  see more of the area on the left and right; nothing is stretched or cropped.
  Backgrounds are continued to the screen edges, screen fades and flashes cover
  the visible picture.
- Characters and enemies: the original game wakes them up only when they reach
  the 16:9 picture. The mod does it just outside the wide picture, so they do
  not pop in at the sides. They keep their positions, but start to act a little
  earlier than in the original.
- Rooms that are only one screen wide (nearly half of the map, many boss rooms
  among them) keep their original width, with black sides: there is nothing
  beyond their walls to show. The HUD stays in the same place on the screen in
  every room.
- HUD: by default halfway between the screen edges and its original position.
  Can be moved to the edges or kept in the original position - see
  CONFIGURATION.
- Menus, dialogues and boss health bars keep their original size in the center.
  The title screen, story pictures and tutorial pages stay 16:9 with black
  sides.

The mod only does something on a screen wider than 16:9. On a 16:9 or 16:10
screen the game looks exactly like the original.

## Installation

1. Open the game folder: in Steam, right-click Rabi-Ribi > Manage >
   Browse local files.
2. Copy winmm.dll and ultrawide.ini into that folder, next to rabiribi.exe.
3. Start the game. Borderless or fullscreen in the game's options fills the
   screen. With the mod, fullscreen is shown as a borderless window, because
   monitors have no display mode for the wide picture.

## Configuration (ultrawide.ini)

```
[Ultrawide]
Enabled=1        1 = mod on, 0 = mod off
Hud=between      between = halfway between the edges and the center (default)
                 edges   = HUD at the screen edges
                 center  = HUD in the centered 16:9 area (original position)
HudAspect=0      Width of the area the HUD spreads over with Hud=edges, as an
                 aspect ratio, e.g. 21:9 or 2.0. 0 = the whole screen.
                 Hud=between moves the HUD half of that distance.
```

```
[Debug]
Log=1            1 = write a short ultrawide_log.txt into the game folder
```

Hud and HudAspect can be changed while the game is running: save the file and
the HUD moves within a few seconds. Enabled and Log need a restart. The ini
file is optional; without it the values above are used. Comments in the file
must be on their own lines (starting with ;), not after a value.

## Uninstall

Delete winmm.dll, ultrawide.ini and ultrawide_log.txt from the game folder
(also ultrawide_log_prev.txt and ultrawide_crash.dmp if they exist).
Do not delete anything else there: your saves are in the "save" subfolder.
The mod does not modify any game files or saves.

## Compatibility

- Tested on a 3440x1440 screen with the game's resolution set to 1920x1080:
   ```
   borderless, fullscreen and window. Other ultrawide resolutions use the same
   code but are untested.
   ```
- Made for the Steam version of Rabi-Ribi (Windows, version 2.0.1, Steam build
  21687764). Other versions are not supported.
- The ultrawide screen must be the main display in Windows.
- Do not combine it with another mod that also uses a winmm.dll file.
- Linux / Steam Deck (Proton), untested: set the game's launch options to
   ```
   WINEDLLOVERRIDES="winmm=n,b" %command%
   ```
- The mod checks at startup that it finds everything it needs. If anything is
  different it does not switch on at all (the log says "NOT active") and the
  game runs as without the mod.

## Known limits

- In wide rooms some boss attacks start at the edge of the original 16:9
  picture, so you can see them appear inside the wide one. This is on purpose:
   ```
   moving them would change the fights.
   ```
- Shops, the ending credits and the menus with a gamepad were not looked at in
  the game. They are drawn by the same code as the other menus.

## FAQ

**My antivirus complains about winmm.dll.**

The mod is a proxy DLL that the game loads instead of the Windows
winmm.dll. It forwards everything to the real one and changes the game's
rendering in memory. Heuristic scanners sometimes flag this technique. The full source code is in this repository.

**Can it unlock the frame rate?**

No. The game counts frames, so a higher frame rate would speed it up.

**Something looks wrong.**

Please report it with a screenshot, your monitor resolution and the
ultrawide_log.txt file from the game folder.

## How it works

winmm.dll is a proxy of the Windows system library. When the game starts it
redirects calls to the game's graphics library (DxLib) in memory: the game gets
a wider picture, the world is drawn with a wider camera that stays inside the
room, backgrounds are repeated or mirrored on the sides and the HUD is moved
outwards. The game files on disk are never changed.

The source code can be built with Visual Studio 2022 (C++ x86 build tools) by
running build.bat; the result is build\winmm.dll.

## Changes

### 1.0.0

- First release.

## More mods

Other ultrawide fixes and mods: [metankus/Mods](https://github.com/metankus/Mods).
