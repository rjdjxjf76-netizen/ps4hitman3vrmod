# hitman3-move: PS Move controls for Hitman 3 VR (PS4, PSVR1)

A GoldHEN plugin that hooks the game's pad reads and merges PlayStation Move input into the DualShock data the
game sees, and hands the game's VR tracker the right Move's pose in place of the DualShock's:

- **Arm-swing running.** Swing the Moves like you are running and you walk forward. A slow swing is a slow walk, a
  fast swing is a fast run. It drives the left stick.
- **Tracked device.** The game asks the tracker about the DualShock and gets the right Move's pose (untested).
- **Head steering.** Swinging walks toward where the headset looks (untested).
- **Weapons, menus, turning.** Left Move buttons are the D-pad (Square / Circle change weapons) and the turns.
- **Buttons.** Move buttons become pad buttons, and the T button becomes an analog trigger.

## Status, plainly

| Part | State |
| --- | --- |
| Core (`src/core`): swing, fusion, aim, button mapping, INI parser, runtime | Built and tested on the host. 196 tests pass with the SDK, 175 without (g++ with AddressSanitizer and UBSan, and clang Release). |
| Move translation (`src/orbis/move_abi.hpp`) | Host-tested, including an end-to-end test from raw Move data through the runtime to the overlay. |
| Move reader (`src/orbis/move_source_orbis.cpp`) | **Written, never run.** The libSceMove prototypes and struct come from one public source I could not check on hardware (see below). |
| Hook layer (`pad_hooks.cpp`, `prologue_plan.cpp`, `plugin_main.cpp`) | Written against the real GoldHEN plugin SDK. Syntax-checked with clang against the real SDK and OpenOrbis headers. The "can this function be hooked safely" planner is unit-tested against the SDK's own HDE64 disassembler. **Never run on a console.** |
| The `.prx` file | **Not produced here.** The sandbox has no OpenOrbis toolchain release. It is built by the GitHub workflow below. |
| Tracker hook (`tracker_hooks.cpp`, `src/core/tracker.cpp`) | The byte-level logic is host-tested. The hook itself is compiled only and **never run on a console**. |
| Arm-swing walking on a console | Reported working by the tester on build-14. |

## Arm-swing running

Each Move's gyroscope rate (its magnitude, so the way the sensor is mounted does not matter) is smoothed by an
envelope follower: quick to rise, slow to fall, so the stick does not stutter at the end of each swing. The
envelope becomes the forward deflection:

    forward = clamp((envelope - swing_min_rad_s) / (swing_full_rad_s - swing_min_rad_s), 0, 1) ^ swing_curve

Both Moves count by default (mean of the hands that are connected): both arms swinging is full speed, one arm is
about half, one connected Move uses that hand alone. If you hold the gun with one hand and only swing the other,
set `swing_combine = max`. With head steering the walk sets both left stick axes; with `walk_direction = game` it only
raises the forward axis. A harder real push on the DualShock always wins. A snapshot that stops changing for 250 ms counts as
"no controller", so a Move that drops out mid-swing does not keep you running.

**Every number is an uncalibrated estimate** (a rough pendulum guess: about 2.5 rad/s for a lazy swing, about
8 rad/s for a hard one), not a measurement of a real controller. Tune it in the INI:

1. Set `swing_debug = on`, start the game, swing your arms the way you want to walk, then run.
2. Read the `swing: peak |w| ... envelope ... forward ...` lines in `/data/GoldHEN/hitman3_move.log`.
3. Put `swing_min_rad_s` a little below the envelope of your slowest walking swing, and `swing_full_rad_s` at the
   envelope of your hardest run. No rebuild needed.

Assumed, not checked in the game: the left stick's forward axis is how Hitman 3 VR moves you, and the DualShock
stick Y byte is 0 at the top. If forward and back are swapped, flip `StickPolicy::invertY` in
`src/core/pad_apply.hpp`.

## Build without installing anything: GitHub Actions

`.github/workflows/build.yml` builds the `.prx` on GitHub's servers. Put the project in a GitHub repository (push it,
or use "Run workflow" on the Actions tab). It downloads the same OpenOrbis toolchain release and builds the SDK
library the way GoldHEN's own CI does, builds the plugin, runs the host tests, and publishes a Release holding
`hitman3_move.prx` and the sample INI (repository page, Releases, newest `build-N`). The same files are also an
Actions artifact named `hitman3_move`.

This workflow has run: the toolchain download, the SDK build, the plugin build and the host tests all passed
(two earlier runs failed on a compiler-mode problem and a float narrowing under the toolchain's libc++, both fixed).
That proves it compiles and links against the real toolchain. It does not prove the plugin works on a console.

## Build on your own machine

Needs the OpenOrbis toolchain release (`OO_PS4_TOOLCHAIN`), clang and ld.lld (LLVM 10+), and a GoldHEN_Plugins_SDK
checkout (`GOLDHEN_SDK`) where `make` has been run (it produces `build/crtprx.o` and `libGoldHEN_Hook.a`).

    export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
    export GOLDHEN_SDK=/path/to/GoldHEN_Plugins_SDK
    make            # writes out/hitman3_move.prx

The `Makefile` follows the GoldHEN plugin template's build recipe and has built successfully in GitHub Actions
(see above). The workflow lists the linked plugin's imports with `llvm-nm` in its log. Whether the real firmware libraries export
each imported name is not checked.

Install: ONE file. Copy `hitman3_move.prx` to `/data/GoldHEN/plugins/` and add this to `/data/GoldHEN/plugins.ini`
(under `[default]`, or under the section for your copy of the game, `[CUSAxxxxx]`, your game's title ID):

    [default]
    /data/GoldHEN/plugins/hitman3_move.prx=1

`config/hitman3_move.ini` (to `/data/GoldHEN/hitman3_move.ini`) is optional: without it the plugin runs on the
defaults written in that file. GoldHEN 2.3 or newer with plugin loading enabled in the GoldHEN menu.

## What it does at start-up, and when it does the real work

`plugin_load` runs while the game is still booting, so it does almost nothing: one popup (`plugin_load reached`),
start one background thread, a second popup (`loaded, idle until VR`). The thread then:

1. waits about 5 seconds, then reads the INI (if there is one);
2. waits for the activation trigger, `activate` in `[general]`. The default `vr` waits until the game has loaded a
   PSVR library (`sceSysmoduleIsLoaded` for `libSceHmd`), then waits `activate_delay_s` (10) more seconds. Whether
   Hitman 3 loads that library only when VR starts is NOT verified; the log shows the return code each time it
   changes. If no
such module shows up within `activate_fallback_s` (45) seconds of reading the INI, it starts anyway (0 turns that
   off). `delay` starts a fixed time after load, `now` starts right after step 1;
3. only then loads libScePad, installs the two pad hooks, waits `move_start_delay_ms` (3000) and starts the Move
   library (`sceMoveInit`, opens slots 0 and 1). The Move start is retried up to 3 times, 5 s apart;
4. with `tracking = move` or head steering, waits for the game to load `libSceVrTracker` (up to 180 s, then tries
   anyway) and hooks it.

Popups, numbered, in roughly the order they appear (12 to 15 run alongside 6 to 11). The last number you saw is how far it got:

| # | Popup | Means |
|---|---|---|
| 1 | `plugin_load reached` | GoldHEN loaded the file and called it. |
| 2 | `loaded, idle until VR` | The start-up thread is running. |
| 3 | `waiting for VR mode, nothing is installed yet` | INI read, waiting for the trigger. |
| 4 | `VR detected, starting in N s` or `no VR module seen after N s, starting anyway` | The gate opened. |
| 5 | `N of 2 pad hooks installed, starting Move in N ms` | The hooks are in. |
| 6 | `the game is reading the pad (fn, handle, connected)` | The game calls a hooked pad function. If this never shows, the game reads the pad some other way. `connected 0` means the pad it reads is not connected. |
| 7 | `Move source started` | libSceMove loaded and initialised. |
| 8 | `Move N connected` | `sceMoveOpen` worked for slot N. (`Move N could not be opened: ...` instead means it failed, with the code.) |
| 9 | `Move N is sending data` | Fresh sensor data is arriving. |
| 10 | `Move N input seen (raw buttons ...)` | A button or the trigger was pressed on that Move. |
| 11 | `Move input applied to the pad (handle N)` | The overlay carried input and was merged into the game's pad data. |
| 12 | `tracker hooked (N of 3)` | The VR tracker hooks are in. `the tracker hook could not be installed` means they are not. |
| 13 | `Move registered with the tracker` | The tracker accepted the right Move. `the tracker refused the Move (0x...)` means it did not. |
| 14 | `the game is now tracking the Move` | The game has been given the Move's pose at least once. |
| 15 | `walking follows the headset` | A headset orientation was read from the tracker. |

If 11 shows and the game still ignores the Move, the game is not looking at the data the hook edits. If
`Move input seen but the system owns the pad` shows instead, the pad is flagged as intercepted by the system.

Logging goes to `/data/GoldHEN/hitman3_move.log` (or `/data/hitman3_move.log`), written with the kernel file calls
because GoldHEN's own loader notes that `fopen` for writing is refused inside a game process. The first builds used
`fopen` and so never produced a log; that was a bug.

## First run, in this order

**0. If the game crashes at launch**, tell me the last popup you saw, or that you saw none, and send the log if it
exists. Without a plugin the game must start: put a `;` in front of the `hitman3_move.prx` line in
`/data/GoldHEN/plugins.ini` to check that first. The INI switches in `[general]` narrow it down further:

| Setting | What is active | If it still crashes |
|---|---|---|
| `enabled = off` | Only the plugin file, its thread, reading the INI. | The `.prx` or its thread start is the problem. |
| `activate = vr`, game not in VR | Plus polling the module list. | Polling the module list is the problem. |
| `move_enabled = off` | Plus libScePad and the pad hooks, as pass-through. | The pad hook is the problem. |
| `move_enabled = on` | Plus the Move library. | The Move part is the problem; try a larger `move_start_delay_ms`. |
| `tracking = move` | Plus the VR tracker hooks. | Set `tracking = pad`. |

**1. Check the hook layer.** Start the game and open the log. For each of `scePadReadState` and `scePadRead` you
should see `<name> at 0x..., first bytes: ...` and then `<name> hooked (x64|x32|forwarder ...)` or `<name> not hooked: <reason>`.
After the game reads the pad, `first <name> call: ...` appears. Success is at least one `hooked` line and a
`first ... call` line for the function the game really uses, with the game behaving exactly as before. If a function
says `not hooked`, send me its `first bytes:` line and the reason.

**2. Check the Move reader.** Set `sensor_debug = on`, switch on the Move(s), start the game. The Move lines appear
about `move_start_delay_ms` after the pad hooks go in. Expected log lines:

- `libSceMove loaded (module N)`, `Move user id 0x...`, then `Move slot 0 opened (handle N)`.
- If the load or an export fails, the line names it. `already opened (probably by the game)` means the game holds
  that slot, which this plugin cannot share. `no controller connected` just means that Move is off or not paired yet;
  the slot is retried every two seconds.
- `sensor slot 0 raw: accel ... G (|a|^2 ...)`. Hold the Move still, sphere forward, buttons up. `|a|^2` should be
  about 1.0 (that confirms G units). Which axis carries the 1 G tells you the axis map: with the default map the
  internal up axis is raw Y and should read about +1. If it reads -1, set `accel_sign = -1`. If gravity is on
  another axis, set `orientation_axes` so internal Y comes from it (example in the INI).
- Only with `aim = on`: recenter with Select while pointing straight ahead, yaw right about 30 degrees (stick X should go positive),
  pitch up (stick Y should go up). Fix a wrong axis with `orientation_axes` first, then `invert_pitch`.

Turn `sensor_debug` off afterwards: it writes to the log file from the game's pad thread.

**3. Tune the swing** as described above.

## Orientation: IMU only

libSceMove reports acceleration and angular velocity but no orientation, so `src/core/fusion.cpp` builds one: a
Mahony-style filter integrates the gyroscope and lets gravity correct roll and pitch. Yaw has no reference and will
drift slowly; press Select (default) to recenter. The gyro is integrated at the pad poll rate (one Move read per
game pad read), so very fast wrist flicks are under-integrated. This orientation is only used with `aim = on`;
the tracked pose comes from the PS Camera tracker instead. The swing feature does not use the fusion and works even if the axes are wrong.

## What the hook layer does (and the SDK behaviors it works around)

Read from the SDK source (GoldHEN_Plugins_SDK commit `bcea3c7e`), not observed on hardware:

- Entry points are `plugin_load` / `plugin_unload` plus exported `g_plugin*` strings. GoldHEN's loader calls
  `plugin_unload` only if `plugin_load` returns non-zero, and never unloads the module.
- The plugin prefers the SDK's x64 detour (absolute jump, no distance limit) and falls back to x32. In x32 mode
  the SDK truncates the jump offset silently if its malloc'd trampoline is more than 2 GiB away, so the plugin
  checks the distance right after patching and puts the original bytes back itself if it is out of range.
- The SDK's own x32 restore copies 9 bytes too many, so it is never used. The plugin never calls
  `Detour_Destroy` either: it would unmap the stub under a thread that may be inside the hook. On unload the
  detours stay installed as pass-through and only injection is turned off.
- If a function already starts with `jmp rel32` (another hook), the SDK follows it and hooks the destination.
  It computes that destination wrongly for backward jumps, so the plugin refuses those.
- No C++ runtime library is used: no `std::string`, `std::vector`, `std::mutex`, heap, exceptions or global
  constructors. The final import list is shown above: libc and libm names plus kernel, user service and pad symbols
  (the detour code is linked in statically and brings `malloc` and the mmap calls).

## The Move reader: provenance and what is unverified

`src/orbis/move_abi.hpp` pins the libSceMove data layout (size 64) with `static_assert`. It comes from **one** public
source: the header and `PROTOCOL.md` of the repository `nekohaku/REMovePS4` (commit `7ffbb45b`). That repository
has **no license file**, so nothing was copied: the offsets are derived from its field list with natural C
alignment, and the constants (button bits, error codes) are facts. OpenOrbis declares the libSceMove exports only as
empty `void name();` stubs, so there is no second source. Prototypes used:

    sceMoveInit(void)    sceMoveTerm(void)    sceMoveOpen(userId, deviceType = 0, deviceIndex) -> handle
    sceMoveClose(handle) sceMoveReadStateLatest(handle, MoveData*)     (all return 0 on success)

Unverified on a console: every one of the above, the sensor axes, the units (G and rad/s per that source), the
update rate, the gravity sign, whether a read with no Move paired returns code 1 or an error, whether Hitman 3
already initializes libSceMove or holds a slot, and whether the initial user is the user who is playing (otherwise
set `move_user_id`). An already-initialized library is tolerated and then not terminated by this plugin.

## Tracked device: how it works and what is unverified

With `tracking = move` (default) the plugin hooks `sceVrTrackerGetResult` in `libSceVrTracker.sprx`. When the game
asks about the DualShock, the plugin registers the right Move with the tracker (device type 2), asks for its result,
checks it, and copies its status, qualities, motion and pose over the DualShock's answer. Handle, timestamps, LED
colour and camera data are left alone. `sceVrTrackerUpdateMotionSensorData` and `sceVrTrackerCpuProcess` are
mirrored for the Move.

The struct layouts and constants are the shadPS4 emulator's declarations (`vr_tracker.h`), which are reverse
engineered and not measured on a console. Every call is size-checked and anything unexpected leaves the DualShock
tracked and writes a `tracker:` line to the log. Unverified: whether these functions can be hooked safely on this
firmware, whether the tracker accepts a Move the game never set up, whether the DualShock's tracker handle equals
its pad handle, and which way the Move's pose points (`tracking_pitch_offset_deg` tilts it). If the game crashes or
misbehaves, set `tracking = pad`.

The same Move's accelerometer, gyroscope and fused orientation are written into the pad data's motion fields, in
case a gesture reads those instead of the tracker.

Head steering reads the head pose quaternion from the tracker results the game asks for, takes its heading, and
rotates the walking stick by it. "Ahead" starts as the tracker's own forward and is reset by the right Move's Select.
Unverified: the tracker's axis signs (`walk_direction = head_mirrored` flips left and right) and whether the game
already steers by head (`walk_direction = game`).

Player-model hand or weapon transforms inside the game are not written. The gun and fiber wire move because the game
already drives them from its tracked controller. That controller is one device, so the left hand has no motion of its
own. Independent hands would need offsets from this exact game build, which I do not have.

## Default layout

Based on public Hitman 3 control lists, not checked against this build's binding screen; edit the INI. Both Moves are
needed.

| Right Move (slot 0) | Does |
| --- | --- |
| Point and move it | the tracked device: hands, gun aim, fiber wire |
| T | R2 (analog, plus the digital bit at 0.8): shoot, choke. In VR the first pull readies a weapon |
| Move | L2 |
| Cross, Circle, Square, Triangle | the same buttons |
| Start | Options |
| Select | set walking "ahead" to where you look (not forwarded) |

| Left Move (slot 1) | Does |
| --- | --- |
| Square / Circle | D-pad left / right: cycle inventory and weapons |
| Triangle / Cross | D-pad up / down: holster / drop |
| Select / Start | turn left / right (right stick, `turn_strength`) |
| T | R1: pick up, stow at your chest, reload |
| Move | L1 |

Swinging both Moves walks (slow swing = walk, fast swing = run, stop swinging = stop) toward where the headset looks.
Crouch (R3) is not on any Move button.

If the hands come out the wrong way round, set `swap_moves = on`. The DualShock keeps working alongside: buttons are
OR-ed, triggers take the larger value, and a stick only changes when the overlay's value is larger. While the system
UI is showing, a Move sends no buttons and no motion. The PS Move has no PS button in the data libSceMove reports, so
there is no `btn.ps`.

## Host tests

    cmake -S . -B build -DHM_SANITIZE=ON -DHM_GOLDHEN_SDK=/path/to/GoldHEN_Plugins_SDK
    cmake --build build && ./build/hm_tests

Without `HM_GOLDHEN_SDK` the planner tests are skipped (they need the SDK's `HDE64.c`) and the count is 175
instead of 196.

## Pad layout provenance

`src/orbis/pad_abi.hpp` pins the pad struct (size 120) and button bits with `static_assert`. Two public
declarations agree on every offset used: OpenOrbis `include/orbis/_types/pad.h` (commit `0a1aaf9d`) and GoldHEN's
`gamepad_helper` `pad.h` (plugin repo commit `998fe03f`). Written independently here, not copied. The
"intercepted" bit (`0x80000000`) comes from the GoldHEN file only.

## Verified versus assumed

- Verified here: the swing envelope and mapping (monotonic, rides through the zero-crossings of a synthetic swing,
  stops when the swing stops); the fusion against synthetic rotations (convergence, bounded gyro-bias error, gap and
  garbage handling); axis remapping for proper and improper maps, including the axial-vector sign; the Move data
  translation, stale-data guard and implausible-value guard; the whole chain from raw Move data to the overlay;
  stick merging; INI parsing; the hook planner against the real HDE64 on hand-assembled prologues; syntax of the
  PS4 layer against real headers; the import list of the compiled objects.
- Synthetic means synthetic: the swing tests feed a made-up `|sin|` signal. They prove the filter does what it says,
  not that a real arm produces those numbers.
- Read from public sources, not run on hardware: the pad layout and bits, the loader's call flow, the SDK
  behaviors listed above, and everything about libSceMove.
- Assumed: `scePadReadState` returns 0 on success and `scePadRead` a positive entry count; the address taken
  through the `-lScePad` import is the function's real entry; the libm and libc names above exist in the console's `libSceLibcInternal`;
  DualShock stick Y is 0 at the top; the left stick moves you in the game's PSVR mode.

## Licensing note

All code here is written for this project. Nothing was copied from the GoldHEN plugin repository (GPL-3.0) or from
REMovePS4 (no license). The GoldHEN Plugin SDK (MIT) is only included and linked at build time. Layouts, bit values
and error codes are public facts about the console's APIs.
