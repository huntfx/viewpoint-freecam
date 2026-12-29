# STAR WARS Jedi: Fallen Order

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Unreal Engine 4.21, 64-bit.
- `xinput1_3.dll`, in `SwGame\Binaries\Win64\`, next to `starwarsjedifallenorder.exe` and `SwGame-Win64-Shipping.exe`. Start the game as usual.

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
`%APPDATA%\viewpoint-freecam\JediFallenOrder.ini`:
- `[Camera]` Speed 1000 (cm a second), plus HideFades.
- `[Commands]` F7–F11 and PrintScreen: console commands, read again on every press.
- Every shared setting applies.

## Limits
- Only the area around the player is loaded; flying further away shows missing or low-detail scenery.
