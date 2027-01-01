# Star Wars Jedi: Fallen Order

Keys and settings not listed here follow [the conventions](../../conventions.md).

![The free camera above a village on Zeffo, with the settings panel open](image.jpg)

## Install
- `xinput1_3.dll`, in `SwGame\Binaries\Win64\`, next to `starwarsjedifallenorder.exe` and `SwGame-Win64-Shipping.exe`. Start the game as usual.
- **Only tested with the Steam version** (exe of May 2020). With any other exe the camera stays off, the log says so, and the game runs as normal.

## Keys
| Key | Does |
|---|---|
| Print Screen | Screenshot without menus, saved in `%LOCALAPPDATA%\SwGame\Saved\Screenshots\` |

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation, Game (paused / running) |
| Depth of field | On / off, Focal distance, Intensity |
| Picture | Exposure, Contrast, Saturation, Temperature, Tint |
| Effects | Bloom, Vignette, Chromatic aberration, Grain |
| Status (read-only) | Position, Heading / pitch, Areas loaded |

*Areas loaded*: the rest of the current planet or district loads while the camera is open, and unloads when it closes.

## Settings
This game's own settings are described in `%APPDATA%\viewpoint-freecam\JediFallenOrder.ini`.

If the game runs slowly while the camera is open, lower `DetailDistance`. It sets how much further away grass and detailed buildings are drawn.

## Limits
- With less than 500 MB of memory free, no more areas load.
- In a cutscene the sound stops while the camera has the game paused, so the two stay in step. Anywhere else the sound goes on.
