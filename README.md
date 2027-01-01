# Viewpoint Freecam

Free cameras for several games. Press F5 to leave the character and fly around the world, and Tab for the settings panel.

Each camera is one small DLL placed next to the game's exe. None of the game's own files are changed, and deleting the DLL removes the camera.

- [How to use the camera](conventions.md#using-the-camera): keys, controller, settings and the panel.
- [Installing](#installing)
- [Settings and logs](#settings-and-logs)
- [For developers](#for-developers)

## Games
Each game's page covers where to install it, anything that works differently there, and known limits.

| Game | DLL | Download |
|---|---|---|
| [Alien: Isolation](games/alienisolation/README.md) | `xinput1_3.dll` (32-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=AlienIsolation-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22Alien%3A+Isolation%22) |
| [Cyberpunk 2077](games/cyberpunk2077/README.md) | `xinput9_1_0.dll` (64-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=Cyberpunk2077-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22Cyberpunk+2077%22) |
| [Dying Light](games/dyinglight/README.md) | `xinput1_3.dll` (64-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=DyingLight-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22Dying+Light%22) |
| [From Dust](games/fromdust/README.md) | `dinput8.dll` (32-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=FromDust-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22From+Dust%22) |
| [God of War (2018)](games/godofwar/README.md) | `xinput1_4.dll` (64-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=GodOfWar-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22God+of+War%22) |
| [Gravel](games/gravel/README.md) | `xinput1_3.dll` (64-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=Gravel-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22Gravel%22) |
| [No Man's Sky](games/nomanssky/README.md) | `xinput9_1_0.dll` (64-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=NoMansSky-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22No+Man%27s+Sky%22) |
| [Redout / Redout 2](games/redout/README.md) | `xinput1_3.dll` (64-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=Redout-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22Redout+%2F+Redout+2%22) |
| [Severed Steel](games/severedsteel/README.md) | `dsound.dll` (64-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=SeveredSteel-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22Severed+Steel%22) |
| [Star Wars Jedi: Fallen Order](games/jedifallenorder/README.md) | `xinput1_3.dll` (64-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=JediFallenOrder-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22Star+Wars+Jedi%3A+Fallen+Order%22) |
| [Star Wars Jedi: Survivor](games/jedisurvivor/README.md) | `xinput1_3.dll` (64-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=JediSurvivor-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22Star+Wars+Jedi%3A+Survivor%22) |
| [Titan Quest Anniversary Edition](games/titanquest/README.md) | `dinput8.dll` (32-bit) | [![Newest release](https://img.shields.io/github/v/release/huntfx/viewpoint-freecam?filter=TitanQuest-*&label=)](https://github.com/huntfx/viewpoint-freecam/releases?q=%22Titan+Quest%22) |

## Installing
1. Download the newest zip for your game from the [table above](#games).
2. Close the game.
3. Copy the DLL from the zip into the folder given on the game's page, next to the game's exe.

To remove the camera, delete the DLL.

**If another mod already uses the same DLL name**, don't replace its file. To use both, rename the other mod's DLL to `<name>.orig.dll` (for example `xinput1_3.orig.dll`), then copy this one in.

For more mods with that DLL name, rename each to `<name>.<anything>.dll` (for example `xinput1_3.mymod.dll`). The camera loads them all. Only `.orig.dll` also gets the game's calls to that DLL, so use that name for a mod that changes them, such as a controller mod. Don't keep a backup DLL under such a name, because it would be loaded too.

## Settings and logs
| File | Contents |
|---|---|
| `%APPDATA%\viewpoint-freecam\settings.ini` | Settings shared by every game: keys, camera and controller |
| `%APPDATA%\viewpoint-freecam\<Game>.ini` | One game's own settings |
| `%LOCALAPPDATA%\viewpoint-freecam\logs\<Game>.log` | Log of the last time the game ran. The one before is `<Game>.prev.log` |

The files are created the first time you start a game with the camera installed. To change a setting, remove the `;` in front of it and edit the value:

```ini
; Camera on / off.
Open=F6
```

- Changes are applied the next time the camera opens, so you can edit the files while the game runs.
- To change a shared setting for one game only, put it in that game's file, under the same `[section]`.
- Changes made while flying are lost when the camera closes. Put anything you want to keep in a file.
- Key names: `F1`–`F24`, `A`–`Z`, `0`–`9`, `Tab`, `Esc`, `Space`, `Enter`, `Shift`, `Ctrl`, `Alt`, `Insert`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, `Up`, `Down`, `Left`, `Right`, `Numpad0`–`Numpad9`, `MiddleMouse`, `Mouse4`, `Mouse5`, or `none` for no key. The full list is `kKeyNames` in `fc_settings.h`, and a virtual-key code such as `0x74` works too.

# For developers

The shared code is at the top of this folder. Each game has a folder under `games/` with its source, `build.bat`, `install.ps1` and `README.md`. The rules every camera follows are in [conventions.md](conventions.md#for-developers).

## How it works
- The game imports a Windows DLL such as `xinput1_3.dll`. Windows looks in the exe's folder first, so it loads ours, which passes every call on to Windows' copy (or to `<name>.orig.dll` if there is one). It also loads any other `<name>.<anything>.dll` in that folder.
- Building needs only Visual Studio's C++ tools, no game and no Python. Intermediate files go in `build/<game>/`. Git ignores `build/` and `dist/`.
- The headers are header-only (C++17 `inline` variables), build as 32-bit and 64-bit with VS 2022 `cl`, and need `user32.lib` and `gdi32.lib`.

## Building
You need Visual Studio 2022 or newer with the C++ tools. The free Build Tools are enough.

1. Run `games/<game>/build.bat`. The DLL ends up in `dist/<game>/`.
2. Close the game.
3. Run this from the viewpoint-freecam folder. It copies the DLL next to the game's exe.

```
powershell -ExecutionPolicy Bypass -File games\<game>\install.ps1 on "<game's install folder>"
```

Use `off` instead of `on` to remove it, or `status` to see whether it's installed. If another mod already uses the same DLL name, the script leaves that mod alone and stops.

## Releasing
On GitHub, go to **Actions > Release > Run workflow** and pick a game, or **All games** for a separate release of every game. GitHub builds it from the default branch, then makes the tag (`DyingLight-2026.12.29`) and the release with the zip (`DyingLight-ViewpointFreecam-2026.12.29.zip`). Nothing is published if the build fails.

- **Test run** only builds. The zip is on the run's page.
- A change to the shared code reaches players of a game only when that game is released again.
- The download column in the games table always shows the newest release, so it needs no editing.

## Versions
- A release's version is its date, without leading zeros: `2026.12.29`, or `2026.12.29.1` for a second release of the same game that day. Each game has its own releases.
- The release workflow passes it to `build.bat` in the `FC_VERSION` environment variable. Builds made without it are marked `dev`.
- It's shown in the DLL's Properties, the log and `install.ps1 status`.
- Each game's source also has a build number, which is only shown in the log.

## How settings files work
- Every setting is written into its file as a commented-out default (`;Open=F5`) with a description above it. Missing files, sections and settings are added each time the settings are read.
- If a newer build changes a default, the commented line is updated. Active lines are never touched.
- A value is looked up in this order:
  1. an active line in the game's file
  2. an active line in `settings.ini` (shared settings only)
  3. the game's own default for a shared setting, if it has one (commented in its file)
  4. the built-in default
- Values set in a file or by the game's own default are logged with where they came from.
- Two games starting together can't clash: writing is guarded by a named mutex, and files are replaced whole (temp file + rename).

## Shared code

### `freecam_common.h`
The one to include. Raise `FC_COMMON_VERSION` on any change in behaviour; each game logs it.

### `fc_proxy.h`
Standing in for the Windows DLL.
- `fc::loadOriginal(name)`: loads every `<name>.<anything>.dll` next to ours, except other copies of the camera. Returns `<name>.orig.dll` if it was one of them, otherwise Windows' copy.
- `fc::fillStubs`: fills the generated jump table.

### `fc_log.h`
- `fc::openLog(game)`: call from `DllMain`. After that, `fc::logf(...)` works from any thread.
- `fc::setDir`, `fc::envDir`: folder helpers.

### `fc_settings.h`
The settings files.
- `fc::K`: the shared settings. `fc::Setting`: one entry in a game's own list.
- `fc::loadSettings(game, title, list, n)`: reads the files. It can be called again, and values go back to their defaults first.
- `fc::reloadSettings()`: the same again, for when the player opens the camera.
- `fc::readSettingNow(setting)`: re-reads one of the game's own settings.
- `fc::readSharedNow(&fc::K.x)`: re-reads one shared setting, looking in the game's file first.
- `fc::gameDefault(&fc::K.x, text)`: gives a shared setting a different default in this game.
- `keyFromName`, `keyName`: key names.

### `fc_controls.h`
Keyboard and controller together. The keys, the buttons and the rules around them (faster / slower, what the panel takes over) are only here.
- `fc::controls(...)`: call once a frame. Returns what the player asks for, as rates (fly, look, roll, zoom) and buttons just pressed.
- `fc::mouseLook(dx, dy)`: turns mouse counts into degrees.
- `fc::cameraKey(vk)`: a key the camera uses, to keep from the game while it's on.
- `fc::g_padInUse`: a controller is being used rather than keyboard / mouse.

### `fc_input.h`
- `fc::down(vk)`: a key is held. `Press`: it was just pressed. `Repeat`: held-key repeat (after 0.4 s, then every 60 ms).
- `fc::keyEvent`: the key or mouse button a window message is about. `fc::sameKey`: compares it with a setting. `fc::directInputKey`: a key's number in DirectInput.
- `zoom`: keeps the field of view within 1–179°.
- `wheelSpeed`: changes the speed by wheel notches.

### `fc_pad.h`
Controllers, used through `fc_controls.h`. Reads XInput controllers, or a DualShock 4 / DualSense directly if there are none.

`fc::pad::hookImports` shows the game an untouched controller while the camera is on. It filters the game's own XInput imports, and what the game gets when it looks XInput up while running. The filter isn't inside our stand-in DLL because Steam's overlay answers before that is reached. It's checked again every second and whenever the camera opens, because other overlays (Epic's) replace imports too.

- `fc_pad_steam.h`: the same for games that use Steam Input (64-bit, part of `fc_pad.h`).
- `fc_pad_unreal.h`: the same for Unreal Engine games, inside the engine, where every way of reading a controller ends up. Start it with `fc::pad::unreal::start(window, place, handlerAt)`.

### `fc_import.h`
- `fc::forEachImport`: goes through a module's import table.
- `fc::replacePointer`: replaces a pointer.
- `fc::Where`: writes an address as `name.dll+0x1234` for the log.

### `fc_rawmouse.h`
Raw mouse input in a game whose engine also uses it (Unreal). Included separately, by the cameras that need it.
- `fc::rawMouseKeep(window)`: call every frame while the mouse looks around. Registers it if the engine has removed its own.
- `fc::rawMouseRelease()`: removes only our own registration. Call it when the mouse stops looking around, also when the game loses focus.

### `fc_frame.h`
The maths for `FreeRotation`.
- `fc::Frame`: view direction, screen right and screen up, turned about its own axes with `look`.
- `fc::levelRoll`: fills a game's level-mode state back in from the frame.
- `fc::capRoll`: keeps level mode's roll within 90° either way.
- `fc::ueFrame`, `fc::ueRotator`: convert Unreal rotators.

### `fc_panel.h`
The settings panel, painted with GDI and shown by `fc_overlay.h`. Handles rows, headings, colours, hidden rows, rows that can't be changed right now, the Status lines (`PanelDef::view`, plus the game's own) and the help lines. `fc::controls` works it (`panelPoll`), and `fc::K.panel` is the key that shows or hides it.

### Unreal Engine games
Code the Unreal cameras share. It uses names each game defines itself (offsets, camera state, panel rows), so these files are included in the middle of `freecam.cpp`, and each lists at its top what has to come before it.
- `fc_unreal.h`: finding engine code, and the way to the player's controller. Include it after the offsets.
- `fc_unreal_417.h`: Unreal 4.17 to 4.21 (Gravel, Fallen Order) and Respawn's version of 4.26 (Jedi: Survivor). Include it after the panel's rows and state.
- `fc_unreal_426.h`: Unreal 4.26 and 4.27 (Redout, Severed Steel), in the same place.
- `fc_unreal_426_engine.h`: where things are in Unreal 4.26 and 4.27, and finding its code. Include it first in those games; it includes `fc_unreal.h`.
- `fc_unreal_camera.h`: mouse look and keys. Included by the last two.
- `fc_unreal_fly.h`: opening the camera, flying, closing it. Include it after the game's own parts; its top lists the few steps each game writes itself (`game_opening`, `game_frame`, ...).
- `fc_unreal_start.h`: the window hook, the panel's set-up and start-up. Include it last.
- `fc_unreal_target.h`: holds the view through the game's view target. All but the two Jedi games, which only write the view.
- `fc_unreal_widgets.h`: hides the on-screen widgets (menus, HUD). Included by the 417 and 426 files.
- `fc_unreal_dof.h`: the depth of field's Intensity row: its formula, and the renderer's limits on the blur's size.
- `fc_unreal_sound.h`: stops the sound (Wwise) while the camera has a cutscene paused (Fallen Order, Survivor).
- `fc_unreal_lens.h`: writes that row's lens, and keeps the brightness the same. Included by the 417 and 426 files; each game or engine version has a small table (`LENS`) of where its settings are.

### `fc_overlay.h`
Puts the panel on screen. It's drawn into the game's frame from a `Present` hook in a Direct3D 11 or 12 game, which works in exclusive fullscreen, or by `fc_overlay_vk.h` in a Vulkan game. With other renderers, or `PanelInFrame=0`, it's a click-through window over the game.
- `fc::surfaceUpdate`: call once a frame. `fc::surfaceRedraw`: call on a change.

### `fc_overlay_d3d12.h`
The Direct3D 12 half of that hook. Used by `fc_overlay.h`; a game doesn't include or call it.

### `fc_overlay_vk.h`
Vulkan games only. A Vulkan layer in the game's own process draws the panel into the frame.
- `fc::vk::arm(game, inst)`, from `DllMain`, writes the layer's manifest to `%LOCALAPPDATA%\viewpoint-freecam\vulkan\<Game>\` and sets `VK_ADD_LAYER_PATH` and `VK_INSTANCE_LAYERS` for the process.
- The panel is copied into the swapchain image, so it's opaque. Only 8- and 10-bit sRGB formats work; others get the window.

### Other files
- `vcvars.bat`: called by every `build.bat`. Finds Visual Studio and sets up its 32-bit or 64-bit compiler.
- `version.bat`: called by every `build.bat`. Checks `FC_VERSION` and makes the version details for the DLL.
- `proxies/<dll>/`: pass-through stubs for each stand-in (`stubs.asm`, `exports.def`, `stub_names.h`), generated once from Windows' copy and committed.
- `gen_stubs.py`: makes those files, and is only needed for a new DLL name. Run `python gen_stubs.py C:\Windows\System32\<dll>.dll`, or use the copy in `SysWOW64` for 32-bit, which goes into `proxies/<dll>_x86/`. Exports that only have an ordinal are kept.
- `install-common.ps1`: install, remove and status for every game's `install.ps1`. It recognises our DLLs by the text `viewpoint-freecam` inside them and never touches any other.

## Adding a game
1. **Pick the DLL to stand in for.**
   - The game's exe has to import it directly, not delay-loaded (check with `dumpbin /dependents`), and it can't be in Windows' `KnownDLLs`, which always load from System32.
   - Prefer the input DLLs (`xinput*`, `dinput8`), so controller input can be taken over later. If the game ships its own copy of one, pick another small DLL instead (`dsound` in Severed Steel); controllers don't depend on it. Avoid graphics DLLs (`dxgi`, `d3d*`) and `dwmapi`, which ReShade and UE4SS use.
   - If `proxies/<dll>/` doesn't exist yet, run `gen_stubs.py`.
2. **Make `games/<game>/`.** Copy `build.bat`, `install.ps1` and `README.md` from another game and change the names. `install.ps1` checks for the game's exe, then calls `Invoke-ProxyInstall` from `install-common.ps1`.
3. **Include** `"freecam_common.h"` and `"proxies/<dll>/stub_names.h"`. Add `using fc::logf;` and `using fc::down;` if the code calls them unqualified.
4. **Write `DllMain`** (copy another game's):
   - Call `fc::setDir(inst)` and `fc::openLog("<Game>")`, and log a loaded line with `FC_VERSION_TEXT`, the build number and `FC_COMMON_VERSION`.
   - Then call `fc::fillStubs(fc::loadOriginal("<dll>"), g_real, STUB_NAMES, STUB_COUNT)`.
   - A Vulkan game also includes `fc_overlay_vk.h`. It returns from `DllMain` straight away if `!fc::vk::besideExe(inst)` (a process the game started, loading the layer), and calls `fc::vk::arm("<Game>", inst)` once the log is open.
5. **Settings:**
   - List the game's own as `fc::Setting {section, key, type, &variable, size, description}`. The variables' initial values are the defaults.
   - Call `fc::loadSettings("<Game>", "<game's full name>", list, n)` once the game is starting, after the log is open.
   - Call `fc::reloadSettings()` each time the player opens the camera, before setting the start values ([details](conventions.md#opening-the-camera)).
   - Use `fc::K` for the shared keys and settings. Only add to `kShared` if a setting means the same in at least two games.
6. **Controls:**
   - Call `fc::pad::hookImports()` in `DllMain`, and `fc::pad::start()` once the settings are loaded.
   - Once a frame, call `fc::Controls in = fc::controls(cameraOn, gameFocused)` and use only what it returns.
   - Add the mouse separately, as each game reads it its own way. `fc::mouseLook` turns the counts into degrees and notes that the mouse is being used.
7. **Panel:**
   - Fill `fc::P.def` once with the rows and callbacks, and `view` (position, heading, pitch) for the Status lines. Use `status` only for lines no other game has.
   - Add a row named `fc::LOOK_ROW` after the speed, with `lookRow`.
   - If the camera can pause the game, add a row named `fc::PAUSE_ROW` last under Camera, with `pauseRow`, `paused` and `togglePause`. The shared panel draws and works both of these rows.
   - When the camera opens, set `fc::P.visible = fc::K.panelOnStart != 0`.
   - Call `fc::panelUpdate(gameWindow, cameraOn)` every frame on the game thread, and `fc::panelPoll(in)` while the camera is on.
8. **Follow [conventions.md](conventions.md)**, list any differences in the game's `README.md`, and add the game to the table above, in alphabetical order (copy the download column and change the game's short name and full name in it) and to both lists in `.github/workflows/release.yml`. The short name is the one its settings file uses.
