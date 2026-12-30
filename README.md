# PGA TOUR Team Challenge

Play the GlobalVR arcade game **PGA TOUR Golf Team Challenge** (version 4.0) on a normal Windows PC, with a mouse and keyboard.

You get the real arcade menus and the 3D golf round. The arcade trackball and buttons are replaced by your mouse and keyboard. Your PC stays a normal PC: the game does not replace the desktop, start with Windows or restart the computer.

<p align="center">
  <img src="docs/images/round.jpg" alt="A golf round at 1440x1080" width="49%">
  <img src="docs/images/menu.jpg" alt="The main menu" width="49%">
</p>

<p align="center">
  <a href="https://discord.gg/h7tBkSMbeB"><img src="https://img.shields.io/badge/Discord-join%20the%20community-5865F2?style=for-the-badge&logo=discord&logoColor=white" alt="Join the Discord community"></a>
</p>

## What you need

- Windows 10 or 11, 64-bit
- About 5.5 GB of free space to install. The game takes 3 GB afterwards.
- The three discs of PGA TOUR Team Challenge 4.0.0, part number 050-0098-01, as ISO files or real discs

The game itself is not included in the download. The three ISO files are preserved on the Internet Archive: [PGA TOUR Team Challenge 4.0.0](https://archive.org/details/pga-tour-team-challenge-4.0.0-game-050-0098-01-d-1_202612).

## Install

1. Download the three ISO files from the Internet Archive page above.
2. Download **`PGA-TOUR-Team-Challenge-<version>-Setup.exe`** from [Releases](../../releases).
3. Put the three ISO files in the same folder as the Setup file. You do not need to mount them.
4. Double-click the Setup file. Click **Yes** when Windows asks for administrator rights.
5. If Windows says "Windows protected your PC", click **More info**, then **Run anyway**.
6. Pick a folder, for example `C:\Games`. The install takes a few minutes.
7. Start the game from its desktop shortcut.

With real discs and one drive, Setup asks for the next disc.

The game needs the old .NET Framework 1.1. Setup puts a copy in the game folder and does not install it into Windows.

## Update

Download the newest Setup and run it. It finds your install and asks "Update it now?".

No disc is needed. Your scores and settings are kept. A copy goes to the `Backup` folder in the install folder first.

## Remove

Open Windows Settings > **Apps**. Choose **PGA TOUR Team Challenge (GlobalVR arcade)**, then **Uninstall**.

Your scores and settings are copied to `Documents\PGA_GVR Backup` first.

## Controls

| | Mouse | Keyboard |
|---|---|---|
| Swing | hold the left button, pull back, push forward | |
| Aim | | left / right arrow |
| Change club | wheel | up / down arrow |
| Shot type | right click | `T` |
| Fly over the hole | | `F` or `Backspace` |
| Pause | | `Enter` |
| Menus: move | move the mouse | arrows |
| Menus: select | left click | `Enter` |
| Menus: back | | `Esc`, `Backspace` or `F` |
| Menus: difficulty | right click | `T` |
| Operator menu | | `O` |

### Trackball

For a trackball that Windows sees as a mouse, set `Mode=trackball` under `[Controls]` in `pga_settings.ini`.

- Roll back, then push forward to swing. No button is held.
- Roll left or right to change the club.
- Roll to move in the menus and in the pause menu.
- Left click is Start. The other buttons are set in the same section.

`TrackballScale` sets the swing speed. Start with `0.3` for a large arcade trackball. `TrackballClubStep` sets how far to roll for one club. Both can be changed while you play, save the file and wait two seconds.

Difficulty can be changed on the course, golfer and game length screens. It goes from Very Easy to Very Hard.

## Courses

**Play Golf** offers all 28 courses on the discs, with the training course and the driving range. The arcade kept 11 of them for World Tour and a monthly bonus.

## World Tour

World Tour is a career on 18-hole courses. Choose **World Tour** in the main menu and type a number of 6 or 7 digits. That number is your player: type the same one next time to continue.

The course list shows your score, your points and how often you played each course. No player card is needed.

## Game Face

Game Face makes your own golfer. Choose **More Games**, then **Game Face**, and type a number of 6 or 7 digits. Pick a golfer to start from, change the face, hair, clothes and equipment, and choose **Yes** when the game asks to save. The same number opens your golfer again.

To play as your golfer, choose the last portrait on the golfer page. Play Golf then asks for the number.

## Known problems

- In rare cases the menus close with a script error. Start the game again.
- In rare cases a round starts with a black course behind the scores. Close the round and start it again.
- No gamepad compatibility yet.

## Settings

All settings are in `pga_settings.ini` in the install folder. Each one has a short note. Change a value, save, and start the game.

| Setting | What it does |
|---|---|
| `Mode` | `borderless` fills the screen. `window` gives a small window. |
| `HDPatch` | `true` plays the round on the whole wide screen. `false` keeps the arcade's 4:3 shape. |
| `HudSize` | Size of the scores, map and clubs with `HDPatch`. `100` is the arcade size, `56` is small. |
| `Resolution` | `auto` is as sharp as the screen allows. `800x600` is the arcade original, also in shape. |
| `DpiAware` | `true` keeps the picture sharp when Windows display scaling is above 100 %. |
| `Stretch` | `true` stretches the menus over a wide screen. `false` keeps black bars at the sides. |
| `MouseScale` | Swing sensitivity. Higher is faster. |
| `InvertY` | `true` reverses the swing direction. |
| `Quit` | A key that closes the round and the menus at once, for example `Quit=esc`. Empty by default. |
| `[Controls]` | The key or mouse button for each action. |

## Source code

| Folder | What is in it |
|---|---|
| `src` | The launcher, the controls and display code and the database layer |
| `setup` | The one-file Setup program and the script that packs it |
| `Deploy` | The finished files that the installer copies |
| `Tools` | The scripts that make the database and the Setup file |

To build it, run `src\build.cmd` with Visual Studio (C++) installed. Then run `Tools\Make-Release.ps1 -Version 0.1` to make the Setup file.

You can also install without the Setup file: download the source code and double-click `Install.bat`.

## More

[docs/MODS.md](docs/MODS.md) lists every change compared with the arcade.

Questions? [Join the Discord](https://discord.gg/h7tBkSMbeB).

## Disclaimer

This is an unofficial fan project to preserve arcade software. PGA TOUR Golf Team Challenge belongs to its respective owners.
