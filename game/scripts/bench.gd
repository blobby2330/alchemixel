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

var _view: TextureRect
var _overlay: Control
var _tex: ImageTexture
var _ess: ImageTexture
var show_loupe := true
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


## Rebuilds the world from the scenario. Same seed, so the same start.
func restart() -> void:
	error = ""
	sim = SimWorld.new()
	sim.create(W, H, 0)
	var e := Substances.attach(sim)
	if not e.is_empty():
		error = e
	_load_vessel_config()
	_refresh_palette()
	_scenario_ticks = 0
	_accum = 0.0
	var sc := scenario()
	if sc.is_empty():
		return
	# Vessels first, so the picture paints around their walls.
	var filled: Array = []
	for v in sc.get("vessel", []):
		var id := _spawn_vessel(str(v.get("type", "beaker")), float(v.get("x", W / 2)), float(v.get("y", H / 2)))
		if id >= 0 and v.has("fill"):
			filled.append([id, str(v.fill), float(v.get("level", 0.6))])
	_paint_image(sc)
	if not filled.is_empty():
		# Let the vessels land before filling them, so what goes in is
		# carried from the start.
		for i in 300:
			sim.step()
			var resting := true
			for f in filled:
				var info := sim.get_vessel_info(f[0])
				resting = resting and (info.is_empty() or info.resting)
			if resting:
				break
		for f in filled:
			_fill_vessel(f[0], _slot(f[1]), f[2])


func _slot(s: String) -> int:
	var name := s
	if s == "slot_a":
		name = slot_a
	elif s == "slot_b":
		name = slot_b
	return sim.find_material(name) if not name.is_empty() else -1


func _paint_image(sc: Dictionary) -> void:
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
		legend[str(k).to_lower().trim_prefix("#")] = _slot(str(leg[k]))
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
				sim.paint(x, y + oy, 0, m, true)


func _fill_vessel(id: int, mat: int, level: float) -> void:
	if mat < 0:
		return
	var info := sim.get_vessel_info(id)
	if info.is_empty():
		return
	var x0 := int(info.x - info.cx) - 1
	var y0 := int(info.y - info.cy) - 1
	var top := y0 + int(float(info.h) * (1.0 - level))
	for y in range(top, y0 + int(info.h) + 2):
		for x in range(x0, x0 + int(info.w) + 2):
			if sim.vessel_at(x, y) == id:
				sim.paint(x, y, 0, mat, true)


func _load_vessel_config() -> void:
	var text := FileAccess.get_file_as_string(VESSELS_PATH)
	if text.is_empty() or not sim.load_vessel_config(text).is_empty():
		return
	_vessel_types = sim.get_vessel_types()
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


func _spawn_vessel(type_name: String, x: float, y: float) -> int:
	for t in _vessel_types:
		if str(t.name) == type_name and _vessel_masks.get(type_name) != null:
			var mat := sim.find_material(str(t.material))
			if mat < 0:
				mat = sim.find_material("glass")
			return sim.add_vessel(_vessel_masks[type_name], mat, x, y)
	error = "scenario wants unknown vessel " + type_name
	return -1


func _run_spouts() -> void:
	for s in scenario().get("spout", []):
		var until := int(s.get("ticks", 240))
		if _scenario_ticks > until:
			continue
		var every := maxi(1, int(s.get("every", 1)))
		if _scenario_ticks % every != 0:
			continue
		var m := _slot(str(s.get("substance", "slot_a")))
		if m > 0:
			sim.paint(int(s.get("x", W / 2)), int(s.get("y", 4)), int(s.get("radius", 1)), m, true)


# ------------------------------------------------------------------ loop

func step_once() -> void:
	_tick()
	paused = true


func _tick() -> void:
	_run_spouts()
	sim.step()
	_scenario_ticks += 1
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
	_update_loupe()
	_shader_time += delta
	_shader.set_shader_parameter("time", _shader_time)
	_overlay.queue_redraw()


func _on_library_changed(_origin: Object) -> void:
	# The library already pushed itself into our world; colors may differ.
	_refresh_palette()
	if not Substances.has(slot_a):
		slot_a = ""
	if not Substances.has(slot_b):
		slot_b = ""


func _refresh_palette() -> void:
	Substances.setup_shader(_shader)
	if _loupe_shader:
		Substances.setup_shader(_loupe_shader)


## The loupe: the cells around the mouse at 8x, in the bench's top-right corner.
func _update_loupe() -> void:
	var on := show_loupe and mouse_in_view()
	_loupe.visible = on
	if not on:
		return
	var c := mouse_cell() - LOUPE_CELLS / 2
	var img := sim.get_view_image(c.x, c.y, LOUPE_CELLS.x, LOUPE_CELLS.y)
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


func _layout() -> void:
	view_scale = maxi(1, mini(int(size.x) / W, int(size.y) / H))
	var px := Vector2(W, H) * view_scale
	_view.size = px
	_view.position = ((size - px) * 0.5).floor()


# ------------------------------------------------------------------ painting

func mouse_cell() -> Vector2i:
	var p := (get_local_mouse_position() - _view.position) / float(view_scale)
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
	var m := 0 if rmb else sim.find_material(paint_substance if not paint_substance.is_empty() else slot_a)
	if m < 0:
		return
	var steps := maxi(1, int(Vector2(cell - from).length() / maxf(1.0, brush_radius * 0.5)))
	for i in steps + 1:
		var p := Vector2(from).lerp(Vector2(cell), float(i) / steps).round()
		sim.paint(int(p.x), int(p.y), brush_radius, m, Input.is_key_pressed(KEY_SHIFT))
	_last_paint = cell


var _pressed_here := false


func _gui_input(event: InputEvent) -> void:
	if event is InputEventMouseButton:
		if event.button_index in [MOUSE_BUTTON_LEFT, MOUSE_BUTTON_RIGHT]:
			_pressed_here = event.pressed
		elif event.pressed and event.button_index == MOUSE_BUTTON_WHEEL_UP:
			brush_radius = mini(brush_radius + 1, 20)
			accept_event()
		elif event.pressed and event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
			brush_radius = maxi(brush_radius - 1, 0)
			accept_event()


func _draw_overlay() -> void:
	if not mouse_in_view():
		return
	if _loupe.visible:
		var r := Rect2(_loupe.position, _loupe.size)
		_overlay.draw_rect(r.grow(1), Color(1, 1, 1, 0.6), false, 1.0)
		var mid := r.position + Vector2(LOUPE_CELLS / 2) * LOUPE_SCALE
		_overlay.draw_rect(Rect2(mid, Vector2(LOUPE_SCALE, LOUPE_SCALE)), Color(1, 1, 1, 0.8), false, 1.0)
	var c := mouse_cell()
	var center := _view.position + (Vector2(c) + Vector2(0.5, 0.5)) * view_scale
	_overlay.draw_arc(center, (brush_radius + 0.5) * view_scale, 0, TAU, 32, Color(1, 1, 1, 0.5), 1.0)


## A line about the cell under the mouse, for the status bar.
func hover_text() -> String:
	if sim == null or not mouse_in_view():
		return ""
	var c := mouse_cell()
	var info := sim.get_cell_info(c.x, c.y)
	if info.is_empty():
		return ""
	return "(%d, %d) %s  %.0f C" % [c.x, c.y, info.material, info.temperature]

