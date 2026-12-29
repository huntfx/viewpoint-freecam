# Viewpoint Freecam

Free cameras for several games: press F5 to leave the character and fly around the world, with an on-screen settings panel. Each game's camera is a small DLL dropped next to the game's exe, named after a Windows input DLL the game loads (so nothing of the game's is renamed or replaced); it changes nothing on disk except its own settings and log files.

The shared code sits at the top of this folder. Each game has its own folder under `games/` with its source, `build.bat` and `install.ps1`.

- **What every camera does the same way** (keys, settings, panel): [conventions.md](conventions.md). Each game's README lists only what differs.

## Games
| Game | DLL |
|---|---|
| [Titan Quest Anniversary Edition](games/titanquest/README.md) | `dinput8.dll` (32-bit) |
| [Redout 2 / Redout](games/redout/README.md) | `xinput1_3.dll` (64-bit) |
| [Gravel](games/gravel/README.md) | `xinput1_3.dll` (64-bit) |
| [STAR WARS Jedi: Fallen Order](games/jedifallenorder/README.md) | `xinput1_3.dll` (64-bit) |
| [God of War (2018)](games/godofwar/README.md) | `xinput1_4.dll` (64-bit) |
| [From Dust](games/fromdust/README.md) | `dinput8.dll` (32-bit) |
| [No Man's Sky](games/nomanssky/README.md) | `xinput9_1_0.dll` (64-bit) |
| [Dying Light](games/dyinglight/README.md) | `xinput1_3.dll` (64-bit) |
| [Alien: Isolation](games/alienisolation/README.md) (test build) | `xinput1_3.dll` (32-bit) |

## Building and installing
- `games/<game>/build.bat` builds the DLL into `dist/<game>/`, with intermediate files in `build/<game>/`. Needs only VS 2022 Build Tools: no game, no Python.
- `games/<game>/install.ps1 on|off|status "<game's install folder>"` copies the DLL from `dist/<game>/` next to the game's exe (the game must be closed); `off` deletes it. Nothing of the game's is touched.
- How it gets loaded: the game imports a Windows DLL of that name, and Windows looks in the exe's folder first. Our DLL passes every call on to Windows' copy, so input works as normal.
- If another mod already uses that DLL name, `install.ps1` leaves it alone. Renaming the other mod's DLL to `<name>.orig.dll` lets both run: ours passes every call on to it instead of to Windows' copy.

## Settings and logs
Nothing is written into game folders.

| File | What |
|---|---|
| `%APPDATA%\viewpoint-freecam\settings.ini` | shared by every game: `[Keys]` Open / Exit / Panel / Pause, `[Camera]` settings that mean the same in every game, and `[Pad]` controller settings |
| `%APPDATA%\viewpoint-freecam\<Game>.ini` | one game's own settings (the name is in the game's README). Any shared setting can be set here too (same section and name); it wins for that game |
| `%LOCALAPPDATA%\viewpoint-freecam\logs\<Game>.log` | log of the current game session; the one before is kept as `<Game>.prev.log` |

- Every setting is written into its file as a **commented-out default** (`;Open=F5`) with a description above it. Removing the `;` makes it active. A commented default is rewritten when a newer build changes it, so the file always shows the current default; active lines are never touched. Missing files, sections and settings are added on each start.
- Lookup: the game's file (active line) > `settings.ini` (active line, shared settings only) > the game's own default for a shared setting, if it has one (commented in its file) > built-in default. Every value that differs from its default is logged with where it came from.
- Read when the game starts and again each time you open the camera, so the files can be edited while the game runs. Opening always starts from the files: what you changed in the panel, with the wheel or by zooming is gone once the camera is closed, so put values you want to keep in a file.
- Keys are written as names: `F1`–`F24`, `A`–`Z`, `0`–`9`, `Tab`, `Esc`, `Space`, `Enter`, `Shift`, `Ctrl`, `Alt`, `Insert`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, arrows, `Numpad0`–`9`, `Mouse4`, `Mouse5` and more (`fc_settings.h` `kKeyNames`), or a virtual-key code (`0x74`).
- Two games starting together can't clash: writes happen under a named mutex, and files are replaced whole (temp file + rename).

## Shared code
| File | What |
|---|---|
| `freecam_common.h` | include this one; `FC_COMMON_VERSION` (raise it on any change in behaviour; each game logs it) |
| `fc_proxy.h` | the stand-in side: `fc::loadOriginal(name)` (Windows' copy, or `<name>.orig.dll` next to ours), `fc::fillStubs` for the generated jump table |
| `fc_log.h` | `fc::openLog(game)` from `DllMain`, then `fc::logf(...)` from any thread; `fc::setDir`, `fc::envDir` |
| `fc_settings.h` | settings files (above): `fc::K` = the shared settings, `fc::Setting` lists for a game's own, `fc::loadSettings(game, list, n)` (can be called again: values go back to their defaults first), `fc::reloadSettings()` (the same again, when the player opens the camera), `fc::readSettingNow(setting)`, `fc::readSharedNow(&fc::K.x)` (a shared setting, game's file first), `fc::gameDefault(&fc::K.x, text)` (a game's own default for a shared setting), key names (`keyFromName`, `keyName`) |
| `fc_controls.h` | `fc::controls(...)`, once a frame: everything the player asks for, keyboard and controller together, as rates (fly, look, roll, zoom) and buttons just pressed. The keys, the buttons and the rules around them (faster / slower, what the panel takes over) are only here. Also `fc::mouseLook(dx, dy)` (mouse counts to degrees) and `fc::g_padInUse` (a controller is being used rather than keyboard / mouse) |
| `fc_input.h` | `fc::down(vk)`, `Press` (edge), `Repeat` (held-key repeat: 0.4 s, then every 60 ms), `zoom` (keeps the field of view within 1..179°), `wheelSpeed` |
| `fc_pad.h` | controllers, used through `fc_controls.h`: reads XInput controllers, or a DualShock 4 / DualSense directly if there is none; `fc::pad::hookImports` puts a filter that shows the game an untouched controller while the camera is on in the game's own XInput imports, and in what it gets when it looks XInput up while running. Not inside the stand-in DLL, because Steam's overlay answers before that is reached; checked again every second and whenever the camera goes on, because other overlays (Epic's) replace imports as well |
| `fc_import.h` | `fc::forEachImport` (a module's import table), `fc::replacePointer`, `fc::Where` (an address as `name.dll+0x1234` for the log) |
| `fc_pad_steam.h` | the same for games that read the controller through Steam Input (64-bit; part of `fc_pad.h`) |
| `fc_pad_unreal.h` | the same for Unreal Engine games, inside the engine, where every way of reading a controller ends up; `fc::pad::unreal::start(window, place, handlerAt)` |
| `fc_frame.h` | `FreeRotation`: `fc::Frame` (view direction, screen right, screen up) turned about its own axes (`look`), `fc::levelRoll` to fill a game's level-mode state back in from it, `fc::uprightRoll` for switching back upright, `fc::ueFrame` / `fc::ueRotator` for Unreal rotators |
| `fc_panel.h` | the settings panel (painted with GDI, shown by `fc_overlay.h`): rows, headings, white / grey for changed or not, hidden rows, rows that can't be changed right now, the standard Status block (`PanelDef::view`, plus the game's own lines) and help lines; worked by `fc::controls` (`panelPoll`); shown / hidden with `fc::K.panel` |
| `fc_overlay.h` | where a GDI-painted panel shows: drawn into the game's frame from a Direct3D 11 `Present` hook (works in exclusive fullscreen), by `fc_overlay_vk.h` in a Vulkan game, or its own click-through window over the game (other renderers, `PanelInFrame=0`); `fc::surfaceUpdate` once a frame, `fc::surfaceRedraw` on a change |
| `fc_overlay_vk.h` | Vulkan games only: the panel drawn into the game's frame by a Vulkan layer of the game's own process (`fc::vk::arm(game, inst)` from `DllMain` writes the layer manifest to `%LOCALAPPDATA%\viewpoint-freecam\vulkan\<Game>\` and sets `VK_ADD_LAYER_PATH` / `VK_INSTANCE_LAYERS` for the process). The panel is copied into the swapchain image, so it's opaque; 8- / 10-bit sRGB formats only, otherwise the window |
| `proxies/<dll>/` | pass-through stubs for each stand-in (`stubs.asm`, `exports.def`, `stub_names.h`), generated once from Windows' copy and committed: `xinput1_3`, `xinput1_4`, `xinput9_1_0` (64-bit), `xinput1_3_x86` (32-bit) |
| `gen_stubs.py` | makes `proxies/<dll>/` (`python gen_stubs.py C:\Windows\System32\<dll>.dll`; 32-bit: from `SysWOW64`, into `proxies/<dll>_x86/`); only needed for a new stand-in name. Keeps exports that have only an ordinal |
| `install-common.ps1` | install / remove / status for every game's `install.ps1` (never touches a DLL that isn't ours; recognises our DLLs by the text `viewpoint-freecam` inside them) |
| `.gitignore` | `build/` and `dist/` |

All headers are header-only (C++17 `inline` variables), build as 32-bit and 64-bit (VS 2022 `cl`), and need `user32.lib` + `gdi32.lib`.

## Adding a game
1. Pick the stand-in: a Windows DLL the game's exe imports directly (not delay-loaded; `dumpbin /dependents`) that Windows doesn't always load from System32 (not in `KnownDLLs`). Prefer the input DLLs (`xinput*`, `dinput8`), so gamepad input can be taken over later; avoid graphics DLLs (`dxgi`, `d3d*`) and `dwmapi` (ReShade, UE4SS). If `proxies/<dll>/` doesn't exist yet, run `gen_stubs.py` on Windows' copy.
2. Make `games/<game>/` with `build.bat`, `install.ps1` and `README.md` (copy another game's and change the names; `install.ps1` checks for the game's exe, then calls `Invoke-ProxyInstall` from `install-common.ps1`).
3. `#include "freecam_common.h"` and `"proxies/<dll>/stub_names.h"`, then `using fc::logf;` (and `using fc::down;`) if the code calls them unqualified.
4. `DllMain`: `fc::setDir(inst)`, `fc::openLog("<Game>")`, log a loaded line with `FC_COMMON_VERSION`, then `fc::fillStubs(fc::loadOriginal("<dll>"), g_real, STUB_NAMES, STUB_COUNT)` (copy another game's). A Vulkan game also includes `fc_overlay_vk.h`, returns at once from `DllMain` if `!fc::vk::besideExe(inst)` (a process the game started, loading the layer), and calls `fc::vk::arm("<Game>", inst)` after the log is open. Any DLL built with the shared code contains the text `viewpoint-freecam`, which is how `install.ps1` recognises it.
5. Settings: a list of `fc::Setting {section, key, type, &variable, size, description}` for the game's own settings (the variables' initial values are the defaults), then `fc::loadSettings("<Game>", list, n)` once the game is starting (not before the log is open), and `fc::reloadSettings()` each time the player opens the camera, before setting the start values (conventions.md, Opening the camera). Use `fc::K` for the shared keys and settings; add a setting to `kShared` only if it means the same in at least two games.
6. Controls: `fc::pad::hookImports()` in `DllMain`, `fc::pad::start()` once the settings are loaded, then once a frame `fc::Controls in = fc::controls(cameraOn, gameFocused, fc::P.visible)`. Use only what it returns (movement, look, roll, zoom, buttons just pressed) and add the mouse: each game reads its movement its own way, in counts, and `fc::mouseLook` turns it into degrees (and notes that the mouse is being used). Where a game differs, set `fc::g_controlOptions` first.
7. Panel: fill `fc::P.def` once: rows and callbacks, a row named `fc::LOOK_ROW` after the speed with `lookRow` (sensitivity; drawn and worked by the shared panel), then `view` (position, heading, pitch) for the standard Status block, and, if the camera can pause the game, a row named `fc::PAUSE_ROW` last under Camera with `pauseRow`, `paused` and `togglePause` (the shared panel draws and works it); `status` only for lines no other game has. Don't write the common lines yourself; every frame on the game thread `fc::panelUpdate(gameWindow, cameraOn)`; while the camera is on `fc::panelPoll(in)`. At camera on: `fc::P.visible = fc::K.panelOnStart != 0`.
8. Keys, settings and panel: follow [conventions.md](conventions.md), and list where the camera differs in the game's `README.md` (its parts are in `conventions.md`). Add a row to the Games table above.
