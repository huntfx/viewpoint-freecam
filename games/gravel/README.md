# Gravel

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Unreal Engine 4.17, 64-bit.
- `xinput1_3.dll`, in `gravel\Binaries\Win64\`, next to `gravel-Win64-Shipping.exe`.

## Keys
| Key | Does |
|---|---|
| F7–F11 | console commands from `[Commands]`: F7 / F8 draw distance, F9 / F10 model detail |
| Print Screen | `HighResShot 1` (`[Commands] PrintScreen`) |

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Field of view, Roll, Free rotation, Mouse, Game (paused / running) |
| Depth of field | On / off, Focal distance, Aperture |
| Picture | Exposure, Contrast, Saturation, Temperature, Tint |
| Effects | Bloom, Vignette, Chromatic aberration, Grain |
| Status (read-only) | Position, Heading / pitch |

Grey rows: the game's look, unchanged. The panel is its own copy, not the shared panel.

## Settings
`%APPDATA%\viewpoint-freecam\Gravel.ini`:
- `[Camera]` Speed 5000 (cm a second), MouseSensitivity 0.1 (° a mouse count), plus StreamTiles (load the track tiles around the camera while paused) and HideFades.
- `[Display]` ForceBorderless: the game switches itself to exclusive fullscreen; this gives it borderless fullscreen instead.
- `[Commands]` F7–F11 and PrintScreen: console commands, read again on every press.
- Every shared setting applies.
- Read again each time the camera goes on, so the files can be edited while the game runs.

## Limits
- Far-away parts of a track stay low-detail unless the game is paused with `StreamTiles` on.
