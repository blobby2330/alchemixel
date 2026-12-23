extends Node
## The workshop's layout (autoload "Workshop"): how big the room is, its wall
## and floor, the windows cut into the wall, and every piece of furniture,
## picture and loose object with its place. Edited in the workshop editor
## (Devkit F4), saved to data/workshop.toml, and shared by the sandbox and the
## editor.
##
## Only one layer is simulated. The room is drawn back to front as:
##   backdrops   images seen through the windows, with parallax
##   wall        substances, still
##   back        fixtures behind the workbench (stand rods, pipes); no collision
##   main        the simulation; fixtures' cells here are real, solid cells
##   front       cabinet doors and the like; no collision
## The still layers are CellLayers: they use the substances' looks and never
## change unless the layout does, or a fitting (a door, a tap's handle) on the
## front layer moves.
##
## Heights are measured up from the floor (or down from the ceiling), so the
## room can grow or shrink without moving the furniture off the floor.

signal changed ## the layout changed for good (the sandbox follows)
signal layers_changed ## the still layers were redrawn (also while something is dragged)

const PATH := "res://data/workshop.toml"
const BACKDROP_DIR := "res://data/backdrops"
const PICTURE_DIR := "res://data/pictures"
const STEP_W := 128 ## the simulation's sizes come in these steps
const STEP_H := 64
const MIN_W := 512
const MIN_H := 320
const MAX_W := 11520
const MAX_H := 832
const SCREEN_W := 480 ## what the player sees at once
const SCREEN_H := 270
const TYPES := ["area", "opening", "picture", "object"]
const LAYERS := ["wall", "back", "main", "front"]
const PATTERNS := ["plain", "blocks", "planks"]
const SHAPES := ["rect", "arch", "round"]
const ROOM_DEFAULTS := {
	width = 3840, height = 320, floor = 8, floor_substance = "stone", ceiling = 0, ceiling_substance = "stone",
	wall_substance = "stone", wall_pattern = "blocks", wall_shade = 0.4, back_shade = 0.7,
}
## Item fields that are written only when they differ from these.
const ITEM_DEFAULTS := {
	name = "", up = 0, down = -1, w = 0, h = 0, shape = "rect", frame = "", frame_size = 2, wall = "",
	object = "", layer = "", loose = false, flip = false, image = "",
}

var room := ROOM_DEFAULTS.duplicate()
var backdrops: Array = [] ## [{image, parallax, up}], farthest first
## [{type, name, x, up or down (>= 0: hangs from the ceiling), ...; uid}]. uid
## is only for this run: it tells items apart in the editor.
var items: Array = []
var error := ""
var dirty := false
var version := 0 ## goes up whenever the layers are redrawn

var wall := CellLayer.new()
var back := CellLayer.new()
var main := CellLayer.new() ## fixtures' solid cells, floor and ceiling: what the simulation starts with
var front := CellLayer.new()
var rails := CellLayer.new() ## the parts of the back layer that clamps can be fixed to (stand rods, lattices)
var loose := CellLayer.new() ## loose objects where they start (for the editor; the sandbox spawns bodies)

var _parser := SimWorld.new() ## only for parse_toml
var _mtime := 0
var _poll := 0.0
var _next_uid := 1
var _cells := {} ## object path + flip -> cells_of() result
var _ids := {} ## substance name -> id, as the layers were drawn
var _solid := {} ## backdrop file -> true if nothing shows through it (quicker to draw)
var _images := {} ## image path -> [mtime, Image]
## The working parts of the furniture as it stands: Objects' fittings with
## their places in the world (x not wrapped), plus key (names it for this run),
## uid (its item) and title.
var fittings: Array = []
var _poses := {} ## fitting key -> how far open it is drawn, 0..1 (its `start` if it is not here)
var _hidden := {} ## what the last rebuild left out


func _ready() -> void:
	_read()
	rebuild()
	Substances.changed.connect(func(_o: Object) -> void:
		if _substance_ids() != _ids: # looks are up to the views
			_on_parts_changed())
	Objects.changed.connect(_on_parts_changed)


func _process(delta: float) -> void:
	_poll += delta
	if _poll < 1.0:
		return
	_poll = 0.0
	if not dirty and FileAccess.get_modified_time(PATH) != _mtime:
		reload()


func _substance_ids() -> Dictionary:
	var out := {}
	for n in Substances.subs:
		out[n] = int(Substances.subs[n].get("id", 0))
	return out


## An object was edited, or a substance came or went: redraw, and let the sandbox follow.
func _on_parts_changed() -> void:
	_cells.clear()
	rebuild()
	changed.emit()


# ------------------------------------------------------------------ file

func reload() -> void:
	_read()
	dirty = false
	rebuild()
	changed.emit()


func _read() -> void:
	error = ""
	_mtime = FileAccess.get_modified_time(PATH)
	var parsed := _parser.parse_toml(FileAccess.get_file_as_string(PATH))
	if not parsed.ok:
		error = "workshop.toml: " + str(parsed.error)
		push_warning(error)
		return
	_images.clear()
	_solid.clear()
	var data: Dictionary = parsed.data
	room = ROOM_DEFAULTS.duplicate()
	var r: Dictionary = data.get("room", {})
	for k in room:
		if r.has(k):
			room[k] = type_convert(r[k], typeof(room[k]))
	room.width = snap_width(room.width)
	room.height = snap_height(room.height)
	backdrops.clear()
	for b in data.get("backdrop", []):
		backdrops.append({image = str(b.get("image", "")), parallax = float(b.get("parallax", 0.1)), up = int(b.get("up", 0))})
	# Items that did not change keep their uid: the sandbox does not start
	# their loose objects again.
	var old := items
	items = []
	for t in TYPES:
		for d in data.get(t, []):
			var it := make_item(t, d)
			for o in old:
				var same: Dictionary = o.duplicate()
				same.uid = it.uid
				if same == it:
					it.uid = o.uid
					old.erase(o)
					break
			items.append(it)


## A complete item from the fields that are given.
func make_item(type: String, fields: Dictionary) -> Dictionary:
	var it := ITEM_DEFAULTS.duplicate()
	for k in it:
		if fields.has(k):
			it[k] = type_convert(fields[k], typeof(it[k]))
	it.type = type
	it.x = int(fields.get("x", 0))
	it.uid = _next_uid
	_next_uid += 1
	return it


func to_toml() -> String:
	var lines: PackedStringArray = [
		"# The workshop's layout, made in the workshop editor (Devkit F4). It reloads",
		"# while the game runs. Sizes are in cells; x is the left edge; \"up\" is how far",
		"# a piece's bottom is above the floor, \"down\" how far its top is below the",
		"# ceiling.",
		"",
		"[room]",
	]
	for k in ROOM_DEFAULTS:
		lines.append("%s = %s" % [k, _value(room[k])])
	for b in backdrops:
		lines.append("")
		lines.append("[[backdrop]]")
		lines.append("image = %s" % _value(b.image))
		lines.append("parallax = %s" % _value(b.parallax))
		lines.append("up = %s" % _value(b.up))
	for t in TYPES:
		for it in items:
			if it.type != t:
				continue
			lines.append("")
			lines.append("[[%s]]" % t)
			lines.append("x = %d" % it.x)
			for k in ITEM_DEFAULTS:
				if it[k] != ITEM_DEFAULTS[k]:
					lines.append("%s = %s" % [k, _value(it[k])])
	return "\n".join(lines) + "\n"


static func _value(v: Variant) -> String:
	if v is float:
		return String.num(v, 3) if v != floorf(v) else "%.1f" % v
	if v is String:
		return "\"%s\"" % v.replace("\\", "\\\\").replace("\"", "\\\"")
	return str(v)


## Returns "" or the problem.
func save() -> String:
	var f := FileAccess.open(PATH, FileAccess.WRITE)
	if f == null:
		return "could not write %s (%s)" % [PATH, error_string(FileAccess.get_open_error())]
	f.store_string(to_toml())
	f.close()
	_mtime = FileAccess.get_modified_time(PATH)
	dirty = false
	return ""


## The whole layout, for undo.
func snapshot() -> Dictionary:
	return {room = room.duplicate(), backdrops = backdrops.duplicate(true), items = items.duplicate(true)}


func restore(s: Dictionary) -> void:
	room = s.room.duplicate()
	backdrops = s.backdrops.duplicate(true)
	items = s.items.duplicate(true)
	commit()


## Call after an edit: redraws and tells the sandbox.
func commit() -> void:
	dirty = true
	rebuild()
	changed.emit()


# ------------------------------------------------------------------ geometry

static func snap_width(w: int) -> int:
	return clampi(ceili(float(w) / STEP_W) * STEP_W, MIN_W, MAX_W)


static func snap_height(h: int) -> int:
	return clampi(ceili(float(h) / STEP_H) * STEP_H, MIN_H, MAX_H)


## The row the floor starts at: things stand on the row above it.
func floor_y() -> int:
	return int(room.height) - int(room.floor)


func wrap_x(x: int) -> int:
	return posmod(x, int(room.width))


## The object a layout item places, or {} if it is gone.
func object_of(it: Dictionary) -> Dictionary:
	return Objects.find("%s/%s.toml" % [Objects.DIR, it.object])


## What an item covers, in world cells (x not wrapped).
func rect_of(it: Dictionary) -> Rect2i:
	var size := Vector2i(it.w, it.h)
	match it.type:
		"area":
			return Rect2i(it.x, 0, maxi(1, it.w), int(room.height))
		"object":
			var o := object_of(it)
			size = Vector2i(o.w, o.h) if not o.is_empty() else Vector2i(16, 16)
		"picture":
			var img := image(PICTURE_DIR, it.image)
			size = img.get_size() if img != null else Vector2i(16, 16)
	size = size.max(Vector2i.ONE)
	if it.down >= 0:
		return Rect2i(it.x, int(room.ceiling) + it.down, size.x, size.y)
	return Rect2i(it.x, floor_y() - it.up - size.y, size.x, size.y)


## Moves an item so its top-left cell is at `at`, keeping what it is measured from.
func place_at(it: Dictionary, at: Vector2i) -> void:
	it.x = wrap_x(at.x)
	if it.type == "area":
		return
	var h := rect_of(it).size.y
	if it.down >= 0:
		it.down = maxi(0, at.y - int(room.ceiling))
	else:
		it.up = floor_y() - at.y - h


func find(uid: int) -> Dictionary:
	for it in items:
		if it.uid == uid:
			return it
	return {}


## The first item with that name: how game code finds a piece (to upgrade
## "storage cabinet" from the wooden to the iron one, set its object).
func find_named(n: String) -> Dictionary:
	for it in items:
		if it.name == n:
			return it
	return {}


## Swaps a piece for another object, standing on the same spot, centered.
func swap(it: Dictionary, object: String) -> void:
	var was := rect_of(it)
	it.object = object
	var now := rect_of(it)
	it.x = wrap_x(was.position.x + (was.size.x - now.size.x) / 2)


## The area at x, or {}.
func area_at(x: int) -> Dictionary:
	for it in items:
		if it.type == "area" and posmod(x - it.x, int(room.width)) < it.w:
			return it
	return {}


## What is wrong with the layout: [{uid, text}].
func problems() -> Array:
	var out: Array = []
	for it in items:
		if it.x >= int(room.width):
			out.append({uid = it.uid, text = "%s is past the end of the room" % title(it)})
		if it.type == "object":
			var o := object_of(it)
			if o.is_empty():
				out.append({uid = it.uid, text = "%s: there is no object %s" % [title(it), it.object]})
			elif Objects.check(o).level == Objects.Level.ERROR:
				out.append({uid = it.uid, text = "%s: %s" % [title(it), "; ".join(Objects.check(o).problems)]})
		elif it.type == "picture" and image(PICTURE_DIR, it.image) == null:
			out.append({uid = it.uid, text = "%s: there is no picture %s" % [title(it), it.image]})
	return out


## What to call an item: its own name, or what it is.
func title(it: Dictionary) -> String:
	if not str(it.name).is_empty():
		return it.name
	match it.type:
		"object":
			return str(it.object).get_file().replace("_", " ")
		"picture":
			return str(it.image).get_basename()
		"opening":
			return "window"
	return str(it.type)


## The bodies a new world starts with.
func loose_items() -> Array:
	return items.filter(func(it: Dictionary) -> bool: return it.type == "object" and is_loose(it))


func is_loose(it: Dictionary) -> bool:
	return it.loose and str(object_of(it).get("kind", "fixture")) != "fixture"


# ------------------------------------------------------------------ cells

func material(name: String) -> int:
	return int(Substances.get_value(name, "id")) if Substances.has(name) else 0


## An object's cells as material ids, per layer: {w, h, grid, back, front}
## (PackedInt32Array; layers it does not have are left out). With a front layer
## also still (the front without its fittings' moving parts) and moving (those,
## one per fitting, over its part).
func cells_of(o: Dictionary, flip: bool = false) -> Dictionary:
	var key := "%s|%s" % [o.path, flip]
	if _cells.has(key):
		return _cells[key]
	var ids := PackedInt32Array([0])
	for n in Objects.check(o).names:
		ids.append(material(n) if n != "" else 0)
	ids.resize(256) # Objects.INSIDE and anything unknown: nothing
	var out := {w = o.w, h = o.h}
	for k in Objects.layer_keys(o):
		var g: PackedByteArray = o[k]
		var mats := PackedInt32Array()
		mats.resize(g.size())
		for y in o.h:
			for x in o.w:
				mats[y * o.w + (o.w - 1 - x if flip else x)] = ids[g[y * o.w + x]]
		out[k] = mats
	if out.has("front"): # what moves, apart from what does not
		out.still = out.front.duplicate()
		out.moving = []
		for f in _fittings_of(o, flip):
			var mats := PackedInt32Array()
			mats.resize(f.part.size.x * f.part.size.y)
			for y in f.part.size.y:
				for x in f.part.size.x:
					var at: Vector2i = f.part.position + Vector2i(x, y)
					if at.x >= 0 and at.y >= 0 and at.x < o.w and at.y < o.h:
						mats[y * f.part.size.x + x] = out.front[at.y * o.w + at.x]
						out.still[at.y * o.w + at.x] = 0
			out.moving.append(mats)
	_cells[key] = out
	return out


## Which layer each part of a placed object goes on: [[layer, mats]]. An item
## with a layer of its own puts all of the object there, back to front.
func parts_of(it: Dictionary) -> Array:
	var o := object_of(it)
	if o.is_empty():
		return []
	var c := cells_of(o, it.flip)
	var out: Array = []
	for k in ["back", "grid", "front"]:
		if c.has(k):
			var to: String = "main" if k == "grid" else k
			if is_loose(it):
				to = "loose"
			elif it.layer in LAYERS:
				to = it.layer
			out.append([to, c[k]])
	return out


# ------------------------------------------------------------------ fittings

const DOOR_EDGE := 0.12 ## how wide an open door looks, of its width shut
const PLUG_LIFT := 8 ## cells a drain's plug is pulled up


## An object's fittings where they are on it, turned left to right with it.
func _fittings_of(o: Dictionary, flip: bool) -> Array:
	if not flip:
		return o.get("fittings", [])
	return o.get("fittings", []).map(func(f: Dictionary) -> Dictionary:
		var n := f.duplicate()
		n.handle.x = o.w - 1 - f.handle.x
		n.part.position.x = o.w - f.part.end.x
		n.port.position.x = o.w - f.port.end.x
		n.hinge = "right" if f.hinge == "left" else "left"
		return n)


## An item's fittings in the world. None if the item puts all of the object on
## one layer: then it is only a picture (or only solid).
func _place_fittings(it: Dictionary) -> Array:
	var o := object_of(it)
	if it.layer != "" or o.is_empty() or o.kind != "fixture":
		return []
	var at := rect_of(it).position
	var out: Array = []
	var list := _fittings_of(o, it.flip)
	for i in list.size():
		var f := Objects.moved_fitting(list[i], at)
		if not Objects.fitting_problem(o, f).is_empty():
			continue
		f.key = "%d:%d" % [it.uid, i]
		f.uid = it.uid
		f.title = title(it)
		f.index = i
		out.append(f)
	return out


func pose(f: Dictionary) -> float:
	return _poses.get(f.key, f.start)


## Draws a fitting as far open as `v` (0 shut .. 1 open).
func set_pose(f: Dictionary, v: float) -> void:
	if is_equal_approx(pose(f), v):
		return
	_poses[f.key] = v
	_draw_front()
	version += 1


## Everything as the layout has it at the start.
func reset_poses() -> void:
	_poses.clear()
	_draw_front()
	version += 1


## Where the hand takes a fitting: its handle goes along with the moving part.
func handle_of(f: Dictionary) -> Vector2:
	var at := Vector2(f.handle) + Vector2(0.5, 0.5)
	var v := pose(f)
	match f.kind:
		"door":
			var r := _door_rect(f.part, f.hinge, v)
			at.x = r.position.x + (at.x - f.part.position.x) * r.size.x / f.part.size.x
		"drain":
			at.y -= roundi(PLUG_LIFT * v)
	return at


## The cells an ever wider open door still hides, at the side of its hinge.
static func _door_rect(part: Rect2i, hinge: String, v: float) -> Rect2i:
	var edge := mini(part.size.x, maxi(3, roundi(part.size.x * DOOR_EDGE)))
	var w := roundi(lerpf(part.size.x, edge, v))
	return Rect2i(part.position.x if hinge == "left" else part.end.x - w, part.position.y, w, part.size.y)


## A moving part (`mats`, over f.part) as it looks at v: [Rect2i, mats].
static func _moved_part(f: Dictionary, mats: PackedInt32Array, v: float) -> Array:
	var part: Rect2i = f.part
	if v <= 0.0:
		return [part, mats]
	var out := PackedInt32Array()
	match f.kind:
		"door":
			var r := _door_rect(part, f.hinge, v)
			out.resize(r.size.x * r.size.y)
			for x in r.size.x:
				var from := int((x + 0.5) * part.size.x / r.size.x)
				for y in r.size.y:
					out[y * r.size.x + x] = mats[y * part.size.x + from]
			return [r, out]
		"drain":
			return [Rect2i(part.position - Vector2i(0, roundi(PLUG_LIFT * v)), part.size), mats]
	# A handle turns about its middle, the way the hand turned it. Every cell
	# looks up the one it came from, so it keeps to the grid.
	var n := ceili(Vector2(part.size).length()) | 1
	var mid := Vector2(part.position) + Vector2(part.size) * 0.5
	var r := Rect2i(Vector2i(roundi(mid.x - n * 0.5), roundi(mid.y - n * 0.5)), Vector2i(n, n))
	out.resize(n * n)
	for y in n:
		for x in n:
			var d := (Vector2(r.position) + Vector2(x + 0.5, y + 0.5) - mid).rotated(v * TAU) + Vector2(part.size) * 0.5
			var c := Vector2i(d.floor())
			if c.x >= 0 and c.y >= 0 and c.x < part.size.x and c.y < part.size.y:
				out[y * n + x] = mats[c.y * part.size.x + c.x]
	return [r, out]


## The front layer, with every door and handle where it is now.
func _draw_front() -> void:
	front.clear()
	for it in items:
		if it.type != "object" or _hidden.has(it.uid):
			continue
		var r := rect_of(it)
		var moving := _place_fittings(it).filter(func(f: Dictionary) -> bool: return f.part.has_area())
		if moving.is_empty():
			for p in parts_of(it):
				if p[0] == "front":
					front.stamp(r.position.x, r.position.y, r.size.x, r.size.y, p[1])
			continue
		var c := cells_of(object_of(it), it.flip)
		if not c.has("front"):
			continue
		front.stamp(r.position.x, r.position.y, r.size.x, r.size.y, c.still)
		for f in moving:
			var m := _moved_part(f, c.moving[f.index], pose(f))
			front.stamp(m[0].position.x, m[0].position.y, m[0].size.x, m[0].size.y, m[1])


func layer(n: String) -> CellLayer:
	return {wall = wall, back = back, main = main, front = front, loose = loose}[n]


## Redraws the still layers from the layout, leaving out the items in
## `hidden` (uid -> true): the editor draws those itself while they move.
func rebuild(hidden: Dictionary = {}) -> void:
	_ids = _substance_ids()
	var w := int(room.width)
	var h := int(room.height)
	_hidden = hidden.duplicate()
	fittings = []
	for l: CellLayer in [wall, back, main, front, rails, loose]:
		if l.get_width() != w or l.get_height() != h:
			l.create(w, h)
		else:
			l.clear()
	_draw_wall(0, w, room.wall_substance)
	var shown := items.filter(func(it: Dictionary) -> bool: return not hidden.has(it.uid))
	for it in shown:
		if it.type == "area" and not str(it.wall).is_empty():
			_draw_wall(it.x, mini(it.w, w), it.wall)
	for it in shown:
		if it.type == "opening":
			_cut(it)
	main.fill_rect(0, floor_y(), w, int(room.floor), material(room.floor_substance))
	main.fill_rect(0, 0, w, int(room.ceiling), material(room.ceiling_substance))
	for it in shown:
		if it.type == "object":
			var r := rect_of(it)
			fittings.append_array(_place_fittings(it))
			for p in parts_of(it):
				if p[0] == "front":
					continue # with the doors, below
				layer(p[0]).stamp(r.position.x, r.position.y, r.size.x, r.size.y, p[1])
			var o := object_of(it)
			if o.get("clamp", false) and o.kind == "fixture" and o.has("back"):
				rails.stamp(r.position.x, r.position.y, r.size.x, r.size.y, cells_of(o, it.flip).back)
	_draw_front()
	version += 1
	layers_changed.emit()


## Where a clamp would be fixed to hold something at the cell `at`: the nearest
## rail straight left, right, above or below it, at most `reach` cells away.
## {cell, rect}: the rail's cell, and the cells of the metal bar from there to
## `at`; {} if there is none.
func rail_near(at: Vector2i, reach: int) -> Dictionary:
	for d in reach + 1:
		for dir: Vector2i in [Vector2i.LEFT, Vector2i.RIGHT, Vector2i.UP, Vector2i.DOWN]:
			var cell := at + dir * d
			if rails.material_at(cell.x, cell.y) == 0:
				continue
			# The bar goes right across the rail and grips its far side.
			var far := _across(cell, dir)
			var near := at if d > 0 else _across(cell, -dir)
			var thick := Vector2i(absi(dir.y), absi(dir.x))
			var a := Vector2i(mini(far.x, near.x), mini(far.y, near.y)) - thick
			var b := Vector2i(maxi(far.x, near.x), maxi(far.y, near.y)) + thick
			return {cell = cell, rect = Rect2i(a, b - a + Vector2i.ONE)}
	return {}


## One cell past the rail's far side, going from `cell` (at most 4 cells on).
func _across(cell: Vector2i, dir: Vector2i) -> Vector2i:
	for k in 4:
		if rails.material_at(cell.x, cell.y) == 0:
			break
		cell += dir
	return cell


## A stretch of wall, with joints one cell wide (in ash, for mortar) if it has
## a pattern.
func _draw_wall(x0: int, w: int, substance: String) -> void:
	var h := int(room.height)
	wall.fill_rect(x0, 0, w, h, material(substance))
	var joint := material("ash")
	match room.wall_pattern:
		"blocks": # 32 x 16 blocks, every other row shifted by half
			for row in ceili(h / 16.0):
				wall.fill_rect(x0, row * 16, w, 1, joint)
				var first := ceili((x0 - (row % 2) * 16) / 32.0) * 32 + (row % 2) * 16
				for x in range(first, x0 + w, 32):
					wall.fill_rect(x, row * 16, 1, 16, joint)
		"planks":
			for x in range(ceili(x0 / 16.0) * 16, x0 + w, 16):
				wall.fill_rect(x, 0, 1, h, joint)


## The rows of an opening's shape, grown by `grow` cells: [[x, y, width]].
func opening_rows(it: Dictionary, grow: int = 0) -> Array:
	var r := rect_of(it).grow(grow)
	var out: Array = []
	for i in r.size.y:
		var inset := 0
		var half := r.size.x * 0.5
		var curve := 0.0 # height of the rounded part
		var from_center := 0.0
		if it.shape == "arch":
			curve = minf(half, r.size.y)
			from_center = curve - i - 0.5
		elif it.shape == "round":
			curve = r.size.y * 0.5
			from_center = absf(curve - i - 0.5)
		if curve > 0.0 and from_center > 0.0:
			inset = roundi(half * (1.0 - sqrt(maxf(0.0, 1.0 - pow(from_center / curve, 2.0)))))
		if r.size.x - 2 * inset > 0:
			out.append([r.position.x + inset, r.position.y + i, r.size.x - 2 * inset])
	return out


func _cut(it: Dictionary) -> void:
	if not str(it.frame).is_empty() and it.frame_size > 0:
		for r in opening_rows(it, it.frame_size):
			wall.fill_rect(r[0], r[1], r[2], 1, material(it.frame))
	for r in opening_rows(it):
		wall.fill_rect(r[0], r[1], r[2], 1, 0)


# ------------------------------------------------------------------ images

## The PNGs in a folder, by file name.
func images_in(dir: String) -> PackedStringArray:
	var out: PackedStringArray = []
	var d := DirAccess.open(dir)
	if d != null:
		for f in d.get_files():
			if f.get_extension().to_lower() == "png":
				out.append(f)
	out.sort()
	return out


## A PNG from one of the folders (RGBA8), or null. Read straight from the file,
## so a picture just dropped in the folder shows without an import.
func image(dir: String, file: String) -> Image:
	if file.is_empty():
		return null
	var path := dir + "/" + file
	if not _images.has(path):
		var img: Image = null
		if FileAccess.file_exists(path):
			img = Image.load_from_file(ProjectSettings.globalize_path(path))
			if img != null:
				img.convert(Image.FORMAT_RGBA8)
		_images[path] = img
	return _images[path]


## Forgets the pictures read so far, to read them again.
func refresh_images() -> void:
	_images.clear()
	_solid.clear()
	rebuild()


## The backdrops over a window of size cells whose top-left is world cell
## `cam`: far ones move less than the room when the player pans. Only what the
## windows show is drawn (null if there is none in sight), or all of it with
## `everywhere`, for when the wall is hidden.
func backdrop_image(cam: Vector2i, size: Vector2i, everywhere: bool = false) -> Image:
	var view := Rect2i(Vector2i.ZERO, size)
	var holes: Array[Rect2i] = []
	if everywhere:
		holes.append(view)
	else:
		for it in items:
			if it.type != "opening":
				continue
			var r := rect_of(it)
			r.position -= cam
			r.position.x = posmod(r.position.x + r.size.x, int(room.width)) - r.size.x
			while r.position.x < size.x:
				if r.intersects(view):
					holes.append(r.intersection(view))
				r.position.x += int(room.width)
	if holes.is_empty() or backdrops.is_empty():
		return null
	var out := Image.create_empty(size.x, size.y, false, Image.FORMAT_RGBA8)
	var w := int(room.width)
	var low := int(room.height) - SCREEN_H # the camera's lowest row: backdrops line up with the room there
	for b in backdrops:
		var img := image(BACKDROP_DIR, b.image)
		if img == null:
			continue
		var iw := img.get_width()
		var solid: bool = _is_solid(b.image, img)
		# Going once around the ring must shift the image by whole widths, or it
		# would jump at the seam.
		var p := roundf(float(b.parallax) * w / iw) * iw / w
		var x := posmod(-floori(cam.x * p), iw) - iw
		var y := floor_y() - int(b.up) - img.get_height() - low + floori((low - cam.y) * float(b.parallax))
		while x < size.x:
			for hole in holes:
				var part := Rect2i(Vector2i(x, y), img.get_size()).intersection(hole)
				if not part.has_area():
					continue
				var from := Rect2i(part.position - Vector2i(x, y), part.size)
				if solid:
					out.blit_rect(img, from, part.position)
				else:
					out.blend_rect(img, from, part.position)
			x += iw
	return out


## The pictures on a layer ("wall", "back" or "front") over the same window.
func pictures_image(layer_name: String, cam: Vector2i, size: Vector2i, hidden: Dictionary = {}) -> Image:
	var out: Image = null
	for it in items:
		if it.type != "picture" or hidden.has(it.uid) or (it.layer if it.layer != "" else "wall") != layer_name:
			continue
		var img := image(PICTURE_DIR, it.image)
		if img == null:
			continue
		if out == null:
			out = Image.create_empty(size.x, size.y, false, Image.FORMAT_RGBA8)
		var r := rect_of(it)
		if it.flip:
			img = img.duplicate()
			img.flip_x()
		var x := posmod(r.position.x - cam.x + r.size.x, int(room.width)) - r.size.x
		while x < size.x:
			out.blend_rect(img, Rect2i(Vector2i.ZERO, r.size), Vector2i(x, r.position.y - cam.y))
			x += int(room.width)
	return out


func _is_solid(file: String, img: Image) -> bool:
	if not _solid.has(file):
		_solid[file] = img.detect_alpha() == Image.ALPHA_NONE
	return _solid[file]
