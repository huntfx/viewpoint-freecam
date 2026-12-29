# Alien: Isolation

Test build. Flies the free camera the developers left in the game. Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Creative Assembly's own engine, 32-bit, Direct3D 11.
- `xinput1_3.dll`, in the game's install folder, next to `AI.exe`.
- **Only tested with the Epic Games Store version** (exe of December 2020). With another version, such as Steam's, the camera looks for the same code in that exe when the game starts. If all of it is there, the camera works from that, untested; if not, it stays off, the log says what is missing, and the game runs as normal.

## Keys
| Key | Does |
|---|---|
| F9 | write the state of the game's cameras to the log |

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation, Game (paused / running) |
| Status (read-only) | Position, Heading / pitch |

A grey field of view follows the game's own camera.

## Settings
`%APPDATA%\viewpoint-freecam\AlienIsolation.ini`:
- `[Camera]` Speed 4 (metres a second).
- `[Rooms]` LoadWhilePaused 1 (load rooms also while the camera has paused the game).
- Shared settings it ignores: KeepOnLevelChange, KeepLook.

## Limits
- Subtitles and messages on screen are hidden with the HUD.
- Rooms load outwards from the camera, nearest first, which takes a while in a large level. The camera makes the game's memory areas for models and textures larger at start (320 and 640 MB instead of 128 and 300), so the game uses about 530 MB more memory, also while the camera is off. Should memory still run low, far rooms make way for nearer ones.
- While flying, everything in view is drawn, also what walls would hide, so the frame rate can drop in a large level. Small objects still disappear with distance, as in the game.
- The player's body is only modelled for the first-person view.
- F5 does nothing in the main menu and while a level loads.
- The Game row can't resume a pause the game made itself (its pause menu).
