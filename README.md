# Alchemixel

An alchemy sandbox where every pixel is simulated. A disgraced alchemist, a
round tower workshop, and a workbench full of dangerous substances.

Architecture: [Alchemixel simulation architecture](https://claude.ai/artifact/E8c9eNweoz2tJkoc6jrN8c).
In short: a multithreaded cellular-automata sim core in C++, hosted in Godot
through GDExtension.

## Layout

| Path | What |
| --- | --- |
| `sim/` | Engine-agnostic simulation library (`alx_sim`). No Godot types. |
| `sim/tests/` | Headless tests and a small benchmark (`alx_tests`). |
| `gdext/` | The GDExtension: exposes the sim to Godot as `SimWorld`. |
| `game/` | The Godot project. Open `game/project.godot`. |
| `game/data/substances/` | One TOML file per substance. Edited by the substance designer; hand edits hot-reload too. |
| `game/data/reactions.toml` | Reactions between substances. Hot-reloaded. |
| `game/data/scenarios/` | Test bench scenarios: a PNG plus a few lines of TOML each. |
| `game/data/objects/` | Objects for the sandbox's palette (vessels and solid ingredients), made in the object editor. One TOML per object; the folder is its category. Programmer art. |
| `game/data/workshop.toml` | The workshop's layout: room size, wall, windows, furniture and the loose objects that start in it. Made in the workshop editor; hot-reloaded. |
| `game/data/backdrops/`, `game/data/pictures/` | PNGs for the view through the windows, and for pictures on the walls. Placeholders for now. |
| `game/data/vessels.toml` | How vessels feel (follow, sloshing, tilt, friction, buoyancy), plus the vessel types test bench scenarios use. Hot-reloaded. |
| `game/vessels/` | Vessel masks for bench scenarios: white pixels = glass wall. Placeholder shapes. |
| `game/shaders/cells.gdshader` | Turns cell data into color with each substance's look layers. |
| `extern/` | `godot-cpp` and `box2d` v3.2 (submodules) and `toml++` (vendored, MIT). |

## Building on Windows

You need:

- [Godot 4.8](https://godotengine.org/download) (4.5 or newer works)
- Visual Studio 2022 with the "Desktop development with C++" workload
- [CMake](https://cmake.org/download/) 3.22 or newer
- Python 3 (godot-cpp uses it to generate bindings)

From a terminal in the repo folder:

```
git submodule update --init
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

This builds `game/bin/alchemixel.Windows.dll` and the test runner. The first
build takes a few minutes because it compiles godot-cpp; later builds are fast.

Run the tests:

```
build\tests\Release\alx_tests.exe
```

Then open `game/project.godot` in Godot and press F5. That opens the Devkit:
F1 is the sandbox, F2 the substance designer, F3 the object editor, F4 the
workshop editor.

On Linux or macOS the same commands work without the `-G` and `-A` flags.

### Rebuilding while the editor is open

The extension is marked reloadable, so rebuilding while Godot is open usually
picks up the new DLL. If Windows reports the DLL is locked, close the running
game (not the editor) and build again.

## Sandbox controls

| Input | Action |
| --- | --- |
| Left mouse | Paint the selected material (or heat / cool) |
| Left mouse on a body | Grab it where you clicked: drag to carry or swirl, release to drop. Heavy things lag behind the hand, things held off-centre swing, and letting go mid-swing throws |
| Mouse wheel / Q, E / right drag while holding | Tilt the held body (pour) |
| F while holding or pointing at a body | Lift it in front of the world: it touches nothing (so it passes over jars, walls and shelves), and what sits in it comes along (test tubes in a rack, a spoon in a beaker). Its contents go on sloshing, heating and reacting; tilt it to pour, and what runs out lands in the world. If it bursts, it does so down in the world. Red marks what is in its way; a green outline shows the gap it will snap into. Let go (or click) to put it down; with no room it stays in the hand. F again lowers it but keeps hold, to pour |
| Bring a flask's neck near a retort stand or the ceiling lattice | A ghost clamp shows where it would be held; let go and it is clamped there, at the tilt it has. Only the object's connection points count (object editor), within `clamp_reach` cells (`[hand]` in vessels.toml). Grab it to take it off. Hold Ctrl to put it down without a clamp. If the glass at the clamp breaks, it falls |
| Shift while holding | Careful hand: moves and turns at a quarter of the speed (`careful` under `[hand]` in vessels.toml), for slow pours and tight spots |
| H, or the [hand] tool | A hand that never paints: the left mouse takes a handful of loose powder (8 cells across; 4 with Shift, a pinch) and lets it fall where you let go. Over a jar of powder, click the powder for a handful or the glass for the jar |
| Jiggle the mouse while holding | Shake it: loosens clumped powders and sticky liquids inside, and fizzy liquids (`fizz`) build pressure in a corked vessel |
| Work something with a held tool | Anything held grinds, squeezes or cracks what it rubs and presses against, if it is at least as hard (Tools card in the designer). Tools palette: mortar and pestle (rock to grit, salt lumps to salt, glass shards to dust), press block and tub (herbs to juice and pulp), brush (sweeps powder) |
| 1 to 8 (number row or keypad) while holding or pointing at a body, or let go over a slot | Put that body in the hotbar slot (the row at the top of the view), contents and all. If the slot is taken, the two swap. A slot flashes red when something can't go in or come out (the reason shows in the status line) |
| 1 to 8, or click a slot, with an empty hand | Take that slot's body out into the hand; it stays held until the next click (click to set it down, or press and drag to carry on) |
| Palette (right) | Click an object, then click in the world to place it; Q / E turn it, the wheel or G / Shift+G picks the next, Esc stops. Double-click (or Edit) opens it in the object editor. A red badge means a substance it uses was deleted (it cannot be placed until replaced), amber that one was renamed or changed phase |
| Shift+1 to 9 | Place one of the first nine objects in the palette's category at the mouse |
| P | Fold the palette away |
| Ctrl+E | Open the body under the mouse (or the chunk being drawn with B) in the object editor as a new object |
| Delete | Remove the body under the mouse (a vessel's contents spill) |
| Click a cabinet door | Open it; click its knob to shut it. A shut door hides what is behind it: nothing can be grabbed there or put down there. It also opens while you hold something lifted |
| Hold a tap or a valve and circle it | Turn it, like a real wheel: against the clock opens, one full turn is fully open. Farther from the knob is finer, Shift finer still, and the wheel nudges it. A plain click shuts it, or opens it again as far as it was |
| Click the plug's ring in the sink | Pull or drop the plug. The drain swallows liquids and powders for good |
| C over a vessel | Lid menu: cork (pops when the pressure gets too high), stopper (stays until the vessel itself gives), valve (a stopper you can open by turning), take off. Hold C, move towards one and let go, or tap C and click |
| J, or the [line] tool | Lay a fluid or gas line: press on a tap or a valve lid (or anywhere, for an open end) and drag to another, or into an open vessel. Rings show where a line can go on |
| Drag a line's brass end | Move it, on or off taps and valves. The wheel makes the line longer or shorter. A plain click pushes the end on tight |
| Hold a clog in a line and shake it | Work the grains loose |
| C over a line | Put a one-way valve in it, turn it round, take it out |
| Delete over a line | Remove it; what is in it spills |
| B | Draw a chunk: the brush paints a ghost with the selected solid or powder (switch substances mid-way to mix them, right mouse erases ghost cells); releasing the left mouse drops it as one rigid body. Hold Ctrl to keep adding over several strokes, then Enter |
| L | Loosen: the solid under the mouse and all of the same substance touching it becomes a rigid body and falls |
| Esc | Leave chunk drawing or placing |
| Shift while drawing | Keep the stroke on one row or column (whichever way the mouse first moves) |
| T | Brush shape: round or square |
| N | Paint only into empty cells |
| M | Magnifier by the mouse; Ctrl+wheel zooms it |
| Right mouse | Erase |
| Mouse wheel | Brush size (when not holding a vessel); 0 is one cell |
| Middle mouse | Pick the substance under the mouse into the brush and open it in the designer |
| A / D or arrows | Pan around the ring (it wraps) |
| W / S | Pan up and down |
| Space | Pause |
| . | Step one tick (pauses) |
| O | Cycle overlay: none, temperature, chunk activity, air (pressure tint: red over, blue under; arrows for wind; hatched where air cannot flow) |
| [bellows] tool | Press the left mouse where the nozzle goes and drag to aim it and set how hard it blows; right mouse lets off a puff of pressure |
| R | Reload vessels.toml (substances and objects reload by themselves) |
| V | Show or hide the front layer (cabinet doors); while it is hidden you can reach behind the doors |
| F1 / F2 / F3 / F4 | Switch between the sandbox, the substance designer, the object editor and the workshop editor |
| X | Reset the world to the workshop's layout (doors and taps go back too) |

## Making objects

Open the object editor with F3. Objects are the vessels and solid ingredients
(rocks, logs, wax blocks) the sandbox's palette places. The shelf on the left
lists them by category; the canvas in the middle shows every cell as it will
look in the sandbox; the inspector on the right names it, sorts it into a
category, chooses its kind and lists what it is made of.

- A **vessel** carries what is inside it. The inside is found by itself (cells
  with wall to the left, right and below); paint "Inside" for shapes where that
  guess is wrong, like a retort's sideways neck.
- A **chunk** is one rigid lump. It may mix substances: each cell keeps its own.
- A **fixture** is furniture for the workshop: fixed in place, no physics. It is
  drawn on three layers (keys 1, 2, 3): Back and Front are only pictures, and
  Sim becomes real cells that hold things up, burn and melt. Liquids and
  powders on the Sim layer are real too: that is how the basin gets its water.

Vessels and chunks can hang from stands. Tick **Can be clamped** and mark where a
clamp can take hold with the Points tool (C): the points are invisible in the
shop, and only they count when the object is brought to a stand. Draw on the
**Clamped** layer (key 2) what shows only while it hangs there, such as a band
around the neck, and on a vessel's **Corked** layer (key 3) what shows only while
a stopper closes it; the stopper underneath stays real and can still pop. On a
fixture, **Clamps can be fixed to it** makes its Back layer hold clamps, like the
retort stand's rod.

Fixtures can have **fittings**, the parts the player works by hand. Add a door, a
tap or a drain in the inspector, then place it with the Fittings tool (C): click
its handle, and drag boxes around its moving part (on the Front layer) and, for
a tap or a drain, its port (the cells it fills or empties). A door swings to its
hinge, a tap's part turns with it and a drain's part lifts out. A tap gives any
liquid, powder or gas; its flow is in cells per tick when fully open. In the file
each is a `[[fitting]]` table:

```toml
[[fitting]]
kind = "tap"
handle = [8, 48]          # column, row
part = [3, 43, 11, 11]    # column, row, width, height
port = [35, 29, 3, 1]
substance = "water"
id = 9
flow = 3.0
```

| Input | Action |
| --- | --- |
| Left / right mouse | Paint / erase with the tool: Brush (B), Line (L), Rect (R), Fill (F) or, on objects that can be clamped, Points (C); on fixtures, Fittings (C) |
| Shift | Brush: stay on one row or column. Line: snap to 0, 45 or 90 degrees. Rect: square |
| Ctrl | Rect: outline only |
| Mouse wheel / Ctrl+wheel | Brush size / zoom at the mouse |
| Middle mouse | Drag to pan; click to pick the substance under it |
| T, X, G, Home | Round or square brush, mirror left-right, grid, fit the view |
| Compare ▾ | Show other objects beside this one at the same scale, standing on the same floor line, to judge proportions. Double-click a reference to edit it (the open object takes its place); right-click one to put it away |
| Ctrl+Z, Ctrl+Y, Ctrl+S | Undo, redo, save |

Saving writes `game/data/objects/<category>/<name>.toml`: rows of characters
with a legend that names each substance and keeps its id. If a substance is
renamed, the object finds it again by id (amber warning until you save); if it
is deleted, the object shows a red badge in the palette and the inspector's
Replace menu swaps every cell of it for another substance. Replace also works
on any substance, to make a copper version of a glass flask. "Try in sandbox"
saves and switches to the sandbox with the object ready to place.

## Building the workshop

Only one layer is simulated. The room is drawn, back to front, as backdrops
(seen through the windows), wall, back fixtures, the simulation, front
fixtures, effects, and whatever the player lifts out of the simulation. The
still layers use the same substances and looks as everything else.

Open the workshop editor with F4. Pick a fixture, a loose object, a window, an
area or a picture on the left and click in the room to place it. Every piece
keeps its box, so it can be picked up whole and moved. A piece turns red while
its solid cells overlap others. Edits show in the sandbox at once, touching only
the cells that changed; loose objects go back to their places when the world is
reset (X). A new room length or height starts the sandbox over.

| Input | Action |
| --- | --- |
| Left mouse | Select; drag to move; drag a window's or area's handles to resize; drag on the bare wall to box-select. Shift adds to the selection |
| Arrows | Nudge by one cell (Shift: 8) |
| Mouse wheel / middle drag / A, D, W, S | Zoom / pan. The strip under the room shows the whole ring; click it to go there |
| 1 to 5 | Show or hide a layer. Hidden layers cannot be clicked |
| E, B, C | Snapping (Alt turns it off for a moment), boxes, and the frame that shows what the player sees at once |
| F, PgUp, PgDn | Flip, draw in front, draw behind |
| Ctrl+D, Del, Ctrl+Z, Ctrl+Y, Ctrl+S | Duplicate, remove, undo, redo, save |
| Double-click | Open the piece in the object editor |

Heights are measured from the floor, or from the ceiling for pieces fixed to
it, so furniture stays put when the room's height changes. The inspector's
Object menu swaps a piece for another on the same spot, which is how upgrades
will work (a wooden cabinet for an iron one): game code finds the piece by its
name with `Workshop.find_named` and calls `Workshop.swap`.

Drop PNGs in `game/data/backdrops/` or `game/data/pictures/` and they appear in
the menus; one image pixel is one cell.

## Making substances

Open the substance designer with F2. The shelf on the left lists every
substance (search by name or by tag: solid, powder, liquid, gas, flammable,
glowing, essence; the arrow collapses it). The middle is the test bench, a
small world of its own that replays a scenario with the selected substance in
it. The inspector on the right edits behavior (phase, flow, heat, state
changes, burning, lifetime, essences) and look (colors, glow, label). Every
edit applies at once to the bench and to the sandbox; a dot marks fields that
differ from the saved file, and the arrow next to it resets a field to its
default.

| Input | Action |
| --- | --- |
| Left / right mouse on the bench | Paint the selected substance / erase |
| Mouse wheel on the bench | Brush size |
| Space, `.`, R | Pause, step one tick, restart the scenario |
| Ctrl+Z, Ctrl+Shift+Z | Undo, redo (renames and deletes too) |
| Ctrl+S | Save |

Saving writes one file per substance to `game/data/substances/` with only the
fields that differ from the defaults. Each file carries a stable `id`, which is
what cells store, so renaming, reordering or deleting a substance never shifts
another one (cells of a deleted substance become air). Renaming updates every
reference to it. A substance cannot be deleted while something still names it.
The designer rewrites a file only when you saved an edit to it, and comments in
a rewritten file are not kept; the field explanations live in the designer's
tooltips and in `game/scripts/substance_schema.gd`.

You can still edit the files by hand: they hot-reload, unless the same
substance has unsaved edits in the designer.

Behavior cards beyond flow and heat:

- **Sticking**: `stickiness` makes powders and liquids hold still against
  solids and hang from their own kind (honey drapes from a ledge and drips
  from the bottom). Its counterpart is `slick` on solids: sticky things hold
  with stickiness × (1 − slick), so honey slides off wax.
- **Clumping**: resting powder grains hold together (steep piles, towers,
  overhangs; falling grains still fall). `when wet` is the clumping while it
  touches a liquid: wet sand builds castles.
- **Corrosion**: a corrosive substance eats neighboring solids and powders,
  slowed by their `corrosion_resistance` (glass is 1, so acid keeps in a
  flask), turning them into their `eaten into` and itself into its `spent
  into` now and then.

The Cling scenario shows all of these.

The Look tab is a fixed stack of pixel-art layers, all drawn by one shared
shader (`game/shaders/cells.gdshader`), so a hundred substances cost the same
as one:

- **Palette**: a ramp of 1 to 8 colors, dark to light. Every other layer picks
  steps on it. `lock to palette` snaps this substance's ramp to the project
  palette in `game/data/palette.toml` (per substance); `quantize` snaps the
  final color, after glow and heat, back onto the ramp.
- **Grain**: speckle, blotches, strata, veins or stripes, stuck to the cells
  (the pattern travels with them: cells carry a smooth noise seed) or to the
  world (the substance flows through a fixed pattern).
- **Surface**: top highlight (meniscus, crust), edge darken, outline.
- **Depth**: darker the deeper a cell sits under more of itself.
- **Glow**: amount, flicker, flicker speed, light color.
- **Heat response**: incandescence (on by default from 450 °C), frost tint,
  heat shimmer.
- **Sparkle**: twinkling cells; rising bubbles in liquids.
- **Mixture**: tints cells by their essences (colors in `game/data/essences.toml`).
- **Relief**: experimental fake lighting from the ramp step.

Under the bench bar:

- **Compare** (A/B split) runs the scenario twice, A above B. "saved
  version" puts the substance as it is on disk in B, so you see exactly what
  your unsaved edits change; picking a substance runs that one in B instead
  (handy after Mutate). Painting goes into both worlds.
- **Probes**: Ctrl+click the bench to pin up to four probes (Ctrl+click again
  to remove one). A graph in the corner shows their temperature over the last
  ten seconds, solid for A and faint for B, with the substance each one sees.
- **Save as scenario** writes the bench as it is now to `data/scenarios/`
  (a PNG and a TOML). The substance under test becomes slot A and the second
  one slot B, so the new scenario works with any substance; vessels are saved
  with their contents as a fill.

The swatch card above the inspector shows the substance as a pool or pile, a
stream, a block and a hot block. The loupe in the corner of the bench magnifies
the cells under the mouse.

Reactions ("a next to b: a becomes a_into, b becomes b_into") are saved in
`game/data/reactions.toml` and edited on the Reactions tab, one card per
reaction that involves the selected substance. Besides chance and heat, a
reaction can have a temperature window (`only above` / `only below`, checked
on a), a catalyst (must touch a or b and is not used up), an essence gate (a
needs at least so much of one essence) and a byproduct (spawned in an empty
cell next to the pair).

The tabs above the bench switch the middle between:

- **Bench**: the test bench.
- **Matrix**: every substance against every substance. A dot means "row
  touching column" reacts; a faint ring marks the same pair from the other
  side. Click a dot to open that reaction, click a gap to make one.
- **Transitions**: where the selected substance can end up (melting, boiling,
  freezing, burning, decay, reactions), a few steps deep; click a box to jump
  to it. Below it, warnings for the whole library: state changes that undo
  each other, fires with no fuel, decay that never happens, reactions that
  change nothing or can never run.

**Mutate** on the shelf copies the selected substance with a few random
changes (some numbers move 30 to 60 percent, essences drift, the colors shift
hue, now and then the phase flips) and names it after a mood. Undo if it is
boring.

The **Sound** tab tags each substance for the audio system to come: a sound
family (grains, splash, hiss, glass, ...), pitch, loudness and roughness. Play
gives a rough programmer preview, not the final sound.

Scenarios are described in `game/data/scenarios/README.md`.

## Recording GIFs

F9 (or the Record GIF button) records the active workspace's view, the
sandbox world or the test bench, to an animated GIF; F9 again stops (at most
20 seconds). Files go to `game/recordings/` (not committed); click the note
that appears to open the folder. While recording, the sandbox hides its panel
and text so only the world is in the picture, and the window title shows the
time. The bench is recorded at 2 pixels per cell, the sandbox at 1.

## Tests

`alx_tests` runs scripted experiments (sand piles, oil floats on water, steam
bubbles rise through water, salt dissolves, sealed oil does not burn, substance
ids survive renames and deletes, the ring wraps, results are identical on any
thread count) and a small benchmark. Add a test whenever you add a rule you
care about, so later changes cannot silently break it.

GitHub Actions (`.github/workflows/ci.yml`) builds everything and runs
`alx_tests` on Windows (MSVC 2022) and Linux for every pull request and every
push to `main`, then opens the Godot project headless on Linux for 600 frames
and fails on any script or extension error. Each run uploads the built
extension (`alchemixel-Windows`, `alchemixel-Linux`) for a week.

## Art and audio

All visuals and sounds in this repo are placeholders. The list of real assets
to make lives in [Alchemixel art and audio asset list](https://claude.ai/artifact/3bXLYzN5gjy8R6hD93R3RS).

## Vessels

Draw vessels in the object editor (F3, see Making objects). The inside (what
gets carried) is found automatically as every cell with wall to its left, right
and below it; paint "Inside" for shapes where that guess is wrong. Keep walls 2
cells thick. A vessel's walls may mix substances (a glass flask with a stone
foot); the most common one sets its pressure rating.

Test bench scenarios still name vessel types from `game/data/vessels.toml`:
there a vessel is a PNG mask, opaque white wall and transparent nothing
(optional opaque blue inside).

How it works: the walls are stamped into the grid as solid cells each tick the
vessel moves, so everything collides with them normally. Cells inside are
carried rigidly (with sub-cell offsets so slow turns stay smooth), anything the
walls move into is pushed through the surrounding liquid or powder to the
nearest free cell (so dipping a beaker raises the basin level and water pours in
over the rim), and while the vessel accelerates its contents fall along
"gravity minus acceleration" through a damped spring, which is what makes them
slosh. Tune it all in the `[feel]` section of `vessels.toml`.

### Pressure

A vessel is sealed when part of its inside can only reach the outside air
through solids: a cork in its neck, a stopper or a shut valve (C in the sandbox), or a
closed shape. The sealed part's pressure is its gas over its room: an air cell
counts 1 and a gas cell its `gas_expansion` (steam 10), each times its
absolute temperature over the room's. So heating a corked vial raises its
pressure, boiling water in it raises it fast, and under pressure liquids boil
later (`[pressure] boil_shift`). When the overpressure passes the weakest
stopper's `burst_pressure` (cork 1.5 atm) the stopper pops out as a rigid
body and the contents spray after it; if the walls are weaker (glass 3 atm,
less when hot) the vessel bursts, and its `shatter_into` (glass shards) flies
out. A sandbox gauge over each sealed vessel shows how close it is. The
Pressure bench scenario shows all three cases side by side.

A valve lets gas, liquid and air through by the difference in pressure and by
gravity, up to what its setting allows, so an open one can save a vessel that
would have burst. `get_vessel_info` gives its setting (`valve`), what goes through
it (`valve_flow`) and where it comes out (`outlet`, `outlet_dir`), which is where
fluid and gas lines connect.

### Fluid and gas lines

A line is a see-through tube two cells wide that hangs like a rope behind the
simulation and touches nothing. It holds real cells, so mixtures, heat and
reactions go on inside. They move by the difference in pressure between its ends
and by the weight of what is in it, slowed by thick liquids and by how far the
valve or tap is open. So water siphons, steam goes where the pressure is lower,
and a flask clamped on its head drains (its valve lets air in). A line comes off
when its vessel is pulled away, lifted, stowed or broken.

What can go wrong, how it looks, and what helps:

| Fault | Looks like | Fix |
| --- | --- | --- |
| Clogged with grains (they settle in sags, at bends and on slow climbs) | A rust-colored lump with the grains in it, contents piled up on one side, an empty tube on the other | Hold it and shake; or dissolve them; or enough pressure (`blow`) shoots them through |
| Frozen or set solid | A pale lump where it is coldest | Warm the air around the tube |
| Too much pressure | The tube swells and turns red, the brass end rattles; from 60% of what an end holds (`hold`) it works loose, then blows off and whips about | Shut the valve or take away the heat, or keep clicking the end on; afterwards drag it back on |
| Leaking | The brass sits askew and drips or puffs | Click it to push it on |
| Running the wrong way | Bands in the tube drift with the flow, so clear gas shows too | One-way valve (C), or raise an end |

Pointing at a line shows it through whatever is in front of it and names the
fault. Tune lines in `[lines]` in `vessels.toml`. Events for sounds: `line_clog`,
`line_clear`, `line_rattle`, `line_pop`, `line_leak`, `line_on`, `line_off`. Ten
long full lines cost about 1 ms per tick.

### Air

The open air is a coarse grid (one air cell per 4 x 4 cells) of pressure and
wind over everything that is not solid, liquid, a body or a sealed vessel's
inside. Pressure spreads as a wave and blows from high to low; hot air rises
and draws cooler air in behind it, so a fire makes a plume; the wind carries
itself, the air's heat, gases, smoke and fire, and once it is strong enough
powders and liquids; pressure fronts and wind push bodies. A sealed vessel
holds against the air around it rather than a fixed one atmosphere: a blast
outside can crush a sealed vial (walls hold 1.5 times more that way round),
and what a popped stopper or a burst lets out puffs into the room.
Substances with `explosive` (blastpowder 12) detonate: they burn without air,
set off everything within a few cells, and leave that much overpressure in
the air, which throws loose cells and kicks bodies at once and then rolls on
as a wave. Still air sleeps chunk by chunk, so a calm room costs nothing; a
whole stirred-up ring costs about 2 ms per tick. Tune it in `[air]` in
`vessels.toml`. Hooks: `air_puff` and `vessel_implode` events, the air's
pressure and wind under the mouse, and `SimWorld.get_air_image` for effects
(heat shimmer, mist that blows about) and a wind sound (`air_max_wind`,
`air_wind_energy` in the stats).

### Breaking and sagging

A vessel whose wall material has a `shatter_speed` (glass: 7 cells per tick,
about a fall from the top of the screen) breaks into rigid shards when it
hits something that hard, and a burst vessel always does. The wall is split
into Voronoi cells, small near the hit and big further away; every piece big
enough becomes its own Box2D body (a beaker's bottom still holds its puddle),
the rest becomes `shatter_into` (glass shards), and stoppers fall out whole.
Shards are ordinary vessels: grab them, burn them, float them. Above 70% of
its melting point a wall with `sag` > 0 softens and its top slumps down and
sideways in the vessel's own frame, so a glass in a fire droops before it
melts.

### Chunks

Rocks, logs, lumps of salt: rigid bodies made of substances, for knocking
about now and grinding in a mortar later. A brush stroke would start to fall
while it is still being drawn, so chunks are drawn into a ghost layer first
(B) or placed whole from the palette (objects of kind chunk), and become one body at once.
Under the hood a chunk is the same thing as a glass shard: a vessel whose
every pixel is wall, each pixel keeping its own substance (a geode is a stone
shell around salt). So chunks fall, tumble, float by density, burn, melt and
corrode pixel by pixel, and a chunk cut in two becomes two bodies. L turns a
painted solid into a chunk (refused for anything over 4096 cells, so the
floor stays put). Powder pixels in a chunk stay put while it is a chunk.
