# Redout 2 / Redout

One DLL for both games. Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Unreal Engine 4.26 / 4.27, 64-bit.
- `xinput1_3.dll`, in `Redout2\Binaries\Win64\` (Redout 2) or `redout\Binaries\Win64\` (Redout), next to the `*-Win64-Shipping.exe`.

## Keys
| Key | Does |
|---|---|
| Mouse | with `MouseLook=always`, a right click pauses mouse look |
| F7–F11 | console commands from `[Commands]`: F7 / F8 `r.ForceLOD` 0 / -1, F9 / F10 `r.HLOD` 0 / 1, F11 empty |
| Print Screen | `HighResShot 1` (`[Commands] PrintScreen`) |

## Panel rows
| Heading | Rows |
|---|---|
| Lens / view | Field of view, Roll, Free rotation, Mouse / Controller sensitivity, Game (paused / running) |
| Depth of field | On / off, Focus on ship, Focal distance, Aperture, Sensor width |
| Picture | Exposure, Brightness, Contrast, Highlights, Shadows, Temperature, Tint |
| Effects | Vignette, Chromatic aberration, Aberration offset, Grain, Kinetic lines and Kinetic intensity (Redout 2) |
| Motion blur | Motion blur, Shutter speed (Redout 2) |
| Status (read-only) | Position, Heading / pitch |

Grey values: the level's own look, unchanged. Rows that can't be changed at times: Kinetic lines, Kinetic intensity, Motion blur and Shutter speed outside a race, Focus on ship without a ship, Aberration offset while Chromatic aberration is 0. The panel has no speed or mouse rows. It is its own copy, not the shared panel.

## Settings
`%APPDATA%\viewpoint-freecam\Redout2.ini` / `Redout.ini`:
- `[Camera]` Speed 3000 (cm a second).
- `[Commands]` F7–F11 and PrintScreen: console commands, read again on every press.
- Every shared setting applies.

## Limits
- Scenery away from the track is low-detail by design; the default F7–F10 detail commands make no visible difference.
- Redout has no photo mode, so its panel lacks the effects only photo mode provides.
