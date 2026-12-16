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
| `game/data/materials.toml` | Materials and reactions. Hot-reloaded while the game runs. |
| `game/shaders/cells.gdshader` | Turns cell data into color (placeholder look). |
| `extern/` | `godot-cpp` (submodule) and `toml++` (vendored, MIT). |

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

Then open `game/project.godot` in Godot and press F5.

On Linux or macOS the same commands work without the `-G` and `-A` flags.

### Rebuilding while the editor is open

The extension is marked reloadable, so rebuilding while Godot is open usually
picks up the new DLL. If Windows reports the DLL is locked, close the running
game (not the editor) and build again.

## Sandbox controls

| Input | Action |
| --- | --- |
| Left mouse | Paint the selected material (or heat / cool) |
| Shift + left mouse | Paint only into empty cells |
| Right mouse | Erase |
| Mouse wheel | Brush size |
| A / D or arrows | Pan around the ring (it wraps) |
| W / S | Pan up and down |
| Space | Pause |
| . | Step one tick (pauses) |
| O | Cycle overlay: none, temperature, chunk activity |
| R | Reload materials (also automatic when the file changes) |
| X | Reset the world |

## Making substances

Everything about a material is data in `game/data/materials.toml`: phase,
density, viscosity, heat, melting, boiling, burning, lifetime, colors and
essences. Reactions are rules of the form "a next to b becomes a_into and
b_into". Save the file while the sandbox runs and it reloads. Errors show in red
in the top-left corner.

Add new materials at the end of the file: cells store material ids by position.

## Tests

`alx_tests` runs scripted experiments (sand piles, oil floats on water, salt
dissolves, sealed oil does not burn, the ring wraps, results are identical on
any thread count) and a small benchmark. Add a test whenever you add a rule you
care about, so later changes cannot silently break it.

## Art and audio

All visuals and sounds in this repo are placeholders. The list of real assets
to make lives in [Alchemixel art and audio asset list](https://claude.ai/artifact/3bXLYzN5gjy8R6hD93R3RS).
