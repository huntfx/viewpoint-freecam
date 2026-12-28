# Titan Quest Anniversary Edition

Drives the game's own free-fly camera. Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Iron Lore engine, 32-bit.
- `dinput8.dll`, in the game's folder next to `TQ.exe`. The game needs that file name: the camera holds game keys back through DirectInput while flying.

## Keys
| Key | Does |
|---|---|
| Shift, held | flies ×5 faster (`FastMultiplier`; also the controller's Fast); no slow key (Alt shows item labels in the game), only the controller's Slow |
| R (panel hidden) | resets the zoom |
| Q / E | not used: the game's camera has no roll |
| **Shadows** = F11 | shadows on / off while flying (F6 until build 66; F6 is Pause now) |
| **Portals** = F7 | view through doors and cave entrances on / off |
| **AreaDump** = F8 | test: log every area drawn in the next frame |
| **CaveLight** = F9 | minimum cave light on / off |
| **DoorOverlay** = F10 | test: the game's door view over the main view on / off |
| Print Screen | not used: the game's own screenshot key works |

The bold keys are in `[Keys]` of `TitanQuest.ini`.

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Fly speed, Mouse sensitivity, Field of view |
| View | Near plane, Far plane |
| Lighting | Ambient cave light |
| Status (read-only) | Areas loaded / waiting, Memory, Memory state, Frame time, Game (running / paused by F6 / paused by the game) |

Grey rows: the game's own field of view and near plane.

## Settings
`%APPDATA%\viewpoint-freecam\TitanQuest.ini`:
- `[Camera]` Speed 32 (game units, about metres, a second), MouseSensitivity 0.15 (° a pixel), plus FastMultiplier, FieldOfView (0 = the game's), BlockGameKeys, EyeDistance.
- `[View]` near and far plane, shadow distance, cave light.
- `[Loading]` how areas load and unload while flying.
- `[Memory]` the memory guard.
- `[Caves and doors]` what is drawn through doors and cave entrances.
- Shared settings it ignores: MouseLook, RollSpeed and FreeRotation (the game's free-fly mode takes only yaw / pitch), KeepOnLevelChange, KeepLook.

## Limits
- The game is 32-bit and runs out of address space if too much of the world is loaded. The memory guard stops new areas loading near that point, so distant areas can wait a while.
- Past a far plane of about 12,000, areas flash invisible: the game's own choice of which areas are in view starts jumping around.
- Mouse clicks still reach the game while flying.
- The game's HUD stays on screen.
- With the game's Direct3D 9 renderer the settings panel is a separate window, so it shows only in windowed or borderless mode (with Direct3D 11 it's drawn into the picture).
