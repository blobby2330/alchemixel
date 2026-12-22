class_name Bench
extends Control
## The substance designer's test bench: a small world of its own that loads
## scenarios and fills their slots with the substances being tested.
##
## A scenario is res://data/scenarios/<name>.toml plus a PNG drawn at
## 1 pixel = 1 cell. The TOML's [legend] maps pixel colors to substances;
## "slot_a" and "slot_b" stand for the substance under test and the one
## picked to go with it. See res://data/scenarios/README.md.

signal ticked

const W := 256 ## bench world size in cells (a multiple of 128 by 64)
const H := 128
const TICK_HZ := 60.0
const SCENARIO_DIR := "res://data/scenarios"
const VESSELS_PATH := "res://data/vessels.toml"
const SEED := 1 ## fixed, so a restart replays the same way

var sim: SimWorld
var scenarios: Array = [] ## [{id, name, description, image, legend, vessels, spouts, slot_b}]
var scenario_index := 0
var slot_a := "" ## substance under test
var slot_b := ""
var paused := false
var speed := 1.0
var brush_radius := 3
var paint_substance := "" ## LMB paints this; "" = slot_a
var view_scale := 3
var error := ""
## A/B split: "" shows one world. "saved" adds a second world (B) where the
## substance under test is the version on disk, so edits can be judged
## against it. Any other value is a substance name: B runs the same scenario
## with that substance in slot A (a mutant, a rival, the original).
var split := ""
var sim_b: SimWorld
## Probes: up to MAX_PROBES pinned cells; each keeps the last PROBE_TICKS
## temperatures of A (and B) and the substance it last saw.
var probes: Array = [] ## [{cell, temp_a: PackedFloat32Array, temp_b, mat_a, mat_b}]
const MAX_PROBES := 4
const PROBE_TICKS := 600
const PROBE_COLORS := [Color(1.0, 0.85, 0.3), Color(0.4, 0.9, 1.0), Color(1.0, 0.45, 0.6), Color(0.6, 1.0, 0.5)]

var _view: TextureRect
var _view_b: TextureRect
var _overlay: Control
var _tex: ImageTexture
var _ess: ImageTexture
var _tex_b: ImageTexture
var _ess_b: ImageTexture
var _shader_b: ShaderMaterial
var _last_wall_mat := -1
var _mouse_lane := -1 ## which view the mouse is over: 0 = A, 1 = B, -1 = neither
var _hands: Dictionary = {} ## world instance id -> [{id, x, y, motion, ...}] (scripted tool hands)
var _vessel_kind: Dictionary = {} ## vessel id -> [type name, wall material id], for save_as_scenario
var show_loupe := true
var recording := false ## hides the loupe while the Devkit records a GIF
var _loupe: TextureRect
var _loupe_tex: ImageTexture
var _loupe_shader: ShaderMaterial
const LOUPE_CELLS := Vector2i(20, 14)
const LOUPE_SCALE := 8
var _shader: ShaderMaterial
var _accum := 0.0
var _shader_time := 0.0
var _scenario_ticks := 0
var _vessel_types: Array = []
var _vessel_masks: Dictionary = {} ## vessel name -> Image
var _last_paint := Vector2i(-99999, -99999)


func _ready() -> void:
	clip_contents = true
	mouse_filter = Control.MOUSE_FILTER_STOP
	_view = TextureRect.new()
	_view.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_view.stretch_mode = TextureRect.STRETCH_SCALE
	_view.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	_view.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_shader = ShaderMaterial.new()
	_shader.shader = load("res://shaders/cells.gdshader")
	_shader.set_shader_parameter("world_width", W)
	_shader.set_shader_parameter("use_essences", true)
	_view.material = _shader
	add_child(_view)
	_view_b = _view.duplicate() as TextureRect
	_shader_b = _shader.duplicate() as ShaderMaterial
	_view_b.material = _shader_b
	_view_b.visible = false
	add_child(_view_b)
	_loupe = TextureRect.new()
	_loupe.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_loupe.stretch_mode = TextureRect.STRETCH_SCALE
	_loupe.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	_loupe.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_loupe_shader = ShaderMaterial.new()
	_loupe_shader.shader = _shader.shader
	_loupe_shader.set_shader_parameter("world_width", W)
	_loupe.material = _loupe_shader
	_loupe.visible = false
	add_child(_loupe)
	_overlay = Control.new()
	_overlay.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_overlay.set_anchors_preset(Control.PRESET_FULL_RECT)
	_overlay.draw.connect(_draw_overlay)
	add_child(_overlay)
	resized.connect(_layout)
	load_scenarios()
	Substances.changed.connect(_on_library_changed)
	restart()


func _exit_tree() -> void:
	sim = null
	sim_b = null


# ------------------------------------------------------------------ scenarios

func load_scenarios() -> void:
	scenarios.clear()
	var dir := DirAccess.open(SCENARIO_DIR)
	if dir == null:
		error = "no folder " + SCENARIO_DIR
		return
	var parser := SimWorld.new()
	var files := dir.get_files()
	files.sort()
	for f in files:
		if f.get_extension() != "toml":
			continue
		var parsed := parser.parse_toml(FileAccess.get_file_as_string(SCENARIO_DIR + "/" + f))
		if not parsed.ok:
			error = "%s: %s" % [f, parsed.error]
			continue
		var d: Dictionary = parsed.data
		d["id"] = f.get_basename()
		scenarios.append(d)
	scenarios.sort_custom(func(a, b): return int(a.get("order", 99)) < int(b.get("order", 99)))


func scenario() -> Dictionary:
	return scenarios[scenario_index] if scenario_index < scenarios.size() else {}


func scenario_uses_slot_b() -> bool:
	return scenario().get("legend", {}).values().has("slot_b") or _spouts_use("slot_b")


func _spouts_use(slot: String) -> bool:
	for s in scenario().get("spout", []):
		if str(s.get("substance", "")) == slot:
			return true
	return false


func set_scenario(i: int) -> void:
	scenario_index = clampi(i, 0, maxi(0, scenarios.size() - 1))
	var sb := str(scenario().get("slot_b", ""))
	if not sb.is_empty() and Substances.has(sb):
		slot_b = sb
	restart()


## Rebuilds the world (both worlds, when split) from the scenario. Same seed,
## so the same start.
func restart() -> void:
	error = ""
	_scenario_ticks = 0
	_accum = 0.0
	for p in probes:
		p.temp_a = PackedFloat32Array()
		p.temp_b = PackedFloat32Array()
	_hands.clear()
	sim = _build_world(slot_a, "")
	sim_b = null
	if not split.is_empty():
		sim_b = _build_world(b_substance(), b_swap())
	_view_b.visible = sim_b != null
	_tex_b = null
	_ess_b = null
	_refresh_palette()
	_layout()


## The substance in B's slot A.
func b_substance() -> String:
	return slot_a if split == "saved" else split


## The substance whose saved version B uses, or "".
func b_swap() -> String:
	return slot_a if split == "saved" else ""


func set_split(mode: String) -> void:
	split = mode
	restart()


func _build_world(a: String, swap: String) -> SimWorld:
	var w := SimWorld.new()
	w.create(W, H, 0)
	var e := Substances.attach(w, swap)
	if not e.is_empty():
		error = e
	_load_vessel_config(w)
	var sc := scenario()
	if sc.is_empty():
		return w
	# Vessels first, so the picture paints around their walls.
	var filled: Array = []
	var stoppered: Array = [] ## [vessel id, stopper substance]
	var kinds := {}
	for v in sc.get("vessel", []):
		var type_name := str(v.get("type", "beaker"))
		var id := _spawn_vessel(w, type_name, float(v.get("x", W / 2)), float(v.get("y", H / 2)))
		if id >= 0:
			kinds[id] = [type_name, _last_wall_mat]
			if v.has("fill"):
				filled.append([id, str(v.fill), float(v.get("level", 0.6))])
			if v.has("stopper"):
				stoppered.append([id, str(v.stopper)])
	if swap.is_empty() and a == slot_a:
		_vessel_kind = kinds
	_paint_image(w, sc, a)
	_spawn_tools(w, sc, a)
	if not filled.is_empty() or not stoppered.is_empty():
		# Let the vessels land before filling them, so what goes in is
		# carried from the start.
		for i in 300:
			w.step()
			var resting := true
			for f in filled + stoppered:
				var info := w.get_vessel_info(f[0])
				resting = resting and (info.is_empty() or info.resting)
			if resting:
				break
		for f in filled:
			_fill_vessel(w, f[0], _slot(w, f[1], a), f[2])
		for s in stoppered:
			var m := _slot(w, s[1], a)
			if m > 0:
				w.stopper_vessel(s[0], m, 3)
	return w


## Objects from the library ([[object]]), lumps of a substance ([[lump]],
## for tools to work on) and objects held by a scripted hand ([[hand]]): the
## Grind and Squeeze scenarios.
func _spawn_tools(w: SimWorld, sc: Dictionary, a: String) -> void:
	var hands: Array = []
	for o in sc.get("object", []):
		_spawn_named(w, str(o.get("name", "")), float(o.get("x", W / 2)), float(o.get("y", H / 2)))
	for l in sc.get("lump", []):
		var m := _slot(w, str(l.get("substance", "slot_a")), a)
		if m <= 0:
			continue
		var cx := float(l.get("x", W / 2))
		var cy := float(l.get("y", H / 2))
		var rx := float(l.get("w", 10)) * 0.5
		var ry := float(l.get("h", 10)) * 0.5
		var cells := PackedInt32Array()
		for y in range(int(cy - ry), int(cy + ry) + 1):
			for x in range(int(cx - rx), int(cx + rx) + 1):
				var dx := (x + 0.5 - cx) / rx
				var dy := (y + 0.5 - cy) / ry
				if dx * dx + dy * dy <= 1.0:
					cells.append_array([x, y, m])
		w.add_chunk(cells)
	for h in sc.get("hand", []):
		var id := _spawn_named(w, str(h.get("name", "")), float(h.get("x", W / 2)), float(h.get("y", 20)))
		if id >= 0:
			hands.append({id = id, x = float(h.get("x", W / 2)), y = float(h.get("y", 20)),
				motion = str(h.get("motion", "grind")), depth = float(h.get("depth", 8)),
				sweep = float(h.get("sweep", 6)), rest_y = 0.0, start = int(h.get("start", 60)), period = float(h.get("period", 50))})
	_hands[w.get_instance_id()] = hands


func _spawn_named(w: SimWorld, name: String, x: float, y: float) -> int:
	for o in Objects.objects:
		if str(o.name) == name:
			var why := []
			var id := Objects.spawn(w, o, x, y, 0, why)
			if id < 0:
				error = str(why[0]) if not why.is_empty() else "could not place " + name
			return id
	error = "scenario wants unknown object " + name
	return -1


## The scripted hands: each holds its object from `start` on and moves it.
## grind: down onto the work, pressing `depth` cells past where it stops, and
## back and forth by `sweep`. press: screws down `depth` cells past the work
## over `period` ticks, and holds there.
func _run_hands(w: SimWorld) -> void:
	for h in _hands.get(w.get_instance_id(), []):
		var info := w.get_vessel_info(h.id)
		if info.is_empty():
			continue
		var t: int = _scenario_ticks - int(h.start)
		if t < 0:
			continue
		if t == 0 or not info.held:
			w.grab_vessel(h.id, info.x, info.y)
			h.rest_y = float(info.y)
		var ty: float
		var tx: float = h.x
		if h.motion == "press":
			ty = lerpf(h.rest_y, H + h.depth, clampf(t / maxf(1.0, h.period), 0.0, 1.0))
		else:
			# Round and round: pressed down onto the work (which holds it up),
			# easing off as it swings to the sides so it can ride over.
			var a: float = t * TAU / maxf(1.0, h.period)
			tx += h.sweep * sin(a)
			ty = H + h.depth * (0.55 + 0.45 * cos(2.0 * a)) - 12.0 * (1.0 - cos(2.0 * a)) * 0.5
		w.set_vessel_target(h.id, tx, minf(ty, H + h.depth), 0.0)


func _slot(w: SimWorld, s: String, a: String) -> int:
	var name := s
	if s == "slot_a":
		name = a
	elif s == "slot_b":
		name = slot_b
	return w.find_material(name) if not name.is_empty() else -1


func _paint_image(w: SimWorld, sc: Dictionary, a: String) -> void:
	var path := SCENARIO_DIR + "/" + str(sc.get("image", str(sc.id) + ".png"))
	var img := Image.load_from_file(ProjectSettings.globalize_path(path))
	if img == null or img.is_empty():
		var tex := load(path) as Texture2D
		if tex == null:
			error = "could not load " + path
			return
		img = tex.get_image()
	img.convert(Image.FORMAT_RGBA8)
	var legend := {}
	var leg: Dictionary = sc.get("legend", {})
	for k in leg:
		legend[str(k).to_lower().trim_prefix("#")] = _slot(w, str(leg[k]), a)
	var data := img.get_data()
	var iw := mini(img.get_width(), W)
	var ih := mini(img.get_height(), H)
	var stride := img.get_width() * 4
	var oy := H - ih # pictures shorter than the bench sit on its floor
	for y in ih:
		for x in iw:
			var o := y * stride + x * 4
			if data[o + 3] < 128:
				continue
			var key := "%02x%02x%02x" % [data[o], data[o + 1], data[o + 2]]
			var m: int = legend.get(key, -1)
			if m > 0:
				w.paint(x, y + oy, 0, m, true)


func _fill_vessel(w: SimWorld, id: int, mat: int, level: float) -> void:
	if mat < 0:
		return
	var info := w.get_vessel_info(id)
	if info.is_empty():
		return
	# Only the vessel's inside (vessel_at also answers for a margin around the
	# walls, which would spill some outside).
	var raster := w.get_vessel_raster(id)
	var y0 := int(info.y - info.cy) - 1
	var top := y0 + int(float(info.h) * (1.0 - level))
	for k in range(0, raster.size(), 4):
		if raster[k + 2] == 2 and raster[k + 1] >= top:
			w.paint(raster[k], raster[k + 1], 0, mat, true)


func _load_vessel_config(w: SimWorld) -> void:
	var text := FileAccess.get_file_as_string(VESSELS_PATH)
	if text.is_empty() or not w.load_vessel_config(text).is_empty():
		return
	_vessel_types = w.get_vessel_types()
	for t in _vessel_types:
		var n := str(t.name)
		if _vessel_masks.has(n):
			continue
		var path := "res://" + str(t.mask)
		var img := Image.load_from_file(ProjectSettings.globalize_path(path))
		if img == null or img.is_empty():
			var tex := load(path) as Texture2D
			img = tex.get_image() if tex else null
		_vessel_masks[n] = img


func _spawn_vessel(w: SimWorld, type_name: String, x: float, y: float) -> int:
	for t in _vessel_types:
		if str(t.name) == type_name and _vessel_masks.get(type_name) != null:
			var mat := w.find_material(str(t.material))
			if mat < 0:
				mat = w.find_material("glass")
			_last_wall_mat = mat
			return w.add_vessel(_vessel_masks[type_name], mat, x, y)
	error = "scenario wants unknown vessel " + type_name
	return -1


func _run_spouts(w: SimWorld, a: String) -> void:
	for s in scenario().get("spout", []):
		var until := int(s.get("ticks", 240))
		if _scenario_ticks > until:
			continue
		var every := maxi(1, int(s.get("every", 1)))
		if _scenario_ticks % every != 0:
			continue
		var m := _slot(w, str(s.get("substance", "slot_a")), a)
		if m > 0:
			w.paint(int(s.get("x", W / 2)), int(s.get("y", 4)), int(s.get("radius", 1)), m, true)


# ------------------------------------------------------------------ loop

func step_once() -> void:
	_tick()
	paused = true


func _tick() -> void:
	_run_spouts(sim, slot_a)
	_run_hands(sim)
	sim.step()
	if sim_b != null:
		_run_spouts(sim_b, b_substance())
		_run_hands(sim_b)
		sim_b.step()
	_scenario_ticks += 1
	_sample_probes()
	ticked.emit()


func _process(delta: float) -> void:
	if sim == null or not is_visible_in_tree():
		return
	_handle_paint()
	if not paused:
		_accum += delta * speed
		var n := 0
		while _accum >= 1.0 / TICK_HZ and n < 8:
			_tick()
			_accum -= 1.0 / TICK_HZ
			n += 1
		if n == 8:
			_accum = 0.0
	var img := sim.get_view_image(0, 0, W, H)
	var ess := sim.get_view_essence_image(0, 0, W, H)
	if _tex == null:
		_tex = ImageTexture.create_from_image(img)
		_view.texture = _tex
		_ess = ImageTexture.create_from_image(ess)
		_shader.set_shader_parameter("essences", _ess)
	else:
		_tex.update(img)
		_ess.update(ess)
	if sim_b != null:
		var img_b := sim_b.get_view_image(0, 0, W, H)
		var ess_b := sim_b.get_view_essence_image(0, 0, W, H)
		if _tex_b == null:
			_tex_b = ImageTexture.create_from_image(img_b)
			_view_b.texture = _tex_b
			_ess_b = ImageTexture.create_from_image(ess_b)
			_shader_b.set_shader_parameter("essences", _ess_b)
		else:
			_tex_b.update(img_b)
			_ess_b.update(ess_b)
		_shader_b.set_shader_parameter("time", _shader_time)
	_update_loupe()
	_shader_time += delta
	_shader.set_shader_parameter("time", _shader_time)
	_overlay.queue_redraw()


func _on_library_changed(_origin: Object) -> void:
	# The library already pushed itself into our worlds; colors may differ.
	# Saving changes what B's "saved" version is, so push B again.
	if sim_b != null and split == "saved":
		Substances.attach(sim_b, b_swap())
	if not split.is_empty() and split != "saved" and not Substances.has(split):
		split = ""
	_refresh_palette()
	if not Substances.has(slot_a):
		slot_a = ""
	if not Substances.has(slot_b):
		slot_b = ""


func _refresh_palette() -> void:
	Substances.setup_shader(_shader)
	Substances.setup_shader(_shader_b, b_swap())
	if _loupe_shader:
		Substances.setup_shader(_loupe_shader, b_swap() if _mouse_lane == 1 else "")


## The loupe: the cells around the mouse at 8x, in the bench's top-right corner.
func _update_loupe() -> void:
	var on := show_loupe and not recording and mouse_in_view()
	_loupe.visible = on
	if not on:
		return
	var c := mouse_cell() - LOUPE_CELLS / 2
	var img := _lane_sim().get_view_image(c.x, c.y, LOUPE_CELLS.x, LOUPE_CELLS.y)
	if _loupe_tex == null:
		_loupe_tex = ImageTexture.create_from_image(img)
		_loupe.texture = _loupe_tex
	else:
		_loupe_tex.update(img)
	_loupe_shader.set_shader_parameter("world_offset", c)
	_loupe_shader.set_shader_parameter("time", _shader_time)
	_loupe.size = Vector2(LOUPE_CELLS * LOUPE_SCALE)
	# Keep it in the corner away from the mouse.
	var right := get_local_mouse_position().x < size.x * 0.5
	_loupe.position = Vector2(size.x - _loupe.size.x - 8 if right else 8.0, 8)


const LABEL_H := 16 ## room for the A / B labels above each view when split

func _layout() -> void:
	var px: Vector2
	if sim_b == null:
		view_scale = maxi(1, mini(int(size.x) / W, int(size.y) / H))
		px = Vector2(W, H) * view_scale
		_view.size = px
		_view.position = ((size - px) * 0.5).floor()
		return
	# Split: A above B, each with a label.
	view_scale = maxi(1, mini(int(size.x) / W, int(size.y - 2 * LABEL_H - 6) / (2 * H)))
	px = Vector2(W, H) * view_scale
	var total := Vector2(px.x, 2 * px.y + 2 * LABEL_H + 6)
	var origin := ((size - total) * 0.5).floor()
	_view.size = px
	_view.position = origin + Vector2(0, LABEL_H)
	_view_b.size = px
	_view_b.position = origin + Vector2(0, 2 * LABEL_H + 6 + px.y)


## The views on screen (A, or A and B with their labels), for recording.
func capture_rect() -> Rect2:
	var r := Rect2(_view.global_position, _view.size)
	if sim_b != null:
		r = r.merge(Rect2(_view_b.global_position, _view_b.size))
		r = r.grow_side(SIDE_TOP, LABEL_H)
	return r


## The views to record, with the world each one shows (see devkit.gd).
func capture_layers() -> Array:
	var out := [{view = _view, sim = sim, origin = Vector2i.ZERO, wrap = 0}]
	if sim_b != null:
		out.append({view = _view_b, sim = sim_b, origin = Vector2i.ZERO, wrap = 0})
	return out


func _lane_sim() -> SimWorld:
	return sim_b if _mouse_lane == 1 and sim_b != null else sim


func _lane_view(lane: int) -> TextureRect:
	return _view_b if lane == 1 else _view


# ------------------------------------------------------------------ painting

func mouse_cell() -> Vector2i:
	var m := get_local_mouse_position()
	var lane := 1 if sim_b != null and Rect2(_view_b.position, _view_b.size).has_point(m) else 0
	_mouse_lane = lane
	var p := (m - _lane_view(lane).position) / float(view_scale)
	return Vector2i(int(floor(p.x)), int(floor(p.y)))


func mouse_in_view() -> bool:
	var c := mouse_cell()
	return c.x >= 0 and c.y >= 0 and c.x < W and c.y < H and get_global_rect().has_point(get_global_mouse_position())


func _handle_paint() -> void:
	var lmb := Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT)
	var rmb := Input.is_mouse_button_pressed(MOUSE_BUTTON_RIGHT)
	if (not lmb and not rmb) or not mouse_in_view() or not _pressed_here:
		_last_paint = Vector2i(-99999, -99999)
		return
	var cell := mouse_cell()
	var from := cell if _last_paint.x == -99999 else _last_paint
	# Painting goes into both worlds, so A and B stay comparable; "the
	# substance under test" is each world's own slot A.
	var worlds := [[sim, slot_a]]
	if sim_b != null:
		worlds.append([sim_b, b_substance()])
	for wa in worlds:
		var w: SimWorld = wa[0]
		var m := 0 if rmb else w.find_material(paint_substance if not paint_substance.is_empty() else wa[1])
		if m < 0:
			continue
		var steps := maxi(1, int(Vector2(cell - from).length() / maxf(1.0, brush_radius * 0.5)))
		for i in steps + 1:
			var p := Vector2(from).lerp(Vector2(cell), float(i) / steps).round()
			w.paint(int(p.x), int(p.y), brush_radius, m, Input.is_key_pressed(KEY_SHIFT))
	_last_paint = cell


var _pressed_here := false


func _gui_input(event: InputEvent) -> void:
	if event is InputEventMouseButton:
		if event.button_index == MOUSE_BUTTON_LEFT and event.pressed and event.ctrl_pressed:
			if mouse_in_view():
				toggle_probe(mouse_cell())
			_pressed_here = false
			accept_event()
		elif event.button_index in [MOUSE_BUTTON_LEFT, MOUSE_BUTTON_RIGHT]:
			_pressed_here = event.pressed
		elif event.pressed and event.button_index == MOUSE_BUTTON_WHEEL_UP:
			brush_radius = mini(brush_radius + 1, 20)
			accept_event()
		elif event.pressed and event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
			brush_radius = maxi(brush_radius - 1, 0)
			accept_event()


func _draw_overlay() -> void:
	var font := get_theme_default_font()
	if sim_b != null:
		var a_label := "A   %s   (as edited)" % slot_a
		var b_label := "B   %s   (as saved)" % slot_a if split == "saved" else "B   %s" % split
		if split == "saved" and not Substances.is_dirty(slot_a):
			b_label += ": no unsaved edits yet, so A and B match"
		_overlay.draw_string(font, _view.position + Vector2(0, -4), a_label, HORIZONTAL_ALIGNMENT_LEFT, -1, 13, Color(1, 1, 1, 0.75))
		_overlay.draw_string(font, _view_b.position + Vector2(0, -4), b_label, HORIZONTAL_ALIGNMENT_LEFT, -1, 13, Color(1, 1, 1, 0.75))
	_draw_probes(font)
	if not mouse_in_view():
		return
	if _loupe.visible:
		var r := Rect2(_loupe.position, _loupe.size)
		_overlay.draw_rect(r.grow(1), Color(1, 1, 1, 0.6), false, 1.0)
		var mid := r.position + Vector2(LOUPE_CELLS / 2) * LOUPE_SCALE
		_overlay.draw_rect(Rect2(mid, Vector2(LOUPE_SCALE, LOUPE_SCALE)), Color(1, 1, 1, 0.8), false, 1.0)
	var c := mouse_cell()
	for lane in ([0, 1] if sim_b != null else [0]):
		var center := _lane_view(lane).position + (Vector2(c) + Vector2(0.5, 0.5)) * view_scale
		_overlay.draw_arc(center, (brush_radius + 0.5) * view_scale, 0, TAU, 32,
			Color(1, 1, 1, 0.5 if lane == _mouse_lane else 0.25), 1.0)


## A line about the cell under the mouse, for the status bar.
func hover_text() -> String:
	if sim == null or not mouse_in_view():
		return ""
	var c := mouse_cell()
	var info := _lane_sim().get_cell_info(c.x, c.y)
	if info.is_empty():
		return ""
	return "%s(%d, %d) %s  %.0f C" % ["" if sim_b == null else ("B " if _mouse_lane == 1 else "A "),
		c.x, c.y, info.material, info.temperature]


# ------------------------------------------------------------------ probes

## Pins a probe on a cell, or takes away the one already there.
func toggle_probe(cell: Vector2i) -> void:
	for i in probes.size():
		if Vector2(probes[i].cell - cell).length() <= 2.5:
			probes.remove_at(i)
			return
	if probes.size() >= MAX_PROBES:
		probes.pop_front()
	probes.append({cell = cell, temp_a = PackedFloat32Array(), temp_b = PackedFloat32Array(), mat_a = "", mat_b = ""})


func clear_probes() -> void:
	probes.clear()


func _sample_probes() -> void:
	for p in probes:
		_sample(p, sim, "temp_a", "mat_a")
		if sim_b != null:
			_sample(p, sim_b, "temp_b", "mat_b")


func _sample(p: Dictionary, w: SimWorld, tk: String, mk: String) -> void:
	var info := w.get_cell_info(p.cell.x, p.cell.y)
	if info.is_empty():
		return
	var t: PackedFloat32Array = p[tk]
	t.append(info.temperature)
	if t.size() > PROBE_TICKS:
		t = t.slice(t.size() - PROBE_TICKS)
	p[tk] = t
	p[mk] = info.material


## Markers on the views, and a small temperature graph in the bottom-left
## corner: solid lines for A, faint ones for B.
func _draw_probes(font: Font) -> void:
	if probes.is_empty():
		return
	for i in probes.size():
		var p: Dictionary = probes[i]
		var col: Color = PROBE_COLORS[i % PROBE_COLORS.size()]
		for lane in ([0, 1] if sim_b != null else [0]):
			var c := _lane_view(lane).position + (Vector2(p.cell) + Vector2(0.5, 0.5)) * view_scale
			_overlay.draw_circle(c, 2.0 + view_scale * 0.5, Color(0, 0, 0, 0.6))
			_overlay.draw_circle(c, 1.0 + view_scale * 0.5, col)
			_overlay.draw_string(font, c + Vector2(5, -4), str(i + 1), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, col)
	var box := Rect2(Vector2(8, size.y - 108), Vector2(minf(320.0, size.x - 16), 100))
	_overlay.draw_rect(box, Color(0, 0, 0, 0.72))
	_overlay.draw_rect(box, Color(1, 1, 1, 0.2), false, 1.0)
	var lo := INF
	var hi := -INF
	for p in probes:
		for k in ["temp_a", "temp_b"]:
			for t in p[k]:
				lo = minf(lo, t)
				hi = maxf(hi, t)
	if lo == INF:
		return
	if hi - lo < 10.0:
		var mid := (hi + lo) * 0.5
		lo = mid - 5.0
		hi = mid + 5.0
	var plot := Rect2(box.position + Vector2(36, 6), box.size - Vector2(42, 12 + 14 * 0))
	plot.size.y -= 14
	_overlay.draw_string(font, Vector2(box.position.x + 4, plot.position.y + 10), "%d°" % int(hi), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, Color(1, 1, 1, 0.6))
	_overlay.draw_string(font, Vector2(box.position.x + 4, plot.end.y), "%d°" % int(lo), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, Color(1, 1, 1, 0.6))
	var legend_x := box.position.x + 4
	for i in probes.size():
		var p: Dictionary = probes[i]
		var col: Color = PROBE_COLORS[i % PROBE_COLORS.size()]
		for k in ["temp_b", "temp_a"]:
			var t: PackedFloat32Array = p[k]
			if t.size() < 2:
				continue
			var pts := PackedVector2Array()
			for j in t.size():
				var x := plot.position.x + plot.size.x * float(j + PROBE_TICKS - t.size()) / float(PROBE_TICKS - 1)
				var y := plot.end.y - plot.size.y * (t[j] - lo) / (hi - lo)
				pts.append(Vector2(x, y))
			_overlay.draw_polyline(pts, Color(col, 1.0 if k == "temp_a" else 0.35), 1.0)
		var now := "%d %s" % [i + 1, p.mat_a]
		if not p.temp_a.is_empty():
			now += " %d°" % int(p.temp_a[p.temp_a.size() - 1])
		_overlay.draw_string(font, Vector2(legend_x, box.end.y - 4), now, HORIZONTAL_ALIGNMENT_LEFT, -1, 11, col)
		legend_x += font.get_string_size(now, HORIZONTAL_ALIGNMENT_LEFT, -1, 11).x + 10


# ------------------------------------------------------------------ saving

## Writes world A as it is now into data/scenarios/<id>.toml + .png: every
## substance gets a legend color (the one under test becomes slot_a, the
## second one slot_b), and vessels are saved with their contents as a fill.
## Returns the new scenario's id, or "" (and sets error).
func save_as_scenario(title: String) -> String:
	title = title.strip_edges()
	if title.is_empty():
		error = "give the scenario a name"
		return ""
	var id := title.to_lower().replace(" ", "_").validate_filename()
	var base := ProjectSettings.globalize_path(SCENARIO_DIR + "/" + id)
	if FileAccess.file_exists(base + ".toml"):
		error = "a scenario called %s already exists" % id
		return ""
	var names := sim.get_material_names()
	var raw := sim.get_view_image(0, 0, W, H).get_data()
	var img := Image.create(W, H, false, Image.FORMAT_RGBA8)
	var legend := {} ## material id -> hex color
	var used_colors := {}
	var vessel_cells := {} ## vessel id -> {material id: count}
	var vessel_top := {} ## vessel id -> highest row with contents
	for y in H:
		for x in W:
			var o := (y * W + x) * 4
			var m := raw[o] | (raw[o + 1] << 8)
			var v := sim.vessel_at(x, y)
			if v >= 0:
				if _vessel_kind.has(v) and m != int(_vessel_kind[v][1]):
					if m != 0:
						vessel_top[v] = mini(int(vessel_top.get(v, H)), y)
						var counts: Dictionary = vessel_cells.get(v, {})
						counts[m] = int(counts.get(m, 0)) + 1
						vessel_cells[v] = counts
				continue
			if m == 0 or m >= names.size():
				continue
			if not legend.has(m):
				legend[m] = _legend_color(str(names[m]), used_colors)
			img.set_pixel(x, y, Color.html(legend[m]))
	var lines: PackedStringArray = []
	lines.append('name = "%s"' % title.c_escape())
	lines.append("order = %d" % (50 + scenarios.size()))
	lines.append('description = "Saved from the bench (%s with %s)."' % [slot_a, slot_b])
	lines.append('image = "%s.png"' % id)
	if not slot_b.is_empty():
		lines.append('slot_b = "%s"' % slot_b)
	lines.append("")
	lines.append("[legend]")
	for m in legend:
		var n := str(names[m])
		var slot := "slot_a" if n == slot_a else ("slot_b" if n == slot_b else n)
		lines.append('"%s" = "%s"' % [legend[m], slot])
	for v in _vessel_kind:
		var info := sim.get_vessel_info(v)
		if info.is_empty():
			continue
		lines.append("")
		lines.append("[[vessel]]")
		lines.append('type = "%s"' % str(_vessel_kind[v][0]))
		lines.append("x = %d" % int(round(info.x)))
		lines.append("y = %d" % int(round(info.y)))
		var counts: Dictionary = vessel_cells.get(v, {})
		var best := -1
		var total := 0
		for m in counts:
			total += int(counts[m])
			if best < 0 or counts[m] > counts[best]:
				best = m
		if best > 0:
			var n := str(names[best])
			lines.append('fill = "%s"' % ("slot_a" if n == slot_a else ("slot_b" if n == slot_b else n)))
			# level is a fraction of the vessel's height, like _fill_vessel reads it.
			var y0 := int(info.y - info.cy) - 1
			var level := float(y0 + int(info.h) - int(vessel_top.get(v, y0 + int(info.h)))) / maxf(1.0, float(info.h))
			lines.append("level = %.2f" % clampf(level, 0.05, 1.0))
	var f := FileAccess.open(base + ".toml", FileAccess.WRITE)
	if f == null:
		error = "could not write " + base + ".toml"
		return ""
	f.store_string("\n".join(lines) + "\n")
	f.close()
	img.save_png(base + ".png")
	load_scenarios()
	for i in scenarios.size():
		if scenarios[i].id == id:
			scenario_index = i
	return id


func _legend_color(name: String, used: Dictionary) -> String:
	var c := Substances.ramp_of(name)[Substances.ramp_of(name).size() / 2] if Substances.has(name) else Color.GRAY
	var r := int(c.r8)
	var g := int(c.g8)
	var b := int(c.b8)
	var hex := "#%02x%02x%02x" % [r, g, b]
	while used.has(hex):
		b = (b + 7) % 256
		hex = "#%02x%02x%02x" % [r, g, b]
	used[hex] = true
	return hex

