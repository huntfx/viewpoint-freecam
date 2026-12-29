# No Man's Sky

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Hello Games' own engine, Vulkan, 64-bit.
- `xinput9_1_0.dll`, in `No Man's Sky\Binaries\`, next to `NMS.exe`.
- Play offline.

## Keys
| Key | Does |
|---|---|
| Mouse, arrow keys, Q / E | by default turn about the camera's own axes: six degrees of freedom, no fixed "up" (as in a spaceship). Space / Ctrl move towards the top / bottom of the screen. With `FreeRotation=0` (or the panel row Off): inside a planet's atmosphere, level turning about that planet's up where the camera is, so the horizon stays level all round the planet; Space / Ctrl along that up. Above `AtmosphereHeight` (space), turning stays free. A view that is upside down when level turning starts (row switched Off, or flying into an atmosphere) is turned upright |
| R (panel hidden) | resets the zoom; inside an atmosphere also turns the view upright |

No **Pause** yet (key or panel row).

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Fly speed, Mouse / Controller sensitivity, Roll, Free rotation |
| Lens | Field of view |
| Status (read-only) | Position, Heading / pitch |

Free rotation makes no difference in space, where turning is always free. Roll and pitch are measured against the planet's up inside its atmosphere, against the game's own up axis in space.

## Settings
This game's own settings are described in `%APPDATA%\viewpoint-freecam\NoMansSky.ini`.

`FreeRotation` is on by default in this game.

These shared settings have no effect here: `Pause`, `MouseLook`, `KeepOnLevelChange`, `PauseOnOpen`, `KeepLook`.

`PanelInFrame` is only read when the game starts. While it's on, the panel is drawn by a Vulkan layer that only this game loads, and a small file describing the layer is written to `%LOCALAPPDATA%\viewpoint-freecam\vulkan\NoMansSky\`.

## Limits
- With HDR or an unusual display format the panel uses its own window, which shows only in windowed or borderless mode.
- Plants only load around the camera while the player is on a planet, not in space.
