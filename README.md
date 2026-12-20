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
| `game/data/vessels.toml` | Vessel types and how vessels feel (follow, sloshing, tilt, friction, buoyancy). Hot-reloaded. |
| `game/vessels/` | Vessel masks: white pixels = glass wall. Placeholder shapes. |
| `game/data/chunks/` | Premade rigid chunks for the stamp tool: PNGs plus `chunks.toml` (a color legend). Programmer art. |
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
F1 is the sandbox, F2 the substance designer.

On Linux or macOS the same commands work without the `-G` and `-A` flags.

### Rebuilding while the editor is open

The extension is marked reloadable, so rebuilding while Godot is open usually
picks up the new DLL. If Windows reports the DLL is locked, close the running
game (not the editor) and build again.

## Sandbox controls

| Input | Action |
| --- | --- |
| Left mouse | Paint the selected material (or heat / cool) |
| Left mouse on a vessel | Grab it: drag to carry or swirl, release to drop |
| Mouse wheel / Q, E while holding | Tilt the held vessel (pour) |
| 1 to 9 | Spawn a vessel type at the mouse (order from `vessels.toml`) |
| Delete | Remove the vessel under the mouse (its contents spill) |
| C / Shift+C | Cork the vessel under the mouse / stopper it with stone (only the glass can give) |
| B | Draw a chunk: the brush paints a ghost with the selected solid or powder (switch substances mid-way to mix them, right mouse erases ghost cells); releasing the left mouse drops it as one rigid body. Hold Ctrl to keep adding over several strokes, then Enter |
| G / Shift+G | Stamp premade chunks (`data/chunks/`): G again or the wheel picks, Q / E turn, click places |
| L | Loosen: the solid under the mouse and all of the same substance touching it becomes a rigid body and falls |
| Esc | Leave chunk drawing or stamping |
| Shift + left mouse | Paint only into empty cells |
| Right mouse | Erase |
| Mouse wheel | Brush size (when not holding a vessel) |
| Middle mouse | Pick the substance under the mouse into the brush and open it in the designer |
| A / D or arrows | Pan around the ring (it wraps) |
| W / S | Pan up and down |
| Space | Pause |
| . | Step one tick (pauses) |
| O | Cycle overlay: none, temperature, chunk activity |
| R | Reload vessels.toml (substances reload by themselves) |
| F1 / F2 | Switch between the sandbox and the substance designer |
| X | Reset the world |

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

A vessel is a PNG mask drawn at 1 pixel = 1 cell: opaque white is wall,
transparent is nothing. The inside (what gets carried) is found automatically
as every cell with wall to its left, right and below it; paint it opaque blue
for shapes where that guess is wrong. Keep walls 2 pixels thick. Add a
`[[vessel]]` entry in `game/data/vessels.toml` pointing at the mask.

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
through solids: a cork in its neck (C in the sandbox), a stone stopper, or a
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
(B) or stamped whole from `data/chunks/` (G), and become one body at once.
Under the hood a chunk is the same thing as a glass shard: a vessel whose
every pixel is wall, each pixel keeping its own substance (a geode is a stone
shell around salt). So chunks fall, tumble, float by density, burn, melt and
corrode pixel by pixel, and a chunk cut in two becomes two bodies. L turns a
painted solid into a chunk (refused for anything over 4096 cells, so the
floor stays put). Powder pixels in a chunk stay put while it is a chunk.
