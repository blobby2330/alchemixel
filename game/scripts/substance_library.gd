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
const MERGE_SECONDS := 1.0 ## edits to one field this close together undo as one

var subs: Dictionary = {} ## name -> substance dictionary (the live, edited state)
var reactions: Array = [] ## [{name, a, b, a_into, b_into, chance, min_temp, heat}]
var essence_names: PackedStringArray = ["essence 1", "essence 2", "essence 3", "essence 4"]
var error := "" ## the last load or apply error, "" if all is well

var _saved: Dictionary = {} ## name -> substance as last read from or written to disk
var _saved_reactions: Array = []
var _mtimes: Dictionary = {} ## file path -> modified time when last read or written
var _worlds: Array[WeakRef] = []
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
## Returns the error text ("" on success).
func attach(sim: SimWorld) -> String:
	for w in _worlds:
		if w.get_ref() == sim:
			return apply_to(sim)
	_worlds.append(weakref(sim))
	return apply_to(sim)


func apply_to(sim: SimWorld) -> String:
	return sim.load_substances(texts(), reactions_to_toml())


func texts() -> PackedStringArray:
	var out: PackedStringArray = []
	for n in subs:
		out.append(SubstanceSchema.to_toml(subs[n]))
	return out


func _apply_all() -> void:
	error = ""
	var alive: Array[WeakRef] = []
	for w in _worlds:
		var sim: SimWorld = w.get_ref()
		if sim == null:
			continue
		alive.append(w)
		var e := apply_to(sim)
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


func reactions_involving(name: String) -> Array:
	var out: Array = []
	for r in reactions:
		if name in [r.get("a", ""), r.get("b", ""), r.get("a_into", ""), r.get("b_into", "")]:
			out.append(r)
	return out


## Every place that names this substance: "steam: condenses into", "reaction quench".
func references_to(name: String) -> PackedStringArray:
	var out: PackedStringArray = []
	for n in subs:
		if n == name:
			continue
		for f in SubstanceSchema.FIELDS:
			if f.type == "material" and str(subs[n].get(f.key, "")) == name:
				out.append("%s (%s)" % [n, f.label])
	for r in reactions:
		if name in [r.get("a", ""), r.get("b", ""), r.get("a_into", ""), r.get("b_into", "")]:
			out.append("reaction \"%s\"" % r.get("name", "?"))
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
		for k in ["a", "b", "a_into", "b_into"]:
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
		+ "# min_temp (optional): a must be hotter than this.\n"
	for r in reactions:
		out += "\n[[reaction]]\n"
		for k in ["name", "a", "b", "a_into", "b_into", "chance", "min_temp", "heat"]:
			if r.has(k):
				out += "%s = %s\n" % [k, SubstanceSchema.value_to_toml(r[k])]
		for k in r:
			if not k in ["name", "a", "b", "a_into", "b_into", "chance", "min_temp", "heat"]:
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
