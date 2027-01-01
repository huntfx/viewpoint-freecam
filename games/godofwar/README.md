# God of War (2018)

Keys and settings not listed here follow [the conventions](../../conventions.md).

![The free camera high above Kratos and Atreus, with the settings panel open](image.jpg)

## Install
- `xinput1_4.dll`, in the game's install folder, next to `GoW.exe`.
- Made for the exe dated 2022-05-25.
- The camera works through the game's photo mode: F5 opens photo mode and takes over its camera, without the photo mode's limit on how far the camera may move from Kratos. F5 also takes over a photo mode opened from the game's menu; then F5 / Esc leave photo mode open.

## Keys
| Key | Does |
|---|---|
| **Pause** | nothing: photo mode always pauses the game (the controller's Pause likewise) |

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation |
| Depth of field | Depth of field, Focus on, Focal distance, Intensity |
| Picture | Exposure, Filter, Filter strength |
| Effects | Vignette, Vignette falloff, Vignette size, Grain |
| Characters | Kratos, Atreus, Enemies |
| Status (read-only) | Position, Heading / pitch |

- **Focus on** keeps the focus on Kratos, Atreus or an enemy while you fly. Changing Focal distance takes over from there.
- **Filter** has photo mode's filters, and **Grain** uses the same numbers as photo mode.
- **Characters** hides them, with what they wear and carry. They are shown again when the camera closes.

## Settings
This game's own settings are described in `%APPDATA%\viewpoint-freecam\GodOfWar.ini`.

These shared settings have no effect here: `KeepOnLevelChange`, `PauseOnOpen`, `KeepLook`. The camera uses the game's photo mode, which always pauses and has its own look.

## Limits
- F5 only works where the game allows photo mode.
- The world is loaded around Kratos: far from him, areas may be missing or low-detail.
