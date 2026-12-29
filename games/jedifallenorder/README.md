# STAR WARS Jedi: Fallen Order

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Unreal Engine 4.21, 64-bit.
- `xinput1_3.dll`, in `SwGame\Binaries\Win64\`, next to `starwarsjedifallenorder.exe` and `SwGame-Win64-Shipping.exe`. Start the game as usual.

## Keys
| Key | Does |
|---|---|
| Print Screen | `HighResShot 1` (`[Commands] PrintScreen`) |

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation, Game (paused / running) |
| Depth of field | On / off, Focal distance, Aperture |
| Picture | Exposure, Contrast, Saturation, Temperature, Tint |
| Effects | Bloom, Vignette, Chromatic aberration, Grain |
| Status (read-only) | Position, Heading / pitch, Areas loaded |

Grey values: the game's own look, unchanged. The panel is its own copy, not the shared panel.

## Settings
`%APPDATA%\viewpoint-freecam\JediFallenOrder.ini`:
- `[Camera]` Speed 1000 (cm a second), HideFades, and DetailDistance 10: how many times further away grass, small objects and detailed models are drawn. Lower it if the game runs slowly.
- `[Commands]` PrintScreen: the console command it runs.
- Every shared setting applies.

## Limits
- The rest of the current planet or district loads while the camera is open, and goes again when it closes. *Areas loaded* in the panel shows how far it is.
- Areas load with everything in them, enemies included.
- With less than 500 MB of memory free, no more areas load.
