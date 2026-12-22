# Test bench scenarios

Each scenario is a TOML file plus a PNG, drawn at 1 pixel = 1 cell. The bench
is 256 x 128 cells; a smaller picture sits on the bench floor. Edit the PNG in
any paint program and restart the scenario (R) to see it.

```toml
name = "Pour"            # shown in the scenario menu
order = 1                # menu position
description = "..."      # shown under the bench
image = "pour.png"       # defaults to <file name>.png
slot_b = "water"         # default second substance, if the scenario uses one

[legend]                 # pixel color -> substance
"#808080" = "stone"
"#ff00ff" = "slot_a"     # the substance being designed
"#00ffff" = "slot_b"     # the second substance (picked next to the scenario menu)

[[spout]]                # paints a substance every tick for a while
substance = "slot_a"
x = 70
y = 4
radius = 1
ticks = 420              # how long it runs
every = 1                # paint every n ticks

[[vessel]]               # a vessel from vessels.toml, placed before the picture
type = "round flask"
x = 128
y = 76
fill = "slot_a"          # optional contents
level = 0.55             # how full, 0..1
stopper = "cork"         # optional: plug its mouth with this (after filling)

[[object]]               # an object from the object library (data/objects), by name
name = "mortar"
x = 128
y = 110

[[lump]]                 # a rigid oval lump of a substance, for tools to work on
substance = "slot_a"
x = 128
y = 100
w = 12
h = 10

[[hand]]                 # an object held and moved by a scripted hand
name = "pestle"
x = 128
y = 50
motion = "grind"         # grind: pressed down onto the work, swept back and forth;
                         # press: screwed down onto the work over `period` ticks
depth = 8                # how far past the work the hand pushes (harder press)
sweep = 6                # grind: cells either side
period = 40              # grind: ticks per sweep; press: ticks to screw down
start = 60               # tick the hand takes hold
```

"Save as scenario" in the designer writes a new pair of files from whatever
is on the bench; edit them like any other.

Transparent pixels and colors missing from the legend are left empty. The
picture paints around vessel walls, never over them.
