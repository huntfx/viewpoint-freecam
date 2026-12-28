# Dying Light (2015)

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- Techland's Chrome Engine 6, 64-bit, Direct3D 11. Made on v1.55 and finds its hook points by name, so v1.52 works too. If a build changes the code it hooks, the camera stays off and says so in its log rather than risk a crash.
- `xinput1_3.dll`, in the game's install folder, next to `DyingLightGame.exe`.
- **Valve Anti-Cheat: untested, use at your own risk.** Dying Light has Valve Anti-Cheat with an in-game online option, "VAC Secure Game" (off by default). According to [Valve's answer on the Steam forum](https://steamcommunity.com/app/239140/discussions/0/405691491125590147/#c405691491125715961), VAC bans only come from multiplayer sessions that said they were VAC secured when you joined; offline and single-player sessions aren't. So the camera should be safe from a VAC ban, but that hasn't been tested. Use it only in single-player or in games with that option off, and take the DLL out before joining anyone else's game.

## Keys
| Key | Does |
|---|---|
| F6 | game paused / running, time of day included (the game's timers stopped, as its own developer free camera does); paused when the camera goes on |
| H | HUD and menus hidden / shown (the level's whole UI, as the developer free camera does) |
| R (panel hidden) | reset roll and zoom |
| F9 | write the camera's state to the log |

While the camera is on, the game gets no keyboard or mouse input, nor the Esc press that switches the camera off.
F5 does nothing while the game's own menu has it paused.

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Field of view, Roll, Free rotation, Mouse |

Grey row: the game's field of view when the camera went on, unchanged.

## Settings
`%APPDATA%\viewpoint-freecam\DyingLight.ini`:
- `[Camera]` Speed 10 (metres a second), MouseSensitivity 0.1 (° a mouse count).
- Shared settings used: the keys, PanelOnStart, PanelInFrame, WheelSpeedStep, MouseLook, InvertY, RollSpeed, FreeRotation, HideHud (1 = the HUD is hidden when the camera goes on), PauseOnOpen. Not used: KeepOnLevelChange (the camera goes off on a level change), HideMenus (menus go with the HUD), KeepLook.

## Limits
- Only the current area is loaded.
- Zombies appear only near the player.
