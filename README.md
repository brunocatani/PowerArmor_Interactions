# ROCK Power Armor Interactions

A Fallout 4 VR F4SE plugin that lets the player open and close parked power armor frames with their hands, using ROCK's physical hands.

**ROCK Power Armor Interactions is a personal mod.** The author will not release it on Nexus Mods, so do not expect it there: what is in this repository is all that is provided. It has no packaged release and no support, and you build and use it at your own risk. You may use its code in your own mods. You may not release it, or bundle it into your own mod, mod list or pack, without the author's explicit permission. See [License](#license).

## What it does

### Opening

- Grab the wheel on the back of a parked frame with the grip button and turn it about a quarter turn. One hand or both hands work; two hands do not turn it faster.
- When the turn completes, the frame unlocks and plays its opening animation (1.8 s, taken from the vanilla "enter from stand" clip). It then stays open.
- You can let go and grab the wheel again; it keeps the angle already turned.

### Closing

- Grab an open frame at one of its three close controls: the centre of the wheel, or the lower tip of either side arm of the raised back hatch. The opening animation plays backwards and the frame is closed again.

### Hands

- A touch marker shows when the hand is close enough to the rim or a close control.
- While a hand holds the wheel, it is drawn on the rim with a finger grip (mirrored for the left hand).
- While holding, ROCK's own grabbing with that hand is blocked, and so are that controller's game input and the held-weapon trigger.
- The hand lets go when the grip is released or the palm moves away from the wheel. A tracking jump also makes it let go instead of turning the wheel.

### Collision

- From the moment a frame starts opening, its collision follows its moving parts (legs, arms, helmet, chest and so on).
- When the frame is closed again, the game's original collision comes back.

### Saving

- Open frames stay open after saving and loading (up to 256 frames).

### When it stays out of the way

- It does nothing while the player wears power armor.
- It hands the frame back to the game when the game is using or blocking it, for example when someone is entering it.
- Menus and ROCK's configuration mode make it let go of everything.
- A wheel left half-turned is put back closed when the player leaves the cell or the frame becomes blocked.
- It never enters, activates or equips a frame. The game's own way of getting into power armor is unchanged.

### Limits

- It only works on frames that use the vanilla power armor frame model, within 500 units of the player.
- It has no INI and no PALM settings.

## Requirements

- Fallout 4 VR 1.2.72 with F4SE VR.
- The VR Address Library (`Data/F4SE/Plugins/version-1-2-72-0.csv`).
- ROCK 1.0 (provider API major 2).
- If `ROCK_Interactive_objects.dll` is loaded, this plugin stays inactive. That mod ships the same feature, and only one of the two may drive a frame.

## How it works

Read the files in this order:

| File | What it does |
| --- | --- |
| `src/Plugin.cpp` | F4SE entry points. It binds to ROCK when the game has loaded and registers the co-save. |
| `src/runtime/PowerArmorRuntime.cpp` | Everything that happens each frame, in two ROCK animation phases (below). |
| `src/mechanism/PowerArmorControl.cpp` | The wheel as a state machine: Turning, Opening, Open, Closing, Closed. It has no engine code and the unit tests cover it. |
| `src/runtime/FrameScene.cpp` | Finds a frame's nodes in the scene graph and writes the bone pose. |
| `src/runtime/PowerArmorCollision.cpp` | Gives an open frame its own copy of its collision shape and moves the 17 child shapes with the bones. |
| `src/runtime/Transforms.cpp`, `src/mechanism/Frame.cpp` | Transform math and conversions. |
| `data/power-armor-wheel.json`, `tools/build_power_armor.py` | The authored animation data, and the script that checks it and compiles it into a header. |

### Each frame

Before ROCK updates the hands (`BeforeRock`):

1. **Player check.** A player wearing power armor cannot interact; frames that are already moving keep animating.
2. **Discovery** (`scan`, `consider`). Each frame it checks 64 references of the current cell, plus a few frames saved as open. A frame is tracked when it uses the profiled model and is within 500 units of the player.
3. **Hands** (`readHands`). A hand can interact when all of these hold:
   - ROCK tracks it;
   - its grip button was sampled less than 100 ms ago;
   - it is not holding or carrying anything;
   - no other mod suppresses its input.
4. **Frames** (`updateArmors`). For each tracked frame:
   - ask ROCK whether the game is using it or blocks it;
   - advance its opening or closing motion;
   - find, per free hand, the nearest wheel rim point (closed frames) and the nearest close control (open frames).
5. **Grips** (`updateGrips`). Near a rim or a close control, a hand shows ROCK's touch indicator. A grip press grabs it.
6. **Turning** (`turnWheels`). A held wheel turns by the average angle the holding hands moved around its axis. A full turn unlocks the frame.

After ROCK updates the hands (`AfterRock`), for each frame the mod drives:

1. It writes the bone pose: the wheel angle while turning, otherwise a sample of the opening motion.
2. It moves the collision.
3. It draws the holding hand on the wheel rim with the authored grip.

### ROCK interfaces used

| Interface | Permissions | Calls |
| --- | --- | --- |
| Core | Read | binding |
| Animation | Read, Write, Callbacks | `registerAnimationPhaseCallback` (BeforeRock, AfterRock), `setHandVisualAuthority`, `clearHandVisualAuthority` |
| Hands | Read | `getHandFrame` |
| Input | Read, Write | `getRawWandButtonState` (grip button), `getHandInputSuppressionState`, `setHandInputSuppression`, `clearHandInputSuppression` |
| Grab | Read | `getHandInteractionState`, `queryReferenceInteraction`, `queryPowerArmorTarget` |
| Touch | Read, Write | `getSample`, `setAuthoredHand`, `clearAuthoredHand` |
| Collision | Read | `getEnvironment` (Havok scale) |

Every ROCK request is a lease of 2 frames that is renewed each frame. A lease lapses on its own if the plugin stops renewing it.

### Engine access

All engine knowledge comes from CommonLibF4VR, so the plugin holds no raw addresses:

- `REL::guarded_read`, `REL::guarded_copy`, `REL::guarded_read_vfunc`, `REL::guarded_call`: reads and calls that fail instead of crashing on a stale pointer. They use structured exception handling only, never `VirtualQuery`, so they are cheap enough for every frame.
- `RE::...::VRCodeMatches()`: at startup, checks that every engine function the plugin calls or compares still holds the expected FO4VR code. If one does not match, the plugin stays inactive.
- `RE::hknpBSWorld::WriteLock`, `RE::hknpDynamicCompoundShape`, `RE::hknpShapeInstance`, `RE::hkReferencedObject::AddReference` and `RemoveReference`: the Havok pieces behind the collision.
- `RE::NiAVObject::VR_GetObjectByNameSlot` and `VR_UpdateWorldDataSlot`: FO4VR vtable slots. CommonLib declares the flat Fallout 4 slots for these functions.

## Authored data

`data/power-armor-wheel.json` describes the vanilla frame model `meshes/furniture/powerarmor/characterassets/powerarmorfurniture.nif`. It holds:

| Field | Contents |
| --- | --- |
| `bones` | 29 animated bones, each with its closed pose and 55 samples of the opening motion. The motion is the 1.0 to 2.8 s segment of `enterfromstand.hkx`. |
| `wheelTravel` | The wheel turn that unlocks the frame (1.57 rad, a quarter turn). |
| `rimRadius`, `rimDepth` | The wheel rim the hands grip. |
| `fingers` | The right-hand grip (15 finger joints). The left hand uses it mirrored. |
| `collisionBindings` | The bone that drives each of the 17 collision child shapes. |
| `closeControls` | Points that close an open frame when grabbed, each an offset in an animated bone's space: the wheel centre and the two hatch arm tips. |

CMake runs `tools/build_power_armor.py` when it configures the project. The script checks the data and writes `PowerArmorData.h` into the build folder. The tools that authored the data live in ROCK Interactive Objects.

## Build

1. Copy `CMakeUserPresets.json.template` to `CMakeUserPresets.json` and fill in:
   - `COMMON_LIB_F4VR_PATH`: a CommonLibF4VR checkout from `https://github.com/brunocatani/CommonLibF4VR`. The upstream ArthurHub repository does not have the helpers listed above.
   - `ROCK_INCLUDE_DIR`: ROCK's `include` folder.
   - `RPS_FRAMEWORK_INCLUDE_DIR`: RPS Framework's `include` folder (`https://github.com/brunocatani/RPS_Framework`), for its header-only saved-form references.
   - `COPY_PLUGIN_BASE_PATH`: the mod folder that receives the DLL.
2. Build and deploy:

   ```text
   cmake --preset custom-fast
   cmake --build build-fast --config Release
   ```

3. Run the tests (they cover the wheel state machine and the geometry):

   ```text
   cmake --build build-fast --config Release --target build_tests
   ctest --test-dir build-fast -C Release --output-on-failure
   ```

Building needs Visual Studio 2022 and vcpkg (`VCPKG_ROOT`).

## Runtime files

- `F4SE/Plugins/ROCK_PowerArmor_Interactions.dll`
- Log: `Documents/My Games/Fallout4VR/F4SE/ROCK_PowerArmor_Interactions.log`
- Co-save: unique ID `RPAI`, record `PAOP` version 2 (the open frames by plugin and local ID, so light plugins and load-order changes survive a load; version 1, raw form IDs, is still read).
- No INI.

## License

[Personal Mod License](LICENSE): the GNU GPL v3's terms with two added rules. In short:

- You may read, build, run and change ROCK Power Armor Interactions for yourself.
- You may copy parts of its code into a different mod of your own. Those parts are then under the GNU GPL v3.
- You may not release ROCK Power Armor Interactions, a build of it or a renamed or repackaged version of it, on Nexus Mods or any other mod site, mod list, collection or pack, without the author's explicit permission.
- You may not bundle it into your own mod, mod list or pack without that permission. Name it as a requirement and link to this repository.

The license text decides; this summary does not replace it.
