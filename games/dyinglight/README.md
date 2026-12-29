# Dying Light (2015)

Keys and settings not listed here follow [the conventions](../../conventions.md).

![The free camera above the rooftops of Harran, with the settings panel open](image.jpg)

## Install
- `xinput1_3.dll`, in the game's install folder, next to `DyingLightGame.exe`.
- Works with v1.52 and v1.55. If another version isn't compatible, the camera stays off and the log says so.
- **Valve Anti-Cheat: untested, use at your own risk.** Dying Light has Valve Anti-Cheat with an in-game online option, "VAC Secure Game" (off by default). According to [Valve's answer on the Steam forum](https://steamcommunity.com/app/239140/discussions/0/405691491125590147/#c405691491125715961), VAC bans only come from multiplayer sessions that said they were VAC secured when you joined; offline and single-player sessions aren't. So the camera should be safe from a VAC ban, but that hasn't been tested. Use it only in single-player or in games with that option off, and take the DLL out before joining anyone else's game.

## Keys
| Key | Does |
|---|---|
| **Pause** (no key by default) or the panel's Game row | game paused / running, time of day included (the game's timers stopped, as its own developer free camera does); paused when the camera goes on |

While the camera is on, the HUD and menus are hidden (the whole UI of the level) and the game gets no keyboard or mouse input, nor the Esc press that switches the camera off.
F5 does nothing while the game's own menu has it paused.

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation, Game (paused / running) |
| Status (read-only) | Position, Heading / pitch |

Game can't be changed while the game itself has stopped time.

## Settings
This game's own settings are described in `%APPDATA%\viewpoint-freecam\DyingLight.ini`.

These shared settings have no effect here: `KeepOnLevelChange`, `KeepLook`. The camera closes on a level change.

## Limits
- Only the current area is loaded.
- Zombies appear only near the player.
