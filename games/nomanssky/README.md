# No Man's Sky

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Hello Games' own engine, Vulkan, 64-bit.
- `xinput9_1_0.dll`, in `No Man's Sky\Binaries\`, next to `NMS.exe`.
- Play offline.

## Keys
| Key | Does |
|---|---|
| Mouse, arrow keys, Q / E | turn about the camera's own axes: six degrees of freedom, no fixed "up" (as in a spaceship). Space / Ctrl move towards the top / bottom of the screen |
| Shift / Alt with Q / E | roll ×2 / ×0.25 |
| Ctrl+**Open** (Ctrl+F5) | the game's own debug fly camera instead (its keys: W A S D E Q, ↑ / ↓ speed); its movement is logged |
| F9 | write the camera state to the log |
| **Hud** = H | the game's HUD shown / hidden (its own "HUD hidden" option) |

No **Pause** (F6) yet.

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Fly speed, Mouse sensitivity |
| Lens | Field of view |
| Screen | Hide HUD |

Grey field of view: the game's value, unchanged.

## Settings
`%APPDATA%\viewpoint-freecam\NoMansSky.ini`:
- `[Camera]` Speed 50 (metres a second), MouseSensitivity 5 (° a mouse step, as the game reads the mouse), MouseInvertY.
- Shared settings it ignores: Pause, MouseLook (the mouse always looks), KeepOnLevelChange, PauseOnOpen, HideMenus, KeepLook.
- Read when the game starts.
- The panel is drawn into the game's Vulkan frames by a Vulkan layer of the game's own process. At start the DLL writes the layer's description to `%LOCALAPPDATA%\viewpoint-freecam\vulkan\NoMansSky\` and points the game's Vulkan loader at it, in the game's process environment only. `PanelInFrame=0` leaves the layer out.

## Limits
- The panel is opaque in the game's frame: it's copied in, not blended.
- With HDR or an unusual display format the panel uses its own window, which shows only in windowed or borderless mode.
- The view is the game's detached debug camera: the player stays where it was, and the world loads around the camera as the game decides.
