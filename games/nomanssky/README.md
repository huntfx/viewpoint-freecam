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
| Ctrl+**Open** (Ctrl+F5) | the game's own debug fly camera instead (its keys: W A S D E Q, ↑ / ↓ speed); its movement is logged |
| F9 | write the camera state to the log |

No **Pause** yet (key or panel row).

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Fly speed, Mouse / Controller sensitivity, Roll, Free rotation |
| Lens | Field of view |
| Status (read-only) | Position, Heading / pitch |

Free rotation makes no difference in space, where turning is always free. Roll and pitch are measured against the planet's up inside its atmosphere, against the game's own up axis in space.

## Settings
`%APPDATA%\viewpoint-freecam\NoMansSky.ini`:
- `[Camera]` Speed 50 (metres a second), AtmosphereHeight 1276: with `FreeRotation=0`, the height above a planet's surface radius up to which turning stays level (the game's own top of the atmosphere on normal planets; gas giants 2476). Planets and their radii come from the game's planet table.
- FreeRotation: this game's own default is 1 (as the camera always worked), written as a commented default into `NoMansSky.ini`; an active line in either file wins.
- Shared settings it ignores: Pause, MouseLook (the mouse always looks), KeepOnLevelChange, PauseOnOpen, KeepLook.
- `PanelInFrame` only takes effect when the game starts.
- The panel is drawn into the game's Vulkan frames by a Vulkan layer of the game's own process. At start the DLL writes the layer's description to `%LOCALAPPDATA%\viewpoint-freecam\vulkan\NoMansSky\` and points the game's Vulkan loader at it, in the game's process environment only. `PanelInFrame=0` leaves the layer out.

## Limits
- The panel is opaque in the game's frame: it's copied in, not blended.
- With HDR or an unusual display format the panel uses its own window, which shows only in windowed or borderless mode.
- The view is the game's detached debug camera: the player stays where it was, and the world loads around the camera as the game decides.
