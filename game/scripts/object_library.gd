extends Node
## The object library (autoload "Objects"): vessels and solid ingredients made
## in the object editor (Devkit F3) and placed from the sandbox's palette.
##
## One TOML per object under data/objects/<category>/: its folder is its
## category. Cells are rows of characters, with a legend that names each
## substance and keeps its id, so an object can find a substance again after
## it was renamed. When a substance is deleted or changes phase, check() says
## so: the palette shows a warning badge and the editor offers to replace it.

signal changed

const DIR := "res://data/objects"
const INSIDE := 255 ## grid value of a vessel's inside cell; 0 is nothing, 1..n the legend
const KINDS := ["vessel", "chunk", "fixture"]
## The other layers an object of each kind can have cells on, next to `grid` (the
## one in the simulation). Each is a grid of the same size, under that key in
## the object and under [layers] in its file. A fixture's are drawn behind and
## in front of the simulation; a body's are drawn over it, "clamped" while a
## clamp holds it and "corked" while a stopper closes it.
const KIND_LAYERS := {vessel = ["clamped", "corked"], chunk = ["clamped"], fixture = ["back", "front"]}
const EXTRA_LAYERS := ["back", "front", "clamped", "corked"]
const CLAMP_GRIP := 12 ## cells between a connection point and the object that a clamp still holds (kMaxGrip in sim/src/clamp.cpp)
## A fixture's fittings: the working parts a player opens, turns and pulls.
## {kind, handle: Vector2i (where the hand takes it), part: Rect2i (the cells of
## the front layer that move with it), port: Rect2i (the cells of the
## simulation a tap fills or a drain empties), hinge ("left" / "right", doors),
## substance and id (what a tap gives), flow (cells per tick fully open), start
## (0 shut .. 1 open)}. Positions are cells of the grid.
const FITTINGS := {
	door = "A click swings it open or shut. Shut, nothing can be put down behind it.",
	tap = "Turned by circling the handle. Lets a substance out of its port.",
	drain = "A click pulls or drops the plug. Swallows the liquid and powder that reach its port.",
}
const FITTING_DEFAULTS := {kind = "door", handle = Vector2i.ZERO, part = Rect2i(), port = Rect2i(), hinge = "left",
	substance = "", id = -1, flow = 2.0, start = 0.0}
const EMPTY_CHAR := "."
const INSIDE_CHAR := "~"
const CHARS := "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
const THUMB := 48 ## palette thumbnails are at most this many pixels a side

enum Level { OK, WARN, ERROR }

## [{name, category, kind, w, h, grid: PackedByteArray, legend: [{substance, id}], path, error}]
## plus any of EXTRA_LAYERS (PackedByteArray like grid) it has cells on,
## clamp: true if a clamp can hold it (a fixture: if clamps can be fixed to its
## back layer), points: Array[Vector2i], the cells a clamp can take it by, and
## fittings (see FITTINGS).
var objects: Array = []
var error := "" ## the last load problem, "" if all is well

var _parser := SimWorld.new() ## only for parse_toml; never create()d
var _signature := ""
var _poll := 0.0
var _checks: Dictionary = {} ## path -> check() result, cleared when anything changes
var _thumbs: Dictionary = {} ## path -> ImageTexture


func _ready() -> void:
	reload()
	Substances.changed.connect(func(_o: Object) -> void: _invalidate())


func _process(delta: float) -> void:
	_poll += delta
	if _poll < 1.0:
		return
	_poll = 0.0
	if _dir_signature() != _signature:
		reload()


# ------------------------------------------------------------------ reading

func reload() -> void:
	objects.clear()
	error = ""
	for path in _files():
		var o := parse(FileAccess.get_file_as_string(path), path)
		if not str(o.error).is_empty():
			error = "%s: %s" % [path.get_file(), o.error]
			push_warning("objects: " + error)
			if o.w == 0:
				continue
		objects.append(o)
	objects.sort_custom(func(a: Dictionary, b: Dictionary) -> bool:
		return a.category < b.category if a.category != b.category else str(a.name).naturalnocasecmp_to(b.name) < 0)
	_signature = _dir_signature()
	_invalidate()


func _files() -> PackedStringArray:
	var out: PackedStringArray = []
	var root := DirAccess.open(DIR)
	if root == null:
		return out
	var dirs := root.get_directories()
	dirs.sort()
	for d in dirs:
		var sub := DirAccess.open(DIR + "/" + d)
		if sub == null:
			continue
		var files := sub.get_files()
		files.sort()
		for f in files:
			if f.get_extension() == "toml":
				out.append(DIR + "/" + d + "/" + f)
	return out


func _dir_signature() -> String:
	var parts: PackedStringArray = []
	for p in _files():
		parts.append("%s@%d" % [p, FileAccess.get_modified_time(p)])
	return "|".join(parts)


## Reads one object file. On a problem, error is set (and w is 0 if nothing usable was read).
func parse(text: String, path: String = "") -> Dictionary:
	var o := {name = path.get_file().get_basename().replace("_", " "), category = path.get_base_dir().get_file(),
		kind = "chunk", w = 0, h = 0, grid = PackedByteArray(), legend = [],
		clamp = false, points = [] as Array[Vector2i], fittings = [], path = path, error = ""}
	var parsed := _parser.parse_toml(text)
	if not parsed.ok:
		o.error = str(parsed.error)
		return o
	var data: Dictionary = parsed.data
	o.name = str(data.get("name", o.name))
	o.kind = str(data.get("kind", "chunk"))
	if not o.kind in KINDS:
		o.error = "kind must be vessel, chunk or fixture, not " + o.kind
		o.kind = "chunk"
	o.clamp = bool(data.get("clamp", false))
	for p in data.get("points", []):
		if p is Array and p.size() == 2:
			o.points.append(Vector2i(int(p[0]), int(p[1])))
	for d in data.get("fitting", []):
		o.fittings.append(_read_fitting(d))
	var chars := {}
	var leg: Dictionary = data.get("legend", {})
	for ch in leg:
		var e: Variant = leg[ch]
		var entry := {substance = "", id = -1}
		if e is Dictionary:
			entry.substance = str(e.get("substance", ""))
			entry.id = int(e.get("id", -1))
		else:
			entry.substance = str(e)
		o.legend.append(entry)
		chars[str(ch)] = o.legend.size()
	var layer_rows := {grid = data.get("rows", [])}
	var extra: Dictionary = data.get("layers", {})
	for k in EXTRA_LAYERS:
		if extra.has(k):
			layer_rows[k] = extra[k]
	var h := 0
	var w := 0
	for k in layer_rows:
		h = maxi(h, layer_rows[k].size())
		for r in layer_rows[k]:
			w = maxi(w, str(r).length())
	if w == 0 or h == 0:
		o.error = "no rows"
		return o
	o.w = w
	o.h = h
	for k in layer_rows:
		o[k] = _parse_rows(o, layer_rows[k], chars)
	return o


func _read_fitting(d: Dictionary) -> Dictionary:
	var f := FITTING_DEFAULTS.duplicate()
	for k in f:
		if not d.has(k):
			continue
		var v: Variant = d[k]
		if f[k] is Vector2i:
			if v is Array and v.size() == 2:
				f[k] = Vector2i(int(v[0]), int(v[1]))
		elif f[k] is Rect2i:
			if v is Array and v.size() == 4:
				f[k] = Rect2i(int(v[0]), int(v[1]), maxi(0, int(v[2])), maxi(0, int(v[3])))
		else:
			f[k] = type_convert(v, typeof(f[k]))
	return f


func _append_fitting(lines: PackedStringArray, f: Dictionary) -> void:
	lines.append("")
	lines.append("[[fitting]]")
	for k in FITTING_DEFAULTS:
		var v: Variant = f[k]
		if k == "id":
			if not str(f.substance).is_empty():
				var id := _id_of(str(f.substance))
				lines.append("id = %d" % (id if id > 0 else int(v)))
		elif v is Vector2i:
			lines.append("%s = [%d, %d]" % [k, v.x, v.y])
		elif v is Rect2i:
			if v.has_area():
				lines.append("%s = [%d, %d, %d, %d]" % [k, v.position.x, v.position.y, v.size.x, v.size.y])
		elif k == "kind" or v != FITTING_DEFAULTS[k]:
			lines.append("%s = %s" % [k, _q(v) if v is String else String.num(v, 3)])


## One layer's rows as a grid of o.w x o.h legend values.
func _parse_rows(o: Dictionary, rows: Array, chars: Dictionary) -> PackedByteArray:
	var g := PackedByteArray()
	g.resize(o.w * o.h)
	for y in rows.size():
		var r := str(rows[y])
		for x in r.length():
			var ch := r[x]
			if ch == EMPTY_CHAR or ch == " ":
				continue
			if ch == INSIDE_CHAR:
				g[y * o.w + x] = INSIDE
			elif chars.has(ch):
				g[y * o.w + x] = chars[ch]
			else:
				o.error = "character %s (row %d) is not in the legend" % [ch, y + 1]
	return g


## The keys of the grids an object has: "grid", then its extra layers.
static func layer_keys(o: Dictionary) -> Array:
	return ["grid"] + EXTRA_LAYERS.filter(func(k: String) -> bool: return o.has(k))


# ------------------------------------------------------------------ writing

## The TOML text of an object (trimmed to what is drawn; unused legend entries dropped).
func to_toml(o: Dictionary) -> String:
	var t := trimmed(o)
	var used := {}
	for k in layer_keys(t):
		for v in t[k]:
			if v != 0 and v != INSIDE:
				used[v] = true
	var char_of := {}
	var taken := {}
	var keys := used.keys()
	keys.sort()
	for i in keys:
		var sub := str(t.legend[i - 1].substance)
		var ch := ""
		for c in [sub.left(1).to_lower(), sub.left(1).to_upper()]:
			if not c.is_empty() and CHARS.contains(c) and not taken.has(c):
				ch = c
				break
		if ch.is_empty():
			for c in CHARS:
				if not taken.has(c):
					ch = c
					break
		taken[ch] = true
		char_of[i] = ch
	var lines: PackedStringArray = [
		"# An object for the sandbox's palette, made in the object editor (Devkit F3).",
		"# Each character of rows is one cell: \".\" is nothing, \"~\" is inside (vessels",
		"# only: leave it out and the inside is found automatically), anything else",
		"# is a substance from [legend]. The id finds a renamed substance again.",
		"name = %s" % _q(t.name),
		"kind = %s" % _q(t.kind),
	]
	if t.get("clamp", false):
		lines.append("clamp = true # %s" % ("clamps can be fixed to its back layer" if t.kind == "fixture" else "a clamp can hold it by its points"))
	if not t.get("points", []).is_empty() and t.kind != "fixture":
		lines.append("points = [%s] # column and row in rows, from 0" % ", ".join(t.points.map(func(p: Vector2i) -> String: return "[%d, %d]" % [p.x, p.y])))
	_append_rows(lines, "rows", t, "grid", char_of)
	var extra := EXTRA_LAYERS.filter(func(k: String) -> bool: return t.has(k) and t[k].count(0) < t[k].size())
	if not extra.is_empty():
		lines.append("")
		if t.kind == "fixture":
			lines.append("# Drawn behind and in front of the simulation, over the same cells; nothing")
			lines.append("# collides with these.")
		else:
			lines.append("# Drawn over it only while a clamp holds it (clamped) or a stopper closes it")
			lines.append("# (corked); nothing collides with these.")
		lines.append("[layers]")
		for k in extra:
			_append_rows(lines, k, t, k, char_of)
	lines.append("")
	lines.append("[legend]")
	for i in keys:
		var e: Dictionary = t.legend[i - 1]
		var id := _id_of(str(e.substance))
		if id < 0:
			id = int(e.get("id", -1))
		lines.append("%s = { substance = %s, id = %d }" % [char_of[i], _q(str(e.substance)), id])
	if t.kind == "fixture" and not t.get("fittings", []).is_empty():
		lines.append("")
		lines.append("# Its working parts: the handle [column, row], the cells of the front layer that")
		lines.append("# move with it (part) and those of the simulation it fills or empties (port), as")
		lines.append("# [column, row, width, height].")
		for f in t.fittings:
			_append_fitting(lines, f)
	return "\n".join(lines) + "\n"


func _append_rows(lines: PackedStringArray, key: String, t: Dictionary, layer: String, char_of: Dictionary) -> void:
	lines.append("%s = [" % key)
	for y in t.h:
		var r := ""
		for x in t.w:
			var v: int = t[layer][y * t.w + x]
			r += EMPTY_CHAR if v == 0 else (INSIDE_CHAR if v == INSIDE else char_of[v])
		lines.append("\t\"%s\"," % r)
	lines.append("]")


func _q(s: String) -> String:
	return "\"%s\"" % s.replace("\\", "\\\\").replace("\"", "\\\"")


static func slug(s: String) -> String:
	var out := ""
	for c in s.strip_edges().to_lower():
		out += c if (c >= "a" and c <= "z") or (c >= "0" and c <= "9") or c == "_" or c == "-" else "_"
	return out.trim_prefix("_").trim_suffix("_")


func path_for(name: String, category: String) -> String:
	return "%s/%s/%s.toml" % [DIR, slug(category), slug(name)]


## Writes an object to data/objects/<category>/<name>.toml. old_path is the
## file it was read from: when the name or category changed, that file goes.
## Returns "" or the problem.
func save_object(o: Dictionary, old_path: String = "") -> String:
	if slug(o.name).is_empty():
		return "give it a name"
	if slug(o.category).is_empty():
		return "give it a category"
	var t := trimmed(o)
	if t.w == 0:
		return "nothing is drawn"
	var path := path_for(o.name, o.category)
	if path != old_path and FileAccess.file_exists(path):
		return "%s already has an object called %s" % [slug(o.category), o.name]
	DirAccess.make_dir_recursive_absolute(path.get_base_dir())
	var f := FileAccess.open(path, FileAccess.WRITE)
	if f == null:
		return "could not write %s (%s)" % [path, error_string(FileAccess.get_open_error())]
	f.store_string(to_toml(o))
	f.close()
	if not old_path.is_empty() and old_path != path and FileAccess.file_exists(old_path):
		DirAccess.remove_absolute(old_path)
		_remove_empty_dir(old_path.get_base_dir())
	reload()
	return ""


func delete_object(path: String) -> String:
	if not FileAccess.file_exists(path):
		return "no file " + path
	var err := DirAccess.remove_absolute(path)
	if err != OK:
		return "could not delete %s (%s)" % [path, error_string(err)]
	_remove_empty_dir(path.get_base_dir())
	reload()
	return ""


func _remove_empty_dir(dir: String) -> void:
	var d := DirAccess.open(dir)
	if d != null and d.get_files().is_empty() and d.get_directories().is_empty():
		DirAccess.remove_absolute(dir)


func find(path: String) -> Dictionary:
	for o in objects:
		if o.path == path:
			return o
	return {}


## Every category, or only those with something for the sandbox's palette.
func categories(loose_only: bool = false) -> PackedStringArray:
	var out: PackedStringArray = []
	for o in objects:
		if loose_only and o.kind == "fixture":
			continue
		if not out.has(o.category):
			out.append(o.category)
	return out


func in_category(category: String) -> Array:
	return objects if category.is_empty() else objects.filter(func(o: Dictionary) -> bool: return o.category == category)


## The objects the sandbox's palette offers: everything but fixtures, which
## are placed in the workshop editor (F4).
func loose_objects(category: String = "") -> Array:
	return in_category(category).filter(func(o: Dictionary) -> bool: return o.kind != "fixture")


# ------------------------------------------------------------------ grids

## A copy cropped to the drawn cells.
static func trimmed(o: Dictionary) -> Dictionary:
	var x0: int = o.w
	var y0: int = o.h
	var x1 := -1
	var y1 := -1
	var keys := layer_keys(o)
	for k in keys:
		var src: PackedByteArray = o[k]
		for y in o.h:
			for x in o.w:
				if src[y * o.w + x] != 0:
					x0 = mini(x0, x)
					y0 = mini(y0, y)
					x1 = maxi(x1, x)
					y1 = maxi(y1, y)
	var t := o.duplicate()
	if x1 < 0:
		t.w = 0
		t.h = 0
		for k in keys:
			t[k] = PackedByteArray()
		return t
	t.w = x1 - x0 + 1
	t.h = y1 - y0 + 1
	for k in keys:
		var g := PackedByteArray()
		for y in t.h:
			var from: int = (y + y0) * o.w + x0
			g.append_array(o[k].slice(from, from + t.w))
		t[k] = g
	var pts: Array[Vector2i] = []
	for p: Vector2i in o.get("points", []):
		pts.append(p - Vector2i(x0, y0))
	t.points = pts
	t.fittings = o.get("fittings", []).map(func(f: Dictionary) -> Dictionary: return moved_fitting(f, Vector2i(-x0, -y0)))
	return t


static func moved_fitting(f: Dictionary, by: Vector2i) -> Dictionary:
	var n := f.duplicate()
	n.handle += by
	n.part.position += by
	n.port.position += by
	return n


## The grids and points turned by quarter turns clockwise: {w, h, grid, points,
## and the extra layers it has}.
static func rotated(o: Dictionary, turns: int) -> Dictionary:
	var out := {points = o.get("points", []).duplicate()}
	for k in layer_keys(o):
		var w: int = o.w
		var h: int = o.h
		var g: PackedByteArray = o[k]
		for t in posmod(turns, 4):
			var n := PackedByteArray()
			n.resize(w * h)
			for y in h:
				for x in w:
					n[x * h + (h - 1 - y)] = g[y * w + x] # (x, y) -> (h-1-y, x) in a h-wide grid
			g = n
			var was := w
			w = h
			h = was
		out[k] = g
		out.w = w
		out.h = h
	for t in posmod(turns, 4):
		var rows: int = o.h if t % 2 == 0 else o.w
		for i in out.points.size():
			var p: Vector2i = out.points[i]
			out.points[i] = Vector2i(rows - 1 - p.y, p.x)
	return out


# ------------------------------------------------------------------ substances

func _id_of(name: String) -> int:
	return int(Substances.get_value(name, "id")) if Substances.has(name) else -1


## Which substance a legend entry means now: its name, or (when that is gone)
## the substance that has its id, which is most likely the same one renamed.
## Returns {name, how}: how is "ok", "renamed" or "missing".
func resolve(entry: Dictionary) -> Dictionary:
	var n := str(entry.get("substance", ""))
	if Substances.has(n):
		return {name = n, how = "ok"}
	var id := int(entry.get("id", -1))
	if id > 0:
		for s in Substances.subs:
			if int(Substances.subs[s].get("id", -1)) == id:
				return {name = s, how = "renamed"}
	return {name = "", how = "missing"}


## What is wrong with an object now that substances may have changed:
## {level: Level, problems: PackedStringArray, names: Array (substance per
## legend entry, "" if missing), counts: Array (cells per legend entry)}.
func check(o: Dictionary) -> Dictionary:
	if o.path != "" and _checks.has(o.path):
		return _checks[o.path]
	var r := {level = Level.OK, problems = PackedStringArray(), names = [], counts = []}
	r.counts.resize(o.legend.size())
	r.counts.fill(0)
	for k in layer_keys(o):
		var g: PackedByteArray = o[k]
		for i in o.legend.size():
			r.counts[i] += g.count(i + 1)
	if not str(o.get("error", "")).is_empty():
		r.problems.append(str(o.error))
		r.level = Level.ERROR
	for i in o.legend.size():
		var e: Dictionary = o.legend[i]
		var res := resolve(e)
		r.names.append(res.name)
		if r.counts[i] == 0:
			continue
		match res.how:
			"missing":
				r.problems.append("%s no longer exists (%d cells)" % [e.substance, r.counts[i]])
				r.level = Level.ERROR
			"renamed":
				r.problems.append("%s was renamed to %s (found by its id; save the object to keep it)" % [e.substance, res.name])
				r.level = maxi(r.level, Level.WARN)
		if res.how != "missing" and o.kind != "fixture": # a fixture's water is real water
			var phase := str(Substances.get_value(res.name, "phase"))
			if phase != "solid" and phase != "powder":
				r.problems.append("%s is a %s now: it will be held rigid as part of the %s" % [res.name, phase, o.kind])
				r.level = maxi(r.level, Level.WARN)
	var clamp_problem := _clamp_problem(o)
	if not clamp_problem.is_empty():
		r.problems.append(clamp_problem)
		r.level = maxi(r.level, Level.WARN)
	for f in o.get("fittings", []):
		var p := fitting_problem(o, f)
		if not p.is_empty():
			r.problems.append(p)
			r.level = maxi(r.level, Level.WARN)
	if o.path != "":
		_checks[o.path] = r
	return r


## What keeps a fitting from working, or "".
func fitting_problem(o: Dictionary, f: Dictionary) -> String:
	if not FITTINGS.has(f.kind):
		return "there is no fitting called %s" % f.kind
	if f.kind == "door":
		return "" if f.part.has_area() else "a door needs a moving part: the cells of the front layer that swing"
	if not f.port.has_area():
		return "a %s needs a port: the cells it %s" % [f.kind, "fills" if f.kind == "tap" else "empties"]
	if f.kind == "tap":
		var res := resolve(f)
		if res.how == "missing":
			return "the tap gives nothing: pick a substance" if str(f.substance).is_empty() else "the tap's %s no longer exists" % f.substance
		if str(Substances.get_value(res.name, "phase")) == "solid":
			return "%s is a solid: it would block the tap" % res.name
	return ""


func _clamp_problem(o: Dictionary) -> String:
	if not o.get("clamp", false) or o.w == 0:
		return ""
	if o.kind == "fixture":
		return "" if o.has("back") and o.back.count(0) < o.back.size() else "clamps are fixed to its back layer, which is empty"
	if o.get("points", []).is_empty():
		return "it can be clamped but has no connection points"
	for p: Vector2i in o.points:
		var near := false
		for y in range(maxi(0, p.y - CLAMP_GRIP), mini(o.h, p.y + CLAMP_GRIP + 1)):
			for x in range(maxi(0, p.x - CLAMP_GRIP), mini(o.w, p.x + CLAMP_GRIP + 1)):
				var v: int = o.grid[y * o.w + x]
				near = near or (v != 0 and v != INSIDE and Vector2(p.x - x, p.y - y).length() <= CLAMP_GRIP)
		if not near:
			return "a connection point is too far from it to hold anything (over %d cells)" % CLAMP_GRIP
	return ""


func _invalidate() -> void:
	_checks.clear()
	_thumbs.clear()
	changed.emit()


# ------------------------------------------------------------------ spawning

## Places the object centered on (x, y) in a world, turned by quarter turns.
## Returns the body id, or -1 and the reason in `why`.
func spawn(sim: SimWorld, o: Dictionary, x: float, y: float, turns: int = 0, why: Array = []) -> int:
	var c := check(o)
	if o.kind == "fixture":
		why.append("%s is a fixture: place it in the workshop editor (F4)" % o.name)
		return -1
	if c.level == Level.ERROR:
		why.append("%s: %s (fix it in the object editor, F3)" % [o.name, "; ".join(c.problems)])
		return -1
	var mats := PackedInt32Array()
	for n in c.names:
		mats.append(sim.find_material(n) if n != "" else -1)
	var r := rotated(o, turns)
	var w: int = r.w
	var h: int = r.h
	if o.kind == "vessel":
		var classes := PackedByteArray()
		var cm := PackedInt32Array()
		classes.resize(w * h)
		cm.resize(w * h)
		for i in w * h:
			var v: int = r.grid[i]
			if v == INSIDE:
				classes[i] = 2
			elif v != 0 and mats[v - 1] > 0:
				classes[i] = 1
				cm[i] = mats[v - 1]
		var id := sim.add_body(w, h, classes, cm, x, y)
		if id < 0:
			why.append("%s could not be placed there" % o.name)
		else:
			_give_extras(sim, id, o, r, mats, Vector2i.ZERO)
		return id
	var cells := PackedInt32Array()
	var x0 := int(floor(x)) - w / 2
	var y0 := int(floor(y)) - h / 2
	for yy in h:
		for xx in w:
			var v: int = r.grid[yy * w + xx]
			if v == 0 or v == INSIDE or mats[v - 1] <= 0:
				continue
			cells.append(x0 + xx)
			cells.append(y0 + yy)
			cells.append(mats[v - 1])
	var cid := sim.add_chunk(cells)
	if cid < 0:
		why.append("no room for %s there" % o.name)
	else: # its mask is cropped to the cells that found room
		var v := sim.get_vessel_info(cid)
		var width := sim.get_width()
		_give_extras(sim, cid, o, r, mats, Vector2i(
			wrapi(x0 - roundi(float(v.x) - float(v.cx)), -width / 2, width / 2), y0 - roundi(float(v.y) - float(v.cy))))
	return cid


## Connection points and conditional art, for a body just placed.
func _give_extras(sim: SimWorld, id: int, o: Dictionary, r: Dictionary, mats: PackedInt32Array, offset: Vector2i) -> void:
	var points := PackedVector2Array()
	if o.get("clamp", false):
		for p: Vector2i in r.points:
			points.append(Vector2(p) + Vector2(0.5, 0.5))
	var art := {clamped = {}, corked = {}}
	var any := not points.is_empty()
	for k: String in art:
		if not r.has(k) or not k in KIND_LAYERS[o.kind]:
			continue
		var cells := PackedInt32Array()
		for v in r[k]:
			cells.append(maxi(0, mats[v - 1]) if v != 0 and v != INSIDE else 0)
		art[k] = {w = r.w, h = r.h, mats = cells}
		any = true
	if any:
		sim.set_body_extras(id, points, art.clamped, art.corked, offset)


## Cells relative to the center for a ghost preview: [Vector3i(dx, dy, legend value)].
func preview_cells(o: Dictionary, turns: int) -> Array[Vector3i]:
	var r := rotated(o, turns)
	var out: Array[Vector3i] = []
	for y in r.h:
		for x in r.w:
			var v: int = r.grid[y * r.w + x]
			if v != 0 and v != INSIDE:
				out.append(Vector3i(x - r.w / 2, y - r.h / 2, v))
	return out


# ------------------------------------------------------------------ looks

## A color for every cell of an object, in its substances' ramps; missing
## substances show as a magenta checker.
func image_of(o: Dictionary, names: Array) -> Image:
	var img := Image.create_empty(maxi(1, o.w), maxi(1, o.h), false, Image.FORMAT_RGBA8)
	var ramps := []
	for n in names:
		ramps.append(Substances.ramp_of(n) if n != "" else [])
	var keys := layer_keys(o)
	for y in o.h:
		for x in o.w:
			var v := 0
			var shade := 1.0
			for k in ["front", "grid", "back"]: # the frontmost cell shows
				if k in keys and o[k][y * o.w + x] != 0:
					v = o[k][y * o.w + x]
					shade = 0.7 if k == "back" else 1.0
					break
			if v == 0:
				continue
			if v == INSIDE:
				img.set_pixel(x, y, Color(0.3, 0.5, 1.0, 0.18))
				continue
			var ramp: Array = ramps[v - 1] if v <= ramps.size() else []
			if ramp.is_empty():
				img.set_pixel(x, y, Color(1, 0, 1) if (x + y) % 2 == 0 else Color(0.1, 0, 0.1))
			else:
				var h := hash(Vector2i(x, y)) & 0xffff
				var c: Color = ramp[h % ramp.size()]
				img.set_pixel(x, y, Color(c.r * shade, c.g * shade, c.b * shade, c.a))
	return img


## The palette's picture of an object, with a warning badge when it has problems.
func thumbnail(o: Dictionary) -> Texture2D:
	if _thumbs.has(o.path):
		return _thumbs[o.path]
	var c := check(o)
	var img := image_of(o, c.names)
	var k := maxi(1, mini(THUMB / maxi(1, o.w), THUMB / maxi(1, o.h)))
	if k > 1:
		img.resize(o.w * k, o.h * k, Image.INTERPOLATE_NEAREST)
	elif o.w > THUMB or o.h > THUMB:
		var s := minf(float(THUMB) / o.w, float(THUMB) / o.h)
		img.resize(maxi(1, int(o.w * s)), maxi(1, int(o.h * s)), Image.INTERPOLATE_NEAREST)
	var canvas := Image.create_empty(THUMB, THUMB, false, Image.FORMAT_RGBA8)
	canvas.blit_rect(img, Rect2i(Vector2i.ZERO, img.get_size()), (Vector2i(THUMB, THUMB) - img.get_size()) / 2)
	if c.level != Level.OK:
		_badge(canvas, Color(1.0, 0.25, 0.2) if c.level == Level.ERROR else Color(1.0, 0.75, 0.2))
	var tex := ImageTexture.create_from_image(canvas)
	_thumbs[o.path] = tex
	return tex


## A small warning triangle with a "!" in the top-right corner.
static func _badge(img: Image, col: Color) -> void:
	var s := 13
	var x0 := img.get_width() - s
	for y in s:
		var half := y / 2
		for x in range(s / 2 - half - 1, s / 2 + half + 2):
			if x < 0 or x >= s:
				continue
			var edge := x == s / 2 - half - 1 or x == s / 2 + half + 1 or y == s - 1
			img.set_pixel(x0 + x, y, Color.BLACK if edge else col)
	for y in [3, 4, 5, 6, 7, 9]:
		img.set_pixel(x0 + s / 2, y + 1, Color.BLACK)
