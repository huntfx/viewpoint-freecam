# Alien: Isolation

Flies the free camera the developers left in the game. Keys and settings not listed here follow [the conventions](../../conventions.md).

![The free camera outside Sevastopol station, with the settings panel open](image.jpg)

## Install
- `xinput1_3.dll`, in the game's install folder, next to `AI.exe`.
- **Only tested with the Epic Games Store version** (exe of December 2020). With another version, such as Steam's, the camera looks for the same code in that exe when the game starts. If all of it is there, the camera works from that, untested; if not, it stays off, the log says what is missing, and the game runs as normal.

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation, Game (paused / running) |
| Status (read-only) | Position, Heading / pitch |

A grey field of view follows the game's own camera.

## Settings
This game's own settings are described in `%APPDATA%\viewpoint-freecam\AlienIsolation.ini`.

These shared settings have no effect here: `KeepOnLevelChange`, `KeepLook`.

## Limits
- The game uses about 530 MB more memory, also while the camera is off: its space for models and textures is made larger at start, so that whole levels fit.
- Rooms load outwards from the camera, so in a large level the far ones take a while to appear.
- From outside the rooms, large outside scenery can cut through them.
- The player's body is only modelled for the first-person view.
- F5 does nothing in the main menu.
