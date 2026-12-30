# hitman3-move: PS Move controls for Hitman 3 VR (PS4, PSVR1)

A GoldHEN plugin that hooks the game's pad reads and merges PlayStation Move input into the DualShock data the
game sees, and hands the game's VR tracker the right Move's pose in place of the DualShock's:

- **Walk and run buttons.** Hold X on the left Move to walk. Hold the big Move button on the left Move to run.
- **Arm-swing running.** Swing the Moves like you are running and you walk forward. A slow swing is a slow walk, a
  fast swing is a fast run. It drives the left stick.
- **Tracked device.** The game asks the tracker about the DualShock and gets the right Move's pose (untested).
- **Head steering.** Swinging walks toward where the headset looks (untested).
- **Look-and-run turning.** Look off to one side while swinging and the body turns that way (untested).
- **Weapons and menus.** Left Move buttons are the D-pad (Square / Circle change weapons).
- **Buttons.** Move buttons become pad buttons. The right T is a hair trigger for R2: a light squeeze is a full pull.
- **DualShock off.** While the pad reads as not connected, the Moves are presented as the pad (untested).
- **No settings file.** Everything is built in; the only file you edit is GoldHEN's `plugins.ini`.

## Status, plainly

| Part | State |
| --- | --- |
| Core (`src/core`): swing, fusion, aim, button mapping, runtime | Built and tested on the host. 190 tests pass with the SDK, 167 without (g++ with AddressSanitizer and UBSan, and clang Release). |
| Move translation (`src/orbis/move_abi.hpp`) | Host-tested, including an end-to-end test from raw Move data through the runtime to the overlay. |
| Move reader (`src/orbis/move_source_orbis.cpp`) | **Written, never run.** The libSceMove prototypes and struct come from one public source I could not check on hardware (see below). |
| Hook layer (`pad_hooks.cpp`, `prologue_plan.cpp`, `plugin_main.cpp`) | Written against the real GoldHEN plugin SDK. Syntax-checked with clang against the real SDK and OpenOrbis headers. The "can this function be hooked safely" planner is unit-tested against the SDK's own HDE64 disassembler. **Never run on a console.** |
| The `.prx` file | **Not produced here.** The sandbox has no OpenOrbis toolchain release. It is built by the GitHub workflow below. |
| Tracker hook and sphere lights (`tracker_hooks.cpp`, `src/core/tracker.cpp`, `move_keeper.cpp`) | The byte-level and light logic is host-tested. The hooks themselves are compiled only and **never run on a console**. |
| Sphere lights, head steering and tracked Move on build-17 | Tester reported that none of them worked. build-18 reworks that path and has not been tried. |
| Arm-swing walking on a console | Reported working by the tester on build-14. |

## Arm-swing running

Each Move's gyroscope rate (its magnitude, so the way the sensor is mounted does not matter) is smoothed by an
envelope follower: quick to rise, slow to fall, so the stick does not stutter at the end of each swing. The
envelope becomes the forward deflection:

    forward = clamp((envelope - minRadPerSec) / (fullRadPerSec - minRadPerSec), 0, 1) ^ curveExponent

Both Moves count by default (mean of the hands that are connected): both arms swinging is full speed, one arm is
about half, one connected Move uses that hand alone. With a headset heading the walk sets both left stick axes;
without one it only raises the forward axis. A harder real push on the DualShock always wins. A snapshot that stops changing for 250 ms counts as
"no controller", so a Move that drops out mid-swing does not keep you running.

**Every number is an uncalibrated estimate** (a rough pendulum guess: about 2.5 rad/s for a lazy swing, about
8 rad/s for a hard one), not a measurement of a real controller. They live in `SwingSettings` in
`src/core/swing.hpp`; `debugLog` there logs the live `|w|`, envelope and forward values for tuning.

Assumed, not checked in the game: the left stick's forward axis is how Hitman 3 VR moves you, and the DualShock
stick Y byte is 0 at the top. If forward and back are swapped, flip `StickPolicy::invertY` in
`src/core/pad_apply.hpp`.

## Build without installing anything: GitHub Actions

`.github/workflows/build.yml` builds the `.prx` on GitHub's servers. Put the project in a GitHub repository (push it,
or use "Run workflow" on the Actions tab). It downloads the same OpenOrbis toolchain release and builds the SDK
library the way GoldHEN's own CI does, builds the plugin, runs the host tests, and publishes a Release holding
`hitman3_move.prx` (repository page, Releases, newest `build-N`). The same files are also an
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

There is no settings file for the plugin. Every setting is a default in `src/core/config.hpp`, `swing.hpp` and
`move_pad_map.cpp`, and an old `/data/GoldHEN/hitman3_move.ini` is not read. GoldHEN 2.3 or newer with plugin loading
enabled in the GoldHEN menu.

## What it does at start-up, and when it does the real work

`plugin_load` runs while the game is still booting, so it does almost nothing: one popup (`plugin_load reached`),
start one background thread, a second popup (`loaded, idle until VR`). The thread then:

1. waits about 5 seconds;
2. waits until the game has loaded a PSVR library (`sceSysmoduleIsLoaded` for `libSceHmd`), then 10 more seconds.
   Whether Hitman 3 loads that library only when VR starts is NOT verified; the log shows the return code each time
   it changes. If no such module shows up within 45 seconds, it starts anyway;
3. only then loads libScePad, installs the two pad hooks, waits 3 seconds and starts the Move library
   (`sceMoveInit`, opens slots 0 and 1). The Move start is retried up to 3 times, 5 s apart;
4. waits for the game to load `libSceVrTracker` (up to 20 s, then tries anyway), hooks it, and then twice a second
   for as long as the game runs lights the Move spheres and offers the right Move to the tracker until it takes it.

Popups, numbered, in roughly the order they appear (12 to 15 run alongside 6 to 11):

| # | Popup | Means |
|---|---|---|
| 1 | `plugin_load reached` | GoldHEN loaded the file and called it. |
| 2 | `loaded, idle until VR` | The start-up thread is running. |
| 3 | `waiting for VR mode, nothing is installed yet` | Waiting for the trigger. |
| 4 | `VR detected, starting in N s` or `no VR module seen after N s, starting anyway` | The gate opened. |
| 5 | `N of 2 pad hooks installed, starting Move in N ms` | The hooks are in. |
| 6 | `the game is reading the pad (fn, handle, connected)` | The game calls a hooked pad function. If this never shows, the game reads the pad some other way. `connected 0` means the pad it reads is not connected. |
| 7 | `Move source started` | libSceMove loaded and initialised. |
| 8 | `Move N connected` | `sceMoveOpen` worked for slot N. (`Move N could not be opened: ...` instead means it failed, with the code.) |
| 9 | `Move N is sending data` | Fresh sensor data is arriving. |
| 10 | `Move N input seen (raw buttons ...)` | A button or the trigger was pressed on that Move. |
| 11 | `Move input applied to the pad (handle N)` | The overlay carried input and was merged into the game's pad data. |
| 12 | `tracker hooked (N of 3)` | The VR tracker hooks are in. `could not hook the tracker` means they are not. |
| 13 | `Move registered with the tracker` | The tracker accepted the right Move. `the tracker refused the Move (0x...)` means it did not. |
| 14 | `the game is now tracking the Move` | The game has been given the Move's pose at least once. |
| 15 | `walking follows the headset` | A headset orientation was read from the tracker. |
| 16 | `DualShock is off, the Moves are standing in` | The pad has read as not connected for a while and the Moves are being presented as it. |

### Sphere colours

| Right Move's sphere | Means |
|---|---|
| Off | The plugin never opened it, or the light call failed. |
| Steady white | The plugin has it. The tracker has not taken it yet. |
| Blinking white | The tracker refused it. |
| Any other colour | The tracker took it. |

The left Move stays white, because the game tracks one controller. If the colour is on the hand you do not aim with,
swap the two Moves between your hands.

### The report popup

About 20 s, 60 s and 150 s after tracking starts, one line is shown and logged:

    hitman3_move report: hooks=3 asked=1 head=1 pad=1 reg=ok lights=2 move=0 led=1

| Field | Means |
|---|---|
| `hooks` | Tracker hooks installed, out of 3. |
| `asked` | 1 = the game has called the hooked tracker query. |
| `head` | 1 = a headset orientation has been read. Without it walking cannot follow your look. |
| `pad` | 1 = the game has asked the tracker about the DualShock's handle. |
| `reg` | `ok` = the tracker took the Move; `no` = not asked yet; `0x...` = the tracker's error. |
| `lights` | Spheres that accepted a colour. |
| `move` | -1 no answer yet, 0 tracked, 1 wrong handle, 2 not seen by the camera, 3 bad pose, anything else is an error code. |
| `led` | Sphere colour number the tracker reports for the Move (-1 none yet). |

If 11 shows and the game still ignores the Move, the game is not looking at the data the hook edits. If
`Move input seen but the system owns the pad` shows instead, the pad is flagged as intercepted by the system.

Logging goes to `/data/GoldHEN/hitman3_move.log` (or `/data/hitman3_move.log`), written with the kernel file calls
because GoldHEN's own loader notes that `fopen` for writing is refused inside a game process. The first builds used
`fopen` and so never produced a log; that was a bug.

## First run, in this order

**0. If the game crashes at launch**, tell me the last popup you saw, or that you saw none, and send the log if it
exists. Without the plugin the game must start: put a `;` in front of the `hitman3_move.prx` line in
`/data/GoldHEN/plugins.ini` to check that first.

**1. Check the hook layer.** Start the game and open the log. For each of `scePadReadState` and `scePadRead` you
should see `<name> at 0x..., first bytes: ...` and then `<name> hooked (x64|near|forwarder ...)` or `<name> not hooked: <reason>`.
After the game reads the pad, `first <name> call: ...` appears. Success is at least one `hooked` line and a
`first ... call` line for the function the game really uses. If a function says `not hooked`, send me its
`first bytes:` line and the reason.

**2. Check the Move reader.** Switch on both Moves and start the game. Expected log lines:

- `libSceMove loaded (module N)`, `Move user id 0x...`, then `Move slot 0 opened (handle N)`.
- If the load or an export fails, the line names it. `already opened (probably by the game)` means the game holds
  that slot, which this plugin cannot share. `no controller connected` just means that Move is off or not paired yet;
  the slot is retried every two seconds.

To check the sensor axes, build with `Config::sensorLog = true`: hold the Move still, sphere forward, buttons up, and
the logged `|a|^2` should be about 1.0 with the 1 G on raw Y.

**3. Check tracking.** With the DualShock on, look at the right Move's sphere and wait for the first report popup.
Hold the Move where the PS Camera can see it. Then look left and swing both arms: you should walk left.

**4. Check the DualShock-off mode.** Start the game with the DualShock on, wait for popups 11, 14 and 15, then switch
it off (hold PS, or Quick Menu). Popup 16 should show within a few seconds and the Moves should keep working. If the
game says the controller was disconnected, send the log.

## Orientation: IMU only

libSceMove reports acceleration and angular velocity but no orientation, so `src/core/fusion.cpp` builds one: a
Mahony-style filter integrates the gyroscope and lets gravity correct roll and pitch. Yaw has no reference and will
drift slowly. The gyro is integrated at the pad poll rate (one Move read per game pad read), so very fast wrist
flicks are under-integrated. This orientation is only used when `ControllerProfile::aimEnabled` is set (it is not);
the tracked pose comes from the PS Camera tracker instead. The swing feature does not use the fusion and works even if the axes are wrong.

## What the hook layer does (and the SDK behaviors it works around)

Read from the SDK source (GoldHEN_Plugins_SDK commit `bcea3c7e`), not observed on hardware:

- Entry points are `plugin_load` / `plugin_unload` plus exported `g_plugin*` strings. GoldHEN's loader calls
  `plugin_unload` only if `plugin_load` returns non-zero, and never unloads the module.
- The plugin uses the SDK's x64 detour (absolute jump, no distance limit) when the first 14 bytes can be moved as
  they are. Otherwise it uses its own "near" hook (`prologue_plan.cpp`): a page is allocated close to the function,
  the first instructions are moved there with their relative distances re-aimed, and a 5-byte jump is written over
  the function. The SDK's x32 mode is not used, because it cuts its jump offset off silently when its trampoline is
  more than 2 GiB away.
- The plugin never calls `Detour_Destroy`: it would unmap the stub under a thread that may be inside the hook. On
  unload the hooks stay installed as pass-through and only injection is turned off.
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
`Config::moveUserId` has to be set). An already-initialized library is tolerated and then not terminated by this plugin.

## Tracked device: how it works and what is unverified

The plugin's own thread registers the right Move with the tracker (`sceVrTrackerRegisterDevice`, device type 2),
retrying until the tracker is up and offering it again if the game restarts the tracker. It hooks
`sceVrTrackerGetResult` in `libSceVrTracker.sprx`: when the game asks about the DualShock (its pad handle, or any
other tracked controller once the headset has been told apart), the plugin asks for the Move's result, checks it, and
copies its connected flag, timestamps, status, qualities, motion and pose over the DualShock's answer. The handle, LED
colour and camera data are left alone (when the DualShock call itself fails in DualShock-off mode, those come from the
Move too). `sceVrTrackerUpdateMotionSensorData` and `sceVrTrackerCpuProcess` are mirrored for the Move; if the game
stops making them for the DualShock, the headset's calls set the pace.

Spheres: the plugin sets both white with `sceMoveSetLightSphere`. After registration it leaves the right one to the
tracker; if the tracker reports the Move as unseen for 5 seconds, the plugin sets the colour number the tracker
reports (0 blue, 1 red, 2 cyan, 3 magenta, 4 yellow; the shades are an untested choice).

The struct layouts and constants are the shadPS4 emulator's declarations (`vr_tracker.h`), which are reverse
engineered and not measured on a console. Every call is size-checked and anything unexpected leaves the DualShock
tracked and writes a `tracker:` line to the log. Unverified: whether these functions can be hooked safely on this
firmware, whether the tracker accepts a Move the game never set up, whether it lights the sphere itself, whether the
DualShock's tracker handle equals its pad handle, whether the camera follows the Move once registered, and which way
the Move's pose points (`Config::trackingPitchOffsetDeg` tilts it).

The same Move's accelerometer, gyroscope and fused orientation are written into the pad data's motion fields, in
case a gesture reads those instead of the tracker.

Head steering reads the head pose quaternion from the tracker results the game asks for, takes its heading, and
rotates the walking stick by it. While walking with the head more than 20 degrees off "ahead", the right stick also
turns the body that way (full deflection from 60 degrees). "Ahead" starts as the tracker's own forward and is reset by
the right Move's Select. With the game's VR turn option on Snap, expect one snap per look; Smooth follows the head.
Unverified: the tracker's axis signs, whether the game already steers by head, and the three turn numbers.

Player-model hand or weapon transforms inside the game are not written. The gun and fiber wire move because the game
already drives them from its tracked controller. That controller is one device, so the left hand has no motion of its
own. Independent hands would need offsets from this exact game build, which I do not have.

## Layout

Based on public Hitman 3 control lists, not checked against this build's binding screen. Both Moves are needed.
The notebook (touchpad) has no Move button.

| Right Move (slot 0) | Does |
| --- | --- |
| Point and move it | the tracked device: hands, gun aim, fiber wire |
| T | R2, full pull from a light squeeze (0.25): shoot, choke |
| Move | L2 |
| Cross, Circle, Square, Triangle | the same buttons |
| Start | Options |
| Select | set walking "ahead" to where you look (not forwarded) |

| Left Move (slot 1) | Does |
| --- | --- |
| Square / Circle | D-pad left / right: cycle inventory and weapons |
| Cross | walk while held |
| Move (big button) | run while held (full stick + L1) |
| Triangle | D-pad up: holster |
| Start | D-pad down: inventory |
| Select | R3: crouch |
| T | R1: pick up, stow at your chest, reload |

Swinging both Moves walks (slow swing = walk, fast swing = run, stop swinging = stop) toward where the headset looks,
and looking off to one side while swinging turns you.

The DualShock keeps working alongside when it is on: buttons are OR-ed, triggers take the larger value, and a stick
only changes when the overlay's value is larger. While the system UI is showing, a Move sends no buttons and no
motion. The PS Move has no PS button in the data libSceMove reports.

## Host tests

    cmake -S . -B build -DHM_SANITIZE=ON -DHM_GOLDHEN_SDK=/path/to/GoldHEN_Plugins_SDK
    cmake --build build && ./build/hm_tests

Without `HM_GOLDHEN_SDK` the planner tests are skipped (they need the SDK's `HDE64.c`) and the count is 167
instead of 190.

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
  stick merging; the hook planner against the real HDE64 on hand-assembled prologues; syntax of the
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
