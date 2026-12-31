# Cat Simulator — Unreal Engine 5.9

Three cats, Cheezit, Oreo and Tokoyami, in a 1:1 replica of the house at 7931. The house comes from
`Models/House/house_replica.blend` and the cats from `Models/Cats/*.glb`. The game is a C++20 UE 5.9
project in `UnrealCatSim/`, built with UnrealBuildTool. Every path is relative to this folder.

## Requirements

| Tool | Notes |
|---|---|
| Unreal Engine 5.9 | Found automatically; see *Tool discovery*. |
| Visual Studio 2022/2026 + MSVC 14.50 | UBT 5.9 rejects MSVC 14.51. Install the "MSVC v14.50" component. |
| Blender 5.x | Exports `UnrealCatSim/RawImports` from the source .blend (required on a fresh clone). |
| DX12 GPU with hardware ray tracing | Needed for Lumen HWRT, ray-traced shadows and the path tracer. |

## Fresh clone

The repository holds only source code, config and scripts. The source models and everything generated from them are
not versioned (see `.gitignore`):

1. `git clone https://github.com/ealdalur/CatSimulator`
2. Copy the `Models` folder (`Models/House/house_replica.blend`, `Models/Cats/*.glb`) into the clone's root.
3. Run `build_project.bat`. It exports `RawImports` from Blender (about 35 min), compiles both targets, and builds
   every asset and the map under `UnrealCatSim/Content` (about 25 min).
4. Run `run_game.bat`.

`build_project.bat /gfxaudit` also re-renders the Cycles references the first time (about 25 min on the GPU).

## Quick start

```bat
build_project.bat            :: export (only if needed) -> compile -> build the world map
run_game.bat                 :: /Game/Maps/MainHouse7931 -game -dx12
```

`build_project.bat` options:

| Switch | Effect |
|---|---|
| `/reexport` | Rerun the Blender export even if `RawImports` already exists. Implies `/reimport`, so the new export replaces the previously imported content. |
| `/noexport` | Never run Blender. |
| `/reimport` | Re-import every asset through Interchange (`CATSIM_REIMPORT=1`). |
| `/reimportcats` | Re-import only the three cat GLBs from `Models/Cats` (`CATSIM_REIMPORT_CATS=1`), so a cat model or animation change reaches the game without a full reimport. |
| `/noworld` | Compile only. |
| `/nogame` | Skip the standalone `CatSimulator` game target. |
| `/test` | Run the `CatSim.*` automation tests. |
| `/verify` | Run the Phase 6 in-map verification (see below). |
| `/gfxaudit` | Run the graphics audit: Cycles references (if missing), game captures in both modes, comparison report (see below). |
| `/rerender` | With `/gfxaudit`: re-render the Cycles references even if they exist. |
| `/lowmem` | Low-memory world build: 2 shader compilers, Unreal's parallel mesh builds capped at 3 GB, and world builder passes (see "Passes") of 40 percent of the RAM. Slower, but it does not run a 16 GB machine (or an integrated GPU that shares that RAM) out of memory. On automatically with 16 GB of RAM or less. |
| `/nolowmem` | Full-speed world build even with 16 GB of RAM or less. |

Logs go to `tools/logs/`.

### Tool discovery (`tools/find_tools.ps1`)

- **Unreal Engine 5.9** is searched for in this order:
  1. `%UE5_ROOT%`
  2. `%ProgramData%\Epic\UnrealEngineLauncher\LauncherInstalled.dat`
  3. The registry: `HKLM\SOFTWARE\EpicGames\Unreal Engine\5.9` and `HKCU\Software\Epic Games\Unreal Engine\Builds`
  4. `Epic Games\UE_5.9` under Program Files, the user profile and the root of every fixed drive
- **Blender** is searched for in this order: `%BLENDER_EXE%`, then `blender` on `PATH`, then the newest
  `Program Files\Blender Foundation\Blender *`.

## Pipeline

| Phase | Entry point | Output |
|---|---|---|
| 1. Export | `tools/export_to_unreal.py`, headless Blender | `UnrealCatSim/RawImports/{Hero,Doors,Props,Instances,Sky,Manifests,ViewTransform}` and `tools/logs/export.log` (the build prints its warning count) |
| 2. Code | `UnrealCatSim/Source/{CatSimulator,CatSimulatorEditor}` | Compiles with 0 errors and 0 warnings |
| 3. World | `tools/ue_build_world.py`, `UnrealEditor-Cmd -run=pythonscript` | `/Game/Maps/MainHouse7931` and `tools/logs/ue_build_report.json` |
| 4–5. Gameplay and audio | C++ runtime module | — |
| 6. Verification | `-CatVerify` (`ACatVerificationRunner`) | `UnrealCatSim/Saved/VerificationRenders/` |

**The source assets are read-only.** The exporter installs a `save_pre` handler that raises an error,
so `house_replica.blend` can never be written. The world builder only reads `Models/Cats/*.glb` and
writes nothing outside `UnrealCatSim/Content`.

**Blender releases.** The export is tested with Blender 5.1 and 5.2, whose glTF exporters read materials
differently: 5.2 flattens each material for EEVEE first. So the exporter hands glTF only plain
materials: one material output, shared by all render engines, with a Principled BSDF connected
directly to it. Nested shader mixes and colour chains are reduced or baked first. After each GLB is
written, a material whose image base colour went missing is logged as a `WARN` line. The build then
reports a non-zero export warning count instead of producing untextured meshes without a message.

**Door rigs.** Every neighbourhood door, gate, patio slider and garage door is a door rig in the `.blend`: an Empty
with a `cat_door` custom property (`hinged`, `sliding` or `overhead`) whose child meshes are the moving leaf, saved
closed. The Empty's origin and axes are the pivot and the door frame; `cat_swing`, `cat_open_deg`, `cat_travel_m`,
`cat_label` and `cat_pair` give the rest. The full convention is in `tools/blend_requests/neighborhood_doors_prompt.md`.
The exporter reads only this data, never object names. It writes the leaves to `Doors/doors_rigs.glb`, with
identical leaves sharing one mesh (503 rigs, 335 meshes). It also leaves them out of the merged neighbourhood
chunks, so no static copy stays behind an open door. The world builder imports them to `/Game/World/DoorRigs`,
with the same exact collision and the same `AInteractableDoor` as the hero doors. The hero house's 25 doors still
come from the exporter's own lists. Every door type is closed at its `ClosedYaw`. Garage doors and sliders used
to keep the yaw-0 pose of the construction pass that runs at spawn, before the builder sets their type and yaw.
That turned the garage doors and sliders 90 degrees on every street that does not run along X.

### Coordinate contract

Blender uses metres, right-handed, Z-up. UE uses centimetres, left-handed, Z-up. The conversion is
`P_ue = (100x, −100y, 100z)`. The world builder checks every hero mesh's bounds against
`_hero_layout.json` and fails the step if the error reaches 0.5 UU. The current worst error is 0.0001 UU.

### World builder steps

Set `CATSIM_STEPS` to run a subset; the default runs all five.

| Step | What it does |
|---|---|
| `materials` | Master materials, built in C++ by `UCatEditorLibrary::BuildMasterMaterial`: <ul><li>window glass (ThinTranslucent)</li><li>frosted glass</li><li>pool (SingleLayerWater)</li><li>shower curtain (TwoSidedFoliage)</li><li>cat coat (Cloth / Specular 0.12)</li><li>cat shell fur and its post-process filter</li><li>cat strand fur (path tracer)</li><li>eyes (ClearCoat)</li><li>vehicle paint</li><li>grass</li><li>sky dome</li></ul> Also creates `MPC_CatWorld` and the physical materials. |
| `cats` | Interchange import into `/Game/Characters/Cats/<Name>/`. All three cats share Cheezit's 31-bone skeleton and get 27 clips each. Also builds `DA_<Name>` profiles and the coat/eye material instances. |
| `world` | <ul><li>hero zones, doors, props, neighbourhood chunks, ISM sources, vehicles, grass patches</li><li>the sky EXRs, imported as long-lat TextureCubes</li><li>material remapping</li></ul> |
| `collision` | Complex-as-simple on architecture; convex or box shapes on props. |
| `level` | <ul><li>actors, ISM groups, doors, props, easter eggs, Roborock</li><li>the selection stage and the 3 cats</li><li>nav links and the lawn grass (tiled at build time, saved with the map)</li><li>sun, SkyLight, sky dome, post-process volume, reverb volumes, nav bounds</li><li>25 CineCameras with fixed exposure</li></ul> Then saves the map. |

The builder is idempotent. An asset folder that already has content is skipped unless `/reimport` is used.

**Passes.** Building a mesh (Nanite data, distance field, Lumen cards) leaves memory behind that only the end of
the editor process frees: a full reimport in one process held 46 GB. `build_project.bat` therefore runs the builder
as a series of passes, each a fresh editor process (`CATSIM_PASS=1, 2, …`). The work is done a GLB, and then a mesh,
at a time. Once a pass holds half of the RAM (40 percent in low-memory mode), it saves everything, records what is
done in `tools/logs/ue_build_state.json`, and ends with `[CatBuild] CONTINUE`; the next pass carries on from there.
`tools/logs/ue_build_world.log` collects every pass. Run by hand without `CATSIM_PASS`, one process does everything.

## Controls

| Key | Action |
|---|---|
| Any key / mouse button | Leave the attract mode for the selection stage (not the console, Alt, Windows or volume / media keys) |
| A/D, ←/→, Tab, 1–3 | Choose a cat on the selection stage |
| Enter / Space | Confirm the cat |
| WASD / mouse or arrow keys | Move / look. The arrow keys orbit the camera like the mouse (for laptops without one). |
| Shift | Sprint |
| Space | Jump: hold to charge (a tap is the smallest hop, 1 s is full strength) and release to leap. While held, the predicted path is drawn, ending in a green cross where the cat lands (red: it hits a wall). The camera pitch sets the launch angle (look up for a higher, steeper leap; level for a long, flat one). A walk or run carries into the jump. Crouched, the same charge makes a pounce: a lower, flatter, longer leap (the cat stands up as it leaves when there is room). |
| C | Crouch; lets the cat fit under beds and tables |
| Left mouse | Paw swipe: doors, props, other cats (fights), easter eggs |
| E | Social (groom / headbutt) |
| V | Dance |
| F1 | Control legend |
| P | Photo: freezes the frame and path-traces it at 256 spp |
| Esc | Pause |

**Rendering.** The game renders with Lumen HWRT (hit lighting, MegaLights, ray-traced translucency, TSR 75%). The path
tracer is used only for photos (P) and for the verification's reference captures. It was dropped as a live mode:
UE 5.9's real-time path tracer traces 1 sample per pixel per frame, and the denoiser turns that into a smeary,
painterly image with ghost trails behind moving cats. The engine's development-build debug keys (F1 wireframe, F5
shader complexity, …) are cleared in `DefaultInput.ini`.

**Graphics levels.** High is the look described above, matched to the Cycles renders. Medium and Low trade fidelity
for frame rate on weaker GPUs:

| Level | Changes from High |
|---|---|
| High | None: Lumen hit lighting, ray-traced translucency, 2 reflection bounces, TSR 75% |
| Medium | Raster glass (no ray-traced translucency), 1 reflection bounce, TSR 66%. Keeps the hit lighting. |
| Low | Medium, plus: Lumen lights ray hits from its surface cache (darker, less exact bounce light), the engine's default radiosity, fewer screen probes, half-resolution reflections, softer shadows, TSR 50%, textures one mip smaller, half the grass draw distance with no grass shadows or grass in ray tracing, 30 fps cap |

Auto (the default) chooses a level at every launch; nothing is saved between launches:

- A discrete GPU with hardware ray tracing and at least 7.5 GB of its own memory always gets High, without measuring.
- Any other GPU starts at Medium. The loading screen times frames during the first seconds of "Settling the
  lighting", once nothing is compiling or streaming: 2 s of warm-up, then 3 s of frames. Medium passes at 25 fps or
  more with a 95th-percentile frame of 50 ms or less; otherwise the game drops to Low. At 40 fps or more (95th
  percentile 33 ms or less), High is tried too and kept at 30 fps or more (45 ms or less).
- Timing frames does not disturb the lighting. Changing level does, so the settle restarts after a change (about 5 s
  extra per measured level).

The pause menu's Graphics button cycles Auto → High → Medium → Low → Auto for the session. The HUD shows the level,
the frames counted over the last second and the longest frame of that second, so stutter shows even when the
frame count looks fine.

**Loading screen.** Nothing is shown in the game until it's ready to play. A loading screen with a step label, a
progress bar and a detail line covers five steps:

1. Load the map.
2. Prepare ray tracing. The path tracer renders hidden for a few seconds while every material's ray-tracing shaders
   load. Lumen's pipeline contains all of them and relinks in full whenever another one arrives (about 100 s of
   relinking when Lumen starts first). The path tracer's partial pipelines link cheaply, so Lumen then links once.
   This step also gets photo mode ready.
3. Warm up Lumen.
4. Stream textures and meshes.
5. Settle the lighting (20 s with the compile queues empty, so Lumen's multi-frame accumulation converges).

During the steps, the detail line shows "Compiling shaders x / y" (or "Loading cached shaders x / y" when the
shader cache answers every job, as it does after the first launch) or "Preparing GPU pipelines x / y". The world renders
hidden behind the overlay, because Unreal compiles shaders, builds pipelines and streams textures only for what it
actually draws. `-NoCatLoading` turns the loading screen off, and `-CatVerify` runs skip it.

**Attract mode.** After the loading screen the game plays itself until a key is pressed (`UCatDemoSubsystem`):

- It cuts between the 25 Blender camera views in shuffled order, 7–10 s each, with a slow dolly, truck, crane, pan or
  orbit around what the camera looks at. Moves are centred on the authored view and shortened when they would hit
  a wall. Every cut goes through black: 0.7 s held so exposure and Lumen settle, a 1.2 s fade in and a 0.8 s fade out.
- It renders with gameplay Lumen and the level's gameplay auto exposure. The camera has no post-process overrides,
  unlike the 25 audit CineCameras, which are locked to the Blender exposure.
- The three cats roam on their AI. While each cut is black, one to three of them are moved onto floor the camera
  sees (navmesh, line of sight, nearer spots first) and kept within 2.2 m of that spot (4 m outdoors). Tag games
  and long trips are off during the demo.
- The music is a calm, generative piece for felt piano, pad and stereo reverb (`ECatGroove::Calm`), written for the
  game. It never repeats exactly.
- The overlay shows the title, a location card and a slowly pulsing "Press any key to begin...". The gameplay HUD
  is hidden.
- Any key or mouse button fades to the selection stage, and the selection music starts there. It never plays during
  loading.
- While the screen is black at the hand-over, the house is reset: props the cats knocked over, doors, the Roborock
  and easter eggs go back to their placed state (`UCatDemoSubsystem::ResetHouse`).
- `-NoCatDemo` goes straight to the selection stage. `-CatVerify` runs skip the demo.

**First launch is slow.** A fresh machine compiles the game's shader permutations on its first run: ray-tracing
hit groups, the path tracer, Lumen and MegaLights passes. The world builder only compiles what the editor needs. The
results go to the local DerivedDataCache, so later launches start quickly.

**No first-use hitches.** Interactions are measured with `-CatHitchProbe` (with `-NoCatDemo`). It confirms a cat
after the loading screen, then swipes props (one per impact material), opens and closes every door type, spawns fur
tufts and shows a toast, each twice. For each one it logs the worst frame (game / render / GPU) against the second
before, and saves a screenshot to `Saved/HitchProbe/`. It also enables `stat dumphitches` at 32 ms. Fixes so far:

- **Navmesh rebuilds when doors move.** `DataGatheringMode=Lazy` and `bDoFullyAsyncNavDataGathering=True`
  (`DefaultEngine.ini`) gather navmesh geometry on worker threads. A door leaf also leaves the navmesh while it
  moves and rejoins at its final pose. Each door swing used to stall the game thread for 115–320 ms; it now
  stays at the normal frame time.
- **Audio and fur-tuft pools.** All 12 audio emitters and 4 fur-tuft bursts are created at world start, behind the
  loading screen, and reused. The bursts no longer rebuild their render proxies every frame.
- **Shaders and pipelines.** No runtime PSO creation is logged (`-LogCmds="LogPSOHitching Verbose"`).

**No clipping.** Unreal sweeps one upright capsule per character. The cat's capsule is 20 cm wide and 26 cm tall,
but the cat is about 36 cm from nose to haunches, with its ears 8 cm above the capsule. The nose went 12 cm into
walls and glass, and the ears 4–7 cm into ceilings. Five fixes, all behind `cat.CollisionFixes` (default 1; 0
restores the old behaviour for comparisons):

- **Body clearance** (`UCatBodyClearanceComponent`). After each move, a head sphere and a rump sphere are swept out
  from the capsule axis; in the air, a third sphere is swept up to the ear tips. The cat is moved back, swept, by
  whatever they could not reach. The sizes come from the skeletal mesh. Contacts the capsule would step onto, and
  walls the cat may still land against, are left alone. A cat is never pushed off a ledge: on a sill it turns
  along the glass instead. The spheres are also query-only `CatBody` shapes (channel `CatBodyProbe`) that other
  cats' sweeps hit, so cats no longer sink into each other.
- **Solid door and prop glass.** The patio slider, the garage side door and the garage door used to let cats walk
  through closed panes.
- **Swept mantles.** The pull-up onto a ledge used to move the cat without checking anything between its start
  and its end.
- **Checked stand-up.** The engine checks the stand-up height with the narrow crouch radius. The capsule now
  widens back to the standing radius only where there is room, stepping clear by a swept move first.
- **Doors stop at cats.** A closing door used to shove the cat up to 48 cm. It now stops at the last pose clear
  of the cat.

Measured with `-CatCollisionProbe` (with `-NoCatDemo`; `-CatProbeQuit` exits, `-CatProbeKinds=` filters). It
runs 100 cases twice, with the fixes off and on, from spots it finds itself:
- glass on foot and by jumping, walls head-on and while turning, and jumps into ceilings;
- standing up against panes, closing all 16 doors on the cat, and four cat-to-cat bumps.

`door_pass` (fixes on only) opens each door fully and walks the cat through it from the side the leaf swings away
from; it counts the doors the cat got at least 40 cm past. `-CatProbeDoorStride=N` keeps every Nth door by id, since
the door rigs add about 500 doors; `-CatProbeNames=a,b` keeps only the named doors. For the deepest body point the
report also gives what it was inside (`pen_in`: actor / component, height above the feet, position).

Every third door (176 of 528, about 45 min with both door cases):
- `door_close`: 172 doors stop at the cat, deepest body point 9.8 cm (the hero garage side door), 0 at rest.
  Four never start closed: three hero doors that open at the start, and `NRight_FrontDoor`, where a shrub leaves
  no floor 70 cm out.
- `door_pass`: 170 of 172 let the cat through: all 28 garage doors, 116 of 117 hinged doors, 26 of 27 sliders. The
  two that do not are hero doors: the garage side door (the cat holds at an edge 18 cm up outside it) and the
  master closet's B1 slider (the test puts the cat inside the other closet panel).

**Steps need headroom.** The body used to treat anything under step height (25 cm) in front of the nose as a step
the capsule climbs. The neighbourhood's accent armchair (165 of them) has a front rail about 19 cm up under its
seat: the capsule stopped at the seat and the nose stayed 12.8 cm inside the rail. A low edge is now a step only
if a standing cat has headroom on top of it. Stair treads still are; the armchair is a wall. `cat.StepHeadroom 0` restores the old test for comparisons; the wall, glass,
ceiling, stand-up and cat cases measure the same either way.

It logs how far the nose, head, ears, chest and haunches end up past the first surface, and whether the capsule
crossed the plane. The report goes to `Saved/CollisionProbe/report.json`. Off → on:

| Case | Off | On |
|---|---|---|
| Walls head-on (deepest body point) | 12.5 cm | 0.1 cm |
| Walls while turning | 12.2 cm | 0.7 cm (0 at rest) |
| Glass on foot | walked through the patio slider | 1.2 cm mean, 0 at rest |
| Ceilings (ears) | up to 7.1 cm | up to 2.1 cm |
| Doors closing on the cat | shoved up to 45 cm | all 16 stop at the cat |
| Cat-to-cat overlap | 14 cm | 0.4 cm |

Jumps at windows still touch the glass for a frame or two on impact (about 10 cm). At rest the overlap is 4 cm on
average: a cat on a sill that keeps pushing into the window. The gameplay gates (perches, jump links, crawling
under beds, doors, props, fights) pass the same either way.

**Stairs, body tilt and the camera.** Four fixes, all behind `cat.MotionFixes` (default 1; 0 restores the old
behaviour for comparisons):

- **Stair ramps** (`UCatStairRampSubsystem`). The neighbourhood's 50 staircases have 20–22 cm risers on 17–24 cm
  treads (43–52°). The narrowest treads are smaller than the cat's 20 cm capsule, and the tallest risers are within
  1 cm of its 23 cm step limit, so the engine's step-up failed on them. The exporter's `stairs` step finds every
  flight from the geometry, with no names: up-facing rectangular patches 12–50 cm deep that climb evenly (rise
  8–26 cm, run 10–55 cm) in one direction, at least three treads. It writes `stairs_manifest.json` with 52 flights:
  the 50 staircases and the hero house's two. At play start the game lays an invisible box through each flight's
  nosings. Only the cats' movement capsule collides with it (object channel Pawn), and it is walkable up to its
  slope + 8°. The paws (Visibility traces) still stand on the real steps, and the camera ignores the ramps.
  `--steps stairs` runs only this step, in about a minute.
- **Body tilt from fixed ground samples.** The tilt used to come from traces at the animated paws, which the tilt
  itself moves. On a step edge the paws flipped between two heights every frame, and so did the body. It now samples
  the ground under the reference-pose paws, carried by the actor. Each end of the body averages five small sphere
  sweeps over about 24 cm, so a staircase reads as its slope. A critically damped spring with a rate cap moves the
  tilt. The paws' own reach fades out between 60 and 170 cm/s instead of switching off at 90.
- **Camera height** (`UCatSpringArmComponent`). A sudden height change the capsule's own motion cannot explain (a
  kerb or a single step) is absorbed into an offset that glides back to zero. Slopes, ramps and jumps pass straight
  through, so the camera never trails on a long climb.
- **Camera collision.** The player always wins: while the camera is being turned (and for 0.6 s after), the boom
  points exactly where the player aims it and is exactly as long as the room behind the cat allows, like the plain
  engine boom. It snaps in when blocked and eases back out in about 0.1 s.
  - The boom starts 30 cm over the capsule centre (less under a low ceiling), so a fully collapsed boom leaves the
    camera over the cat's head, not inside it. The camera end is lowered by as much, straight down, so an unblocked
    camera sits exactly where the plain boom puts it at any pitch.
  - Only while the camera drives itself (no camera input for 0.6 s, and the cat moving): when something blocks the
    boom, the view tilts up by up to 48° to pass over it (the steps behind a cat going downstairs, a low wall). What
    will block the boom 0.3 s ahead along the floor already shortens it, at a limited rate, and the boom eases back
    out over about 0.25 s. The moment the player turns the camera, any tilt becomes part of the player's own view
    (no jump) and stops.
  - Closer than 25 cm to the body (capsule, head and haunches, ears), the camera rises over the cat. It tilts down
    onto it only while the camera drives itself. If it still ends up inside, the cat is hidden from the camera for
    those frames (its shadow stays). The coat and eye materials are opaque, so a dithered fade would cost every
    frame.

Measured with `-CatMotionProbe` (with `-NoCatDemo`; `-CatMotionQuit` exits, `-CatMotionKinds=` filters,
`-CatMotionFlights=N` takes every Nth flight, default 3, plus the hero flights; `-CatMotionFixesOnly` skips the
off pass). It walks the cat up and down 19 flights, stands it on each facing up and across, and orbits the camera
at the foot of 11 flights, on them, and at the start spot. On three open spots in the street it also orbits fast,
like a mouse (two turns in 6 s, pitch -60 to +40, so it looks up from low too). On every orbit frame where the plain
engine boom would be unblocked, it compares the boom's length with the plain boom's ("pump") and the camera's pitch
with the player's ("steal"). The report goes to `Saved/MotionProbe/report.json`.
Off → on:

| Case | Off | On |
|---|---|---|
| Stairs up: reached the top | 11 of 19 (41.5 s stuck) | 19 of 19 (0 s stuck) |
| Standing on stairs: tilt reversals in 3 s | 948 (jitter up to 3.7° a frame) | 0 (0.02°) |
| Stairs down: camera vertical jerk, mean / max | 16.6 / 83 cm a frame | 0.65 / 6.7 cm |
| Stairs down: largest one-frame camera move | 175 cm | 17 cm |
| Stairs down: frames with the camera inside the cat | 765 | 0 |
| Camera orbit: frames inside the cat | 1062 | 0 (0 hidden) |
| Fast orbit on open ground: frames inside the cat | 183 | 0 |
| Orbit, unblocked frames: boom length off the plain boom, mean | 0.9 cm | 2.7 cm (the 0.1 s ease-out) |
| Orbit: camera pitch off the player's | ≤ 5.4° | ≤ 4.1° (one frame of a fast mouse) |

The largest one-frame camera move in the orbits is 73 cm (76 off): the boom snapping in as it swings into a wall,
which it must (never through the wall). The camera's closest approach to the body is 18 cm in the orbits and 49 cm
going downstairs. The gameplay gates
(perches, jump links, crawling under beds, doors, props, fight, easter egg) all pass with the fixes on.

**GPU stability.** `r.Lumen.AsyncCompute=0` (`DefaultEngine.ini`, `[SystemSettings]`): Lumen on the async compute
queue crashed the GPU on an RTX 5080. It costs about 1–1.5% of frame time. `r.RDG.AsyncCompute` keeps its engine
default (on).

## Phase 6 verification

```bat
build_project.bat /noexport /noworld /verify
```

This launches the map with `-game -dx12 -CatVerify -CatVerifyQuit`. The runner checks these gates:

| Gate | What is checked |
|---|---|
| Rendering | Static lighting off, D3D12, ray tracing, anti-aliasing, NNE denoiser, Lumen HWRT. Frame pacing in both modes: p99 ≤ 2× median. |
| Selection | Line-up, focus dance, confirm. Results in one player cat and two AI cats. |
| Perches | ≥ 15 perches reached with real jumps. AI nav jump links exist. The cat can crawl under beds and tables. |
| Doors | DF1, JackJill, CoatLouver, SideGate and the patio slider open away from the cat. |
| Props | Swatted props never tunnel through static geometry. |
| Fight | Goes standoff → brawl → flee. |
| Easter egg | The family TV egg makes all 3 cats dance. |
| Captures | Path-traced and Lumen captures of the 5 reference cameras, compared with the Cycles stills on a log-luminance grid: \|ΔEV\| ≤ 1 and correlation ≥ 0.6. |

The output is in `UnrealCatSim/Saved/VerificationRenders/`:
- `verification_report.json`
- `UE_PT_<cam>.png`
- `UE_Lumen_<cam>.png`

Runner options:

| Option | Effect |
|---|---|
| `-CatCaptureSPP=<n>` | Path-tracer samples per capture. The default is 128. |
| `-CatVerifySteps=gate4_doors,capture_PT` | Runs only the steps whose names start with these prefixes. The selection steps, the snapshot/diagnostic steps and the final restore always run. |
| `-CatQuality=Low\|Medium\|High\|Auto` | Graphics level for the run. Verification runs default to High. Also works for normal play. |
| `-CatQualityCalibrate` | Measure the GPU at launch even if it qualifies for High (to test the calibration). |

How the captures work:
- **Frame read.** Captures go through `FScreenshotRequest` and `UGameViewportClient::OnScreenshotCaptured`.
  Pixels are read inside the viewport draw, before Present. Calling `ReadPixels` from Tick returns black on
  DX12 flip-model swap chains.
- **Paused game.** The game is paused during captures, in three steps:
  1. The runner switches to the reference camera while the game is still running.
  2. It renders a few frames, then pauses.
  3. While paused, it updates the camera manager every tick, because the engine doesn't do that while paused.

  The order matters. While the world is paused, UE keeps each view's previous-frame matrices read-only
  (`bStatePrevViewInfoIsReadOnly`). A camera switch made after pausing therefore looks like a large camera move
  on every frame, and the path tracer restarts accumulation each time, so it never gets past 1 spp.
- **Path-tracer readiness.** A small scene view extension reads the view state's accumulated sample index. A
  path-traced capture is taken only once that index reaches `-CatCaptureSPP`.
- **Frame pacing with a moving camera.** The pacing step (Lumen) pans Cam_09 by ±30° (up to 60°/s), the way the
  follow camera moves in play, then restores its authored rotation.
- **Shader warm-up.** Uncooked `-game` runs compile shaders on demand. Captures and frame-pacing windows
  start only once the shader queue is empty.

## Graphics audit

```bat
build_project.bat /noexport /noworld /gfxaudit
```

The audit compares the game against Blender Cycles shot for shot. Everything is written to `UnrealCatSim/GraphicsAudit/`:

| Folder | Contents |
|---|---|
| `Reference/` | Cycles renders of all 25 blend cameras plus 6 three-cat showcases (`<shot>.png` and scene-linear `<shot>.exr`). Made by `tools/graphics_audit/render_cycles_reference.py`, using the scene's own settings: AgX with the Medium High Contrast look, per-camera exposure, 128 spp, OIDN. |
| `scenes.json` | The shot list. Each showcase records its camera, plus each cat's position, yaw and idle pose, solved by raycasts in the blend. |
| `ViewTransform/` | The scene's view transform, baked to a 64³ LUT (`tools/graphics_audit/view_lut.py`). |
| `Game/` | The same shots captured in the game (`-CatGfxAudit`): `Mode1_PathTracer/`, `Mode2_Lumen/`, `Selection/` (the cat-selection screen with each cat focused), `captures.json`. |
| `Report/` | `report.html` / `report.md` / `metrics.json` from `tools/graphics_audit/compare_audit.py`. Per shot and mode: EV offset, CIEDE2000 mean / 95th percentile / % of pixels above 10, colour cast, SSIM, worst tile. `Sheets/<shot>.png` has columns Reference, Mode 2, Mode 1; row 1 shows the images, row 2 the luminance difference (±2 EV), row 3 the ΔE map. |
| `Diagnostics/` | `blend_materials.json`, a read-only audit of how every blend material maps its textures. `LumenViz/` holds `r.Lumen.Visualize` captures (`-CatGfxLumenViz=3,5,8,13`); `Variants/<name>/` holds `-CatGfxVariants` captures. |
| `CyclesIDs/` | Cycles 1-spp Cryptomatte object + material ID maps per shot (`tools/graphics_audit/diag_cycles_ids.py`), used to compare renderers per object. |
| `Baseline/` | The first audit run (before the fixes below), kept for before/after comparison. |

Game-side audit options:

| Option | Effect |
|---|---|
| `-CatGfxShots=Cam_01,Cats_` | Only shots whose names start with these prefixes. |
| `-CatGfxModes=1`, `2` or `12` | Path tracer, Lumen, or both. |
| `-CatCaptureSPP=<n>` | Path-tracer samples per capture. The default is 128. |
| `-CatGfxLumenViz=3,5,8,13` | After each Lumen shot, also capture these `r.Lumen.Visualize` modes. |
| `-CatGfxVariants="base=\|a=cmd1;cmd2"` | A/B test in one launch: one Lumen pass per variant (a `pt_` name uses the path tracer), its console commands run first (cumulative). Extra commands: `cat.pp.LumenDiffuseColorBoost <v>` (post-process value), `cat.light.sun <scale>` / `cat.light.sky <scale>` (relative to the authored intensity; exposure stays on the authored sun), `cat.gfx.settle <s>` (Lumen convergence time per shot, default 24 s), `cat.gfx.hide <a,b>` (hide static meshes whose name contains a token; `cat.gfx.hide` alone restores), `cat.mat.scalar <token> <param> <value>` (dynamic-instance override of a scalar parameter on every slot whose material name contains the token), `cat.gfx.orbit <deg/s> [s] [cat]` (after the settle the camera turns in place, or with `cat` circles the cat nearest its view axis from the game camera's 145 cm chase position, for [s] seconds (default 0.4), and the frame is captured mid-motion, unpaused: temporal ghosting in a fast pan). |

Per-object diagnostics (run with Blender's Python, `python.exe -I`):

| Script | Use |
|---|---|
| `diag_glow_rank.py <CyclesIDs> <GraphicsAudit> <out.json> [Lumen dir]` | Mean luminance per (object, material) in Cycles, Lumen and the path tracer; lists "glow" candidates (Lumen much brighter than Cycles while the path tracer is not). |
| `diag_wall_color.py <CyclesIDs> <GraphicsAudit> <Lumen dir>` | White-wall blue/red ratio and luminance per interior shot. |
| `diag_strip.py` (Blender `--python`) | Side-by-side image strips. |
| `diag_light_split.py <GraphicsAudit> <shots> [mat]` | Sun / sky decomposition: mean linear luminance of the room surfaces (Cycles IDs, glass and mirrors excluded) in Cycles, Lumen and the path tracer, for full, sun-only and sky-only lighting. Needs `render_cycles_reference.py --light sun\|sky --out Reference_sun\|Reference_sky` and the variants `sun` (`cat.light.sky 0`), `pt_sun`, `sky` (`cat.light.sky 1;cat.light.sun 0`), `pt_sky`. `mat` adds a per-material table. |

The gameplay verification (`/verify`) is separate and does not run during the audit.

### What keeps the game close to Cycles

- **View transform.** The game's tonemapper is replaced by `M_CatViewTransform`, a post-process material that
  applies the baked AgX LUT to scene-linear colour. Bloom is off, as in the blend.
- **Texture coordinates.** Most blend materials map textures through Geometry/Object coordinates, often with
  Box projection, and glTF cannot express that. The exporter evaluates each material's mapping and bakes it
  into UV0. Mapping nodes, axis swizzles (Separate/Combine XYZ) and constant vector math are supported.
  Statistics are logged as `uv-bake stats` and written to `Manifests/_uv_bake.json`.
  - Baked UVs are shifted by whole tiles to keep the values small, but only for Repeat images (even tiles for
    Mirror). Blender's Extend images export as glTF CLAMP_TO_EDGE, so a shift would make UE sample the
    edge texels instead. A u minimum of −1e-7 once moved the garage slab to u 1..2, which streaked the whole
    floor and blanked the office canvases.
- **Base-colour chains.** glTF can carry one image per input. When the blend tints or mixes the base
  texture, the exporter keeps the chain's average effect as `baseColorFactor`, computed as the chain
  estimate divided by the image's mean linear colour. The backyard block, for example, is the texture
  × (0.84, 0.73, 0.58).
- **Reimports.** Interchange's `replace_existing` refreshes meshes and textures but keeps existing materials.
  Old materials kept applying an earlier export's texture transform on top of the baked UVs, so the bricks
  came out about 1.6× too big. With `CATSIM_REIMPORT=1`, the world builder therefore deletes each import
  folder's `Materials/` and `StaticMeshes/` before importing.
- **glTF material fixes.** Blender's glTF exporter ignores Sheen Weight, which made the UE Cloth fuzz far too
  strong: white lawns and fabrics. It also writes empty clearcoat extensions, which make Interchange drop
  sheen. The exporter patches each GLB after export (`fix_glb_materials`). Procedural base colours (noise,
  colour ramps) are estimated as constants.
- **Translucency routing.** Lumen lights blended translucency from a coarse volume, so any transmissive
  material left as Interchange translucency glowed white in dark rooms. This affected bulb covers, the
  makeup mirror, the soap dispenser, figurines and seat textures. The fix has two parts:
  - The exporter records every transmissive or constant-alpha material in
    `Manifests/_translucent_materials.json`. The world builder then picks the glass master from those
    optics, not from the name. Coloured glass gets its own `TransmittanceColor`.
  - Texture alpha that is opaque everywhere exports as OPAQUE, and binary cut-outs export as MASK.
  - The Principled master's `dot(Tex, Mask)` inputs take the texture's and the mask's A outputs separately. A
    texture sample's or vector parameter's default output is RGB only, so a cut-out read from the alpha channel
    used to come out as opacity 0. 25 materials vanished this way: the kid bedroom figurines' faces, bodies and
    clothes (only their hair showed), the griddle and water heater logos, and a pickup's perforated leather.
  - The same manifest lists every plainly opaque Principled material under `opaque`. Name rules never turn
    those into glass. For example, `Bulb_Pract_Frosted` is a white diffuse shade in Cycles.
- **Fabric sheen.** A Cycles furnace test of Principled sheen (weight 1, roughness 0.5) gives a directional
  albedo of 0.02 face-on, 0.15 at N·V 0.5 and 0.42 at N·V 0.2. UE's Cloth model gives about 0.2 face-on,
  ten times as much, which washed out red, brown and charcoal fabrics. Materials with sheen therefore use
  `M_FabricSheen` instead:
  - it blends `A(N·V) = 0.015 + K(1 − N·V)^P` over the base colour, conserving energy the way Cycles does;
  - K and P are fitted per sheen roughness.
- **Normal-map strength.** Blender's Normal Map strength is exported as glTF `normalTexture.scale`:
  - most of the blend sits at 0.1–0.6 (walls 0.10–0.14, fabrics 0.3–0.7);
  - Interchange's own materials apply it;
  - the project masters (`M_FabricSheen`, the cats and other textured masters) apply it through a
    `NormalScale` parameter, using glTF's xy × scale.

  Before this, those masters applied every normal map at full strength, which exaggerated the quilt grid
  on the comforters.
- **Lumen surface cache.** Lumen keeps at most 32 cards per mesh, and 12 by default. Hero geometry used to be
  merged into 4 m chunks of up to about 480 objects, which left holes in the surface cache (visible with
  `r.Lumen.Visualize 13`). Interiors lost their multi-bounce light and leaked colour. The exporter now
  writes 2 m chunks, gives every object larger than 3 m its own mesh, and the world builder sets
  `MaxLumenMeshCards=32`.
  - **No merges across walls.** A 2 m cell alone merged whatever shared floor plan: `HS_downstairs_53_55`
    joined the foyer's litter robot and rattan cat tower with the kitchen range behind the 12 cm stair wall.
    Cards are per mesh, so the foyer wall's surface-cache bounce rays sampled the sky-lit kitchen side, which
    put a cyan halo next to the robot (hiding that mesh took the halo from +1.61 to +0.01 EV against Cycles
    sky-only). Each cell is now split into groups of objects whose bounding boxes touch within 2 cm
    (`touch_groups`): an asset's parts touch, rooms are separated by wall thickness. About 810 hero meshes.
  - **The cats keep their cards.** A moving cat's surface-cache lighting lags: after a walk through the sunshine
    Cheezit can light the floor and walls indoors with an orange glow for a while. The obvious fixes cost her
    reflections. `r.MeshCardRepresentation.SkeletalMesh=0` (no cards) leaves hit-lit reflections only the direct
    light, so in a mirror she is black. Taking the cats out of Lumen's GI (`bAffectDynamicIndirectLighting`, the
    diagnostic `cat.gfx.CatsInLumenGI 0`) also drops them from ray-traced reflections, and this project has
    reflection screen traces off. `cat.gfx.RecaptureCats` rebuilds only the cats' cards.
- **Coplanar faces (z-fighting).** The scene has about 120 m² where faces of two objects lie in one plane, face the
  same way and overlap. Examples are walls meeting at corners, door jambs in their wall openings, trim on walls,
  toe-kicks and slabs. The depth test then picks the winner pixel by pixel, so in motion the front surface blinks.
  No depth tolerance helps, because the depths are equal. The scene's near-coplanar pairs are either exactly
  coplanar or at least 0.5 mm apart, and the reversed float depth buffer separates about 1 µm at 20 m.
  The exporter's `coplanar_pushes` runs over the house and yard before any mesh is built:
  - the faces of each overlapping pair are rasterised on a 5 mm grid in their shared plane. Only faces whose
    normals agree within about 0.01° count; a sculpted, slightly wavy mesh crossing a plane (the family-room rug
    through the floor) is not coplanar, and pushing it would only meet its next triangle;
  - one face of each pair is moved 0.3 mm out along its normal, so it is in front everywhere. Not 0.5 mm: the
    model offsets some details by 0.5 or 1 mm, and a push onto one would make a new overlap;
  - which face goes in front follows one fixed order. A main face of its object comes first: one whose
    direction holds at least half of the object's surface (a wall's front, a floor's top, a trim board's face).
    Then the smaller object (bounding-box diagonal): the trim, the jamb, the detail on its base surface;
  - the main-face rule is for wall corners. A wall's end cap or a corner post's side often lies in the next
    wall's outside face, painted with the room colour or trim white. Smaller-first put those in front: a blue
    strip on the front corner by the office, greige and white strips on the back corners, a dark beam top in
    the upstairs bridge floor;
  - the scan repeats on the moved geometry, up to 10 rounds, until no overlap is left. A face that is in front
    against two objects can meet a partner that was moved for another pair.
  `Manifests/_coplanar.json` lists every pair with its area, the pairs of different materials with the face put in
  front (`mixed_materials`), and the pairs where the larger object's main face went in front (`facing_flips`).
  `--steps coplanar` runs only the scan (about 15 min). The neighbourhood's instanced meshes are not covered.
- **Vehicles.** Each vehicle class is decimated to at most 200k triangles. The sources have 0.5–2.1 M. The
  old 25k budget crumpled the body panels, and their normals then mirrored the ground. Smooth normals are
  rebuilt with sharp edges above 35°.
  - Window tint follows the blend. Cycles tints transmission by the glass base colour; the templates range
    from clear (0.8–1.0) through 0.35–0.57 to privacy glass (0.10).
  - Each vehicle glass material gets its own `MI_Veh_*` instance with that tint as `TransmittanceColor`.
  - Previously, all of them used one dark 0.32 tint.
- **Glass and water.** Window and vehicle glass is ThinTranslucent with no raster refraction: thin panes don't
  shift the view behind them. Its Specular is 0.5 (F0 0.04, IOR 1.5) per face. The blend's panes and shelves
  are closed slabs, 758 of the 776 window objects, so both interfaces are drawn.
  - Mode 2 traces translucency with Lumen ray-traced translucency (`r.RayTracedTranslucency.Allowed 1`,
    hit-lighting shadow rays through translucency). Raster translucency gives Lumen reflections only to the
    front-most layer. The other layers (back faces of closed slabs, globes, bottles) read the translucency
    radiance cache, or "unshadowed skylight" where it has no probe, and that made glass glow indoors.
  - Without Substrate, ray-traced translucency ignores IOR and `TransmittanceColor` and treats each hit as
    an opacity blend. The glass masters therefore branch with a `PathTracingQualitySwitch`:
    - the path tracer keeps the ThinTranslucent parameters;
    - the Lumen branch uses Opacity = Fresnel + (1 − Fresnel) · absorption, Metallic 1 and BaseColor =
      Fresnel / Opacity. Each face reflects Fresnel (F0 0.04) and transmits (1 − F) · T, with no diffuse
      term to glow. Transmission hue is reduced to its luminance.
  - Each pane is a closed slab, so a path crosses two faces per pane. The default event budgets (4 primary,
    2 secondary) are raised to 8 and 6 so views through two panes are not cut short.
  - **Glass never shares a mesh with opaque sections.** Ray-tracing instance masks are per mesh, not per
    section, and with ray-traced translucency on, Lumen's opaque GI and reflection rays stop skipping
    translucent sections (`SkipTranslucent = 0` in the engine's `LumenHardwareRayTracingMaterials.cpp`). Glass
    merged with frames or furniture was therefore an opaque sheet to Lumen: the window chunks also held a few
    opaque "glass"-named materials (litter-robot OLED, phone screens), so most windows blocked daylight, and
    the shower glass was a black slab in the master-bath mirror. Turning RTT off brightened the interiors by
    0.1–0.6 EV. The exporter now classifies every material the way the UE build will (`ue_translucent`:
    glass-master routing, or texture alpha left as BLEND). Hero objects go to the glass chunks or the opaque
    chunks by that class, and mixed objects are split face by face. Doors, props and neighbourhood chunks get a
    separate `<mesh>_gl` glass mesh (`AInteractableDoor::LeafGlass`, `ASwattableProp::GlassPart`; no opaque
    shadow). The door glass blocks like the leaf and is part of the navmesh; the prop glass is welded into the
    prop's body.
  - **Light-path glass.** The blend's windows, frosted panes, shower glass and shelves (14 materials, listed
    by the exporter's `lightpath` step under `light_path_transparent`) switch to a Transparent BSDF
    (≈0.98) for shadow and diffuse rays: sunlight and bounce light cross each face with no Fresnel loss. The
    physical pane passes about 0.75 through a closed slab, which cost every sunlit room about 0.5 EV in the
    path tracer. The glass masters' `LightPath*` parameters give those ray types Opacity 0, Specular 0,
    Roughness 0 and the Blender transparent colour (path tracer only, through `PathTracingRayTypeSwitch`;
    Lumen's GI already ignores translucent-only meshes).
  - Lumen reflection screen traces are off (`r.Lumen.Reflections.ScreenTraces 0`). A mirror's reflected rays
    leave the screen almost at once, and the screen trace returned on-screen geometry along the way: Cam_20's
    side mirror showed the vanity instead of the towel rack. Hit-lighting reflections trace them in the scene.
  - Frosted window glass (`Glass_Frosted`) is a bright white sheet from indoors in Cycles: its Translucent
    BSDF scatters the outdoor light. Neither UE renderer transmits diffusely here, so `MI_Glass_FrostedWindow`
    adds a `DaylightGlow` emissive (`FROST_DAYLIGHT_GLOW` × the Blender-to-lux factor, from the Cycles
    reference radiance). It is emitted only when the view runs outward from the house centre, so the panes
    do not glow seen from the street. In the path tracer a `PathTracingRayTypeSwitch` shows camera and glossy
    rays an opaque glowing sheet, while diffuse-bounce and shadow rays see the plain 8% pane, so real daylight
    lights the room and the glow is not added twice. Other materials routed to the frosted master keep
    DaylightGlow 0. Measured with `cat.mat.scalar FrostedWindow DaylightGlow 0`, the glow's glossy reflections are what
    make the path-traced bathrooms bright (Cam_19 room surfaces +0.62 → −0.08 EV without it), because the
    glow is one constant calibrated on Cam_20, whatever the pane's orientation. The Cam_18 window, for one,
    is in the neighbour house's full shadow in both renderers.
    The path tracer therefore swaps it out: the world builder makes a twin `<instance>_PT` on
    `M_FrostedPane_PT` (Masked TwoSidedFoliage), and `UCatGraphicsSubsystem` puts every slot that has a `_PT`
    twin on it while the path tracer runs and back under Lumen. The path tracer's foliage BSDF is a Lambertian
    transmitter (diffuse = BaseColor, transmission = SubsurfaceColor), the same model as the blend's
    Translucent BSDF, so the pane is lit by the actual sun, sky and neighbouring walls. Its colours come from the
    blend's node values: 0.42 Translucent + 0.58 rough glass, folded to transmission ≈ (0.84, 0.83, 0.79).
    Camera and glossy rays see the pane; diffuse and shadow rays pass, as with the blend's Transparent 0.99.
    Lumen keeps the DaylightGlow instance.
  - **Shower curtain.** In the blend, `Curtain_Bath1_Trees` is a 0.74 Transparent BSDF for shadow and
    diffuse rays: sunlight crosses it and it reflects no bounce light. UE's `M_TwoSidedFoliage` (Masked) cuts
    those path-tracer rays out with probability `LightPathTransparent` on a 1.5 mm world-space hash, which
    averages to the same filter. Camera, mirror, raster and Lumen views stay opaque.

  The pool uses SingleLayerWater with absorption converted from the Cycles
  volume (UE's coefficients are per centimetre). Its ripple normal is in world space, and its surface does
  not cast shadows, matching the blend. Its Opacity pin is wired to 0. In SingleLayerWater, Opacity means
  "surface coverage over the water" (foam). The raster path scales the whole underwater term by
  1 − Opacity, and an unconnected pin defaults to 1. Left unwired, Mode 2 showed only a black reflective
  surface. The path tracer ignores this pin.
- **Material chains are baked by Cycles.** Where a Principled input is an image followed by colour
  operations (Mix, Hue/Saturation, Color Ramp, Curves, Invert, Math…), the exporter's `bake_chain` bakes the
  chain into a new texture in the image's own UV space, with a Cycles emission bake (`RawImports/Baked`, listed
  in `Manifests/_baked_chains.json`). UE then gets the per-texel value Cycles computes. The older estimate,
  texture × one average tint capped at 1, made a Hue/Saturation chain 16% too bright, for example. Chains with
  procedural textures or geometry/view inputs are not functions of the texture coordinate and still use the
  estimate.
  The bake runs on a helper plane in a separate scene. It is deselected after each bake, and `export_glb` fails
  if any `__catsim*` helper reaches a GLB: glTF's `use_selection` also sees objects selected in other scenes,
  and in v11 the plane rode into every later GLB and replaced the lawn's grass tuft.
- **Lumen World Cache.** UE 5.9's World Cache replaces the surface cache with a path-traced per-cell cache.
  Tested with `r.Lumen.WorldCache.Supported=1`: the cache fills, but its stored lighting is near zero indoors
  (1–2 EV darker, Cam_18 black), with or without MegaLights and with a 20 s settle. It stays unsupported.
- **Sun colour.** `LightColor` is an `FColor` that the renderer decodes as sRGB, so the linear Blender colour
  (1, 0.855, 0.675) is set with `set_light_color(..., True)`. With `False` the sun arrived as (1, 0.70, 0.41):
  about 0.23 EV dim and too orange, in both renderers.
- **Path-tracer energy.** The path tracer runs up to 16 bounces, the same as the blend's `max_bounces`. Cycles clamps
  indirect samples at 30 in absolute scene-linear units. UE's `r.PathTracing.MaxPathIntensity` is instead
  relative to the current exposure, so the equivalent is 36·2^ev: about 33 outdoors and up to about 1400
  in the dark bathrooms.
  - The audit sets that value per shot.
  - Gameplay uses 512.
  - The old fixed value of 15 cut the bounced sunlight in interiors by 1–3 EV.
- **Lumen energy.** Lumen's firefly clamps are also relative to exposure:
  - `r.Lumen.ScreenProbeGather.MaxRayIntensity` (default 10);
  - `...ShortRangeGI.MaxRayIntensity` (default 5);
  - `r.LumenScene.Radiosity.MaxRayIntensity` (default 40);
  - `r.Lumen.WorldCache.MaxRayIntensity` (default 40).

  Mode 2 sets all four to 200, in `CatGraphicsSubsystem::ApplyMode` and in `DefaultEngine.ini`. With the
  defaults, interiors were up to 4.4 EV darker than Cycles; the downstairs bath was the worst. With 200 the
  five test interiors are 0.5–1.3 EV darker, with no visible fireflies. 1000 gave the same result.
- **Surface-cache radiosity quality.** Lumen's GI rays and every reflection-ray hit read their bounce light from
  the surface cache. Its default probes (every 4 texels, 4×4 rays, 4 frames accumulated) undersample small bright
  windows, which shows up in mirrors as ring-shaped sparkles. Mode 2 uses probes every 2 texels, 8×8 rays and 16
  accumulated frames (`ProbeSpacing`, `HemisphereProbeResolution`, `Temporal.MaxFramesAccumulated`), at about
  +3.4 ms per frame. Converged on Cam_19 / Cam_22: dE 6.87 → 5.49 / 9.24 → 9.01; Cam_19's mirror 9.62 → 7.51.
  Higher card resolution (`CardTexelDensityScale`, an 8K atlas) didn't help. An 8K atlas combined with these probe
  settings breaks Lumen, because the radiosity trace atlas would exceed the 16384 texture limit. Convergence after
  a teleport takes about 25 s, so audit captures settle 24 s. Even converged, Lumen mirrors show the reflected room
  about 0.35 EV brighter than the room itself (the path tracer is within 0.2): the surface cache has less contact
  shadowing than the main view's per-pixel gather.
- **Selection stage.** The game starts in the family room by the sliding door, with the white couch beside
  the cats and the TV wall behind them. The stage actor's position, (250, −1205) in `ue_build_world.py`, is
  the authored shot. It was chosen with a Blender frustum raycast so the camera, 2.15 m east of the cats,
  is clear of the kitchen barstool legs. An earlier position 40 cm further east put a leg 24 cm from the
  lens.
  - `ACatSelectionStage::ResolveLineup` can search around the actor for a better floor patch, but its
    `SearchRadius` is 0. With a wider radius it drifted out under the pergola, which passed the indoor test.
  - The search still checks:
    - with `bRequireIndoors`, the lineup and the camera must both be under a ceiling;
    - `YawPenalty` keeps the authored facing;
    - the depth reward is capped, so open sky through the slider cannot win;
    - it needs 1.2 m of clear space above it;
    - nothing may stand between the lens and the cats, tested with 17×13 complex-collision rays.
  - The result is logged as `Selection lineup:`. When it falls back to the actor's position, the log line
    includes per-test rejection counts.
- **Lawn grass.** The blend's lawns are millions of real blade meshes (3–5.5 cm, about 2,000–5,500 blades per m²).
  The game rebuilds them as tiles, so every lawn in the neighbourhood looks like the hero lawn:
  - The exporter finds blade meshes from their geometry, not their names: thousands of tiny loose parts, each a few
    centimetres tall. Blades with the same materials form a family (F0 natural lawn, F1 the backyard's synthetic
    turf). It cuts 25 cm patches (4 variants) and 12.5 cm edge patches from the hero lawns at their median density,
    gives every blade one of the family's colours by its share of the source faces, and finds the surfaces the
    blades grow on by casting rays down from their roots. Output: `Instances/grass_patches.glb` and
    `lawns_manifest.json`.
  - Every patch has two far versions, used as LOD 1 and 2: 40 % of the blades at 2× width from 12 m, and 15 % at
    3.5× from 25 m. The material cross-fades between LODs (dithered), so they don't pop. The far versions are named
    `_Far1`/`_Far2`, because Interchange reads `_LOD1` as its own LOD naming scheme.
    `UCatEditorLibrary::SetMeshLods` attaches them, because `StaticMeshEditorSubsystem` is not loaded in the
    commandlet.
  - `ALawnGrassManager` tiles every surface that uses a family's surface material on a world-aligned grid, at build
    time. It places a full patch where traces at the centre and 4 corners all hit lawn, and quarter patches
    otherwise. Tiling covers the nav bounds plus 100 m and is saved with the map: 400,062 patches in 16
    hierarchical instanced components, culled by distance (60 m) and by the view.
  - No lawn indoors. In 13 neighbourhood houses the blend's yard lawn slabs run on under the house, 0.4–7.4 cm
    above its floor or foundation slab: Opposite_Left2F, WestClosure N/Mid/S, RearBG West1/East2, CrossSouth
    East1/East2, House West2X/East2X/East3X/East4X, and the garage and front parlour of N7941. So the floor there was
    lawn (Cycles never shows those rooms), and the game grew grass on it. The exporter finds this from the geometry,
    with no names (`lawn_interior_cuts`). A lawn face is cut where it lies 0.1–8 cm over another object's
    up-facing, non-lawn face, and that face is a room's floor: of its centre and a 3×3 spread over it, at least 60 %
    are under a downward-facing ceiling 2–8 m up that goes on 1.2 m out on all 4 sides, with 6 of 8 level rays 1 m
    up meeting something within 12 m. The export copy of the lawn is split along those floors' outline and loses its
    faces over them: 4,016 m² in 12 lawns, all listed in `Manifests/_lawn_cuts.json` with the floor and the ceiling
    behind each cut. `--steps lawncuts` writes only that list, in about 11 minutes. Left alone, because they're
    outdoors or z-fighting pairs, not rooms: lawns coplanar with a pad, garage aprons and stoops under the eaves,
    side yards under the eaves, slabs that run on under yards, and garden walls. The gate `grass_not_indoors` checks
    every placed patch against the game's collision. It finds room-like spots: a ceiling 2–8 m up that also covers
    1.2 m out on all 4 sides, and all 8 level traces hitting within 8 m. It fails any of these where the lawn lies
    over a floor, meaning a slab top within 15 cm under the lawn's top. The test traces through the stack, and a
    slab's own underside has to be the next hit below its top, so a sunk trunk's underside isn't taken for a floor.
    Now: 0 indoors. 21,688 patches are under a roof or a tree, 324 of those over a slab (side yards over foundation
    stems). 51 patches are walled in over plain ground; checked one by one, all are under street trees, the pepper
    tree, an eave, or in the gap between a house wall and a garden wall.
  - Cost, on the dev laptop at 1600×1200 (GPU ms, grass vs. none): Cam_01 +1.0, Cam_02 +2.7, Cam_04 +1.8. Without
    LODs it was +1.2 / +4.9 / +4.1. Grass in ray tracing and grass shadows cost no measurable time, and they give
    the blades the self-shadowing Cycles shows, so both stay on.
  - Console: `cat.grass.Height <scale>` (1 = the blend's height), `cat.grass.Cull <cm>`, `cat.grass.RT 0|1`,
    `cat.grass.Shadows 0|1`.
- **On-screen engine messages.** Engine diagnostics stay in the log and are not drawn over the game. This
  covers the ray-tracing PSO fallback notice, the RT geometry budget and shader compilation.
  `DefaultEngine.ini` sets `bEnableOnScreenDebugMessages=False` and `bSuppressMapWarnings=True` for this.
- **Ray-tracing geometry budget.** The red "RAY TRACING GEOMETRY - ALWAYS RESIDENT MEMORY EXCEEDS 20% OF THE
  BUDGET" message compares the BLAS memory of each mesh's coarsest LOD with
  `r.RayTracing.ResidentGeometryMemoryPoolSizeInMB`. The default is 400 MB. Every mesh here except the grass patches has a single LOD, so
  nearly all of it is always resident: about 190–240 MB. The pool is a streaming budget, not an allocation, and
  `DefaultEngine.ini` raises it to 1536 MB.

## Implementation notes and deviations

- **Lumen lighting mode.** The spec asks for `r.Lumen.HardwareRayTracing.LightingMode=2`. UE 5.9 renumbered
  this cvar, and `1` now means hit lighting for both GI and reflections, which is what the spec intends.
  `DefaultEngine.ini` therefore uses `1`.
- **Sky orientation.** The Blender bake puts the equirect centre on +X, but UE's long-lat import puts it on
  −Y. To compensate:
  - the SkyLight uses `SourceCubemapAngle = −90`
  - the `M_SkyDome` lookup rotates the view vector to match

  The sun azimuth in the HDR then lines up with the directional light.
- **Two skies, as in Blender.** The Blender world shows a backdrop (gradient + clouds) to camera rays and uses a
  separate physical sky for lighting. The UE level does the same:
  - The SkyLight uses the lighting sky.
  - The `SkyDome` uses the visible backdrop. It is drawn in game with `bAffectDynamicIndirectLighting=false` and
    `CastShadow=false`.

  With those settings the path tracer gives the dome only the camera ray mask, so it adds no GI, reflections or
  shadows on top of the SkyLight. HWRT Lumen leaves the dome's sky material out of its ray-traced scene. Showing
  the SkyLight directly (`r.PathTracing.VisibleLights=2`) would display the pale lighting sky instead.
- **Exposure calibration.** The sun is 80,000 lux (the spec range is 65k–95k). The SkyLight and the sky dome
  use the same scale, k = 80000/29. Each reference camera's fixed EV100 is `log2(k/1.2) − ev_exposure`, taken
  from the Blender camera's exposure. Audit captures lock exposure to that value. Gameplay uses histogram
  auto-exposure from EV100 3.4 to 11.8: the darkest Blender camera's exposure − (0.5 + `AE_HEADROOM_EV` = 2) EV, so
  dark rooms can brighten beyond the authored exposures, up to the brightest camera's + 0.5 EV, so outdoor views and
  the sky stay as authored. It adapts at 5.6 EV/s up and 4.4 EV/s down (`AE_SPEED_SCALE` = 2).
- **Cat models and fur.** The cats are the GLBs in `Models/Cats`. The scripts in `tools/cats` edit them; they don't
  build cats from nothing. Each one reads a cat GLB and writes an edited one, in headless Blender 5.1 with its
  bundled Python and numpy, and needs nothing else. The house stays read-only.
  - `Models/` is not versioned, so a fresh clone needs the edited `Models/Cats` folder copied over: `cheezit.glb`,
    `cheezit.fur`, `oreo.glb`, `tokoyami.glb`. The scripts can't recreate the cats' meshes, textures or animations.
  - `aim_eyes.py <in.glb> <out.glb>` turns each eyeball so its painted pupil faces out of the lid opening. The
    pupils were 12–17° off, which gave the cats a "dead" look. Run on all three cats.
  - `ears.py <in.glb> <out.glb> --length 1.3` sets the ear length, in eye-to-eye distances, measured from the base
    to the tip. It shortens or lengthens the ears along their own axis and leaves the base in place. Oreo's ears are
    set to 1.3, as measured on `Models/Cats/cat_references/oreo2.jpg` (they were 1.5). It takes a target, so
    re-running it doesn't shrink the ears again.
  - `groom.py <glb> <out.fur>` grows Cheezit's strand fur, about 200k hairs. `ImportCatFur` imports it as a UE
    Groom. Only the path tracer wears it: in Lumen it cost about 33 ms a frame on a close-up and its sampled lighting
    was grainy in motion.
  - `shells.py <glb> <out.glb>` adds shell fur, the real-time fur of open-world games: 24 skinned copies of the
    coat, stepped out along the strand paths, with short fur on the muzzle and none on the nose leather.
  - `shells.py` and `groom.py` both take existing shells off their input first, so they run on
    `Models/Cats/cheezit.glb` as it is, and `in = out` is fine.
  - The shells use the `CatFurShell` master. It draws soft fur clumps at two scales on each layer, from a 3D grid
    over the hair's root position, so nothing changes from frame to frame. Its layer 0 is the coat itself.
  - The shells cast no shadow and stay out of the ray-tracing scene (`SetSkeletalSlotFlags`).
  - In Lumen, `M_CatFurDenoise` softens the clump edges before TSR. It finds the shells by a GBuffer tag (Cloth,
    cloth amount 153/255), so no custom-depth pass is needed.
  - Cost on the RTX PRO 2000 laptop at 1600×1200: about 2–2.5 ms a frame with Cheezit on screen, against 15–35 ms
    for the strands.
- **Fur-tuft FX.** `AFurTuftBurst` uses `/Game/FX/NS_FurTufts` (Niagara) when that asset exists. Otherwise it
  falls back to a self-simulated instanced-mesh burst that behaves the same, so fights always show fur
  without a hand-authored Niagara asset.
- **Audio.** All cat voices and effects (meows, hisses, purrs, swipes, door and prop impacts, Roborock) are
  procedural `ISoundGenerator` synths (`CatSynthComponent`, `CatFxSynthComponents`). No sample assets are
  needed. They are spatialised, occlusion-traced and routed to the reverb of each room's AudioVolume.
- **Interchange in commandlets.** The world builder waits with `wait_until_all_tasks_done(False)`.
  The argument is *bCancel*. Passing `True` puts the task system into a cancelled state, and every later
  import in the same session then returns no assets without any error.
- **Commandlet exit code.** Interchange's stock glTF material functions log harmless "Invalid input
  AlphaMode/SpecularColorFactor" messages. The builder replaces those materials anyway. The messages still
  make `UnrealEditor-Cmd` return 1, so `build_project.bat` judges success from the saved map and the
  builder report instead.
- **Collision in commandlets.** `UStaticMeshEditorSubsystem` is null in commandlets. Prop hulls are
  therefore built directly with `DecomposeMeshToHulls` (V-HACD, up to 4 hulls), falling back to a bounds box.
  Foliage sections are left out of the prop hulls. These are the material slots matching `Stem`, `Leaf`, `Vine`
  and so on, on the 8 potted-plant props. Otherwise a hull around pothos vines trailing over a shelf edge
  wraps the shelf board, and the pot can't be swatted.
  Architecture uses double-sided complex-as-simple trimeshes.
- **Sky-dome collision.** The sky-dome sphere uses the `NoCollision` profile. Its default sphere body would
  enclose the whole house, and physics would then push every prop and cat out.
- **Runtime cvar priority.** `UCatGraphicsSubsystem` writes its cvars with `ECVF_SetByCode`. Writes at
  `SetByGameSetting` are silently ignored for any cvar that `DefaultEngine.ini` already sets, because
  `SetByProjectSetting` has the higher priority. Runtime switching between modes would then do nothing.
- **Belly crawl.** The bed and table gaps in the model are about 12–13 cm, but a UE capsule's half-height can't
  be smaller than its radius. Crouching therefore shrinks the capsule to radius and half-height 5.5 cm. That
  gives an 11 cm crawl, plus the ~2 cm CharacterMovement floor float.
- **Navmesh.** The Cat navmesh is generated at runtime (`RuntimeGeneration=Dynamic`). It uses a fixed pool of
  512 tiles. The default dynamic pool (bounds tiles × `AverageLayersPerTile` 3 = 60 tiles) is too small for two
  storeys plus furniture tops at 5 cm cells, and tiles that don't fit are silently dropped.
- **AI jump links.** `ACatNavJumpLinkBuilder` waits until the runtime navmesh has finished building, then creates
  the ballistic floor↔perch links once. Link endpoints are actor-relative. The verification gate
  `ai_jump_links` reports how many perches the links reach.
- **Swipe targeting.** Outside a fight, a swipe picks its target in this order: door, then easter egg, then cat,
  then props. In a fight, the other cat comes first. Without that, a brawl next to the family TV would set off
  the easter egg instead of landing the hit.
- **MSVC.** UBT 5.9 bans MSVC 14.51.x. Use 14.50.
