# AC4 Community Patches

Modular fixes for Assassin's Creed IV Black Flag.

This project was AI assisted, based on Kamzik123's handmade AC4Tweaker code.

AI was used to port the AC4Tweaker code into the individual modules and assisted with creating the core. It was also used to help reverse engineer certain functions of the game. The PhysX, Raytracing and Domino modules are pretty much fully vibe-coded.

## Game folder layout

```
dinput8.dll                              proxy: forwards DirectInput, loads the core
CommunityPatches\CommunityPatches.dll    core: module loader, config, logging, code patching, GUI (ImGui)
CommunityPatches\CommunityPatches.ini    [Modules] <file name> = True/False, [GUI] settings
CommunityPatches\CommunityPatches.log
CommunityPatches\imgui.ini               GUI window positions
CommunityPatches\modules\*.dll           one DLL per fix
CommunityPatches\config\<Module>.ini     created with defaults on first run
```

## Building

Requirements:

- Visual Studio 2026 (platform toolset `v145`) with the "Desktop development with C++" workload
- A Windows 10/11 SDK (the projects use the latest installed one). The RayTracing module compiles its shaders with the
  SDK's `fxc.exe` and `dxc.exe` (`bin\<version>\x64\`), which ship with it.

ImGui (`external/imgui`, pinned to `v1.92.6`) and zlib (`external/zlib`, pinned to `v1.3.1`, used by the Inspector) are
submodules, clone with `--recursive` or run `git submodule update --init` after cloning.

Open `AC4CommunityPatches.sln`, pick `Debug` or `Release` with the `x86` platform and build the solution. Everything
is 32-bit like the game, except `RayTracingWorker`, which the solution builds as x64 (it runs out of process). From a
Developer Command Prompt:

```
msbuild AC4CommunityPatches.sln /m /p:Configuration=Release /p:Platform=x86
```

Output goes to `bin\<Configuration>\` (intermediates to `obj\`), which mirrors the game folder layout above. The core
project also copies everything under `data\` there. Release builds use the static CRT, so players don't need the VC++
redistributable. Only Debug builds have debug info and PDBs, Release builds have none.

To have every build copied straight into the game folder, copy `CommunityPatches.user.props.example` to
`CommunityPatches.user.props` (ignored by git) and set `CPGameDir` to your game folder. Then copy the contents of
`bin\<Configuration>\` (or let `CPGameDir` do it) next to `AC4BFSP.exe`.

## Startup

The game imports `dinput8.dll` statically, so the proxy is loaded before the game's CRT starts. It redirects the exe's
`GetSystemTimeAsFileTime` import and loads the core on the first call, which is the CRT entry point's
`__security_init_cookie`: outside the loader lock, before the game's static constructors and `WinMain`. Values the
game's static constructors initialise (like `scimitarCommandLineOptions`) have to be set from a hook at the point
they're used, not at module load.

The core refuses to load modules on any other exe build, every module address is for this one. The exe has no ASLR,
addresses are the absolute ones from IDA.

## GUI

Insert opens the Community Patches window (the key can be changed in its Settings panel). It is styled after the game's own menus (source/Core/Theme.cpp): dark teal panels with gold borders, the selected entry on the game's gold gradient bar and a key prompt to close it. Modules add panels to it and
can draw things while it's closed (overlays). A sidebar lists the panels grouped by the category each module declares
(Fixes, Graphics, Performance, Developer tools), followed by the core's Keybinds and Settings panels; the selected panel
is remembered. Settings has the open key, text size, an FPS counter and the list of modules, which can be enabled or
disabled there for the next start.

The core draws ImGui from the game's own `IDXGISwapChain::Present` call in `GfxSwapChain::Present` (`0x944D42`). It
creates the render target view every frame so nothing holds the back buffer when the game resizes it. The game reads
the mouse through DirectInput with the Windows cursor hidden, so the GUI cursor follows the game's mouse deltas, and the
game's pads are locked while the window is open.

## Writing a module

Copy a module project from `source/Modules`, it imports `build/Module.props`. Include `CommunityPatches/Module.h`,
use `CP_MODULE(name, version, category, description)` once (category is a `CP_CATEGORY_` value) and implement
`bool ModuleLoad()`. The core checks every patch against existing ones, so two
modules patching the same code fail loudly instead of crashing.

ImGui is compiled into `CommunityPatches.dll` and exported, modules call it through `CommunityPatches.lib` so there is
only one ImGui context. Modules have to be built against the same `external/imgui` as the core.

Game types (entities, components, skeletons, the ClassManager, pads, ...) are in the SDK, a static library under
`sdk/AC4/` that every module links (`#include <AC4/Scimitar/Entity/Entity.h>`). It only has types and wrappers for
calling game functions, no hooks. Because the tweaker was compiled with `/Gr`, any function pointer type without an
explicit calling convention there was `__fastcall`; everything here spells the convention out.

Besides panels and overlays the core gives modules rebindable keys (`cp::Gui::AddKeybind`, listed in the Keybinds tab),
callbacks around Present (`cp::Gui::AddPresentCallback`), the game's D3D11 device, custom class registration
(`cp::AddClass` / the SDK's `AC4/CustomClasses.h`: the core hooks `Engine::RegisterClasses` and adds the classes modules
queued from `ModuleLoad` right before the game validates its class table) and named shared data blocks
(`cp::GetSharedData<T>(name)`, layouts in the SDK's `AC4/SharedData.h`). Static data, the SDK's included, is a separate
copy in every module DLL, so anything one module records for another goes through a shared block.

## Modules

| Module | |
|---|---|
| WindowMode | `Mode = Fullscreen / Windowed / Borderless` (default Borderless). Uses the resolution from the game's display options. |
| FrameRate | Removes the game's ~60 FPS cap and replaces it with an even frame limiter, `FPSLimit` (0 = unlimited, default). High frame rate fixes: `ElevatorFix` (Abstergo elevators stuck above 120 FPS, too fast above 60) and `MouseLookFix` (mouse look tuned for 30 FPS input), both on by default. |
| ClothFixes | Framerate independent cloth and soft body inertia, damping and animation blending, and ball joints no longer shooting out after collisions at high FPS. All on by default. `OverrideConstraintIterations` / `ConstraintIterations` (1-32, off by default) replace every cloth's constraint iteration count, which the cloth data limits to 7. |
| ClothSolver | Custom XPBD cloth solver replacing the stock cloth simulation step, off by default and still in development. Per cloth tuning in `config\ClothSolver_Cloth.ini`, reloaded while the game runs. |
| PhysX | Only sends newly streamed in objects to PhysX instead of the whole world every frame (the PhysX stutter), caches cooked collision meshes in `cache\PhysXCache.bin`, and adds extra PhysX smoke and fire for the particle systems in `data\PhysXEffects.txt`. |
| Performance | CPU side fixes: multithreaded rendering with deferred contexts, single worker wake-ups, striped shader parameter cache lock, skipping redundant flushes, irradiance pass every 5th frame. All on by default, toggled at runtime. |
| Graphics | Render toggles (fakes, particles, cloud shadows, fog, skybox, SSAO, ...), reflection culling, draw distance and LOD overrides, shadow resolution, depth of field and a HUD toggle (F4). Defaults match the shipped AC4Tweaker.ini. |
| Fog | Overrides for the fog distance multiplier, clipping distances, height split and sun tint. All off by default. |
| LoadingRange | `NearMultiplier` / `FarMultiplier` scale each world's own loading distance (1 = the game's), `DrawListMultiplier` enlarges the per frame draw lists a high range overflows (restart) and `RaiseObjectIdLimit` raises the graphic object id pool to 65534 (restart, on by default). |
| Resolution | Wide and narrow screen fixes: no pillarboxing on screens wider than 16:9 (Hor+), the 16:9 horizontal FOV kept on narrower ones, and `HUDLayout` centering a 16:9 HUD (the game takes any screen wider than ~1.89:1 for three monitors and puts the HUD on the middle third). `RenderScale` (0.5-2, restart) renders the 3D scene above or below the screen resolution; HBAO+ works at any scale, the game's SSAO gets stronger above 1. |
| Reflections | Screen space reflections at full instead of half resolution (`FullResolutionSSR`, on by default, needs a restart) with adjustable blur. |
| RenderLimits | Debug counters for graphic object ids and per frame object data slots, off by default. |
| BoneModifiers | Registers the 11 bone modifiers stripped from the PC build (RotationPaste, Follow, Stretch, Pendulum, FX, RollBone, Compress, SpringBox, AnvilLookAtBoneModifier, SplineConstraint, RotationConstraint) as custom classes so skeletons can use them. |
| OfflineSaveFix | Keeps an online related object out of save files, which tends to crash the game without an online connection. |
| ModPackages | Loads mod content packages (PackageID 20 or higher, Automatic, Additive holders) from their `dlc_<ID>` folders, so mods can add files instead of editing shared ones. Adds the `OutfitDLCAddon` class, which appends outfit model mappings and items to the outfit page. |
| FirstPerson | First person camera (F7): the camera sits between the eyes of the current pose, the player turns towards the view (turn speed can be overridden) and fights turn the view towards the target. The head, hair and hood (meshes skinned only to bones near the head) become shadow proxies, so they still cast shadows but don't block the view. The player is never culled by the occlusion test in first person (`NeverOccludePlayer` for outside of it too). |
| Weapons | Infinite rope darts and throwing knives (blowpipe darts, bullets and smoke bombs optional). One-sword and machete fight styles for Edward's swords (L back to dual swords), the real machete fights with the light weapon set. Gives the officer smallswords and the rope dart once. |
| Combat | Off until enabled in its panel. Lethal damage, more aggressive enemies, a parry window (a counter only works close to the hit), no normal block, no chain kills or slow motion, faster guard breaks and finishers, guards that block late combo hits. Every part has its own switch and applies live, presets included. |
| CrashHandler | Writes a crash report (`CrashReport.log`) and shows a message box when the game crashes. On by default. |

Developer tools, not needed for playing:

| Module | |
|---|---|
| Profiler | Frame profiler (task, render pass, wait and lock timings) and the D3D11 debug layer. Both off by default and need a restart. |
| Freecam | Free camera (F5), near/far/FOV overrides and HDRI capture. |
| Cheats | Noclip (F9), infinite health and resources, hood and crouch toggles, wanted level, outfits, cosmetic unlocks, rear ship cannons, time scale (F6) and an on-screen cheat display. All off by default. |
| Inspector | Entity and object inspector (names from `data\Inspector\Hashes.hl`, see below), debug rendering of navmeshes, loading grid, collisions, lights, guidance system, skeletons and gizmos, and PNG screenshots (F12). |
| DebugTools | Console window, waiting for a debugger, the game's debug prints, file load logging, ghost mode keys, the leftover debug menu (F10), the game's command line options and a Wwise monitor (F11). |
| Domino | In game editor for the game's own Domino visual scripts (missions, AI, cinematics use them): add any of the game's 121 operators, link their ports (control flow) and data pins (operator arguments), set constant values (numbers, vectors, enums, strings, entity handles, typed dynamic values) on the operator and its data, use script variables, then build and run the script through the game's DominoManager. Live node state and variable values while it runs. Scripts are saved in `data\Domino\Scripts\*.domino`. Loops (ForLoop, ForEach, DoWhile) and EmbeddedScript get an inner script, edited by double clicking the node: its start node has the anchors the operator triggers and the loop's Index/Item, its Return node the anchors that end it (Loop, Broken, an embedded script's outputs). Data defined on the inner start node becomes data pins of the operator, read inside from the start node (In) and written back through the Return node (Out). A SubScript node runs another script file: pick it in the node's inspector, the file's own inputs, outputs and data (set on its start node) are the node's ports and data pins. A script run on its own gets its In data from the values set on its start node, its Out data is shown live. Port directions come from the operators' code (`tools\Domino`), data classes, argument directions and dynamic value types are learned from the scripts the game loads (`cache\Domino\Learned.txt`). Not yet: ParallelForEach, freeing finished scripts. |

## Hash list

`data\CommunityPatches\data\Inspector\Hashes.hl` maps the CRC32 hashes in the game's class descriptors back to names.
It is an HLST file: `uint32 magic ("HLST")`, `int32 version (1)`, `uint8 compression algorithm`, 3 reserved bytes,
`int32 uncompressed size`, `int32 compressed size`, then the compressed list of names, one per line, hashed when it's
loaded.
