# Changes compared with the arcade

The settings named here are in `pga_settings.ini`.

## Picture

| Change | Setting |
|---|---|
| The menus and the round fill the screen without changing the Windows resolution. | `Mode` |
| The texts in the menus grow with the picture. | `Mode` |
| The round is drawn at the height of your screen. The arcade draws it at 800x600. | `Resolution` |
| The round uses the whole wide screen and shows more of the course. Nothing is stretched. | `HDPatch` |
| The scores, the map and the clubs sit at the edges of the wide screen and can be made smaller. | `HudSize` |
| The picture stays sharp when Windows display scaling is above 100 %. | `DpiAware` |
| The scores, the hole map and the pause menu are enlarged with the picture. | `Resolution` |
| The menus can be stretched over a wide screen. | `Stretch` |

## Controls

| Change | Setting |
|---|---|
| The mouse replaces the trackball for the swing. | `MouseScale`, `InvertY` |
| A trackball that Windows sees as a mouse works like on the arcade. | `Mode=trackball`, `TrackballScale`, `TrackballClubStep` |
| One click of the mouse wheel changes one club. | `ClubUp`, `ClubDown` |
| The arcade buttons are on the keyboard and mouse. | `[Controls]` |
| The arrows and the wheel work in the pause menu. | none |
| `Esc` goes back in the menus. | none |
| One key can close the round and the menus at once. | `Quit` |

## Game modes

| Change | Setting |
|---|---|
| Play Golf offers 11 more courses, which the arcade kept for World Tour and a monthly bonus. | none |
| World Tour can be chosen in the main menu. | none |
| World Tour starts in Free Play, without coins. | none |
| Game Face works without a card reader. Golfers are saved under a player number. | none |
| Your own golfer can be chosen for a round by its number. | none |
| Game Face always uses the 4:3 picture, the shape it was made for. | none |

## Fixes

| Change | Setting |
|---|---|
| Quitting a round, or finishing it, no longer ends with an error. | none |
| The menus skip a damaged plug-in entry when Windows reports a new device. | none |
| The leaderboard after a hole loads. | none |
| The menus can run on one processor core, to try when they crash. Off by default. | `MenuOneCore` |

## Windows

| Change | Setting |
|---|---|
| The menus and the round can be closed like any Windows program, with Alt+F4. | none |
| The daily restart of the arcade cabinet is off. The game cannot restart your PC. | none |
| The programs that hide the taskbar and change the screen colours do not run. | none |
| The game cannot change the Windows time zone. | none |
| The game uses its own copy of .NET Framework 1.1, kept in the game folder. | none |
| The game keeps its registry settings in its own folder. | none |
| Scores and settings are stored in a file, so no database server is needed. | none |
