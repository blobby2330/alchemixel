extends Node
## The substance library (autoload "Substances").
##
## Holds every substance from res://data/substances/*.toml and the reactions
## from res://data/reactions.toml as plain dictionaries, applies them to every
## SimWorld that registered with attach(), and saves them back. The designer
## edits the dictionaries here; the sandbox and the bench only listen.
##
## Edits apply to the running worlds at once but only reach the files on
## save(). Files edited by hand still hot-reload, unless the same substance
## has unsaved edits in the designer (then the designer's version wins until
## you save or revert it).

## Emitted after any change. origin is whoever made it (null for undo, redo,
## disk reloads), so an editor can skip rebuilding its own controls.
signal changed(origin: Object)
## Ask the tools to show this substance (the sandbox's pick tool sends it).
signal show_requested(name: String)

const SUBSTANCES_DIR := "res://data/substances"
const REACTIONS_PATH := "res://data/reactions.toml"
const ESSENCES_PATH := "res://data/essences.toml"
const PALETTE_PATH := "res://data/palette.toml"
const LOOK_COLUMNS := 16 ## see shaders/cells.gdshader for the layout
const MERGE_SECONDS := 1.0 ## edits to one field this close together undo as one

var subs: Dictionary = {} ## name -> substance dictionary (the live, edited state)
var reactions: Array = [] ## [{name, a, b, a_into, b_into, chance, min_temp, heat}]
var essence_names: PackedStringArray = ["essence 1", "essence 2", "essence 3", "essence 4"]
var essence_colors: PackedColorArray = [Color.GREEN, Color.ORANGE_RED, Color.LIGHT_YELLOW, Color.PURPLE]
var palette: PackedColorArray = [] ## the project palette that palette_lock snaps to
## One row per substance id with its ramp and look layers, for the cell shader.
## Shared by every view; rebuilt after each change.
var look_texture: ImageTexture
var look_image: Image ## the same table on the CPU (for GIF recording without the GPU)
var error := "" ## the last load or apply error, "" if all is well

var _saved: Dictionary = {} ## name -> substance as last read from or written to disk
var _saved_reactions: Array = []
var _mtimes: Dictionary = {} ## file path -> modified time when last read or written
var _worlds: Array = [] ## [[WeakRef to a SimWorld, swap]]: see attach()
var _swap_looks: Dictionary = {} ## swap name -> ImageTexture, rebuilt after each change
var _parser := SimWorld.new() ## only for parse_toml; never create()d
var _undo: Array = []
var _redo: Array = []
var _last_edit_key := ""
var _last_edit_time := -100.0
var _poll := 0.0


func _ready() -> void:
	reload_from_disk()


func _process(delta: float) -> void:
	_poll += delta
	if _poll >= 0.5:
		_poll = 0.0
		_check_disk()


# ------------------------------------------------------------------ worlds

## Registers a world to receive the library now and after every change.
## With `swap` (a substance name), that world gets the saved version of the
## substance instead of the edited one: the bench's A/B split uses it.
## Returns the error text ("" on success).
func attach(sim: SimWorld, swap: String = "") -> String:
	for w in _worlds:
		if w[0].get_ref() == sim:
			w[1] = swap
			return apply_to(sim, swap)
	_worlds.append([weakref(sim), swap])
	return apply_to(sim, swap)


func apply_to(sim: SimWorld, swap: String = "") -> String:
	return sim.load_substances(texts(swap), reactions_to_toml())


func texts(swap: String = "") -> PackedStringArray:
	var out: PackedStringArray = []
	var source := _with_saved(swap)
	for n in source:
		out.append(SubstanceSchema.to_toml(source[n]))
	return out


## The live substances, with `swap` put back the way it was saved.
func _with_saved(swap: String) -> Dictionary:
	if swap.is_empty() or not _saved.has(swap) or not subs.has(swap):
		return subs
	var out := subs.duplicate()
	out[swap] = _saved[swap]
	return out


## Points a cell shader at the shared look data. Views call this after each
## change (the texture object can be replaced when substances are added).
## With `swap`, the look of the saved version of that substance is used.
func setup_shader(mat: ShaderMaterial, swap: String = "") -> void:
	mat.set_shader_parameter("look", _look_for(swap))
	var cols: Array[Vector4] = []
	for c in essence_colors:
		cols.append(Vector4(c.r, c.g, c.b, 1.0))
	mat.set_shader_parameter("essence_colors", cols)


## The ramp actually drawn: the substance's colors, snapped to the project
## palette if it is locked.
func ramp_of(name: String) -> Array[Color]:
	var out: Array[Color] = []
	for s in get_value(name, "colors"):
		out.append(Color.html(str(s)))
	if out.is_empty():
		out.append(Color.MAGENTA)
	if bool(get_value(name, "palette_lock")) and not palette.is_empty():
		for i in out.size():
			out[i] = _nearest(out[i])
	return out


func _nearest(c: Color) -> Color:
	var best := c
	var bd := INF
	for p in palette:
		var d := Vector3(p.r - c.r, p.g - c.g, p.b - c.b).length_squared()
		if d < bd:
			bd = d
			best = Color(p, c.a)
	return best


func _temp_byte(t: Variant) -> int:
	if t == null:
		return 0
	return clampi(int(round((float(t) + 50.0) * 255.0 / 1550.0)), 1, 255)


func _build_look() -> void:
	var img := _look_image()
	look_image = img
	if look_texture == null or look_texture.get_height() != img.get_height():
		look_texture = ImageTexture.create_from_image(img)
	else:
		look_texture.update(img)
	_swap_looks.clear()


func _look_for(swap: String) -> ImageTexture:
	var source := _with_saved(swap)
	if source == subs:
		return look_texture
	if not _swap_looks.has(swap):
		# _look_image reads `subs` (through get_value and ramp_of), so point
		# it at the variant for the moment.
		var live := subs
		subs = source
		_swap_looks[swap] = ImageTexture.create_from_image(_look_image())
		subs = live
	return _swap_looks[swap]


func _look_image() -> Image:
	var rows := 1
	for n in subs:
		rows = maxi(rows, int(subs[n].get("id", 0)) + 1)
	var img := Image.create(LOOK_COLUMNS, rows, false, Image.FORMAT_RGBA8)
	var by_id := {}
	for n in subs:
		by_id[int(subs[n].get("id", 0))] = n
	for id in rows:
		var n: String = by_id.get(id, by_id.get(0, ""))
		if n.is_empty():
			continue
		var ramp := ramp_of(n)
		ramp.resize(mini(ramp.size(), 8))
		for i in 8:
			img.set_pixel(i, id, ramp[mini(i, ramp.size() - 1)])
		var g := func(k: String) -> Variant: return get_value(n, k)
		var b8 := func(v: float) -> float: return clampf(v, 0.0, 255.0) / 255.0
		img.set_pixel(8, id, Color(b8.call(ramp.size()), b8.call(SubstanceSchema.GRAINS.find(str(g.call("grain")))),
			b8.call(int(g.call("grain_scale"))), 1.0 / 255.0 if str(g.call("grain_sticks")) == "world" else 0.0))
		img.set_pixel(9, id, Color(b8.call(int(g.call("top_highlight"))), b8.call(int(g.call("edge_darken"))),
			1.0 / 255.0 if bool(g.call("outline")) else 0.0, b8.call(int(g.call("depth_darken")))))
		img.set_pixel(10, id, Color(clampf(float(g.call("glow")), 0, 1), clampf(float(g.call("flicker")) / 3.0, 0, 1),
			b8.call(float(g.call("flicker_speed")) * 10.0), 1.0 if bool(g.call("quantize")) else 0.0))
		var gc := str(g.call("glow_color"))
		img.set_pixel(11, id, Color(Color.html(gc), 1.0) if not gc.is_empty() else Color(0, 0, 0, 0))
		img.set_pixel(12, id, Color(b8.call(_temp_byte(g.call("incandescent_from")) if bool(g.call("incandescent")) else 0),
			b8.call(_temp_byte(g.call("frost_below"))), b8.call(_temp_byte(g.call("shimmer_above"))), b8.call(int(g.call("depth_cells")))))
		img.set_pixel(13, id, Color(clampf(float(g.call("sparkle")), 0, 1), clampf(float(g.call("bubbles")), 0, 1),
			clampf(float(g.call("essence_tint")), 0, 1), clampf(float(g.call("relief")), 0, 1)))
		img.set_pixel(14, id, Color(b8.call(SubstanceSchema.PHASES.find(str(g.call("phase"))) + 1), 0, 0, 0))
	return img


func _apply_all() -> void:
	error = ""
	var alive: Array = []
	for w in _worlds:
		var sim: SimWorld = w[0].get_ref()
		if sim == null:
			continue
		alive.append(w)
		var e := apply_to(sim, w[1])
		if not e.is_empty():
			error = e
	_worlds = alive


# ------------------------------------------------------------------ queries

func names_sorted() -> Array:
	var out := subs.keys()
	out.erase("empty")
	out.sort()
	return out


func has(name: String) -> bool:
	return subs.has(name)


func get_value(name: String, key: String) -> Variant:
	var s: Dictionary = subs.get(name, {})
	if s.has(key):
		return s[key]
	return SubstanceSchema.default_of(key)


func saved_value(name: String, key: String) -> Variant:
	var s: Dictionary = _saved.get(name, {})
	if s.has(key):
		return s[key]
	return SubstanceSchema.default_of(key)


func is_field_edited(name: String, key: String) -> bool:
	if not _saved.has(name):
		return true
	return not _same(get_value(name, key), saved_value(name, key))


func is_dirty(name: String) -> bool:
	return not _saved.has(name) or not _same_sub(subs.get(name, {}), _saved[name])


func dirty_count() -> int:
	var n := 0
	for k in subs:
		if is_dirty(k):
			n += 1
	for k in _saved:
		if not subs.has(k):
			n += 1 # deleted or renamed away
	if not _same(reactions, _saved_reactions):
		n += 1
	return n


## Indices into `reactions` of every reaction that names this substance.
func reactions_involving(name: String) -> Array[int]:
	var out: Array[int] = []
	for i in reactions.size():
		var r: Dictionary = reactions[i]
		for k in SubstanceSchema.REACTION_MATERIAL_KEYS:
			if str(r.get(k, "")) == name:
				out.append(i)
				break
	return out


## Index of the first reaction between a and b (in that order), or -1.
func find_reaction(a: String, b: String) -> int:
	for i in reactions.size():
		if str(reactions[i].get("a", "")) == a and str(reactions[i].get("b", "")) == b:
			return i
	return -1


func add_reaction(a: String, b: String, origin: Object = null) -> int:
	_push_undo()
	reactions.append({"name": "%s + %s" % [a, b], "a": a, "b": b, "chance": 0.1})
	_changed(origin)
	return reactions.size() - 1


func delete_reaction(i: int, origin: Object = null) -> void:
	if i < 0 or i >= reactions.size():
		return
	_push_undo()
	reactions.remove_at(i)
	_changed(origin)


## Sets one field of a reaction; null or "" removes it.
func set_reaction(i: int, key: String, value: Variant, origin: Object = null) -> void:
	if i < 0 or i >= reactions.size():
		return
	var f := SubstanceSchema.reaction_field(key)
	if value != null and not f.is_empty():
		match f.type:
			"float", "temp":
				value = float(value)
			"int", "essence":
				value = int(value)
	var r: Dictionary = reactions[i]
	var remove: bool = value == null or (value is String and value == "" and key != "name") \
		or (key == "essence" and int(value) < 0)
	if remove and not r.has(key):
		return
	if not remove and r.has(key) and _same(r[key], value):
		return
	var merge_key := "reaction%d/%s" % [i, key]
	var now := Time.get_ticks_msec() / 1000.0
	if merge_key != _last_edit_key or now - _last_edit_time > MERGE_SECONDS:
		_push_undo()
	_last_edit_key = merge_key
	_last_edit_time = now
	if remove:
		r.erase(key)
	else:
		r[key] = value
	_changed(origin)


## Every place that names this substance: "steam: condenses into", "reaction quench".
func references_to(name: String) -> PackedStringArray:
	var out: PackedStringArray = []
	for n in subs:
		if n == name:
			continue
		for f in SubstanceSchema.FIELDS:
			if f.type == "material" and str(subs[n].get(f.key, "")) == name:
				out.append("%s (%s)" % [n, f.label])
	for i in reactions_involving(name):
		out.append("reaction \"%s\"" % reactions[i].get("name", "?"))
	return out


func next_free_id() -> int:
	var top := 0
	for n in subs:
		top = maxi(top, int(subs[n].get("id", 0)))
	return top + 1


# ------------------------------------------------------------------ edits

## Sets one field. value null (or the default) removes it from the file.
func set_value(name: String, key: String, value: Variant, origin: Object = null) -> void:
	if not subs.has(name):
		return
	value = SubstanceSchema.normalize(key, value)
	if _same(get_value(name, key), value) and subs[name].has(key) == (value != null):
		return
	var merge_key := name + "/" + key
	var now := Time.get_ticks_msec() / 1000.0
	if merge_key != _last_edit_key or now - _last_edit_time > MERGE_SECONDS:
		_push_undo()
	_last_edit_key = merge_key
	_last_edit_time = now
	if value == null:
		subs[name].erase(key)
	else:
		subs[name][key] = value
	_changed(origin)


## Creates a substance (a copy of `from` if given). Returns its name.
func create(from: String = "", origin: Object = null) -> String:
	var base := from if not from.is_empty() else "new_substance"
	var name := base if (from.is_empty() and not subs.has(base)) else _free_name(base)
	_push_undo()
	var sub: Dictionary
	if not from.is_empty() and subs.has(from):
		sub = subs[from].duplicate(true)
	else:
		sub = {"phase": "powder", "density": 1500.0, "colors": ["#c8a0e0", "#bd94d6", "#d3ace9", "#b58bcf"]}
	sub["name"] = name
	sub["id"] = next_free_id()
	subs[name] = sub
	_changed(origin)
	return name


const MUTANT_WORDS := ["fizzy", "cursed", "lumpy", "sulky", "wobbly", "smug", "feral", "damp",
	"haunted", "spicy", "grumpy", "dubious", "jolly", "itchy", "uppity", "sleepy", "sticky", "volatile"]
const MUTATE_SKIP := ["spawn_temp", "depth_cells", "grain_scale"]

## Copies a substance and nudges it at random: 3 to 5 numbers move by 30 to
## 60 percent, essences drift, the ramp shifts hue, and now and then the
## phase flips. The copy is named "<name>_<adjective>". Returns its name.
func mutate(from: String, origin: Object = null, rng: RandomNumberGenerator = null) -> String:
	if not subs.has(from) or from == "empty":
		return ""
	if rng == null:
		rng = RandomNumberGenerator.new()
		rng.randomize()
	var stem := from
	for w in MUTANT_WORDS:
		if stem.ends_with("_" + w):
			stem = stem.trim_suffix("_" + w)
	var name := "%s_%s" % [stem, MUTANT_WORDS[rng.randi() % MUTANT_WORDS.size()]]
	if subs.has(name):
		name = _free_name(name)
	_push_undo()
	var sub: Dictionary = subs[from].duplicate(true)
	sub["name"] = name
	sub["id"] = next_free_id()
	# Numbers: prefer the ones the substance already sets, so the change shows.
	var numeric: Array = []
	for f in SubstanceSchema.FIELDS:
		if f.type in ["float", "int", "temp"] and not f.key in MUTATE_SKIP:
			if sub.has(f.key) or (f.type != "temp" and rng.randf() < 0.3):
				numeric.append(f)
	numeric.shuffle()
	for f in numeric.slice(0, rng.randi_range(3, 5)):
		var v := float(sub.get(f.key, f.default if f.default != null else (f.min + f.max) * 0.5))
		var amount := rng.randf_range(0.3, 0.6) * (1.0 if rng.randf() < 0.5 else -1.0)
		v = v * (1.0 + amount) if absf(v) > 0.001 else lerpf(f.min, f.max, absf(amount) * 0.5)
		v = clampf(v, f.min, f.max)
		sub[f.key] = int(round(v)) if f.type == "int" else snappedf(v, 0.001 if f.max <= 1.0 else 1.0)
	if rng.randf() < 0.15:
		var phases := ["solid", "powder", "liquid", "gas"]
		phases.erase(sub.get("phase", "solid"))
		sub["phase"] = phases[rng.randi() % phases.size()]
	if sub.has("essences") or rng.randf() < 0.3:
		var e: Array = (sub.get("essences", [0, 0, 0, 0]) as Array).duplicate()
		var k := rng.randi() % 4
		e[k] = clampi(int(e[k]) + rng.randi_range(30, 90) * (1 if rng.randf() < 0.6 else -1), 0, 255)
		sub["essences"] = e
	var colors: Array = sub.get("colors", [])
	if not colors.is_empty():
		var shift := rng.randf_range(-0.12, 0.12)
		var out: Array = []
		for c in colors:
			var col := Color.html(str(c))
			col.h = fposmod(col.h + shift, 1.0)
			out.append("#" + col.to_html(col.a < 1.0))
		sub["colors"] = out
	subs[name] = sub
	_changed(origin)
	return name


## Deletes a substance. Refused (returns the reason) while anything names it.
func delete(name: String, origin: Object = null) -> String:
	if name == "empty" or not subs.has(name):
		return "cannot delete " + name
	var refs := references_to(name)
	if not refs.is_empty():
		return "%s is still used by: %s" % [name, ", ".join(refs)]
	_push_undo()
	subs.erase(name)
	_changed(origin)
	return ""


## Renames a substance and every reference to it. Returns "" or the reason.
func rename(old_name: String, new_name: String, origin: Object = null) -> String:
	new_name = new_name.strip_edges().to_lower().replace(" ", "_")
	if new_name == old_name:
		return ""
	if old_name == "empty":
		return "air keeps its name"
	if not new_name.is_valid_ascii_identifier():
		return "names use letters, digits and _ only"
	if subs.has(new_name):
		return new_name + " already exists"
	_push_undo()
	var sub: Dictionary = subs[old_name]
	subs.erase(old_name)
	sub["name"] = new_name
	subs[new_name] = sub
	for n in subs:
		for f in SubstanceSchema.FIELDS:
			if f.type == "material" and str(subs[n].get(f.key, "")) == old_name:
				subs[n][f.key] = new_name
	for r in reactions:
		for k in SubstanceSchema.REACTION_MATERIAL_KEYS:
			if str(r.get(k, "")) == old_name:
				r[k] = new_name
	_changed(origin)
	return ""


## Puts one substance back to its saved state.
func revert(name: String, origin: Object = null) -> void:
	if not _saved.has(name):
		return
	_push_undo()
	subs[name] = _saved[name].duplicate(true)
	_changed(origin)


func can_undo() -> bool:
	return not _undo.is_empty()


func can_redo() -> bool:
	return not _redo.is_empty()


func undo() -> void:
	if _undo.is_empty():
		return
	_redo.append(_snapshot())
	_restore(_undo.pop_back())
	_last_edit_key = ""
	_changed(null)


func redo() -> void:
	if _redo.is_empty():
		return
	_undo.append(_snapshot())
	_restore(_redo.pop_back())
	_last_edit_key = ""
	_changed(null)


func _push_undo() -> void:
	_undo.append(_snapshot())
	if _undo.size() > 200:
		_undo.pop_front()
	_redo.clear()


func _snapshot() -> Dictionary:
	return {subs = subs.duplicate(true), reactions = reactions.duplicate(true)}


func _restore(s: Dictionary) -> void:
	subs = s.subs
	reactions = s.reactions


func _changed(origin: Object) -> void:
	_build_look()
	_apply_all()
	changed.emit(origin)


func _free_name(base: String) -> String:
	var stem := base
	var m := RegEx.create_from_string("^(.*)_(\\d+)$").search(base)
	if m:
		stem = m.get_string(1)
	var i := 2
	while subs.has("%s_%d" % [stem, i]):
		i += 1
	return "%s_%d" % [stem, i]


# ------------------------------------------------------------------ disk

## Writes every edited substance, removes files of deleted or renamed ones,
## and writes reactions.toml if reactions changed. Returns "" or the error.
func save() -> String:
	DirAccess.make_dir_recursive_absolute(SUBSTANCES_DIR)
	for n in subs:
		if not is_dirty(n) and FileAccess.file_exists(_path(n)):
			continue
		var e := _write(_path(n), _file_header(n) + SubstanceSchema.to_toml(subs[n]))
		if not e.is_empty():
			return e
		_saved[n] = subs[n].duplicate(true)
	for n in _saved.keys():
		if not subs.has(n):
			DirAccess.remove_absolute(_path(n))
			_mtimes.erase(_path(n))
			_saved.erase(n)
	if not _same(reactions, _saved_reactions):
		var e := _write(REACTIONS_PATH, reactions_to_toml())
		if not e.is_empty():
			return e
		_saved_reactions = reactions.duplicate(true)
	changed.emit(null)
	return ""


func _file_header(n: String) -> String:
	return "# Air. Only its heat and look can be changed. Its id is always 0.\n" if n == "empty" else ""


func _write(path: String, text: String) -> String:
	var f := FileAccess.open(path, FileAccess.WRITE)
	if f == null:
		return "could not write %s (%s)" % [path, error_string(FileAccess.get_open_error())]
	f.store_string(text)
	f.close()
	_mtimes[path] = FileAccess.get_modified_time(path)
	return ""


func _path(name: String) -> String:
	return SUBSTANCES_DIR + "/" + name + ".toml"


## Reads everything from disk, dropping unsaved edits.
func reload_from_disk() -> void:
	subs.clear()
	_saved.clear()
	_mtimes.clear()
	error = ""
	for file in _substance_files():
		_read_substance(file)
	_read_reactions()
	_read_essences()
	_read_palette()
	_undo.clear()
	_redo.clear()
	_changed(null)


func _substance_files() -> PackedStringArray:
	var out: PackedStringArray = []
	var dir := DirAccess.open(SUBSTANCES_DIR)
	if dir == null:
		error = "no folder " + SUBSTANCES_DIR
		return out
	for f in dir.get_files():
		if f.get_extension() == "toml":
			out.append(SUBSTANCES_DIR + "/" + f)
	out.sort()
	return out


## Reads one substance file into both the live and the saved state.
func _read_substance(path: String) -> bool:
	_mtimes[path] = FileAccess.get_modified_time(path)
	var parsed := _parser.parse_toml(FileAccess.get_file_as_string(path))
	if not parsed.ok:
		error = "%s: %s" % [path.get_file(), parsed.error]
		return false
	var sub := _normalized(parsed.data)
	var name := str(sub.get("name", path.get_file().get_basename()))
	sub["name"] = name
	# A file renamed by hand under a new name: drop the old entry for it.
	for n in subs.keys():
		if n != name and _path(n) == path:
			subs.erase(n)
			_saved.erase(n)
	subs[name] = sub
	_saved[name] = sub.duplicate(true)
	return true


func _normalized(data: Dictionary) -> Dictionary:
	var sub := {}
	for k in data:
		sub[k] = SubstanceSchema.normalize(k, data[k])
	if sub.has("id"):
		sub["id"] = int(sub["id"])
	return sub


func _read_reactions() -> void:
	_mtimes[REACTIONS_PATH] = FileAccess.get_modified_time(REACTIONS_PATH)
	reactions = []
	if not FileAccess.file_exists(REACTIONS_PATH):
		_saved_reactions = []
		return
	var parsed := _parser.parse_toml(FileAccess.get_file_as_string(REACTIONS_PATH))
	if not parsed.ok:
		error = "reactions.toml: " + str(parsed.error)
	else:
		for r in parsed.data.get("reaction", []):
			reactions.append(r)
	_saved_reactions = reactions.duplicate(true)


func _read_essences() -> void:
	var parsed := _parser.parse_toml(FileAccess.get_file_as_string(ESSENCES_PATH))
	if parsed.ok and parsed.data.get("names") is Array:
		var n: Array = parsed.data.names
		for i in mini(4, n.size()):
			essence_names[i] = str(n[i])
	if parsed.ok and parsed.data.get("colors") is Array:
		var c: Array = parsed.data.colors
		for i in mini(4, c.size()):
			essence_colors[i] = Color.html(str(c[i]))


func _read_palette() -> void:
	palette.clear()
	var parsed := _parser.parse_toml(FileAccess.get_file_as_string(PALETTE_PATH))
	if parsed.ok and parsed.data.get("colors") is Array:
		for c in parsed.data.colors:
			palette.append(Color.html(str(c)))


## Picks up files changed by hand (or by git) while running.
func _check_disk() -> void:
	var touched := false
	var files := _substance_files()
	var on_disk := {}
	for path in files:
		on_disk[path] = true
		if _mtimes.get(path, -1) == FileAccess.get_modified_time(path):
			continue
		var name := path.get_file().get_basename()
		if subs.has(name) and is_dirty(name):
			_mtimes[path] = FileAccess.get_modified_time(path)
			push_warning("%s changed on disk but has unsaved edits; keeping the edits" % path.get_file())
			continue
		_read_substance(path) # on a parse error, error says so
		touched = true
	# Files deleted by hand.
	for n in _saved.keys():
		if not on_disk.has(_path(n)) and _mtimes.has(_path(n)) and not is_dirty(n):
			subs.erase(n)
			_saved.erase(n)
			_mtimes.erase(_path(n))
			touched = true
	if _mtimes.get(REACTIONS_PATH, -1) != FileAccess.get_modified_time(REACTIONS_PATH):
		if _same(reactions, _saved_reactions):
			_read_reactions()
			touched = true
		else:
			_mtimes[REACTIONS_PATH] = FileAccess.get_modified_time(REACTIONS_PATH)
	if touched:
		_changed(null)


func reactions_to_toml() -> String:
	var out := "# Reactions between substances. Edit while the game runs: it reloads.\n#\n" \
		+ "# \"a next to b\": a becomes a_into and b becomes b_into (omit to leave as is).\n" \
		+ "# chance is per tick per contact; heat is added to both cells.\n" \
		+ "# Optional: min_temp / max_temp (a's temperature window), catalyst (must touch\n" \
		+ "# a or b, not used up), essence + essence_min (a needs at least that much of\n" \
		+ "# essence 0..3), byproduct (spawned in an empty cell next to a or b).\n"
	var order: Array = []
	for f in SubstanceSchema.REACTION_FIELDS:
		order.append(f.key)
	for r in reactions:
		out += "\n[[reaction]]\n"
		for k in order:
			if r.has(k):
				out += "%s = %s\n" % [k, SubstanceSchema.value_to_toml(r[k])]
		for k in r:
			if not k in order:
				out += "%s = %s\n" % [k, SubstanceSchema.value_to_toml(r[k])]
	return out


# ------------------------------------------------------------------ helpers

static func _same(a: Variant, b: Variant) -> bool:
	if typeof(a) in [TYPE_INT, TYPE_FLOAT] and typeof(b) in [TYPE_INT, TYPE_FLOAT]:
		return is_equal_approx(float(a), float(b))
	if a is Array and b is Array:
		if a.size() != b.size():
			return false
		for i in a.size():
			if not _same(a[i], b[i]):
				return false
		return true
	if a is Dictionary and b is Dictionary:
		return _same_sub(a, b)
	return typeof(a) == typeof(b) and a == b


static func _same_sub(a: Dictionary, b: Dictionary) -> bool:
	var keys := {}
	for k in a:
		keys[k] = true
	for k in b:
		keys[k] = true
	for k in keys:
		var va: Variant = a.get(k, SubstanceSchema.default_of(k))
		var vb: Variant = b.get(k, SubstanceSchema.default_of(k))
		if SubstanceSchema.is_default(k, va) and SubstanceSchema.is_default(k, vb):
			continue
		if not _same(va, vb):
			return false
	return true
