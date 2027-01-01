# Conventions

How the cameras work in every game. Each game's own README only lists what's different there.

- [Using the camera](#using-the-camera): keys, controller, settings and the panel.
- [For developers](#for-developers): the rules to follow when adding or changing a game.

# Using the camera

## Keys
Keys in **bold** can be changed under `[Keys]` in `%APPDATA%\viewpoint-freecam\settings.ini`. To change one for a single game, put it in that game's file instead ([more about the files](README.md#settings-and-logs)).

| Key | Action |
|---|---|
| F5 (**Open**) | Camera on / off |
| Esc (**Exit**) | Return to the game |
| W (**Forward**), S (**Back**), A (**Left**), D (**Right**) | Fly |
| Space (**Up**) / Ctrl (**Down**) | Up / down |
| Shift (**Fast**) / Alt (**Slow**), hold | Fly 4× faster / slower, roll 2× faster / 4× slower |
| Mouse wheel | Change the flying speed |
| Mouse | Look around |
| Z (**ZoomIn**) / X (**ZoomOut**) | Zoom in / out |
| Q (**RollLeft**) / E (**RollRight**) | Roll, if the game's camera can |
| Tab (**Panel**) | Show / hide the settings panel |
| Not set (**Pause**) | Pause / unpause the game, if the camera can, for example `Pause=F6`. The panel's Game row does the same |
| Print Screen | Screenshot, if the game's engine has a command for it |

Two actions can share a key, and both then happen. So on a French keyboard, the keys W, A, Q and Z swap places by setting all four:

```ini
[Keys]
Forward=Z
Left=Q
RollLeft=A
ZoomIn=W
```

These change the panel's rows. They work the same while it's hidden, so you can change something with the panel out of the picture:

| Key | Action |
|---|---|
| ↑ / ↓ | Select a row |
| ← / → | Change it. Hold Shift (**Fast**) for steps 5 times as big, Alt (**Slow**) for a fifth |
| R (**Reset**) | Reset the row |

The arrow keys are fixed.

To reset everything, close the camera and open it again.

The game's menus and HUD are hidden while the camera is on, where the game allows it.

## Controller
Buttons in **bold** can be changed under `[Pad]` in the same files. PlayStation button names work too. The sticks and the D-pad are fixed.

| Control | Action |
|---|---|
| Left stick | Fly |
| Right stick | Look around |
| RT (**Up**) / LT (**Down**) | Up / down. Press further to go faster |
| A (**ZoomIn**) / X (**ZoomOut**) | Zoom in / out |
| LB (**RollLeft**) / RB (**RollRight**) | Roll |
| Left stick click (**Fast**) / right stick click (**Slow**) | Hold to fly faster / slower, same as Shift / Alt |
| Back (**Panel**) | Show / hide the settings panel |
| Start (**Pause**) | Pause / unpause the game |
| B (**Exit**) | Return to the game |
| D-pad | ↑ / ↓ select a row of the panel, ← / → change it. Fast and Slow change the step size. Works while the panel is hidden too |
| Y (**Reset**) | Reset the selected row, panel shown or hidden |
| Not set (**Open**) | Camera on / off, for example `Open=LS+RS` to click both sticks |

Panel, Pause and Exit only work while the camera is on. Open isn't set because the game also sees the buttons used for it, so pick some it doesn't use.

Xbox controllers, DualShock 4, DualSense and anything set up through Steam Input should work. The game ignores the controller while the camera is on.

## Settings
Every setting has a description in its file, and the files are read again each time the camera is opened. Changes made while flying (in the panel, with the mouse wheel or by zooming) are lost when the camera is closed, so put anything you want to keep in a file.

`FreeRotation` changes how looking around works:
- **0:** the horizon stays level, and you can't look past straight up or down. Space / Ctrl move along the world's up.
- **1:** turn freely in any direction, like a spaceship. Space / Ctrl move along the screen's up.

If the game can reopen the camera after a level change (`KeepOnLevelChange`), your changes are kept, but the camera starts from the new level's view.

## Panel
- White values have been changed, grey ones haven't. If the name is grey too, the row can't be changed right now.
- The Status lines at the bottom show the camera's position, heading (grows to the right) and pitch (positive is up).
- If the panel doesn't show in fullscreen, use windowed or borderless mode. It can only be drawn over exclusive fullscreen in Direct3D 11, Direct3D 12 and Vulkan games.

# For developers

Follow the section above and these rules when adding a game. If the game can't follow one, say so in its README.

## Controls
- The keys and buttons are settings (`fc::K`), and `fc_controls.h` turns them into movement. Never check for a fixed key such as `W` in a game: `fc::cameraKey` says which ones to keep from it, and `fc::sameKey` compares a key with a setting.
- The default keys are named here and in the READMEs, for example Shift for the Fast key. Shift / Alt are ×4 / ×0.25 for flying and ×2 / ×0.25 for rolling, the same as Fast / Slow.
- Mouse wheel: the speed is multiplied or divided by `WheelSpeedStep` (1.25) per notch (`fc::wheelSpeed`).
- Zoom changes the field of view by 30° a second (`fc::zoom`). Roll is `RollSpeed` (45° a second).
- `MouseSensitivity` is in degrees per mouse count, 0.1 in every game. `MouseLook` is `always`, or `hold` for only while the right button is held. With `always`, the right button does nothing: it must never pause mouse look.
- The panel's keys and buttons do the same whether it's shown or hidden, so they can't be used for anything else.
- The Exit press that closes the camera must never reach the game, or its pause menu could open. Hold it back until the key is let go: `fc::exitKeyHidden`, or `esc_rest` in the Unreal cameras.
- Panel steps come from `fc::panelSteps`, and held keys repeat.
- Always hide the HUD while the camera is on, and bring it back when it goes off. There's no key or setting for it.

`FreeRotation=1` turns about the camera's own axes (`fc_frame.h`). `0` turns about the world's up and stops just short of straight up / down. Every camera supports it except Titan Quest, which can't roll. The default is 1 in No Man's Sky and Redout / Redout 2. In No Man's Sky, "world up" is the planet's: it only applies inside the atmosphere, and space is always free.

## Controllers
- XInput is tried first, which covers Xbox controllers, most others, and anything Steam Input turns into one. If it has none (games that use Steam Input themselves), an Xbox controller is read from Windows' driver. If there's none there either, a DualShock 4 or DualSense is read directly.
- While the camera is on, the game sees a controller with nothing pressed. Buttons still held when it goes off stay hidden until they're let go.
- This works in Unreal Engine games however they read the controller. In others it works if they use XInput (directly or through a library such as SDL) or Steam Input, whether or not the game runs through Steam. Any other way isn't blocked.
- `fc::g_padInUse` says whether a controller is being used. It switches on with the first button, trigger or clear stick movement, and off with a key, mouse button or clear mouse movement. Stick drift, a bumped mouse and the Open key don't count.

## Settings files
- **Shared settings** go in `settings.ini`, and only if they mean the same in at least two games:
  - `[Keys]`: every key in bold in the tables above
  - `[Camera]`: PanelOnStart, PanelInFrame, WheelSpeedStep, MouseLook, MouseSensitivity, InvertY, RollSpeed, FreeRotation, KeepOnLevelChange, PauseOnOpen, KeepLook
  - `[Pad]`: Enabled, the buttons in the controller table, LookSpeed (120° a second), DeadZone, InvertY
- A game ignores the shared settings it has no use for, and its README says which.
- **A game's own settings** go in `<Game>.ini`. Every camera has `[Camera] Speed`, the start speed in the game's units per second. Anything else goes under a section named after what it's about.
- A game can have its own default for a shared setting (`fc::gameDefault`, before `loadSettings`). It's written as a commented default into the game's file, and an active line in either file still wins. Only use it where a game clearly suits another default, as with `FreeRotation=1` in No Man's Sky and Redout.
- Every setting needs a description. It's written into the file, so the README doesn't have to repeat it.

## Opening the camera
- Read the files again with `fc::reloadSettings`. Every panel row starts from them, or from the game's own value if the files don't set one.
- The exception is a camera that comes back by itself after a level change (`KeepOnLevelChange`). The player didn't close it, so it keeps the changed values. Position, direction and roll still start from the new level's view.

## Panel layout
- The title is `Viewpoint Freecam - <Game>` (`fc::panelTitle`). If one DLL serves several games, use the one that's running.
- Group rows under headings (Camera, Depth of field, Picture, Effects, ...).
- The rows under Camera have the same names and order in every game, without those a game can't do: Speed, Look sensitivity, Field of view, Roll, Free rotation, Game. ← / → changes the speed by one wheel notch, and the field of view and roll by 1°.
- Show enough decimals for a fifth of a step to be visible.
- Roll is a row under Camera, not a status line.

Some rows are the same in every game:
- **Look sensitivity** (`fc::LOOK_ROW`) shows "Mouse sensitivity" in degrees per mouse count, or "Controller sensitivity" (`[Pad] LookSpeed`, degrees a second) while a controller is used. R resets the one shown to the files' value.
- **Free rotation** (On / Off) is in every camera that supports `FreeRotation`. R resets it to the files' value.
  - Switching keeps the current view. Within 1° of straight up / down, level mode goes back to the last view it could follow.
  - In level mode, roll stops at 90° either way (`fc::capRoll`), for Q / E, the controller and the panel's Roll row. Switching to level mode with more roll than that brings it back to 90°, same direction. Free rotation has no limit.
- **Intensity** (`fc::BLUR_ROW`) is how strong the depth of field is, after Focal distance: the radius of the blur far behind the focus, in % of the picture's width. A press multiplies or divides it by 1.1.
  - It starts at the game's own blur, or at 0.25% if the game has none.
  - Moving the focus or zooming doesn't change it, and it must not change the brightness.
- **Focus range** comes after Intensity, in games whose depth of field has a sharp zone. ±20% means sharp from 20% closer than the focal distance to 20% further away.
- **Game** (`paused` / `running`) is the last row under Camera. ← / → does the same as the Pause key, once per press. R does nothing to it. Leave it out if the camera can't pause the game. It shows the game's real state. If the game itself holds the pause and the camera can't end it (a menu, for example), the row is greyed out (`PanelDef::off`) and the Pause key does nothing. If the camera can try but the game may refuse, the row stays usable and simply keeps its value when refused.

### Colours
| Name | Value | Meaning |
|---|---|---|
| white | white | changed by the player |
| white | grey | unchanged: the value from the files or the game |
| grey | grey | can't be changed right now |

- A value stepped back to where it started is grey again, and so is one reset with R (`PanelDef::edited`).
- The Game row's value is always white while it can be changed.
- Turn a row off (`PanelDef::off`) when changing it would do nothing right now, such as a race-only effect outside a race. The selection skips it, it's never changed or reset, and its setting is kept for when it works again. If the selected row turns off, the selection moves to the nearest usable row below, or above if there is none.
- Leave a row on if it can usefully be set in advance (No Man's Sky's Free rotation in space, Titan Quest's cave light outside caves), or if changing it switches its effect on (Focal distance with depth of field off).

### Status
Read-only lines below the rows (`fc::commonStatus`), in this order:
1. Position, in the same unit as the speed row (metres in Unreal games).
2. Heading and pitch, in degrees.
3. The game's own lines, if it needs any (Titan Quest: areas and memory).

### Help lines
- Three lines at the bottom (`fc::helpText`) show the current keys for working the panel and returning to the game. To keep them short, they leave out the other keys (pause, zoom, roll, ...) and the Shift / Alt steps.
- While a controller is used, they show its buttons as set in `[Pad]`. Actions with no button are left out.
- Buttons are shown as printed on an Xbox controller (Ⓐ Ⓑ Ⓧ Ⓨ, ☰ for Start, ⧉ for Back), or a PlayStation one (✕ ○ □ △, Options, Share) if a DualShock 4 / DualSense is read directly.

### Drawing
The panel is drawn into the game's own picture in Direct3D 11, Direct3D 12 and Vulkan games, so it also shows in exclusive fullscreen. In Vulkan it's opaque, because it's copied in rather than blended. With other renderers, or `PanelInFrame=0`, it's a window on top of the game that only shows in windowed or borderless mode.

## A game's README
Copy another game's `games/<game>/README.md` and keep the same parts:
1. **Install:** the DLL's name, the folder it goes in (next to which exe), and which versions of the game it works with, if that matters.
2. **Keys:** only what differs from the tables above, and any extra keys.
3. **Panel rows**
4. **Settings:** where the file is, the shared settings the game ignores, and anything the file's own descriptions don't cover. Don't list the settings.
5. **Limits:** known things that don't work or look wrong. Leave out anything obvious.
