# Conventions

What every camera does the same way, so the games feel alike. Each game's own README (`games/<game>/README.md`) lists only where that camera differs from this page and what it adds. When adding a game, follow this page; where the game can't, say so in its README.

## Keys
Keys in **bold** are in `[Keys]` of `%APPDATA%\viewpoint-freecam\settings.ini` and can be remapped there for every game, or in the game's own file for that game alone ([README](README.md#settings-and-logs)).

| Key | Does | Notes |
|---|---|---|
| **Open** = F5 | camera on / off | |
| **Exit** = Esc | return to the game | |
| W S A D | fly forward / back / sideways, in the look direction | |
| Space / Ctrl | up / down | along the world's up; with `FreeRotation`, along the screen's up |
| Shift / Alt, held | flying ×4 faster / ×0.25 slower; rolling ×2 / ×0.25 | the same factors with a controller |
| Mouse wheel | base speed × / ÷ `WheelSpeedStep` (1.25) a notch | `fc::wheelSpeed` |
| Mouse | look | `MouseSensitivity`: degrees a mouse count, 0.1 in every game. `MouseLook`: `always`, or `hold` = only with the right button held. `FreeRotation`: 0 = turns about the world's up, up / down stops just short of straight up / down; 1 = turns about the camera's own axes (as in a spaceship, `fc_frame.h`). Every camera except Titan Quest (no roll); No Man's Sky's "world up" is the planet's, only inside its atmosphere (free in space), and its own default is 1 |
| Arrow keys | look, while the panel is hidden | |
| Z / X | zoom in / out (field of view), 30° a second | `fc::zoom` |
| Q / E | roll, `RollSpeed` (45) degrees a second | if the game's camera can roll |
| **Panel** = Tab | settings panel shown / hidden | `PanelOnStart` = shown when the camera goes on |
| ↑ ↓ / ← → (panel shown) | select a row / change it; Shift = 5 steps, Alt = a fifth of one; held keys repeat | `fc::panelSteps`. Alt works here in every game, also where it doesn't slow the flying |
| R (panel shown) | reset the row | every row: close and open the camera |
| R (panel hidden) | reset roll and zoom | |
| **Pause** = none | game paused / running | if the game can be paused; no key by default, because the panel's Game row does it (set e.g. `Pause=F6`) |
| F7–F11 | free for the game's own extras | |
| Print Screen | screenshot | if the engine has a screenshot command |

## HUD
The game's menus and HUD are always hidden while the camera is on, where the game lets them be, and come back when it goes off. There is no key or setting for it.

## Controller
Works in every camera. The buttons (bold) are in `[Pad]` of `settings.ini` (or the game's own file) and can all be remapped, PlayStation names included; the sticks and the D-pad are fixed.

| Control | Does | Notes |
|---|---|---|
| Left stick / right stick | fly / look | `LookSpeed` (120° a second), `DeadZone`, `InvertY` |
| **Up** = RT / **Down** = LT | up / down | faster the further the trigger is pressed |
| **ZoomIn** = A / **ZoomOut** = X | zoom in / out | |
| **RollLeft** = LB / **RollRight** = RB | roll | as Q / E |
| **Fast** = left stick click / **Slow** = right stick click, held | as Shift / Alt | |
| **Panel** = Back / **Pause** = Start / **Exit** = B | as the keys of the same name | only while the camera is on |
| **Reset** = Y | as R: panel hidden, roll and zoom; panel shown, the row | |
| D-pad, panel hidden | up / down: speed, one wheel notch | |
| D-pad, panel shown | select a row / change it; with Fast: 5 steps, with Slow: a fifth of one | |
| **Open** = none | camera on / off | off by default, because the game sees the buttons that open the camera; e.g. `Open=LS+RS` for both sticks clicked |

- Works with XInput controllers (Xbox, most others, and anything Steam Input turns into one); if XInput has none (games that use Steam Input themselves), an Xbox controller is read at Windows' driver, and with none there either, a DualShock 4 or DualSense is read directly.
- While the camera is on the game sees a controller with nothing pressed. Buttons still held when the camera goes off stay hidden until they are let go. This covers Unreal Engine games however they read it, and others that read it through XInput (directly or through a library such as SDL) or Steam Input, whether or not the game runs through Steam; another way isn't held back.

## Settings
- **Shared** (`settings.ini`): `[Keys]` Open, Exit, Panel, Pause; `[Camera]` PanelOnStart, PanelInFrame, WheelSpeedStep, MouseLook, MouseSensitivity, InvertY, RollSpeed, FreeRotation, KeepOnLevelChange, PauseOnOpen, KeepLook; `[Pad]` (Controller, above). A setting belongs here only if it means the same in at least two games. A game that has no use for one ignores it; its README says which.
- A game can give a shared setting its own default (`fc::gameDefault`, before `loadSettings`): it's written as a commented default into the game's file, and an active line in either file still wins. Use it only to keep a camera's earlier behaviour (No Man's Sky: FreeRotation=1).
- **The game's own** (`<Game>.ini`): every camera has `[Camera] Speed` (start speed, in the game's units a second). Anything else goes under a section named for what it's about.
- Every setting is written into its file with a description, so a game's README needn't repeat them: list the sections and what they cover.

## Opening the camera
- Opening always starts fresh, the same in every camera: the settings files are read again (`fc::reloadSettings`) and every panel row starts from them, or from the game's own value where the files set none. Nothing changed in the panel, with the wheel or by zooming survives closing. This is also how to reset everything.
- Exception: a camera that comes back by itself after a level change (`KeepOnLevelChange`) keeps the changed values, as the player didn't close it. Place, direction and roll start from the new level's view.

## Panel
- A camera that supports `FreeRotation` has a "Free rotation" row (On / Off) to switch it while flying; R hands it back to the file's value. Switching keeps the view where it is (only within 1° of straight up / down does level mode go back to the last view it could follow). Switching back to level mode turns a view that is rolled past 90° (as after going over the top) upright (roll 0, same view direction; `fc::uprightRoll`), so level mode never stays upside down.
- It's drawn into the game's own picture, so it shows in exclusive fullscreen too (Direct3D 11 and Vulkan games; opaque in Vulkan, where it's copied in rather than blended). Where that isn't possible (other renderers, or `PanelInFrame=0`), it's a window on top of the game's and shows only in windowed or borderless mode.
- The title is "Viewpoint Freecam - <Game>" (`fc::panelTitle`), with the game that is running where one DLL serves several.
- Rows sit under headings (Camera, Lens / view, Depth of field, Picture, Effects, ...).
- Colours: a white name = the row can be changed, a white value = the player changed it; a grey value is the one the row started with, from the files or the game's own (`PanelDef::edited`). So white + white = changed, white + grey = unchanged, grey + grey = can't be changed right now. A value stepped back to the start is grey again. R makes the value grey. The Game row's paused / running is a state, always white while it can be changed.
- A row whose change would have no effect right now (a race-only effect outside a race, say) is **off** (`PanelDef::off`): grey + grey, skipped by the selection, never changed or reset. Its setting is kept for when it works again. If the selected row goes off, the selection moves to the nearest usable row below, else above. Not off: a row that is only waiting for a place (No Man's Sky's Free rotation in space, Titan Quest's cave light outside caves), so it can be set beforehand; a row whose change switches its effect on (Focal distance with depth of field off).
- A read-only **Status** block below the rows, the same in every camera (`fc::commonStatus`), in this order:
  1. Position (in the unit the speed row uses; metres in Unreal games).
  2. Heading / pitch, in degrees: heading grows to the right, pitch is + looking up.
  3. The game's own lines, if it needs any (Titan Quest: areas and memory).
- Roll is a row under Camera, not a status line.
- Values show enough decimals for a fifth of a step to be seen.
- **Look sensitivity** comes after the speed (Redout, which has no speed row: after Free rotation): "Mouse sensitivity" in degrees a mouse count, or "Controller sensitivity" (`[Pad] LookSpeed`, degrees a second) while a controller is used (`fc::LOOK_ROW`). R hands the one shown back to the files' value.
- **Game** is the last row under Camera (Redout: under Lens): `paused` / `running`; ← / → does what the Pause key does, once per press. R leaves it alone. Left out where the camera can't pause the game.
- Three help lines at the bottom (`fc::helpText`), with the keys as they are set: only what works the panel, and the way back to the game. Other keys (pause, zoom, roll, ...) aren't listed. While a controller is used they name its buttons instead, as set in `[Pad]`; an action with no button is left out. Shift / Alt steps aren't mentioned there, to keep the lines short. Shown as printed on an Xbox controller (Ⓐ Ⓑ Ⓧ Ⓨ, ☰ for Start, ⧉ for Back), or a PlayStation one (✕ ○ □ △, Options, Share) when a DualShock 4 / DualSense is read directly.
- A controller counts as used from the first button, trigger or clear stick movement until a key, a mouse button or clear mouse movement, and the other way round; stick drift and a bumped mouse don't count, nor does the Open key (`fc::g_padInUse`).

## A game's README
`games/<game>/README.md`, with these parts (copy another game's):
1. **Install:** the game, engine and 32 / 64-bit; the DLL's name; the folder it goes in (next to which exe).
2. **Keys:** only differences from the table above and keys of its own.
3. **Panel rows.**
4. **Settings:** the file's name, the start value of `Speed` with its unit, the other sections, and shared settings it ignores.
5. **Limits:** known things that don't work or look wrong.
