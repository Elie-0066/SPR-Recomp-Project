# Controls

> [!NOTE]
> This page comes from TotK Recomp; SPR Recomp keeps the same input code, so it applies to *Splatoon Raiders*. Setting
> and file names are written below with the TotK Recomp names: read `TOTK_*` as `DKB_*` if you prefer (both work, `DKB_`
> wins), `totk.ini` as `dkb.ini` and `totk.exe` as `spr-recomp.exe`. The "Action" column and the game-specific
> examples (mouse camera, scripted input) describe TotK or Bananza; in Raiders the buttons do what the game assigns.

## Aiming up and down in Splatoon Raiders

If the right stick only turns the view left and right, the game's own **Motion Controls** option is on. With it on,
*Splatoon Raiders*, like the other Splatoon games, aims up and down with the controller's gyro only. This happens on
every controller: one without a gyro (an Xbox pad, or a multi-mode pad in its Xbox or XInput mode) cannot aim up or
down at all, and one with a gyro aims vertically by tilting it. To aim with both stick axes, turn **Motion Controls**
off in the game's options menu (the in-game settings, not the F1 menu). The F1 menu's motion setting (`motion = 0`)
only stops sending gyro data: the game keeps its option, and the stick still turns only left and right.
(SPR issues #2 and #23.)

A gamepad's gyro reads a small turn even at rest (its bias, often 0.5 to 2 degrees a second). The Switch removes it
while the controller lies still, and so does the host (`runtime/motion_fusion.c` `zero_drift`): once the gyro and the
accelerometer have held steady for a second, the rate they read is learnt as the bias and taken off every sample. The
log says `motion: gyro bias ... learnt while the controller rested` the first time. Before this, motion aiming drifted
slowly upward or sideways until the recentre button no longer brought the view back; if it drifts, set the controller
down for a few seconds. Held in the hand it trembles too much to be taken for still; there, the accelerometer's up
direction slowly teaches the part of the bias that tilts the view up or down, but not the sideways part.

Input comes from the first SDL3 gamepad, the keyboard and the mouse, merged into one Switch controller (`runtime/input_win.c`). Buttons are ORed; each stick takes the source with the larger deflection. Keys and mouse buttons count only while the game window is in the foreground. `TOTK_INPUT=none` disables both (automated runs). `TOTK_*` settings can also be set in `totk.ini` next to `totk.exe` (`input = none`, `motion = 0`, `rumble = 0`); the environment overrides the file. `TOTK_RUMBLE_STRENGTH` is the rumble strength in percent (0 to 300, default 130; 0 is the same as `rumble = 0`). `TOTK_RUMBLE_CURVE` is the exponent applied to the amplitude before the strength (0.2 to 1.5, default 0.6; lower makes weak pulses stronger, 1 is linear). `TOTK_RUMBLE_TRIGGERS=1` also drives the impulse triggers of an Xbox pad.

`TOTK_PAD_LAYOUT` (`pad_layout`, the *Button layout* row on the Controls tab, live) picks which face button is Switch A:

- `nintendo`: by position, as on a Switch (the table below).
- `xbox`: south A, east B, west X, north Y, as an Xbox pad labels them; on a PlayStation pad cross is A, circle B, square X, triangle Y.
- `auto` (default): `nintendo` for a pad whose east button SDL reports labelled A (Switch Pro Controller, Nintendo-layout pads), `xbox` for the others.
- `xbox_prompts`: the buttons as `nintendo`, and the game's prompts name the Xbox labels (see Xbox button prompts below).
- `pc_prompts`: the buttons as `auto`, and the game's prompts show the keyboard keys and mouse buttons (see PC button prompts below).

The log names the layout in effect (`input: gamepad layout ...`); the menu shows it under *Automatic*. With `nintendo`, `xbox` and `auto` the game's button prompts stay Switch letters; `xbox_prompts` and `pc_prompts` change them.

| Switch | Gamepad (by position, Nintendo layout) | Keyboard and mouse | Action in TotK |
|---|---|---|---|
| Left stick | left stick | W A S D | move |
| Right stick | right stick | mouse; arrow keys as a second source | camera |
| Y | west | F | attack |
| ZL | left trigger (over 50%) | right mouse button, Z | shield, lock on |
| ZR | right trigger (over 50%) | left mouse button, X | bow |
| X | north | Left Shift | jump |
| B | south | Space | run, cancel |
| A | east | E | interact, pick up |
| L | left shoulder | Q | abilities |
| R | right shoulder | R | throw weapon |
| Left stick click | left stick click | Left Ctrl | crouch |
| Right stick click | right stick click | C | first-person view |
| D-pad left, up, right, down | D-pad | 1 2 3 4 | quick-select |
| Plus | Start | Tab | menu, inventory |
| Minus | Back | M | map |

Esc is unbound in the game; it opens the settings menu and releases the mouse cursor (see Mouse camera). Z and X duplicate ZL and ZR so menu pages turn with two neighbouring keys; the menu tabs (L, R) are Q and R. The mouse wheel is unbound. The bindings are the tables of `input_map` in `runtime/input_map.c`: the keys (platform-neutral key ids) and one gamepad table per layout (gamepad inputs by position); `runtime/input_win.c` translates Win32 virtual keys and SDL buttons.

## Xbox button prompts

`pad_layout = xbox_prompts` (*Xbox prompts (A right)* on the Controls tab) is for an Xbox pad played by position. The buttons work as with `nintendo`: the right button, labelled B, does Switch A (interact, confirm), and the bottom one, labelled A, does Switch B (run, cancel). The letters the game shows are swapped to match the labels, A with B and X with Y, so each prompt names the button to press. The other layouts leave the prompts alone: with `xbox` the Switch letters already match the labels.

The swapped letters are part of the game's textures, fonts and messages, so they follow the layout and not the bindings. A button remapped with a `bind_` line or on the Controls tab keeps the letter the game draws for it, and the prompt then names the wrong button. Use `xbox_prompts` with the default bindings.

The buttons change at once, but the game reads its UI archive and fonts once at boot, so the prompts change at the next start (the menu says *prompts change after restart*). `xbox_prompts` loads `romfs-patches-xbox` next to `romfs-index.bin` in place of `romfs-patches` (`runtime/romfs.c`, `overlay_init`): the same 60 fps patches, with the swap made from the game's own files by `tools/make_romfs_patches.py --xbox-prompts`, which the setup runs next to the plain one:

- the action prompt (`DoCommand_00`) draws the letter images `Nt_KeyTexA/B/X/Y_00`, whose image data is swapped, in a diamond that names the other face buttons. The diamond's letters are text the game takes from `LayoutMsg/DoCommand_00.msbt` of each language's `Mals` archive (and the layout's own text panes behind it); both are swapped. The diamond's shape shows the button's position and stays.
- every other prompt is text in the button font (`scft/External.bfotf` in each `Font/Font*.Nin_NX_NVN.bfarc.zs`, glyphs U+E040 to U+E043); the A and B, X and Y glyphs are swapped.

Without the folder (an install made by an older setup, or one where the setup could not prepare it and showed a warning) the menu says the files are missing, the log has `RomFS overlay: pad_layout = xbox_prompts, but ...`, and the Switch prompts stay; running the setup again on the install folder writes it. In a source build, `.venv-py314\Scripts\python tools\make_romfs_patches.py --version <ver> --xbox-prompts` writes `build\<ver>\romfs-patches-xbox`.


## PC button prompts

`pad_layout = pc_prompts` (*PC prompts (keyboard and mouse)* on the Controls tab) shows the key or mouse button that presses each Switch button. A controller works as with `auto`. The prompts follow the keyboard defaults:

| Switch | Prompt |
|---|---|
| A, B, X, Y | E, Space, Shift, F |
| L, R, ZL, ZR | Q, R, right mouse button, left mouse button |
| Plus, Minus | Tab, M |
| D-pad | 1 (left), 2 (up), 3 (right), 4 (down), as a cross or the key of the direction meant |
| Left stick | W A S D |
| Right stick | the mouse, with C (the right stick click) in it: SPR uses the same picture for moving the stick and for clicking it |

A key is a rounded cap with its label cut from the game's own button font (`NinDev-Treasure_00`); a mouse button is a mouse with the pressed button dark. Both have the colours of the game's own buttons. The drawings are TotK Recomp's PC prompts (`tools/button_icons.py`, unmodified).

The game loads `romfs-patches-pc` in place of `romfs-patches`, as it does for the Xbox prompts (`runtime/romfs.c`, `overlay_init`), written by `tools/raiders_pc_prompts.py`, which the setup runs next to the Xbox tool:

- prompts in text use the pictogram font `font/SpPictogram.bffnt` of each `Font/Font*.Nin_Ounce_NVN2.bfarc.zs`: U+E301 to U+E312 (A B X Y, Plus, Minus, L R ZL ZR, the two sticks, the d-pad and its four directions; U+E300 is empty). Its sheets are stored bottom row first, each picture upside down. Each glyph keeps its widths, and the icon fills the box of the game's own picture.
- the menus' key guides use the textures `KeyGuide_00` to `_07`, `_15`, `_16` and `CrossKey_00` of the layout archives, in ASTC 4x4, 5x4 or 6x6. The tool encodes them itself (one partition, 4 x 4 weights), so the setup needs no ASTC encoder.

Prompts drawn from other pictures (the sticks' tutorial images, the blank L/R/ZL/ZR caps that carry a text pane, Home and Capture) keep the Switch icons. The setup passes the install's `dkb.ini` as `--binds`, so the prompts show the first key of each `bind_` line. After a binding changes (the Controls tab, or `dkb.ini` before a start), the game draws them again in the background, at low priority, with the command the setup wrote to `pc-prompts-redraw.txt` (`runtime/romfs.c`, `romfs_pc_prompts_follow`): about 15 seconds and 450 MB of memory, as the largest layout archive is decompressed whole. They change at the next start, like the Xbox ones; the menu says so under the layout. Nothing runs with another layout. Without the folder the menu says the files are missing. In a source build, `.venv-py314\Scripts\python tools\raiders_pc_prompts.py --romfs <romfs> --out <install>\romfs-patches-pc` writes it.

## Window keys

| Key | Gamepad | Action |
|---|---|---|
| F1 or Esc | Guide (Xbox, PS) button, or Minus and Plus together | open or close the settings menu; the game gets no input while it is open |
| F10 | L3 + R3 (both stick clicks) | performance overlay: off, frame rate, full panel |
| F11 | | windowed, or back to the last full-screen mode (`window_mode`), saved to `totk.ini` |

The Minus+Plus combo never reaches the game. In the menu the arrow keys, the D-pad or the left stick move, Enter or A selects, Q and E or L and R switch tabs, Esc or B goes back (Switch button names, as in the table above).

## Remapping

The *Controls* tab of the settings menu lists, under the button layout, every Switch button and the eight stick directions the keys drive (movement and camera), each with two key cells and a controller cell. Select a cell, press A or Enter, then press the new key, mouse button or controller button; Esc or five seconds without a press cancel, and a controller button cancels a key cell. Delete, Backspace or X clears the selected cell. A key another action has moves to the new one (the description names the action it left); a controller button swaps with the one it replaces. A remapped controller button is physical: from then on the face buttons (A B X Y) stay where they are in both layouts, until the buttons are put back as the layout in use has them or *Reset all buttons* is chosen. F1, F8, F10, F11 and Esc cannot be bound (the menu, the flight recorder and the window keep them). Punctuation keys are named by their place on a US keyboard; the menu shows the character the keyboard layout in use puts there.

The tab writes `totk.ini` lines, one per Switch button or stick direction: `bind_<button> = <entry>, <entry>, ...`. The button is `A B X Y L R ZL ZR PLUS MINUS LEFT UP RIGHT DOWN LCLICK RCLICK`, or a stick direction `LSTICK_LEFT LSTICK_UP LSTICK_RIGHT LSTICK_DOWN` (movement, W A S D by default) and `RSTICK_...` (camera, the arrow keys). An entry is `pad:<name>` or `key:<name>`:

- pad names: `south east west north l r zl zr start back lstick rstick dpad_left dpad_up dpad_right dpad_down lpaddle1 rpaddle1 lpaddle2 rpaddle2` (`zl`, `zr` are the triggers; the paddles are the back buttons of an Xbox Elite, DualSense Edge or Steam Controller, upper pair 1, lower pair 2, and no Switch button has them by default)
- key names: `a` to `z`, `0` to `9`, `f2` to `f7`, `f9`, `f12`, `num0` to `num9`, `space tab enter backspace lshift rshift lctrl rctrl lalt capslock insert delete home end pageup pagedown up down left right`, `num_add num_sub num_mul num_div num_decimal`, `minus equals lbracket rbracket semicolon apostrophe comma period slash backslash grave`, `mouse_l mouse_r mouse_m mouse_x1 mouse_x2`
- `key:default` and `pad:default` keep that part's defaults (`pad:default` is each layout's own button).
- `none` leaves the button unbound.

A line replaces every default of that button, pad and keyboard, so list the keys you still want or use `key:default`. Pad names are physical positions, so a line means the same in both layouts and replaces the layout's own button for that Switch button. Stick directions take keys only: the controller's sticks and the mouse camera always work. Buttons without a line keep the table above. Names are case-insensitive. An invalid entry logs one `input: bind ...` line and is skipped; a line without a valid entry changes nothing. The `TOTK_BIND_<button>` environment variables work like any other setting. A changed line applies at once (`runtime/input_win.c` builds the tables again at its next poll).

A pad that reports its face buttons swapped (A/B and X/Y, as some GuliKit models do) is fixed with:

```
bind_A = pad:south, key:E
bind_B = pad:east, key:space
bind_X = pad:west, key:lshift
bind_Y = pad:north, key:F
```

## Mouse camera

Enable **Direct mouse camera** in F1 > Controls to use raw mouse distance for rotation in Bananza 1.0.0's normal ground-follow camera: each count turns `0.064 * TOTK_MOUSE_SENS` degrees. It is off by default. The toggle and sensitivity apply live. This bypasses the stick's dead zone, acceleration and smoothing, so small movements register and fast turns are not capped at full-stick speed. The game's camera inversion settings and vertical limits still apply, and the native camera handles its orbit and collision. Vertical mouse movement can interrupt the native pitch-adjustment waiting states, just as stick input does. Controller and arrow-key input retain the game's normal behavior when the mouse is idle.

Other camera modes use the existing mouse-to-stick fallback. Each presented frame converts raw counts into `counts per second * TOTK_MOUSE_SENS / 3000` of full stick deflection, held for that frame. In that path the game's stick curve and dead zone still apply, and the larger deflection wins between mouse, controller and arrow keys. Aiming and special transformations still need gameplay validation. The setting is stored as `mouse_camera` in `totk.ini`; `DKB_MOUSE_CAMERA=0|1` overrides it. Direct rotation requires regenerating the game code with `recomp/patches-dkb100.txt`.

`TOTK_MOUSE_SENS` (0 to 10, default 1; higher turns faster, 0 turns the mouse camera and the cursor capture off). While the window is the foreground window the cursor is hidden and confined to the client area. It is released on focus loss, minimise, while F11 changes the window, during a size or move loop and while a text entry is open. Esc releases it by hand: the cursor shows, the mouse camera and mouse buttons stop, and the window can be moved, minimised or closed. A mouse click inside the client area captures it again; that click does not reach the game. Activating the window by a click on its title bar or border does not capture, so it can be dragged or closed right away; Alt+Tab or a click in the client area captures as before. `TOTK_INPUT=none` disables the capture too.

`TOTK_STICK_DEADZONE` (0 to 50, default 8) is the gamepad stick dead zone in percent of full deflection, the same for both sticks. It is round: a stick inside the circle reads centred, and the rest of its travel is scaled to start at 0 at the edge, so full deflection still reaches full. Raise it for a stick that drifts. The game's own dead zone applies after it.

`TOTK_CAMERA_SENS_X` and `TOTK_CAMERA_SENS_Y` (10 to 300, default 100; F1 > Controls, live) scale the right stick's
horizontal and vertical deflection as the game reads it, in percent, after the dead zone, the keyboard and the mouse
fallback are merged (`runtime/input.c` `input_poll`). The result is clamped to the stick's range: below 100 the camera
turns slower on that axis, above 100 a partial deflection turns faster and a full one stays full. Raiders' direct mouse
camera applies the same factors to its horizontal and vertical motion (`runtime/raiders_mouse.c`). SPR issue #50: the
game's vertical aim answers the stick faster than its horizontal turn.

The stick direction bits (`StickLLeft` to `StickRDown`) are derived from the sticks at 50% deflection. A gamepad plugged in later is picked up within one second; with none connected the log says `input: no gamepad`.

## Nintendo Switch 2 controllers

### Over Bluetooth (built in)

With `switch2 = 1` in `totk.ini` (F1 > Controls > Controller > "Switch 2 controllers (Bluetooth)", applied at the next
start) the game talks to a Pro Controller 2 or Joy-Con 2 over Bluetooth LE itself: no bridge program. On Windows it
uses the system's Bluetooth through WinRT (`runtime/switch2_win.c`; Windows 10 or 11, a Bluetooth LE adapter), on Linux
BlueZ over D-Bus (`runtime/switch2_bluez.c`); macOS has no transport yet. The code is ported from
[mkw-recomp](https://github.com/adriadam10/mkw-recomp) (`runtime/input/switch2*.c`, MIT), whose protocol header comes
from seedds/mkw-neo.

- **Pairing:** start the game, then hold the small Sync button on the controller until its lights sweep. The log shows
  `input: Pro Controller 2 ... paired with this PC`. From then on, any button wakes it and it reconnects to this PC
  (pairing it with the console again moves it back there). Do not pair it in Windows' Bluetooth
  settings: the game connects it itself.
- **Joy-Con 2:** one Joy-Con alone is held sideways; a left and a right connected together are one controller.
- **What works:** buttons, both sticks with the controller's own calibration, Home, gyro and accelerometer (the
  six-axis sensor), player lights, and the game's **HD rumble**: every vibration value the game sets (amplitude and
  frequency of the low and the high band, left and right) goes to the controller's actuators as it comes, three 5 ms
  samples a packet, left side to the left grip and right side to the right grip (`switch2.c` `rumble`,
  `ov_input.c` `rumble_update`). `rumble_strength` and `rumble_curve` apply. Each controller appears as an SDL
  gamepad named "Pro Controller 2 (Bluetooth)" or "Joy-Con 2 (Bluetooth)".
- **Not found?** `switch2 = 2` also logs every Bluetooth LE device that advertises, once. Close other programs that
  talk to the controller (a bridge, Steam), and turn Bluetooth on before starting the game.

### Over USB

SDL 3.4 drives the Switch 2 controllers over USB (`SDL_hidapi_switch2.c`) when it is built with libusb: buttons,
sticks, gyro and two-motor rumble, which SDL plays as the controller's own rumble at fixed frequencies (the game's HD
frequencies need Bluetooth: SDL's driver takes no raw rumble data). On Linux distribution SDL3 packages usually have
libusb. On Windows SDL loads `libusb-1.0.dll` and needs the controller's second USB interface on the WinUSB driver
(once per controller with Zadig: Options > List All Devices, the controller's **Interface 1**, WinUSB, Replace Driver;
never Interface 0). Neither the MSYS2 nor the upstream Windows SDL3 build has libusb, so a Windows build needs an SDL3
built with `-DSDL_HIDAPI_LIBUSB=ON -DSDL_HIDAPI_LIBUSB_SHARED=ON` and `libusb-1.0.dll` beside `totk.exe` (as
mkw-recomp's `tools/build/windeps.py` does).

### Through a bridge program

Without the above, Windows does not present the Switch 2 Pro Controller as a gamepad SDL can open (the log says `input: no gamepad`), so it needs a bridge program that wakes it and creates a virtual gamepad. The DS4Windows fork by hbashton ([github.com/hbashton/DS4Windows](https://github.com/hbashton/DS4Windows), tested with release VIIPERRC4.5.1, a pre-release) with the output set to an emulated DualSense gives buttons, rumble, gyro and accelerometer, and reads the sticks through the controller's calibration (they rest at 0 to 2%). The game reads its virtual DualSense directly; the log then shows `input: gamepad "DualSense Wireless Controller" (rumble, gyro and accelerometer, ...)` and `input: motion sensors on`. Its release notes also list Joy-Con 2 support, which is untested here.

Bridges that output a ViGEm DualShock 4 (ProCon2Windows, connectyourpro as tested) give buttons and rumble but no motion: their virtual DualShock 4 reports a gyro and an accelerometer that never change, so motion aiming and Ultrahand rotation do nothing. Run one bridge at a time; Steam Input can also claim the controller, so close Steam if the bridge does not find it.

## Scripted input

`TOTK_INPUT_SCRIPT=<file>` replays presses. It is ORed with real input and still applies under `TOTK_INPUT=none`. One event per line, `#` starts a comment:

```
<frame> <button> [hold_frames]            # A B X Y L R ZL ZR PLUS MINUS LEFT UP RIGHT DOWN LCLICK RCLICK; hold defaults to 4
<frame> LSTICK|RSTICK <x> <y> [hold_frames]   # -32767..32767, up is +y
@<ms> <button> [hold_ms]                  # timed on the world clock
@<ms> LSTICK|RSTICK <x> <y> [hold_ms]
[@<ms>|<frame>] wait world|file <name> [timeout_ms]   # hold the lines after it until the game gets there
```

`<frame>` counts 60 Hz ticks of game time since the first frame (presented frames at 60 fps), so the title menus get the presses at the same game time at any frame limit. `@<ms>` counts milliseconds of the world clock: game time stepped since the end of the first save load (TotK: the player leaves the title screen's origin; Bananza: the first frame), so a timed event lands at the same game time at any frame rate and load length. Both clocks add the game time each frame stepped (the real-time step, or whole vsyncs of the game's present interval without it), never the display time, so a load or a shader-compile stall does not move the events that follow. A later load, such as fast travel, still shifts what follows when the game presents a different number of frames during it. In a script with timed lines the untimed ones stop when the world clock starts, as the load ends at another tick in each run. Each event logs once with the time it asked for (`input: script frame N tick T (asked A): X`, `input: script frame N at T ms (asked A): X`), so two replays compare line by line; once no event can land any more a summary follows (`input: script done at frame N: L of M events landed, latest K ticks and D ms after the time asked`): fewer events than M, or a large lateness, mark a run whose input did not land as written. If the run ends first (the game quits, `--seconds` runs out), the exit path logs `input: script ended at frame N: L of M events landed, P pending` instead, so an early end shows how much of the script never ran. `tools/input/load_save.txt` loads the first save from the title screen.

Game time alone does not cover a load that runs in the background while the game keeps presenting frames, as the level load after the save-select screen does: on a slower machine it takes more game time, and a press timed for the end of it lands on the loading screen. A wait line holds every line after it until the game reaches a state the host can see, then shifts the clocks of those lines so they read the wait's time at that moment: the lines keep their spacing from the condition, earlier or later than in the recorded run. The conditions:

- `wait file <name>`: the game opens a file (RomFS or save) whose path contains `<name>`. Opens before the wait is reached do not count. A stream the game starts when a screen appears (the title music, the music of a level) marks that screen; `TOTK_TRACE=fs` logs each open with the world clock (`fs <s> @<ms> rom <path>`), which gives both the name and the time to write.
- `wait world`: the world clock has started (TotK: the first save load ended; Bananza: the first frame).

A wait is reached once the wait before it held (or at the start); the lines before it are not held back. Its time is optional (a bare `wait` is tick 0, so the lines after it count from the moment it held, and its timeout runs from the moment it was reached) and names the moment the condition held in the recorded run. A timed wait that holds before the world clock starts logs `held before the world clock` and does not shift the lines after it. If it has not held when its clock reaches its time plus `timeout_ms` (60000 by default, also for 0; always milliseconds of game time, and for a timed wait not counted before the world clock starts) it falls through as if it had held then. Each wait logs once: `input: script frame N: wait file X held at T ms (asked A): the lines after it move by +D ms` (or `timed out`); T, and the times logged for the lines after it, are on the script's clock, the world clock less the shifts of the earlier waits. The summary adds `input: script waits: W, K of them timed out`. For example, before the first press on the title screen and before the first press in the level (the times from the `TOTK_TRACE=fs` log of the recorded run):

```
@14567.0 wait file <title music stream>
@14952.2 A 133.3
...
@28367.2 wait file <level music stream>
@30171.8 PLUS 866.7
```

For A/B and image tests, `TOTK_FIXED_STEP=1` (or `DKB_FIXED_STEP=1`) with the real-time step on (`TOTK_REALTIME=1`) steps the game 1/60 s per presented frame whatever the frame took, so game time is frames / 60 in every run: the game runs slower than real time when frames take longer than 1/60 s. Without the real-time step the game already steps whole vsyncs of its own present interval, which its controller can raise when a frame runs late.

`TOTK_INPUT_RECORD=<file>` (`input_record` in `totk.ini`, or Input recording in the menu) writes the merged input in the same format, one line per button press and per stick segment: events before the world clock starts by tick, the rest timed; a button or stick held when the world clock starts is cut there and goes on as a timed event. The file replays as a script, which makes it the repro to attach to a bug report. The recording writes no wait lines: add them by hand where a press must follow a screen, with a `TOTK_TRACE=fs` log of the recorded run for the file and its time.

`TOTK_TEST_PAD=<lx>,<ly>,<rx>,<ry>` attaches an SDL virtual gamepad at start whose sticks rest at these raw SDL axis values (-32768 to 32767, down is +y), so a drifting or held stick can be tested without a controller: the values go through the gamepad mapping and `TOTK_STICK_DEADZONE` like a real pad's, and `TOTK_INPUT_RECORD` shows what reached the game.

## RenderDoc capture (blocked)

`TOTK_RDOC=<frame>[,...]` (`runtime/rdoc_win.c`; `TOTK_RDOC_DIR`, `TOTK_RDOC_DLL`) loads RenderDoc before `vkCreateInstance`. RenderDoc hides `VK_EXT_external_memory_host`, which the back end requires for guest pool imports (`runtime/vk_memory.c`), so device creation fails under it. A capture needs a copy-based pool fallback first.
