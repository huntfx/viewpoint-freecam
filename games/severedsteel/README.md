# Severed Steel

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- `dsound.dll`, in `ThankYouVeryCool\Binaries\Win64\`, next to `ThankYouVeryCool-Win64-Shipping.exe` (not next to `SeveredSteel.exe`).
- Leave the `xinput1_3.dll` in that folder alone: it's the game's own.

## Keys
| Key | Does |
|---|---|
| Mouse | with `MouseLook=always`, a right click pauses mouse look, so the left button can click in the game's menus |
| Print Screen | `HighResShot 1` (`[Commands] PrintScreen`) |

The game gets no other keys or mouse buttons while the camera is on, so nothing you press moves the player or fires a weapon.

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation, Game (paused / running) |
| Depth of field | On / off, Focus on player, Focal distance, Aperture, Sensor width |
| Picture | Exposure, Brightness, Contrast, Highlights, Shadows, Temperature, Tint |
| Effects | Vignette, Chromatic aberration, Aberration offset, Grain, Stunt lines, Stunt intensity (the lines the game shows during stunts; 1 = the game's own strength) |
| Status (read-only) | Position, Heading / pitch |

Rows that can't be changed at times: Focus on player without a player, Aberration offset while Chromatic aberration is 0, Stunt lines / intensity without a player.

## Settings
This game's own settings are described in `SeveredSteel.ini`, in `%APPDATA%\viewpoint-freecam\`.

## Limits
- If the game is running rather than paused, the player can still be hit while you fly.
