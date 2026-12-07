## v0.2.7: fixes for the AMD streaks and crashes, and for the Steam Deck and ROG Xbox Ally running out of memory

# **Don't forget to follow me on X for news about the next releases: https://x.com/Lyriiiie**

# **Join the Discord for help, bug reports and release announcements: https://discord.gg/6XtgJrQ3RR**


SPR Recomp: a static recompilation of *Splatoon Raiders* (Switch 2) to a native Windows and Linux executable with a Vulkan renderer. It is an experimental fork of DKB Recomp (itself built on TotK Recomp).

## New in 0.2.7

Each entry says whether it is **tested** or **experimental**. Experimental means that the code is in, but the maintainer has no hardware or setup to confirm it: please report whether it works for you. **This release is mostly for AMD and handheld players: please tell us whether it fixes your problem, even if it does.**

- **The Steam Deck and the ROG Xbox Ally no longer run out of memory when entering a run** (issues #56 and #58) - **experimental** (tested on Windows with the Linux memory mode forced on). On Linux, every block of memory the game made got a second copy that the GPU could read, about 3.3 GB by the time the hub was loaded, while the GPU had used 20 MB of it. On a handheld that left nothing for the rest: the Steam Deck lost its GPU loading the tutorial, and the Z2 Extreme froze on the loading screen and needed a hard reset. The copy is now made only when the GPU first uses the memory: about 180 MB instead of 3.8 GB on the same route.
- **The streaks and white haze on AMD GPUs on Windows** (issues #2, #14, #29, #49) - **experimental**. The first zone draws some objects with vertices of 69 bytes, a size whose values do not start on a multiple of 4 bytes. AMD's driver reads those values wrongly, NVIDIA's reads them as the Switch does. On AMD's own Windows driver the game now copies those vertices into a layout AMD reads correctly before drawing them. Thanks to Eglantine's developers, who found the same cause in their emulator.
- **The AMD crashes (device lost) in the hub and the first zone on Windows** (issues #28, #55, #59, #61) - **experimental**. Some small compressed pictures the game draws into (sizes that are not a multiple of 4 pixels, like 2x2 or 1x1) were copied back past the end of their image on AMD, which crashed the GPU. They now go back through a buffer of the right size.

**Not fixed yet:** the Switch 2 Pro Controller over Bluetooth (issue #45) and the flickering foliage on Intel Arc (issue #37). The fixes above are untested on real AMD hardware: if a problem stays, see below.

## If a problem stays or a new one shows: what to send

All three fixes can be turned off one by one, which tells right away whether one of them is the cause. Start the game from the install folder (with RecompLauncher: the `game` folder inside the launcher's install folder), adding **one** of these at a time:

| Setting | What it does | Default |
|---|---|---|
| `TOTK_POOL_LAZY=0` | Makes the GPU copy of the game's memory at once, as in 0.2.6 (Linux memory fix off) | on |
| `TOTK_VERTEX_REPACK=0` / `=1` | Turns the vertex copy off, or on where it is off by default (Linux and NVIDIA) | on with AMD's Windows driver only |
| `TOTK_BC_COPY_BUFFER=0` | Copies the small compressed pictures back as in 0.2.6 (crash fix off) | on |

- Windows (Command Prompt): `set TOTK_VERTEX_REPACK=0` then `spr-recomp.exe --boot`
- Windows (PowerShell): `$env:TOTK_VERTEX_REPACK="0"; .\spr-recomp.exe --boot`
- Linux / Steam Deck: `TOTK_VERTEX_REPACK=0 ./spr-recomp --boot`

Close the window or the terminal between two tries so a setting does not stay on.

**AMD on Linux (Mesa RADV) with streaks or white haze:** the vertex copy is off there, because Mesa may read those vertices correctly. Please try `TOTK_VERTEX_REPACK=1` and say whether the streaks go.

**What to look for in `logs/dkb.log`** (useful to say in the report, and to check that a fix is on):

- `vk: vertex data with misaligned fetches is repacked: on` - the vertex fix is on. Lines `vk: vertex stream ... repacked to ...` follow when the game draws such vertices (the first zone): if they show and the streaks stay, say so.
- `vk: BC render target level ... goes back through a buffer` - the crash fix was used.
- `vk: imported pools are imported on their first GPU use (TOTK_POOL_LAZY)` - the memory fix is on.
- With `TOTK_TRACE=perf`: `mem: shadow at frame ...` (Linux) gives the memory of those GPU copies, and `perf: frame ...` the video memory in use (`vram ... of ... MiB`). Send these for any memory problem or freeze on a handheld.
- After a crash: the lines starting with `vk: device lost: heap` (how full the GPU memory was) and `vk: GPU breadcrumbs` (where the GPU stopped).

**What to send** (in one comment on the issue, or a new issue):

1. **Your hardware**: GPU or handheld model, driver version (Adrenalin on Windows, Mesa on Linux; on SteamOS or Bazzite the system version), Windows version or Linux distribution, and the SPR Recomp version.
2. **A log made with the AMD options**, after playing until the glitch or the crash:
   - Windows (Command Prompt): `set TOTK_CRUMB_BIND=1` then `set TOTK_TRACE=perf` then `spr-recomp.exe --boot`
   - Windows (PowerShell): `$env:TOTK_CRUMB_BIND="1"; $env:TOTK_TRACE="perf"; .\spr-recomp.exe --boot`
   - Linux: `TOTK_CRUMB_BIND=1 TOTK_TRACE=perf ./spr-recomp --boot`

   Attach `logs/dkb.log` (drag the file into the comment; do not paste it), and `dkb.1.log` if you started the game again since.
3. **A screenshot** of the glitch, and where it shows (title, hub, which zone).
4. **Which of the settings above change it** (same, gone or different, with a screenshot if different). For graphics glitches, `TOTK_NAN_GUARD=mark`, `TOTK_FEEDBACK_SNAP=0`, `TOTK_VEC_INDEX_FIX=0` and `TOTK_DEMOTE=0` are still useful to try one at a time.
5. **If you can, a frame dump** of a frame with the glitch on screen: `TOTK_DUMP=7200` for a glitch about 2 minutes after starting (the game counts about 60 frames a second). Zip the `dump` folder written next to the game and attach it, or a link to it.

Never attach game files, keys, your dump or anything from the setup's build folder: the log, screenshots and the `dump` folder are all that is needed.

Everything from 0.2.6 (the GPU picked in the F1 menu kept by name, the gyro bias removed while the controller rests, the `romfs` folder found next to the game, HDR only when Windows has it on) is in this release too.

## Downloads

| File | System | How to start |
|---|---|---|
| `SPR-Setup-<version>-windows.zip` | **Windows** 10 or 11, x86-64 | Unpack into an empty folder and run `SPR-Setup.exe`. |
| `SPR-Setup-<version>-x86_64.AppImage` | **Linux** and **SteamOS**, x86-64, glibc 2.34 or later | `chmod +x SPR-Setup-*.AppImage`, then `./SPR-Setup-*.AppImage`. When the setup is done, start the game from the install folder with `./spr-recomp --boot`. **Experimental**: new in 0.2.0. |

Both hold the same setup, which builds the game on your machine; neither holds game data.

**A release would hold no game data.** You build the game on your own PC from your own dump, given as a `.nup` file or as an ExeFS folder and a complete RomFS folder.

**Game versions: update 65536 is the only tested version.** The base game (1.0.0) and other updates are accepted, but their support is **experimental**: nothing says they build, start or play correctly, and the setup warns when it sees one. Please check a problem on update 65536 before reporting it.

## State

- The title, the opening cutscene, the character creator, the hub and the first gameplay zone render and play at about 60 fps on an RTX 3050, with the player's body drawn.
- The game's neural-network upscaler is stood in for by FSR 1 EASU.
- Resolution (F1 menu, Graphics, after restart): 1080p, 1440p or 4K docked; handheld renders 1280x720 at 1080p and 1920x1080 above. The higher modes are the game's own and have not been played through whole missions yet.
- The settings that act on Bananza patch sets (render scale, ultrawide, real-time frame timing) are hidden in the Raiders menu: the build has no patch sets.

## Requirements

- A GPU with Vulkan 1.3 and a recent driver; tested on NVIDIA only. **AMD support is experimental**: no AMD GPU has been tested by the maintainer, every AMD fix so far is experimental, and reports from AMD owners, working or not, are welcome.
- An x86-64 CPU with AVX2; one with SSE4.2 only works too, more slowly (new in 0.2.4).
- 16 GB of RAM plus a large page file (the process commits about 11 GB), 32 GB is comfortable.
- About 6 GB free for the build, besides the dump, plus 13 GB for the RomFS when the install folder is on another disk than the dump.

On Linux the build needs the same RAM and disk space, and a Vulkan 1.3 driver (Mesa RADV or NVIDIA's). Linux 6.7 or later is faster (write watch).

## Reporting a bug

Open an issue on https://github.com/Elie-0066/SPR-Recomp-Project/issues with the log, your GPU and driver, your system (Windows version, or Linux distribution and kernel), the SPR Recomp version and what you did before it failed. **Never share generated files, keys, builds or game files.**

The log is `logs/dkb.log` in the install folder, next to `spr-recomp.exe` (Windows) or `spr-recomp` (Linux); the four runs before it are `dkb.1.log` to `dkb.4.log`. With RecompLauncher, the install folder is the `game` folder inside the launcher's install folder. The setup's own log is in its work folder, shown at the end of the setup window.

**A more detailed log.** For a slowdown, stutter or low frame rate, start the game with the performance trace on. It adds a line every 60 frames with the frame time, what held the frame back and the GPU time:

- Windows (Command Prompt, in the install folder): `set TOTK_TRACE=perf` then `spr-recomp.exe --boot`
- Windows (PowerShell, in the install folder): `$env:TOTK_TRACE="perf"; .\spr-recomp.exe --boot`
- Linux (terminal, in the install folder): `TOTK_TRACE=perf ./spr-recomp --boot`

**AMD: a log for a crash or a graphics glitch.** Start the game with the GPU breadcrumbs, which name in the log the last shaders the GPU ran before a crash, together with the performance trace:

- Windows (Command Prompt, in the install folder): `set TOTK_CRUMB_BIND=1` then `set TOTK_TRACE=perf` then `spr-recomp.exe --boot`
- Windows (PowerShell, in the install folder): `$env:TOTK_CRUMB_BIND="1"; $env:TOTK_TRACE="perf"; .\spr-recomp.exe --boot`
- Linux (terminal, in the install folder): `TOTK_CRUMB_BIND=1 TOTK_TRACE=perf ./spr-recomp --boot`

The game runs a little slower this way. Play until the crash or the glitch, then attach `logs/dkb.log` (and `dkb.1.log` if you started it again since) with a screenshot of the glitch, your GPU and driver version.

AMD owners can help test the recorder fence: the recorder thread (which records the GPU commands on a second thread, faster) is off by default on AMD because it crashed at launch in 0.1.8. Start the game the same way with `TOTK_VK_RECORDER=1` instead of `TOTK_TRACE=perf`, and say in an issue whether it still crashes.

Play until the problem shows, close the game, then attach `logs/dkb.log`.
