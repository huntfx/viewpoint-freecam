# Star Wars Jedi: Survivor

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- `xinput1_3.dll`, in `SwGame\Binaries\Win64\`, next to `JediSurvivor.exe`. Start the game as usual.
- **Made for the Steam version** (exe of September 2024). With any other exe the camera stays off, the log says so, and the game runs as normal.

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

## Settings
This game's own settings are described in `%APPDATA%\viewpoint-freecam\JediSurvivor.ini`.

## Limits
- F5 does nothing on the first screens, before the main menu's picture is there.
- The areas nearest to the camera are loaded as it moves (`AreasAroundCamera`, 8 by default), two at a time, so detail arrives a little after you. Places further away stay in low detail. With less than 1 GB of memory free nothing more is loaded.
- Areas loaded while the game isn't paused may start what is in them.
- In a cutscene the sound stops while the camera has the game paused, so the two stay in step. Anywhere else the sound goes on.
