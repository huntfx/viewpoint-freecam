# From Dust

Takes over the game's own camera while the camera is on; the game's camera keeps running underneath and takes back over when it goes off. Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Ubisoft LyN engine, 32-bit, Direct3D 9.
- `dinput8.dll`, in the game's folder next to `From_Dust.exe`. The game reads the keyboard and mouse through DirectInput, which is how the camera holds them back while flying.

## Keys
| Key | Does |
|---|---|
| Hud = H | the game's HUD shown / hidden: the same four display switches as in the game's options (HUD, timeline, decals, power radius), and while hidden the rest of the on-screen interface (tips, message boxes) isn't drawn either |
| Pause = F6 | the whole world frozen: creatures and villagers through the engine's own world pause, water, lava, plants and fire by stopping the engine's clock, and the water's moving surface held still; the camera keeps flying |
| Print Screen | not used |

The camera works only during play (not in menus), including while a tip or message box waits for its key; going back to the main menu switches it off. In the pause menu (also opened by the game when its window is minimised) the camera stays on and where it is, and the keys and mouse work the menu; the HUD comes back there and goes again when play resumes. A world paused with F6 stays paused after the pause menu.

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Fly speed, Mouse sensitivity, Field of view |
| Status (read-only) | Position, Heading / pitch, Roll, Frame time |

Grey row: the game's own field of view.

## Settings
`%APPDATA%\viewpoint-freecam\FromDust.ini`:
- `[Camera]` Speed 40 (world units a second; a map is about 768 across), MouseSensitivity 0.15 (° a mouse count), plus InvertY, FieldOfView (0 = the game's), ArrowLookSpeed, BlockGameKeys, BlockGameMouse.
- HideMenus = 1: the HUD is hidden when the camera goes on (H toggles it).
- Shared settings it ignores: KeepOnLevelChange (the camera goes off on a level change), PauseOnOpen (the camera opens with the world running; F6 pauses), HideHud, KeepLook. PanelInFrame has no effect (Direct3D 9: the panel is always a window).

## Limits
- Cutscenes show their own camera, not the free camera's.
- The settings panel is a separate window, so it shows only in windowed or borderless mode.
- The game was made for a high camera looking down: low or sideways views show the map's edges and unfinished scenery.
