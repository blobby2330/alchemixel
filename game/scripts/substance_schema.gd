class_name SubstanceSchema
extends RefCounted
## Every field a substance file can hold: its type, default, range, the card
## it shows on in the designer and a one-line explanation. The designer builds
## its inspector from this list and writes files in this order, so adding an
## engine feature means adding its fields here (and to the C++ loader in
## sim/src/material.cpp, which owns the real defaults).
##
## Types: float, int, bool, phase, temp (an optional threshold: null = never),
## material (another substance's name, "" = none), essences, colors, color
## (one "#rrggbb", "" = off), choice (one of `options`), text.

const PHASES := ["solid", "powder", "liquid", "gas"]

## The cards of the Behavior tab, in order. A field's "phases" limits where it
## is shown (and so where it matters).
const BEHAVIOR_CARDS := ["Phase", "Flow", "Sticking", "Clumping", "Heat", "State changes", "Burning", "Corrosion", "Pressure", "Tools", "Lifetime", "Essences"]
const LOOK_CARDS := ["Palette", "Grain", "Surface", "Depth", "Glow", "Heat response", "Sparkle", "Mixture", "Relief", "Label"]
const SOUND_CARDS := ["Voice"]
const GRAINS := ["speckle", "blotches", "strata", "veins", "stripes"]
## Sound families for the audio system to come (procedural, chip-style, driven
## by sim events: pouring, landing, splashing, burning, boiling, reacting).
## Only tags for now; the Sound tab's Play button gives a rough preview.
const SOUNDS := ["none", "grains", "pebbles", "splash", "goo", "hiss", "crackle", "sizzle", "glass", "stone", "wood", "metal", "bubble", "chime"]
const GRAIN_STICKS := ["cells", "world"]

const FIELDS: Array[Dictionary] = [
	{key = "phase", label = "phase", card = "Phase", type = "phase", default = "solid",
		help = "Solid stays put, powder piles up, liquid flows and levels out, gas drifts and spreads."},
	{key = "density", label = "density", card = "Phase", type = "float", default = 0.0, min = 0.1, max = 5000.0, exp = true,
		help = "Heavier sinks through lighter liquids and gases, and the bigger the difference the faster. Air is 1.2, water 1000."},

	{key = "viscosity", label = "viscosity", card = "Flow", type = "float", default = 0.0, min = 0.0, max = 1.0,
		phases = ["liquid"], help = "0 to 1: how often a liquid skips flowing sideways. Honey is 0.9."},
	{key = "dispersion", label = "dispersion", card = "Flow", type = "int", default = 1, min = 1, max = 16,
		phases = ["liquid", "gas"], help = "How many cells a liquid or gas can flow sideways in one tick. Higher levels out faster."},

	{key = "conductivity", label = "conductivity", card = "Heat", type = "float", default = 0.1, min = 0.0, max = 1.0,
		help = "0 to 1: how quickly heat passes through it."},
	{key = "heat_capacity", label = "heat capacity", card = "Heat", type = "float", default = 1.0, min = 1.0, max = 20.0,
		help = "How much heat it takes to change its temperature. Higher warms and cools slower."},
	{key = "spawn_temp", label = "spawn temp", card = "Heat", type = "float", default = 20.0, min = -100.0, max = 2000.0, step = 1.0,
		help = "Temperature in degrees C when it is painted or created."},
	{key = "fixed_temp", label = "holds spawn temp", card = "Heat", type = "bool", default = false,
		help = "Keeps its spawn temperature no matter what touches it (fire, hot plates)."},

	{key = "melt_above", label = "melts above", card = "State changes", type = "temp", default = null, min = -100.0, max = 3000.0,
		phases = ["solid", "powder"], help = "Turns into the melt target above this temperature."},
	{key = "melt_into", label = "melts into", card = "State changes", type = "material", default = "",
		phases = ["solid", "powder"], help = "What it melts into."},
	{key = "boil_above", label = "boils above", card = "State changes", type = "temp", default = null, min = -100.0, max = 3000.0,
		phases = ["liquid"], help = "Turns into the boil target above this temperature."},
	{key = "boil_into", label = "boils into", card = "State changes", type = "material", default = "",
		phases = ["liquid"], help = "What it boils into."},
	{key = "freeze_below", label = "freezes below", card = "State changes", type = "temp", default = null, min = -200.0, max = 3000.0,
		phases = ["liquid"], help = "Turns into the freeze target below this temperature."},
	{key = "freeze_into", label = "freezes into", card = "State changes", type = "material", default = "",
		phases = ["liquid"], help = "What it freezes into."},
	{key = "condense_below", label = "condenses below", card = "State changes", type = "temp", default = null, min = -200.0, max = 3000.0,
		phases = ["gas"], help = "Turns into the condense target below this temperature."},
	{key = "condense_into", label = "condenses into", card = "State changes", type = "material", default = "",
		phases = ["gas"], help = "What it condenses into."},
	{key = "condense_chance", label = "condense chance", card = "State changes", type = "float", default = 1.0, min = 0.0, max = 1.0,
		phases = ["gas"], help = "Chance per tick that it condenses once cold enough. Low values let bubbles survive a trip through cool water."},

	{key = "ignite_above", label = "ignites above", card = "Burning", type = "temp", default = null, min = 0.0, max = 3000.0,
		help = "Catches fire above this temperature, if air touches it. Off = not flammable."},
	{key = "burn_into", label = "burns into", card = "Burning", type = "material", default = "",
		help = "What is left when it has burnt out. None = nothing."},
	{key = "burn_duration", label = "fuel (ticks)", card = "Burning", type = "int", default = 0, min = 0, max = 255,
		help = "How many ticks of fuel each cell holds."},
	{key = "burn_temp", label = "burn temp", card = "Burning", type = "float", default = 0.0, min = 0.0, max = 3000.0, step = 1.0,
		help = "The temperature a burning cell holds."},

	{key = "stickiness", label = "stickiness", card = "Sticking", type = "float", default = 0.0, min = 0.0, max = 1.0,
		phases = ["powder", "liquid"], help = "0 to 1: chance per tick that it holds still against a solid. Honey creeps down glass; 1 hangs forever."},
	{key = "slick", label = "slick", card = "Sticking", type = "float", default = 0.0, min = 0.0, max = 1.0,
		phases = ["solid"], help = "0 to 1, on solids: how little sticks to it. Sticky things hold with stickiness x (1 - slick). Ice is slick."},

	{key = "clumping", label = "clumping", card = "Clumping", type = "float", default = 0.0, min = 0.0, max = 1.0,
		phases = ["powder"], help = "0 to 1: how well resting grains hold together. Steep piles, lumps and overhangs; 1 stands in towers. Moving grains still fall."},
	{key = "wet_clumping", label = "when wet", card = "Clumping", type = "float", default = 0.0, min = 0.0, max = 1.0,
		phases = ["powder"], help = "Clumping while it touches a liquid, when higher than the dry value. Wet sand builds castles."},

	{key = "corrosion", label = "corrosion", card = "Corrosion", type = "float", default = 0.0, min = 0.0, max = 1.0,
		help = "0 to 1: how fast it eats the solids and powders it touches. 1 eats an unprotected neighbor about every 10 ticks."},
	{key = "corrosion_cost", label = "used up per bite", card = "Corrosion", type = "float", default = 0.0, min = 0.0, max = 1.0,
		help = "Chance it is spent each time it eats something. 0 = eats forever."},
	{key = "spent_into", label = "spent into", card = "Corrosion", type = "material", default = "",
		help = "What it becomes when it is spent. None = air."},
	{key = "corrosion_resistance", label = "resistance", card = "Corrosion", type = "float", default = 0.0, min = 0.0, max = 1.0,
		phases = ["solid", "powder"], help = "0 to 1: how well it stands up to corrosive things. 1 is never eaten (glass, so acid can be kept in a flask)."},
	{key = "corroded_into", label = "eaten into", card = "Corrosion", type = "material", default = "",
		phases = ["solid", "powder"], help = "What is left when something corrodes it. None = air (rust, sludge...)."},

	{key = "gas_expansion", label = "expansion", card = "Pressure", type = "float", default = 1.0, min = 0.0, max = 100.0,
		phases = ["gas"], help = "How many cells of air one cell of it is worth in a sealed vessel. Steam is 6: boiling water in a stoppered flask builds pressure fast. Hotter gas presses harder."},
	{key = "burst_pressure", label = "holds (atm)", card = "Pressure", type = "float", default = 0.0, min = 0.0, max = 50.0,
		phases = ["solid"], help = "Overpressure (atm above the room) it holds back as a stopper or a vessel wall before it gives: a cork pops out, glass bursts. Weaker when hot. 0 = never gives."},
	{key = "fizz", label = "fizz", card = "Pressure", type = "float", default = 0.0, min = 0.0, max = 1.0,
		phases = ["liquid"], help = "0 to 1: how much gas shaking it lets loose in a sealed vessel. Shake a corked vial of it and the pressure builds until the cork pops. Moonwater is 0.5."},
	{key = "explosive", label = "explosive (atm)", card = "Pressure", type = "float", default = 0.0, min = 0.0, max = 100.0,
		help = "How hard it bangs when it burns away or reacts into something else: the overpressure a patch of it 4 cells across leaves in the open air. Blastpowder is 12. The bang throws powders and knocks vessels over. 0 = no bang."},
	{key = "shatter_into", label = "shatters into", card = "Pressure", type = "material", default = "",
		phases = ["solid"], help = "What the bits of it too small to be shards become when it shatters (glass shards). None = nothing."},
	{key = "shatter_speed", label = "shatters at", card = "Pressure", type = "float", default = 0.0, min = 0.0, max = 30.0,
		phases = ["solid"], help = "Cells per tick: a vessel (or chunk) of it breaks into rigid shards when it hits something this fast. A drop from a shelf is about 6. 0 = never shatters."},
	{key = "sag", label = "sag when hot", card = "Pressure", type = "float", default = 0.0, min = 0.0, max = 1.0,
		phases = ["solid"], help = "0 to 1: how fast vessel walls of it slump under their own weight once hotter than 70% of the melting point. Glass sags in a fire before it melts."},

	{key = "hardness", label = "hardness", card = "Tools", type = "float", default = 3.0, min = 0.0, max = 10.0,
		phases = ["solid", "powder"], help = "0 to 10: a held tool only grinds, squeezes or cracks what is no harder than itself. Stone 6, glass 5, wood 3, salt 2.5, wax 1. Harder things also take longer to grind."},
	{key = "grind_into", label = "grinds into", card = "Tools", type = "material", default = "",
		phases = ["solid", "powder"], help = "What a tool rubbing or pressing on it wears it into, a pixel at a time (stone into grit, wood into sawdust, glass shards into glass dust). Powder pixels of a lump come loose without it."},
	{key = "squeeze_into", label = "squeezes into", card = "Tools", type = "material", default = "",
		phases = ["solid", "powder"], help = "The liquid a tool pressing hard on it squeezes out (herbs give herb juice). Needs an empty cell next to it for the juice."},
	{key = "squeeze_left", label = "leaves behind", card = "Tools", type = "material", default = "",
		phases = ["solid", "powder"], help = "What a squeezed cell becomes (herbs leave pulp). None = the cell turns into the juice itself."},

	{key = "lifetime", label = "lifetime (ticks)", card = "Lifetime", type = "int", default = 0, min = 0, max = 255,
		help = "Ticks until it decays. 0 = lives forever. 60 ticks is one second."},
	{key = "decay_into", label = "decays into", card = "Lifetime", type = "material", default = "",
		help = "What it turns into when its lifetime runs out. None = air."},

	{key = "essences", label = "essences", card = "Essences", type = "essences", default = [0, 0, 0, 0],
		help = "The essence values a fresh cell carries, 0 to 255 each."},

	{key = "colors", label = "ramp", card = "Palette", type = "colors", default = [],
		help = "1 to 8 colors, dark to light. Every other layer picks steps on this ramp. Alpha shows the background through."},
	{key = "palette_lock", label = "lock to palette", card = "Palette", type = "bool", default = false,
		help = "Snap the ramp to the nearest colors of the project palette (data/palette.toml). Per substance: others keep their own colors."},
	{key = "quantize", label = "quantize", card = "Palette", type = "bool", default = false,
		help = "Snap the final color (after glow, heat and tint) back onto the ramp, so even incandescence stays on palette."},

	{key = "grain", label = "grain", card = "Grain", type = "choice", options = GRAINS, default = "speckle",
		help = "How cells pick their ramp step: speckle (random per cell), blotches, strata (bands), veins, stripes."},
	{key = "grain_scale", label = "scale", card = "Grain", type = "int", default = 6, min = 1, max = 32,
		help = "Size of the pattern in cells (for patterns stuck to cells: how many bands)."},
	{key = "grain_sticks", label = "sticks to", card = "Grain", type = "choice", options = GRAIN_STICKS, default = "cells",
		help = "cells: the pattern travels with the cells (sand keeps its speckles as it slides). world: the pattern is fixed in place and the substance moves through it (the classic flowing-liquid look)."},

	{key = "top_highlight", label = "top highlight", card = "Surface", type = "int", default = 0, min = 0, max = 4,
		help = "Ramp steps lighter where nothing of itself sits above: a meniscus on liquids, a crust on piles."},
	{key = "edge_darken", label = "edge darken", card = "Surface", type = "int", default = 0, min = 0, max = 4,
		help = "Ramp steps darker where it touches something else."},
	{key = "outline", label = "outline", card = "Surface", type = "bool", default = false,
		help = "Draw its border cells in the darkest ramp step."},

	{key = "depth_darken", label = "depth darken", card = "Depth", type = "int", default = 0, min = 0, max = 4,
		help = "Up to this many ramp steps darker the deeper a cell sits under more of itself. Makes a full beaker read as deep."},
	{key = "depth_cells", label = "full depth at", card = "Depth", type = "int", default = 8, min = 1, max = 16,
		help = "How many cells deep it takes to reach the full darkening."},

	{key = "glow", label = "glow", card = "Glow", type = "float", default = 0.0, min = 0.0, max = 1.0,
		help = "0 to 1: how much it lights itself. Glowing cells also ignore incandescence."},
	{key = "flicker", label = "flicker", card = "Glow", type = "float", default = 1.0, min = 0.0, max = 3.0,
		help = "How strongly the glow flickers. 0 = steady."},
	{key = "flicker_speed", label = "flicker speed", card = "Glow", type = "float", default = 1.1, min = 0.1, max = 20.0,
		help = "Flickers per second."},
	{key = "glow_color", label = "light color", card = "Glow", type = "color", default = "",
		help = "The color its glow leans toward, and later the color of the light it casts. Off = its own ramp."},

	{key = "incandescent", label = "glows when hot", card = "Heat response", type = "bool", default = true,
		help = "Turns red, then yellow-white, when hot."},
	{key = "incandescent_from", label = "from", card = "Heat response", type = "float", default = 450.0, min = 0.0, max = 1500.0, step = 1.0,
		help = "Temperature where it starts to glow."},
	{key = "frost_below", label = "frost below", card = "Heat response", type = "temp", default = null, min = -50.0, max = 100.0,
		help = "Below this temperature it gets a pale frosty tint."},
	{key = "shimmer_above", label = "shimmer above", card = "Heat response", type = "temp", default = null, min = 0.0, max = 1500.0,
		help = "Above this temperature it shimmers like hot air."},

	{key = "sparkle", label = "sparkle", card = "Sparkle", type = "float", default = 0.0, min = 0.0, max = 1.0,
		help = "Cells now and then flash the lightest ramp step: salt, glitter, mystic dusts."},
	{key = "bubbles", label = "bubbles", card = "Sparkle", type = "float", default = 0.0, min = 0.0, max = 1.0,
		phases = ["liquid"], help = "Single-pixel highlights rising inside the liquid. Purely visual."},

	{key = "essence_tint", label = "essence tint", card = "Mixture", type = "float", default = 0.0, min = 0.0, max = 1.0,
		help = "How much each cell's essences pull its color toward the essence colors (data/essences.toml), so a brew shows what is in it."},

	{key = "relief", label = "relief", card = "Relief", type = "float", default = 0.0, min = 0.0, max = 1.0,
		help = "Experimental: fakes a height from the ramp step and lights it from the top left. For trying out a lit look."},

	{key = "label", label = "label", card = "Label", type = "text", default = "",
		help = "A flavor line for its bottle label in the game."},

	{key = "sound", label = "sound", card = "Voice", type = "choice", options = SOUNDS, default = "none",
		help = "What it sounds like when it pours, lands, splashes or breaks. A tag for the audio system to come."},
	{key = "sound_pitch", label = "pitch", card = "Voice", type = "float", default = 1.0, min = 0.25, max = 4.0, exp = true,
		help = "Higher for small, light things; lower for heavy ones. 1 = the family's usual pitch."},
	{key = "sound_loudness", label = "loudness", card = "Voice", type = "float", default = 0.5, min = 0.0, max = 1.0,
		help = "How loud it is compared with other substances. Quiet things (smoke) near 0."},
	{key = "sound_roughness", label = "roughness", card = "Voice", type = "float", default = 0.5, min = 0.0, max = 1.0,
		help = "0 = clean and tonal, 1 = noisy and gritty."},
]

## The fields of one reaction in reactions.toml, in file order. Material
## fields name substances; "" means none (for a_into / b_into: unchanged).
const REACTION_FIELDS: Array[Dictionary] = [
	{key = "name", label = "name", type = "text", default = "", help = "A name for the reaction, for you."},
	{key = "a", label = "a", type = "material", default = "", help = "The substance this reaction belongs to."},
	{key = "b", label = "touching", type = "material", default = "", help = "What a must touch (one of its four neighbors)."},
	{key = "a_into", label = "a becomes", type = "material", default = "", help = "What a turns into. None = a stays as it is."},
	{key = "b_into", label = "b becomes", type = "material", default = "", help = "What b turns into. None = b stays as it is. Pick empty to make it vanish."},
	{key = "chance", label = "chance / tick", type = "float", default = 1.0, min = 0.0, max = 1.0, help = "Chance per tick, per contact."},
	{key = "heat", label = "heat", type = "float", default = 0.0, min = -2000.0, max = 2000.0, step = 1.0, help = "Degrees added to both cells (negative cools)."},
	{key = "min_temp", label = "only above", type = "temp", default = null, min = -100.0, max = 3000.0, help = "a must be hotter than this."},
	{key = "max_temp", label = "only below", type = "temp", default = null, min = -100.0, max = 3000.0, help = "a must be colder than this."},
	{key = "catalyst", label = "catalyst", type = "material", default = "", help = "Must touch a or b for the reaction to happen, and is not used up."},
	{key = "essence", label = "needs essence", type = "essence", default = -1, help = "Only if a carries enough of this essence."},
	{key = "essence_min", label = "at least", type = "int", default = 0, min = 0, max = 255, help = "How much of that essence a needs."},
	{key = "byproduct", label = "byproduct", type = "material", default = "", help = "Spawned in an empty cell next to a or b (a puff of gas, a spark)."},
]

## The keys of a reaction that name substances.
const REACTION_MATERIAL_KEYS := ["a", "b", "a_into", "b_into", "catalyst", "byproduct"]


static func reaction_field(key: String) -> Dictionary:
	for f in REACTION_FIELDS:
		if f.key == key:
			return f
	return {}


## Keys every file has, written first and never omitted.
const HEADER_KEYS := ["name", "id"]


static func field(key: String) -> Dictionary:
	for f in FIELDS:
		if f.key == key:
			return f
	return {}


static func default_of(key: String) -> Variant:
	var f := field(key)
	if f.is_empty():
		return null
	var d: Variant = f.default
	return d.duplicate() if d is Array else d


static func shown_for(f: Dictionary, phase: String) -> bool:
	return not f.has("phases") or phase in f.phases


## Coerces a value read from a file (or typed in) to the field's type, so
## int/float mix-ups never make an unchanged substance look edited.
static func normalize(key: String, v: Variant) -> Variant:
	var f := field(key)
	if f.is_empty() or v == null:
		return v
	match f.type:
		"float", "temp":
			return float(v)
		"int":
			return int(v)
		"bool":
			return bool(v)
		"essences":
			var out := [0, 0, 0, 0]
			if v is Array:
				for i in mini(4, v.size()):
					out[i] = clampi(int(v[i]), 0, 255)
			return out
		"colors":
			var c: Array = []
			if v is Array:
				for s in v:
					c.append(str(s))
			return c
		"choice":
			var sv := str(v)
			return sv if sv in f.options else f.default
		_:
			return str(v)


static func is_default(key: String, v: Variant) -> bool:
	var f := field(key)
	if f.is_empty():
		return false
	if v == null:
		return true
	if f.type == "material" or f.type == "text" or f.type == "color":
		return str(v) == ""
	if typeof(v) in [TYPE_INT, TYPE_FLOAT] and typeof(f.default) in [TYPE_INT, TYPE_FLOAT]:
		return is_equal_approx(float(v), float(f.default))
	return v == f.default


# ------------------------------------------------------------------ TOML out

## One substance as file text, fields in schema order, defaults left out.
## Keys the schema does not know are kept, at the end.
static func to_toml(sub: Dictionary) -> String:
	var lines: PackedStringArray = []
	lines.append("name = %s" % _str(str(sub.get("name", ""))))
	lines.append("id = %d" % int(sub.get("id", 0)))
	var known := {"name": true, "id": true}
	for f in FIELDS:
		known[f.key] = true
		if not sub.has(f.key):
			continue
		var v: Variant = sub[f.key]
		if f.key != "phase" and is_default(f.key, v):
			continue
		if f.key == "phase" and str(sub.get("name", "")) == "empty":
			continue
		lines.append("%s = %s" % [f.key, value_to_toml(v)])
	for k in sub.keys():
		if not known.has(k):
			lines.append("%s = %s" % [k, value_to_toml(sub[k])])
	return "\n".join(lines) + "\n"


static func value_to_toml(v: Variant) -> String:
	match typeof(v):
		TYPE_BOOL:
			return "true" if v else "false"
		TYPE_INT:
			return str(v)
		TYPE_FLOAT:
			return num(v)
		TYPE_STRING, TYPE_STRING_NAME:
			return _str(str(v))
		TYPE_ARRAY, TYPE_PACKED_STRING_ARRAY:
			var parts: PackedStringArray = []
			for e in v:
				parts.append(value_to_toml(e))
			return "[" + ", ".join(parts) + "]"
		TYPE_DICTIONARY:
			var parts: PackedStringArray = []
			for k in v.keys():
				parts.append("%s = %s" % [k, value_to_toml(v[k])])
			return "{ " + ", ".join(parts) + " }"
	return _str(str(v))


## Short float text: whole numbers without a fraction, others to 4 places.
static func num(x: float) -> String:
	if is_equal_approx(x, roundf(x)) and absf(x) < 1e9:
		return str(int(roundf(x)))
	var s := "%.4f" % x
	s = s.rstrip("0")
	if s.ends_with("."):
		s += "0"
	return s


static func _str(s: String) -> String:
	return "\"" + s.replace("\\", "\\\\").replace("\"", "\\\"").replace("\n", "\\n") + "\""
