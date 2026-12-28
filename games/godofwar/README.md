# God of War (2018)

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Santa Monica Studio's own engine (PC version, 2022-05-25 exe), 64-bit, Direct3D 11.
- `xinput1_4.dll`, in the game's install folder, next to `GoW.exe`.
- The camera works through the game's photo mode: F5 opens photo mode and takes over its camera, without the photo mode's limit on how far the camera may move from Kratos. F5 also takes over a photo mode opened from the game's menu; then F5 / Esc leave photo mode open.

## Keys
| Key | Does |
|---|---|
| F6 | nothing: photo mode always pauses the game |
| H | the game's menus and HUD shown / hidden (hidden at the start when `HideMenus` = 1) |
| R (panel hidden) | reset roll and zoom |
| F9 | write the photo camera's state to the log |

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Field of view, Roll, Free rotation, Mouse |

Grey row: the field of view photo mode started with, unchanged.

## Settings
`%APPDATA%\viewpoint-freecam\GodOfWar.ini`:
- `[Camera]` Speed 8 (metres a second), MouseSensitivity 0.1 (° a mouse count).
- Shared settings used: the keys, PanelOnStart, PanelInFrame, WheelSpeedStep, MouseLook, InvertY, RollSpeed, FreeRotation, HideMenus. The others don't apply (photo mode pauses and keeps its own look).

## Limits
- F5 only works where the game allows photo mode, and does nothing while a level is still loading (press it again once the level shows).
- Photo mode's own menu stays on screen.
- The world is loaded around Kratos: far from him, areas may be missing or low-detail.
