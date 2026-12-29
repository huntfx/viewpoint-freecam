# Redout / Redout 2

One DLL for both games. Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- `xinput1_3.dll`, in `Redout2\Binaries\Win64\` (Redout 2) or `redout\Binaries\Win64\` (Redout), next to the `*-Win64-Shipping.exe`.

## Keys
| Key | Does |
|---|---|
| Mouse | with `MouseLook=always`, a right click pauses mouse look |
| Print Screen | `HighResShot 1` (`[Commands] PrintScreen`) |

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation, Game (paused / running) |
| Depth of field | On / off, Focus on ship, Focal distance, Aperture, Sensor width |
| Picture | Exposure, Brightness, Contrast, Highlights, Shadows, Temperature, Tint |
| Effects | Vignette, Chromatic aberration, Aberration offset, Grain, Kinetic lines and Kinetic intensity (Redout 2) |
| Motion blur | Motion blur, Shutter speed (Redout 2) |
| Status (read-only) | Position, Heading / pitch |

Rows that can't be changed at times: Kinetic lines, Kinetic intensity, Motion blur and Shutter speed outside a race, Focus on ship without a ship, Aberration offset while Chromatic aberration is 0. The panel is its own copy, not the shared panel.

## Settings
This game's own settings are described in `Redout2.ini` or `Redout.ini`, in `%APPDATA%\viewpoint-freecam\`.

## Limits
- Scenery away from the track is low-detail by design.
- Redout has no photo mode, so its panel lacks the effects only photo mode provides.
