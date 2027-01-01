# Titan Quest Anniversary Edition

Drives the game's own free-fly camera. Keys and settings not listed here follow [the conventions](../../conventions.md).

![The free camera high above the Village of Tegea, with the settings panel open](image.jpg)

## Install
- `dinput8.dll`, in the game's folder next to `TQ.exe`.

## Keys
| Key | Does |
|---|---|
| Shift, held | flies ×5 faster (`FastMultiplier`; also the controller's Fast); Alt doesn't slow the flying, because it shows item labels in the game, but its small steps in the panel work. Another `Slow` key, or the controller's Slow, does both |
| Q / E | not used: the game's camera has no roll |
| Print Screen | not used: the game's own screenshot key works |

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Game (paused / running) |
| View | Near plane, Far plane |
| Lighting | Ambient cave light |
| Status (read-only) | Position, Heading / pitch, Areas loaded, Areas waiting, Memory, Memory state |

Ambient cave light only shows inside caves. Game can't be changed in multiplayer.

## Settings
This game's own settings are described in `%APPDATA%\viewpoint-freecam\TitanQuest.ini`.

These shared settings have no effect here: `MouseLook`, `RollSpeed`, `FreeRotation`, `KeepOnLevelChange`, `KeepLook`.

Windows' pointer speed and acceleration also affect how fast the mouse looks around.

## Limits
- Distant areas can wait a while to load: the game is 32-bit, and the memory guard stops new ones when its memory is nearly full.
- Past a far plane of about 12,000, areas flash invisible.
- Mouse clicks still reach the game while flying.
- The game's HUD stays on screen.
- With the game's Direct3D 9 renderer the settings panel is a separate window, so it shows only in windowed or borderless mode (with Direct3D 11 it's drawn into the picture).
