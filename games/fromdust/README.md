# From Dust

Takes over the game's own camera while the camera is on; the game's camera keeps running underneath and takes back over when it goes off. Keys and settings not listed here follow [the conventions](../../conventions.md).

![The free camera low over a river valley, with the settings panel open](image.jpg)

## Install
- `dinput8.dll`, in the game's folder next to `From_Dust.exe`.

## Keys
| Key | Does |
|---|---|
| **Pause** (no key by default) or the panel's Game row | the whole world frozen: creatures and villagers through the engine's own world pause, water, lava, plants and fire by stopping the engine's clock, and the water's moving surface held still; the camera keeps flying; paused when the camera goes on (`PauseOnOpen`) |
| Print Screen | not used |

While the camera is on, the game's HUD is off (the same four display switches as in the game's options: HUD, timeline, decals, power radius), and the rest of the on-screen interface (tips, message boxes) isn't drawn either.

The camera works only during play (not in menus), including while a tip or message box waits for its key; going back to the main menu switches it off. In the pause menu (also opened by the game when its window is minimised) the camera stays on and where it is, and the keys, mouse and controller work the menu; the HUD comes back there and goes again when play resumes. A world paused by the camera stays paused after the pause menu.

While a tip or message box is waiting for its key, the game itself is stopped: the Game row says paused and can't be changed, and the Pause key does nothing. Close the camera and answer the message to go on.

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation, Game (paused / running) |
| Status (read-only) | Position, Heading / pitch |

## Settings
This game's own settings are described in `%APPDATA%\viewpoint-freecam\FromDust.ini`.

These shared settings have no effect here: `KeepOnLevelChange`, `KeepLook`, `PanelInFrame`. The camera closes on a level change.

## Limits
- Cutscenes show their own camera, not the free camera's.
- The settings panel is a separate window, so it shows only in windowed or borderless mode.
