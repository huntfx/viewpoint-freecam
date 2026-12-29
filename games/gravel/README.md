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
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation, Game (paused / running) |
| Depth of field | On / off, Focal distance, Aperture |
| Picture | Exposure, Contrast, Saturation, Temperature, Tint |
| Effects | Bloom, Vignette, Chromatic aberration, Grain |
| Status (read-only) | Position, Heading / pitch |

Grey values: the game's own look, unchanged. The panel is its own copy, not the shared panel.

## Settings
This game's own settings are described in `%APPDATA%\viewpoint-freecam\Gravel.ini`.

## Limits
- Far-away parts of a track stay low-detail unless the game is paused with `StreamTiles` on.
