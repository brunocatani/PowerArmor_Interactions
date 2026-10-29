# AGENTS.md — ROCK_PowerArmor_Interactions

ROCK_PowerArmor_Interactions is a Fallout 4 VR F4SE plugin that carries only the power armor interactions of ROCK Interactive Objects: turning the back wheel of a parked frame to open it, closing an open frame from its right forearm, the articulated native collision while the frame is open, and saving which frames are open. It consumes ROCK's major-2 provider API and owns nothing else.

- Source of truth: the power armor runtime, wheel math, authored data (`data/power-armor-wheel.json`) and its compiler (`tools/build_power_armor.py`) are copied from ROCK Interactive Objects. Port fixes between the two in both directions; authoring tools stay in ROCK Interactive Objects.
- The plugin stays inactive when `ROCK_Interactive_objects.dll` is loaded, because both would drive the same frame bones and collision compound.
- Build and deploy: `cmake --preset custom-fast`, then `cmake --build build-fast --config Release`. Deploys `ROCK_PowerArmor_Interactions.dll` and its PDB to `F4SE/Plugins` under the mod folder set by `COPY_PLUGIN_BASE_PATH` in `CMakeUserPresets.json`. `ROCK_INCLUDE_DIR` there points at ROCK's `include/`.
- Tests: `cmake --build build-fast --config Release --target build_tests`, then `ctest --test-dir build-fast -C Release --output-on-failure`.
- Runtime identity: DLL and F4SE registration `ROCK_PowerArmor_Interactions`; ROCK client name `ROCK_PowerArmor_Interactions`; co-save ID `RPAI` with record `PAOP`; log `Documents\My Games\Fallout4VR\F4SE\ROCK_PowerArmor_Interactions.log`. No INI.
