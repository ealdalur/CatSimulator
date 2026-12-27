# Task: make every neighbourhood door, gate, slider and garage door openable

You are editing `house_replica.blend`, the source scene for a cat simulator game. A headless script exports the
scene into Unreal Engine. In the game, cats can open the hero house's doors (house 7931, collections `02_…`
to `09_…`): hinged doors swing, patio sliders slide and the garage door tilts up. The houses in the
`01_Neighborhood_And_Street` collection look right from outside, but their doors are decoration. Your job is
to rebuild those doors, and the openings and spaces behind them, so the game can open them the same way.

The export script reads the **data** described below (Empties, custom properties, parenting, origins). It does
not look at object names. A door that doesn't follow the convention stays a static mesh in the game, so getting
the convention exactly right matters more than anything else in this task.

Units are metres, Z is up, and the scene is real-world scale. A cat in the game is about 33 cm tall at the ears
and about 20 cm wide. It can step up 23 cm without jumping.

---

## 1. What is in the file today (measured by ray-casting, so treat it as a starting point)

| Category | What exists | Problem |
|---|---|---|
| Front, entry and garage side doors | About 30 thin 6-face slabs, e.g. `Crestview_East1_FDoor`, `RearNeighbor_Left_FrontFDoor`, `Opposite_FrontDoor`, `N7941_FrontDoor_Wood`, `N7941_GarSrvDoor`, `NRight_GarSrvDoor`, `NRight_EntryDoor`. Many houses have no front-door object at all. | Each slab sits on a **solid** house shell (`*_Body_Shell`, `*_Main2F_Shell` …): there is no opening behind it, and no hinge, knob or frame. |
| Garage doors | 71 garage doors. About 20 are sectional doors built from many parts (`*_GarDoor_S_*`, `*_GarDoor_Em_*`, `*_GarDoor_Lt*`). The other 51 are single 5.47 × 0.14 × 2.2 m slabs. | All except **NRight** sit on a solid wall with no garage behind. NRight has a real garage (`NRight_GarageFloor`, `NRight_GarageCeil`) and is the model to follow. Several cars are parked within 0–30 cm of a garage door (CrossSouth_East2, EastClosure_S3, WestClosure_Mid, EastCross_NorthEnd, EastCross_West1, NorthBackdrop_3, NorthBackdrop_6, RearBG_East4, NorthRow_E1). |
| Rear patio sliders | 7 sliders: `N7941_Rear1F_SliderE/W`, `NRight_Rear1F_SliderE`, `RL_1F_SliderCenter`, `RC_1F_FrenchSlider`, `RR_1F_SliderMain`, `RR_1F_FarEastSlider`. | The wall opening and the floor inside are real. But each slider is **one** frame mesh (`*_Vinyl`) plus **one** glass sheet across the full width (`*_Glass`), so there is no separate panel that can move. |
| Gates with their own objects | About 40 gates with separate leaf, hinge and latch objects, e.g. `B1_NRight_WestSideGate` with `…_Latch` and `…_Hinge_0.26`/`…_Hinge_1.46`, plus `B1_W5_Gate`, `B4_North_Gate`, `RL_AlleyWoodGate`, `East2X_CreamEastGate`. | Closest to ready: they need a pivot rig. `B1_N7941_EastSideGate` has a juniper (`N7941_SideJuniper1_Tier_*`) 25 cm behind it, so it can't swing open. |
| Gates joined into one object | 49 objects named `*_SideGates` (e.g. `WestClosure_N5_SideGates`). Each holds **two** complete gate leaves (12 pickets, 4 rails, 4 hinge straps, 2 latches as loose parts) on opposite sides of a house, about 17 m apart. | Split them into separate gate leaves. |

Find every instance yourself. Don't rely on these names; my search was name-based and almost certainly
missed some.

## 2. Scope

For **every house** in `01_Neighborhood_And_Street`, including the distant backdrop rows:

1. **Front door(s).** Every house gets at least one working front door. That includes houses that currently
   have none, where architecturally sensible. Double doors are two leaves.
2. **Garage door for each garage bay,** with a real garage behind it (section 4.4).
3. **Garage side (service) door and house-to-garage entry door** wherever the house has, or should have, one.
4. **Rear patio sliders:** the 7 listed above, plus any you add for consistency.
5. **Side-yard and alley gates:** every gate leaf, including the 49 `*_SideGates` objects split into
   separate leaves.

Out of scope: windows, interior room-to-room doors, cabinets, mailboxes and vehicles (apart from moving cars
away from doors, see 4.4).

## 3. The door rig convention (the export script reads exactly this)

Each **moving leaf** gets one **Empty**, the rig:

- **Transform:** scale exactly (1, 1, 1). Location and rotation as defined per type below.
- **All moving parts are children of the rig.** Use Parent → Object (Keep Transform). That includes the slab or
  panel, glass, knobs or levers, deadbolt, peephole, kick plate, the leaf half of each hinge, gate pickets, rails,
  braces and latch bar. Nesting is fine (knob → slab → rig).
- **Nothing fixed is parented to the rig.** Frames, jambs, head, threshold, slider track, the fixed slider
  panel, gate posts, walls and the latch strike all stay unparented.
- **The file is saved with every rig at rest, meaning every door closed.** The closed pose is the saved pose.
- **Object custom properties on the Empty** (Object Properties → Custom Properties, on the object, not the data):

| Property | Type | Used by | Meaning |
|---|---|---|---|
| `cat_door` | string | all | `"hinged"`, `"sliding"` or `"overhead"`. Gates are `"hinged"`. |
| `cat_label` | string | all | Name shown in the game: `"Front Door"`, `"Garage Door"`, `"Garage Side Door"`, `"Entry Door"`, `"Patio Slider"`, `"Side Gate"`, `"Alley Gate"`. |
| `cat_open_deg` | float | hinged, overhead | Fully-open angle. Default 85 for hinged, 88 for overhead. Use less only if something real (a wall, a fence) stops the leaf, and say so in your report. |
| `cat_swing` | int | hinged | `+1` if the leaf opens by rotating **counter-clockwise seen from above** (positive rotation about the rig's local Z), `-1` if clockwise. |
| `cat_travel_m` | float | sliding | How far the panel moves to open fully. |
| `cat_pair` | string | optional | The same value on both leaves of a double door or double gate (e.g. `"Crestview_East1_FrontPair"`). |

### Rig placement per type

- **Hinged doors and gates:** the origin is on the **hinge axis**, at the **bottom edge** of the leaf.
  - Local +Z points straight up.
  - Local +X lies along the closed leaf, from the hinge edge toward the latch edge.
  - Local Y follows from X and Z. Set `cat_swing` for the opening direction.
  - **Test:** rotating the rig by `cat_swing × cat_open_deg` about its local Z must show the door fully open,
    turning on its hinges, with nothing intersecting. Then set the rotation back.
- **Sliding:** the origin is at the **bottom centre of the moving panel**, in its closed position.
  - Local +X points in the direction the panel moves to open; local +Z points up.
  - **Test:** moving the rig `cat_travel_m` along local +X must show the slider open, with the moving panel
    passing the fixed panel without touching it. Then set the location back.
- **Overhead (garage):** the origin is at the **centre of the door's top edge**, which is the tilt pivot.
  - Local +X runs along the door width; local +Y points **into the garage**; local +Z points up.
  - The game tilts the whole door as one rigid panel: a **positive** rotation of `cat_open_deg` about the
    local X axis swings the bottom edge into the garage and up, until the door lies almost flat under the
    ceiling.
  - **Test:** that rotation must not hit anything. Then set the rotation back.

The rig convention is the only part I can't fix on my side, so check it on every rig.

## 4. Modelling requirements

The game's collision is **exact triangle collision** on every visible surface, so geometry errors become gameplay
errors: cats get stuck on stray faces, walk through holes, or see into void. The hero house's doors, for example
`Door_1F_Office_leaf` and its frame, the front double doors `DF1_*`, the patio slider `DB1_PatioSlider_*` and the
garage door `DF2_*`, are the quality bar for leaf detail, gaps and hardware.

### 4.1 All doors and gates

- **The opening is real.** Cut the doorway through the full wall thickness. Finish the reveal faces (jambs and
  head on both sides) so you can't see into the wall from any angle.
- **Frame:** jambs, head and threshold as separate unparented meshes. The threshold may be at most 5 cm above
  the floor on either side. Porch steps outside are fine.
- **Gaps between the leaf and fixed parts:** about 3 mm at the head, hinge and latch sides, and about 10 mm
  above the threshold. Gates: about 15 mm to the posts and about 50 mm above the ground (a cat must not fit
  under).
- **The swing or slide path is clear** through the full open angle or travel: no plants, furniture, cars, bins,
  downspouts or meter boxes. Move the obstruction, or swing the leaf the other way, before you reduce
  `cat_open_deg`.
- **Thickness:**
  - exterior doors about 45 mm;
  - garage doors about 50 mm;
  - gates 20–40 mm (rails thicker than pickets is fine);
  - slider panels about 45 mm, with glass about 6 mm set into them.
- **Hardware:**
  - doors: knob or lever on **both faces** at about 0.9 m, on the latch side, and three hinges on the hinge edge;
  - gates: hinge straps on the hinge side and a latch on the latch side;
  - garage doors: handle and lock if the style has them.
  
  The hardware must agree with the rig's hinge side.
- **Realistic swing:** front, entry and garage side doors swing **into** the house or garage. Gates swing into the
  yard they guard. Pick what a real house would have.

### 4.2 The space behind every door

- Behind every door there must be a **closed, walkable space**: a floor at threshold level (within 5 cm), walls
  and a ceiling, with no gaps to the outside, the sky or void. There must be no visible back faces and no
  z-fighting.
- For front and entry doors, that space connects to the house interior that already exists (living rooms,
  kitchens, staircases). Finish the room directly behind each door to at least the standard of the rooms that
  are visible through the windows today.
- The interiors must hold up when seen **from inside** at cat height (about 25 cm eye level), not only through
  windows.

### 4.3 Patio sliders

- Split each slider into a **fixed panel** (unparented) and a **moving panel** (parented to a sliding rig).
- Each panel gets its own stiles and rails and its own glass pane, with no single pane spanning both. The
  frame and track stay fixed.
- Put the panels on separate tracks, offset in depth by at least 10 mm, so the moving panel slides past the fixed
  one without touching.
- Put a handle on the moving panel. Travel is roughly the panel width minus the overlap.

### 4.4 Garage doors and garages

- Every garage door opens into a **real garage**:
  - a slab floor at threshold level;
  - walls;
  - a ceiling at least 0.3 m above the top of the door opening;
  - optionally an entry door into the house (section 2, item 3).
  
  A few everyday garage items along the walls are welcome, but keep them out of the tilt zone.
- **Tilt zone:** the rigid door sweeps a quarter circle inward from its top-edge pivot, with a radius equal to the
  door height. The zone inside the garage, across the full door width and from the floor up to the pivot height
  plus 0.1 m, must be **empty**. That means no cars, shelves or opener housing below that height.
- The sectional doors may keep their panels and embossing, all parented to the one overhead rig. Rebuild the
  single-slab garage doors as proper sectional or carriage-style doors that match each house's style.
- **Move parked cars** so that nothing is within 0.6 m of a garage door on either side. The cars are the
  `NVPart_*` objects; move the whole car, never just one part.

### 4.5 Gates

- Split every `*_SideGates` object into separate leaves. Each leaf gets its own pickets, rails, brace, hinge
  straps and latch, all parented to its own rig. Posts stay fixed.
- Each gate must sit in a **real gap** in its fence or wall, not overlap the fence.
- Check the ground on both sides: a walkable surface within 5 cm of the bottom of the gate.

### 4.6 Geometry hygiene (applies to everything you add or change)

- **Scale** is applied: (1, 1, 1) on every mesh you touch and on every rig. No non-uniform scale on any parent.
- Modifiers are **applied** on door, gate, frame and garage geometry. The exporter switches off bevel modifiers
  on neighbourhood objects, so a live bevel would vanish in the game.
- No shape keys, armatures, constraints or drivers on door parts.
- Meshes are closed and manifold, with normals pointing outward. No zero-area faces, loose vertices or duplicate
  overlapping faces.
- No invisible helper geometry, collision boxes or planes. Every face you leave in becomes a collider.
- **Triangle budgets:**

  | Item | Maximum triangles |
  |---|---|
  | Hinged door leaf with hardware | 3,000 |
  | Gate leaf | 2,000 |
  | Slider (both panels plus frame) | 4,000 |
  | Garage door | 6,000 |
  | Garage room shell (walls, floor, ceiling) | 2,000 |

  The game also runs on a 16 GB laptop with integrated graphics, and the export already runs close to its
  memory limit.

### 4.7 Materials

- **Reuse the existing materials.** For example: `Tract_Cream_Gate`, `Iron_Black`, `Vinyl_White`, `Cedar_Wood`,
  the existing door, trim and glass materials, and the hero house's door materials where the style matches.
  Every house keeps its current colours and style.
- Glass must use a glass material already in the file (Principled BSDF with Transmission Weight 1). The
  exporter finds glass by its material, so a glass pane must not share a material with the frame.
- Don't add procedural node-heavy materials or new large image textures. Every procedural material is baked to
  textures during the export, which adds time and memory.

## 5. Don't change

- Don't touch the hero house or its yard: collections `02_Yard_Pool_And_Landscaping`, `03_House_Shell_And_Roof`,
  `04_Downstairs_Interior`, `05_Garage_Interior`, `06_Upstairs_Hall_And_Bath`, `07_Master_Suite`,
  `08_Kid_Bedroom1` and `09_Kid_Bedroom2`.
- Don't touch the scene cameras, the lights, the world or sky, or the render settings.
- Keep everything you add **inside `01_Neighborhood_And_Street`**. Sub-collections are fine. A new top-level
  collection isn't exported.
- Don't change house positions, footprints, roofs or street layout. The only exceptions are cutting openings and
  adding the rooms behind them.
- Keep the file compatible with **Blender 5.1**: use no features from newer versions.
- One small extra: the file currently logs 27 "Invalid driver" warnings on `nodes["Disney Material"]` when it
  loads. Remove or fix those broken drivers.

## 6. Validate before you hand the file back

Write and run a Blender Python check script, and fix everything it finds. It must check:

1. **Rigs:** every Empty with `cat_door`:
   - has a valid type and every property its type needs;
   - has scale (1, 1, 1);
   - has at least one child mesh;
   - has no fixed parts among its children.
2. **Closed pose:** no rig child intersects any mesh that isn't in the same rig. Use BVH-tree overlap with a
   1 mm tolerance.
3. **Open pose:** put each rig at fully open (rotate or slide as in section 3) and repeat check 2. Also check
   against the other leaf of a `cat_pair`. Then restore the closed pose.
4. **Passage:** with each door at fully open, cast horizontal rays at 10, 20 and 30 cm above the threshold through
   the opening's centre, perpendicular to the wall. They must travel at least 1.0 m on each side without hitting
   anything. A downward ray 0.3 m inside and 0.3 m outside must find floor within 5 cm of the threshold height.
5. **No void:** from 1 m inside each door and garage, at 25 cm height, cast rays in 26 directions. Every ray must
   hit geometry within 20 m (none escapes to the sky through a gap).
6. **Garage tilt zone:** sample the zone from section 4.4 and confirm no mesh intersects it.
7. **Coverage:** list every house in `01_Neighborhood_And_Street`, with its rigs by type. Also list every mesh that
   still looks like a door, gate or garage door but isn't part of a rig.

**Report back with:**
- the per-house table from check 7;
- every check result;
- every place you reduced `cat_open_deg` or departed from these rules, and why;
- the total count of rigs by type.

Save the file only after all checks pass. Keep a copy of the original file.
