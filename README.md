# PGA TOUR Team Challenge

Play the GlobalVR arcade game **PGA TOUR Golf Team Challenge** (version 4.0) on a normal Windows PC, with a mouse and keyboard.

You get the real arcade menus and the 3D golf round. The arcade trackball and buttons are replaced by your mouse and keyboard. Your PC stays a normal PC: the game does not replace the desktop, start with Windows or restart the computer.

> **In development.** The game runs and is playable, but there is no installer and nothing to download yet.

<p align="center">
  <img src="docs/images/round.jpg" alt="A golf round at 1440x1080" width="49%">
  <img src="docs/images/menu.jpg" alt="The main menu" width="49%">
</p>

<p align="center">
  <a href="https://discord.gg/h7tBkSMbeB"><img src="https://img.shields.io/badge/Discord-join%20the%20community-5865F2?style=for-the-badge&logo=discord&logoColor=white" alt="Join the Discord community"></a>
</p>

## What works

| Part | State |
|---|---|
| Arcade menus | Work with mouse and keyboard |
| Golf round, started from the menus | Playable |
| Full screen | Works for the menus and the round |
| Sharper picture | The round is drawn at your screen's height instead of 800x600 |
| Gamepad | Planned |
| Installer | Planned |

## Known problems

- In rare cases a round starts with a black course behind the scores. Close the round and start it again.
- Quitting a round from the pause menu ends with an error. Closing it with Alt+F4 works.
- The leaderboard shown after a hole does not load.
- A complete round of 9 or 18 holes has not been tested to the end.

## What you will need

- Windows 11. Other versions have not been tested.
- About 3 GB of free space.
- The three discs of PGA TOUR Team Challenge 4.0.0, part number 050-0098-01.

The game files are not included in this repository.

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

Difficulty can be changed on the course, golfer and game length screens. It goes from Very Easy to Very Hard.

## Settings

All settings are in `pga_settings.ini`, next to the game. Each one has a short note. Change a value, save, and start the game.

| Setting | What it does |
|---|---|
| `Mode` | `borderless` fills the screen. `window` gives a small window. |
| `Resolution` | `auto` is as sharp as the screen allows. `800x600` is the arcade original. |
| `Stretch` | `true` fills a wide screen. `false` keeps the 4:3 shape with black bars. |
| `MouseScale` | Swing sensitivity. Higher is faster. |
| `InvertY` | `true` reverses the swing direction. |
| `[Controls]` | The key or mouse button for each action. |

## More

[docs/MODS.md](docs/MODS.md) lists every change compared with the arcade.

Questions? [Join the Discord](https://discord.gg/h7tBkSMbeB).

## Disclaimer

This is an unofficial fan project to preserve arcade software. PGA TOUR Golf Team Challenge belongs to its respective owners.
