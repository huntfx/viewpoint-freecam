# Gravel

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Unreal Engine 4.17, 64-bit.
- `xinput1_3.dll`, in `gravel\Binaries\Win64\`, next to `gravel-Win64-Shipping.exe`.

## Keys
| Key | Does |
|---|---|
| R (panel hidden) | reset roll and zoom |
| **Look** = F | keep / drop the previous camera's look (its post-process) |
| F7–F11 | console commands from `[Commands]`: F7 / F8 draw distance, F9 / F10 model detail |
| Print Screen | `HighResShot 1` (`[Commands] PrintScreen`) |

**Look** is in `[Keys]` of `Gravel.ini`.

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Field of view, Roll, Mouse |
| Depth of field | On / off, Focal distance, Aperture |
| Picture | Exposure, Contrast, Saturation, Temperature, Tint |
| Effects | Bloom, Vignette, Chromatic aberration, Grain |

Grey rows: the game's look, unchanged. The panel is its own copy, not the shared panel.

## Settings
`%APPDATA%\viewpoint-cam\Gravel.ini`:
- `[Camera]` Speed 5000 (cm a second), MouseSensitivity 0.1 (° a mouse count), plus StreamTiles (load the track tiles around the camera while paused) and HideFades.
- `[Display]` ForceBorderless: the game switches itself to exclusive fullscreen, where the panel can't show.
- `[Commands]` F7–F11 and PrintScreen: console commands, read again on every press.
- Every shared setting applies.
- Read again each time the camera goes on, so the files can be edited while the game runs.

## Limits
- Far-away parts of a track stay low-detail unless the game is paused with `StreamTiles` on.
