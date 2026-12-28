# Conventions

What every camera does the same way, so the games feel alike. Each game's own README (`games/<game>/README.md`) lists only where that camera differs from this page and what it adds. When adding a game, follow this page; where the game can't, say so in its README.

## Keys
Keys in **bold** are in `[Keys]` of `%APPDATA%\viewpoint-freecam\settings.ini` and can be remapped there for every game, or in the game's own file for that game alone ([README](README.md#settings-and-logs)).

| Key | Does | Notes |
|---|---|---|
| **Open** = F5 | camera on / off | |
| **Exit** = Esc | camera off | |
| W S A D | fly forward / back / sideways, in the look direction | |
| Space / Ctrl | up / down | along the world's up; with `FreeRotation`, along the screen's up |
| Shift / Alt, held | ×4 faster / ×0.25 slower | |
| Mouse wheel | base speed × / ÷ `WheelSpeedStep` (1.25) a notch | `fc::wheelSpeed` |
| Mouse | look | `MouseLook`: `always`, or `hold` = only with the right button held. `FreeRotation`: 0 = turns about the world's up, up / down stops just short of straight up / down; 1 = turns about the camera's own axes (as in a spaceship, `fc_frame.h`). Every camera except Titan Quest (no roll); No Man's Sky's "world up" is the planet's, only inside its atmosphere (free in space), and its own default is 1 |
| Arrow keys | look, while the panel is hidden | |
| Z / X | zoom in / out (field of view), 30° a second | `fc::zoom` |
| Q / E | roll, `RollSpeed` (45) degrees a second | if the game's camera can roll |
| **Panel** = Tab | settings panel shown / hidden | `PanelOnStart` = shown when the camera goes on |
| ↑ ↓ / ← → (panel shown) | select a row / change it; Shift = 5 steps; held keys repeat | `fc_panel.h` |
| R / Shift+R (panel shown) | reset the row / every row | |
| **Hud** = H | the game's menus and HUD shown / hidden | if the game has a HUD that can be hidden |
| **Pause** = F6 | game paused / running | if the game can be paused |
| F7–F11 | free for the game's own extras | |
| Print Screen | screenshot | if the engine has a screenshot command |

## Settings
- **Shared** (`settings.ini`): `[Keys]` Open, Exit, Panel, Pause, Hud; `[Camera]` PanelOnStart, PanelInFrame, WheelSpeedStep, MouseLook, InvertY, RollSpeed, FreeRotation, KeepOnLevelChange, PauseOnOpen, HideHud, HideMenus, KeepLook. A setting belongs here only if it means the same in at least two games. A game that has no use for one ignores it; its README says which.
- A game can give a shared setting its own default (`fc::gameDefault`, before `loadSettings`): it's written as a commented default into the game's file, and an active line in either file still wins. Use it only to keep a camera's earlier behaviour (No Man's Sky: FreeRotation=1).
- **The game's own** (`<Game>.ini`): every camera has `[Camera] Speed` (start speed, in the game's units a second) and `[Camera] MouseSensitivity`. Anything else goes under a section named for what it's about.
- Every setting is written into its file with a description, so a game's README needn't repeat them: list the sections and what they cover.

## Panel
- A camera that supports `FreeRotation` has a "Free rotation" row (On / Off) to switch it while flying; R hands it back to the file's value. Switching keeps the view where it is (only within 1° of straight up / down does level mode go back to the last view it could follow). Switching back to level mode turns a view that is rolled past 90° (as after going over the top) upright (roll 0, same view direction; `fc::uprightRoll`), so level mode never stays upside down.
- It's drawn into the game's own picture, so it shows in exclusive fullscreen too (Direct3D 11 and Vulkan games; opaque in Vulkan, where it's copied in rather than blended). Where that isn't possible (other renderers, or `PanelInFrame=0`), it's a window on top of the game's and shows only in windowed or borderless mode.
- Rows sit under headings (Camera, Lens / view, Depth of field, Picture, Effects, ...).
- A grey row shows the game's own value, left unchanged. Changing it takes it over; R hands it back.
- Read-only numbers (loading, memory, frame time) go in a status block below the rows.

## A game's README
`games/<game>/README.md`, with these parts (copy another game's):
1. **Install:** the game, engine and 32 / 64-bit; the DLL's name; the folder it goes in (next to which exe).
2. **Keys:** only differences from the table above and keys of its own.
3. **Panel rows.**
4. **Settings:** the file's name, the start values of `Speed` and `MouseSensitivity` with their units, the other sections, and shared settings it ignores.
5. **Limits:** known things that don't work or look wrong.
