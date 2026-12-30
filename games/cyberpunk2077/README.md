# Cyberpunk 2077

Keys and settings not listed here follow [the conventions](../../conventions.md).

## Install
- `xinput9_1_0.dll`, in `bin\x64` in the game's install folder, next to `Cyberpunk2077.exe`.
- Made for version 2.51. In other versions the camera looks its addresses up in `cyberpunk2077_addresses.json`, a file the game installs next to its exe, so don't delete it. If the game has changed too much, F5 does nothing and the log says why.

## Keys
No differences.

## Panel rows
| Heading | Rows |
|---|---|
| Camera | Speed, Mouse / Controller sensitivity, Field of view, Roll, Free rotation, Game |
| Depth of field | Depth of field, Focal distance, Intensity, Focus range |
| Picture | Exposure, Contrast, Saturation |
| Effects | Bloom, Vignette, Chromatic aberration, Grain |
| Status (read-only) | Position, Heading / pitch |

## Settings
This game's own settings are described in `%APPDATA%\viewpoint-freecam\Cyberpunk2077.ini`.

These shared settings have no effect here: `KeepOnLevelChange` (the camera closes when another world is loaded), `KeepLook`.

## Limits
- The panel is a window on top of the game, so it needs windowed or borderless mode. `PanelInFrame=1` draws it into the picture instead, but made the game hang at startup with Steam's overlay on.
- F5 does nothing while a menu, a loading screen or a start-up video is showing.
- The game stops time itself in some places, such as the phone menu. The Game row is greyed out there and the Pause key does nothing.
- Sound is heard from the camera, and stops while the game is paused.
- People and cars appear around the camera instead of V while it is open.
- Pausing slows time to a millionth, as the game's own menu does, so nothing stands completely still.
- An effect that is switched off in the game's graphics options stays off, whatever its row says.
- The depth of field blurs with few samples, so a high Intensity shows a pattern instead of a smooth blur. It therefore starts at 0.25%, with a Focus range of ±100% (sharp from the camera to twice the focal distance).
- The camera stops 16 km from the middle of the map, where the game's coordinates end.
