class_name SubstanceSchema
extends RefCounted
## Every field a substance file can hold: its type, default, range, the card
## it shows on in the designer and a one-line explanation. The designer builds
## its inspector from this list and writes files in this order, so adding an
## engine feature means adding its fields here (and to the C++ loader in
## sim/src/material.cpp, which owns the real defaults).
##
## Types: float, int, bool, phase, temp (an optional threshold: null = never),
## material (another substance's name, "" = none), essences, colors, text.

const PHASES := ["solid", "powder", "liquid", "gas"]

## The cards of the Behavior tab, in order. A field's "phases" limits where it
## is shown (and so where it matters).
const BEHAVIOR_CARDS := ["Phase", "Flow", "Heat", "State changes", "Burning", "Lifetime", "Essences"]
const LOOK_CARDS := ["Colors", "Label"]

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

	{key = "lifetime", label = "lifetime (ticks)", card = "Lifetime", type = "int", default = 0, min = 0, max = 255,
		help = "Ticks until it decays. 0 = lives forever. 60 ticks is one second."},
	{key = "decay_into", label = "decays into", card = "Lifetime", type = "material", default = "",
		help = "What it turns into when its lifetime runs out. None = air."},

	{key = "essences", label = "essences", card = "Essences", type = "essences", default = [0, 0, 0, 0],
		help = "The essence values a fresh cell carries, 0 to 255 each."},

	{key = "colors", label = "colors", card = "Colors", type = "colors", default = [],
		help = "1 to 4 colors, picked per cell for variation. Alpha shows the background through."},
	{key = "glow", label = "glow", card = "Colors", type = "float", default = 0.0, min = 0.0, max = 1.0,
		help = "0 to 1: how much it lights itself (and flickers)."},
	{key = "palette_lock", label = "lock to palette", card = "Colors", type = "bool", default = false,
		help = "Snap this substance's colors to the project palette. Stored now; takes effect with the look layers."},

	{key = "label", label = "label", card = "Label", type = "text", default = "",
		help = "A flavor line for its bottle label in the game."},
]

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
		_:
			return str(v)


static func is_default(key: String, v: Variant) -> bool:
	var f := field(key)
	if f.is_empty():
		return false
	if v == null:
		return true
	if f.type == "material" or f.type == "text":
		return str(v) == ""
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
