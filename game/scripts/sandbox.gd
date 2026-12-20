extends Control
## Developer sandbox for the falling-sand sim.
##
## Paint materials, heat and cool, pan around the ring, inspect cells and
## watch which chunks are awake. Grab vessels with the mouse to carry, swirl,
## tilt and pour them. Substances come from the substance library (edit them
## in the designer, F2, or in res://data/substances); res://data/vessels.toml
## reloads automatically too. This is workspace F1 of the Devkit.

const VIEW_W := 480 ## internal view in cells; 1 cell = 1 art pixel
const VIEW_H := 270
const WORLD_W := 3840 ## the tower ring: 8 screens around
const WORLD_H := 320
const TICK_HZ := 60.0
const MAX_TICKS_PER_FRAME := 4
const PAN_SPEED := 240.0 ## cells per second
const VESSELS_PATH := "res://data/vessels.toml"
const TILT_KEY_SPEED := 150.0 ## degrees per second with Q / E
const TILT_WHEEL_STEP := 12.0 ## degrees per wheel notch while holding
const TOOL_HEAT := -2
const TOOL_COOL := -3
const CHUNKS_DIR := "res://data/chunks"
const CHUNK_OFF := 0
const CHUNK_DRAW := 1 ## B: the brush paints a ghost; releasing LMB makes it one rigid body
const CHUNK_STAMP := 2 ## G: click to place a premade chunk

var sim: SimWorld
var view_tex: ImageTexture
var essence_tex: ImageTexture
var shader_mat: ShaderMaterial

var view_rect: TextureRect
var overlay_layer: Control
var mat_list: ItemList
var info_label: Label
var status_label: Label
var help_label: Label

var cam_x := 0.0
var cam_y := 0.0
var pixel_scale := 3
var view_origin := Vector2.ZERO

var tool_ids: Array[int] = [] ## ItemList index -> material id or tool
var current_tool := 1
var brush_radius := 4
var only_empty := false
var paused := false
var step_once := false
var overlay_mode := 0 ## 0 none, 1 temperature, 2 chunk activity
var accum := 0.0
var last_paint_cell := Vector2i(-99999, -99999)
var reload_check := 0.0
var materials_error := ""
var shader_time := 0.0

var vessel_types: Array = [] ## [{name, mask, material}] from vessels.toml
var vessel_masks: Array[Image] = []
var vessels_mtime := 0
var vessels_error := ""
var held_vessel := -1
var held_angle := 0.0
var hover_vessel := -1
var grab_stroke := false ## the current left press started on a vessel: do not paint
var event_cursor := 0 ## sim event reader (pops, bursts, blasts)
var flashes: Array = [] ## [{pos: Vector2, age: float, size: float, color: Color}] for pops and bursts
var _ui_panel: Control

var chunk_mode := CHUNK_OFF
var ghost := {} ## Vector2i world cell (x not wrapped) -> material id: the chunk being drawn
var chunk_types: Array = [] ## [{name, cells: [Vector3i(dx, dy, mat)]}] from data/chunks/chunks.toml
var chunk_error := ""
var stamp_index := 0
var stamp_turns := 0 ## quarter turns clockwise (Q / E in stamp mode)
var chunk_note := "" ## last message from the chunk tools
var _mat_colors := {} ## material id -> Color, for ghosts


func _ready() -> void:
	# This root Control covers the whole window. With the default mouse filter
	# (STOP) it would swallow every click and wheel event as GUI input, so
	# _unhandled_input below would never see them. IGNORE lets them through;
	# the material list still gets its own clicks.
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	sim = SimWorld.new()
	sim.create(WORLD_W, WORLD_H, 0)
	_build_ui()
	Substances.changed.connect(func(_o: Object) -> void: _on_library_changed())
	Substances.attach(sim)
	_on_library_changed()
	_load_vessels()
	_load_chunks()
	_build_workbench()
	cam_y = WORLD_H - VIEW_H
	get_viewport().size_changed.connect(_layout)
	_layout()


# ------------------------------------------------------------------ setup

func _build_ui() -> void:
	view_rect = TextureRect.new()
	view_rect.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	view_rect.stretch_mode = TextureRect.STRETCH_SCALE
	view_rect.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	view_rect.mouse_filter = Control.MOUSE_FILTER_IGNORE
	shader_mat = ShaderMaterial.new()
	shader_mat.shader = load("res://shaders/cells.gdshader")
	shader_mat.set_shader_parameter("world_width", WORLD_W)
	shader_mat.set_shader_parameter("use_essences", true)
	view_rect.material = shader_mat
	add_child(view_rect)

	overlay_layer = Control.new()
	overlay_layer.mouse_filter = Control.MOUSE_FILTER_IGNORE
	overlay_layer.set_anchors_preset(Control.PRESET_FULL_RECT)
	overlay_layer.draw.connect(_draw_overlay)
	add_child(overlay_layer)

	var panel := PanelContainer.new()
	_ui_panel = panel
	panel.position = Vector2(8, 8)
	panel.modulate = Color(1, 1, 1, 0.9)
	add_child(panel)
	var box := VBoxContainer.new()
	panel.add_child(box)
	var title := Label.new()
	title.text = "Materials"
	box.add_child(title)
	mat_list = ItemList.new()
	mat_list.custom_minimum_size = Vector2(170, 380)
	mat_list.item_selected.connect(func(i: int) -> void: current_tool = tool_ids[i])
	mat_list.focus_mode = Control.FOCUS_NONE
	box.add_child(mat_list)

	info_label = Label.new()
	info_label.position = Vector2(196, 8)
	info_label.add_theme_color_override("font_shadow_color", Color.BLACK)
	add_child(info_label)

	status_label = Label.new()
	status_label.add_theme_color_override("font_shadow_color", Color.BLACK)
	add_child(status_label)

	help_label = Label.new()
	help_label.add_theme_color_override("font_shadow_color", Color.BLACK)
	help_label.add_theme_color_override("font_color", Color(1, 1, 1, 0.75))
	help_label.text = "LMB paint (or grab a vessel: drag to carry, wheel or Q/E to tilt)   RMB erase   Shift+LMB empty only   wheel brush   MMB pick (opens the designer)\n" \
		+ "C cork the vessel under the mouse (Shift+C stone stopper: it never pops, so the glass bursts)\n" \
		+ "B draw a chunk (paint a ghost, release LMB to drop it; hold Ctrl to keep adding, Enter drops)   G stamp a chunk (G / Shift+G pick, Q/E turn)   L loosen the solid under the mouse   Esc stop\n" \
		+ "1-9 spawn vessel   Del remove vessel   A/D or arrows pan   W/S up/down   Space pause   . step   O overlay   R reload vessels   X reset   F2 designer   F9 record GIF"
	add_child(help_label)


## For the Devkit's GIF recording: the view on screen and its pixels per cell.
func capture_rect() -> Rect2:
	return Rect2(view_rect.global_position, view_rect.size)


func capture_cell_px() -> int:
	return pixel_scale


## While recording, the panel and text lines step aside so the GIF shows the
## world only (middle-click still picks a substance from the world).
func set_recording(on: bool) -> void:
	for c in [_ui_panel, info_label, status_label, help_label]:
		if c:
			c.visible = not on


func _layout() -> void:
	var win := get_viewport_rect().size
	pixel_scale = maxi(1, mini(int(win.x) / VIEW_W, int(win.y) / VIEW_H))
	var size_px := Vector2(VIEW_W, VIEW_H) * pixel_scale
	view_origin = ((win - size_px) * 0.5).floor()
	view_rect.position = view_origin
	view_rect.size = size_px
	status_label.position = Vector2(196, win.y - 64)
	help_label.position = Vector2(196, win.y - 40)
	help_label.position.y = win.y - 46
	status_label.position.y = win.y - 70


## The library has already pushed itself into the world: refresh the look
## and the list.
func _on_library_changed() -> void:
	_mat_colors.clear()
	materials_error = Substances.error
	Substances.setup_shader(shader_mat)
	_fill_material_list()


## Puts a substance in the brush (the designer's "Use in sandbox").
func select_material(name: String) -> void:
	var id := sim.find_material(name)
	if id < 0:
		return
	current_tool = id
	var i := tool_ids.find(id)
	if i >= 0:
		mat_list.select(i)
		mat_list.ensure_current_is_visible()


func _load_vessels() -> void:
	var text := FileAccess.get_file_as_string(VESSELS_PATH)
	vessels_mtime = FileAccess.get_modified_time(VESSELS_PATH)
	if text.is_empty():
		vessels_error = "could not read " + VESSELS_PATH
		return
	var err := sim.load_vessel_config(text)
	vessels_error = err
	if not err.is_empty():
		push_warning("vessels.toml: " + err)
		return
	vessel_types = sim.get_vessel_types()
	vessel_masks.clear()
	for t in vessel_types:
		var img := _load_mask("res://" + str(t.mask))
		if img == null:
			vessels_error = "could not load mask " + str(t.mask)
		vessel_masks.append(img)


## Reads a mask PNG straight from disk so edits show up without a reimport
## (falls back to the imported texture in exported builds).
func _load_mask(path: String) -> Image:
	var img := Image.load_from_file(ProjectSettings.globalize_path(path))
	if img == null or img.is_empty():
		var tex := load(path) as Texture2D
		if tex == null:
			return null
		img = tex.get_image()
	return img


func spawn_vessel(type_index: int, x: float, y: float) -> int:
	if type_index < 0 or type_index >= vessel_types.size() or vessel_masks[type_index] == null:
		return -1
	var mat := sim.find_material(str(vessel_types[type_index].material))
	if mat < 0:
		mat = sim.find_material("glass")
	return sim.add_vessel(vessel_masks[type_index], mat, x, y)


func _fill_material_list() -> void:
	var keep := current_tool
	mat_list.clear()
	tool_ids.clear()
	mat_list.add_item("[heat]")
	tool_ids.append(TOOL_HEAT)
	mat_list.add_item("[cool]")
	tool_ids.append(TOOL_COOL)
	var names := sim.get_material_names()
	var order: Array = []
	for i in range(1, names.size()):
		if not names[i].is_empty(): # unused ids (deleted substances) are ""
			order.append(i)
	order.sort_custom(func(a: int, b: int) -> bool: return names[a] < names[b])
	mat_list.add_item("[erase]")
	tool_ids.append(0)
	for i in order:
		mat_list.add_item(names[i])
		tool_ids.append(i)
	var idx := tool_ids.find(keep)
	if idx < 0:
		idx = tool_ids.find(1)
		keep = 1
	current_tool = keep
	mat_list.select(idx)


## A stone floor, a wooden bench and a few glass vessels to play in.
func _build_workbench() -> void:
	var stone := sim.find_material("stone")
	var wood := sim.find_material("wood")
	var glass := sim.find_material("glass")
	if stone < 0 or wood < 0 or glass < 0:
		return
	for y in range(WORLD_H - 8, WORLD_H):
		for x in range(0, WORLD_W, 1):
			sim.paint(x, y, 0, stone)
	var bench_y := WORLD_H - 60
	for x in range(60, 420):
		for y in range(bench_y, bench_y + 6):
			sim.paint(x, y, 0, wood)
	for leg_x in [70, 400]:
		for x in range(leg_x, leg_x + 8):
			for y in range(bench_y + 6, WORLD_H - 8):
				sim.paint(x, y, 0, wood)
	# A stone basin of water to scoop from, and a heap of sand.
	var water := sim.find_material("water")
	var sand := sim.find_material("sand")
	var tub_x0 := 72
	var tub_x1 := 178
	var tub_top := bench_y - 44
	for y in range(tub_top, bench_y):
		for t in 3:
			sim.paint(tub_x0 + t, y, 0, stone)
			sim.paint(tub_x1 - t, y, 0, stone)
	for x in range(tub_x0, tub_x1 + 1):
		for t in 3:
			sim.paint(x, bench_y - 1 - t, 0, stone)
	if water >= 0:
		for y in range(tub_top + 8, bench_y - 3):
			for x in range(tub_x0 + 3, tub_x1 - 2):
				sim.paint(x, y, 0, water)
	if sand >= 0: # on the floor, right of the bench
		for i in 22:
			var hw := 24 - i
			for x in range(454 - hw, 454 + hw):
				sim.paint(x, WORLD_H - 9 - i, 0, sand)
	# One of each vessel along the bench.
	var x := 190.0
	for i in vessel_types.size():
		var m := vessel_masks[i]
		if m == null:
			continue
		var w := m.get_width()
		var id := spawn_vessel(i, x + w * 0.5, bench_y - m.get_height() * 0.5 - 2)
		if id >= 0:
			x += w + 8


# ------------------------------------------------------------------ loop

func _process(delta: float) -> void:
	_handle_pan(delta)
	_handle_vessel(delta)
	_handle_painting()

	if not paused:
		accum += delta
		var ticks := 0
		while accum >= 1.0 / TICK_HZ and ticks < MAX_TICKS_PER_FRAME:
			sim.step()
			accum -= 1.0 / TICK_HZ
			ticks += 1
		if ticks == MAX_TICKS_PER_FRAME:
			accum = 0.0 # running slow: drop time rather than spiral
	elif step_once:
		sim.step()
	step_once = false

	reload_check += delta
	if reload_check > 0.5:
		reload_check = 0.0
		if FileAccess.get_modified_time(VESSELS_PATH) != vessels_mtime:
			_load_vessels()

	_poll_events(delta)
	_upload_view()
	shader_time += delta
	shader_mat.set_shader_parameter("time", shader_time)
	shader_mat.set_shader_parameter("overlay_mode", 1 if overlay_mode == 1 else 0)
	_update_labels()
	overlay_layer.queue_redraw()


func _upload_view() -> void:
	var img := sim.get_view_image(int(cam_x), int(cam_y), VIEW_W, VIEW_H)
	var ess := sim.get_view_essence_image(int(cam_x), int(cam_y), VIEW_W, VIEW_H)
	if view_tex == null:
		view_tex = ImageTexture.create_from_image(img)
		view_rect.texture = view_tex
		essence_tex = ImageTexture.create_from_image(ess)
		shader_mat.set_shader_parameter("essences", essence_tex)
	else:
		view_tex.update(img)
		essence_tex.update(ess)
	shader_mat.set_shader_parameter("world_offset", Vector2i(int(cam_x), int(cam_y)))


func _handle_pan(delta: float) -> void:
	var dx := Input.get_axis("ui_left", "ui_right")
	if Input.is_physical_key_pressed(KEY_A):
		dx -= 1.0
	if Input.is_physical_key_pressed(KEY_D):
		dx += 1.0
	var dy := 0.0
	if Input.is_physical_key_pressed(KEY_W):
		dy -= 1.0
	if Input.is_physical_key_pressed(KEY_S):
		dy += 1.0
	cam_x = fposmod(cam_x + clampf(dx, -1, 1) * PAN_SPEED * delta, float(WORLD_W))
	cam_y = clampf(cam_y + dy * PAN_SPEED * delta, 0.0, float(WORLD_H - VIEW_H))


## Mouse position in world cells, with sub-cell precision (x not wrapped).
func _mouse_world() -> Vector2:
	var local := (get_viewport().get_mouse_position() - view_origin) / float(pixel_scale)
	return local + Vector2(cam_x, cam_y)


func _handle_vessel(delta: float) -> void:
	hover_vessel = -1
	if held_vessel >= 0:
		if not Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT) or sim.get_vessel_info(held_vessel).is_empty():
			sim.release_vessel(held_vessel)
			held_vessel = -1
		else:
			if Input.is_physical_key_pressed(KEY_Q):
				held_angle -= deg_to_rad(TILT_KEY_SPEED) * delta
			if Input.is_physical_key_pressed(KEY_E):
				held_angle += deg_to_rad(TILT_KEY_SPEED) * delta
			var m := _mouse_world()
			sim.set_vessel_target(held_vessel, m.x, m.y, held_angle)
			hover_vessel = held_vessel
			return
	if _mouse_in_view() and not _mouse_over_ui():
		var c := _mouse_cell()
		hover_vessel = sim.vessel_at(c.x, c.y)


func _try_grab() -> bool:
	if not _mouse_in_view() or _mouse_over_ui():
		return false
	var c := _mouse_cell()
	var id := sim.vessel_at(c.x, c.y)
	if id < 0:
		return false
	var m := _mouse_world()
	sim.grab_vessel(id, m.x, m.y)
	held_vessel = id
	held_angle = sim.get_vessel_info(id).angle
	last_paint_cell = Vector2i(-99999, -99999)
	return true


func _mouse_cell() -> Vector2i:
	var local := (get_viewport().get_mouse_position() - view_origin) / float(pixel_scale)
	return Vector2i(int(floor(local.x + cam_x)), int(floor(local.y + cam_y)))


func _mouse_in_view() -> bool:
	var p := get_viewport().get_mouse_position() - view_origin
	return p.x >= 0 and p.y >= 0 and p.x < VIEW_W * pixel_scale and p.y < VIEW_H * pixel_scale


func _handle_painting() -> void:
	var lmb := Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT)
	var rmb := Input.is_mouse_button_pressed(MOUSE_BUTTON_RIGHT)
	if held_vessel >= 0 or grab_stroke or chunk_mode == CHUNK_STAMP:
		lmb = false
	if chunk_mode == CHUNK_STAMP:
		rmb = false
	if (not lmb and not rmb) or not _mouse_in_view() or _mouse_over_ui():
		last_paint_cell = Vector2i(-99999, -99999)
		return
	var cell := _mouse_cell()
	var from := cell if last_paint_cell.x == -99999 else last_paint_cell
	# Paint along the line from the last position so fast strokes have no gaps.
	var steps := maxi(1, int(Vector2(cell - from).length() / maxf(1.0, brush_radius * 0.5)))
	for i in steps + 1:
		var p := Vector2(from).lerp(Vector2(cell), float(i) / steps).round()
		_apply_tool(int(p.x), int(p.y), rmb)
	last_paint_cell = cell


func _apply_tool(x: int, y: int, erase: bool) -> void:
	if chunk_mode == CHUNK_DRAW:
		_paint_ghost(x, y, erase)
	elif erase:
		sim.paint(x, y, brush_radius, 0, false)
	elif current_tool == TOOL_HEAT:
		sim.heat(x, y, brush_radius, 25.0)
	elif current_tool == TOOL_COOL:
		sim.heat(x, y, brush_radius, -25.0)
	else:
		sim.paint(x, y, brush_radius, current_tool, only_empty or Input.is_key_pressed(KEY_SHIFT))


func _mouse_over_ui() -> bool:
	var p := get_viewport().get_mouse_position()
	return mat_list.get_global_rect().grow(8).has_point(p) or get_viewport().gui_get_hovered_control() != null


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventMouseButton and event.button_index == MOUSE_BUTTON_LEFT:
		if event.pressed:
			if chunk_mode == CHUNK_STAMP:
				_place_stamp()
			elif chunk_mode == CHUNK_OFF:
				grab_stroke = _try_grab()
		else:
			grab_stroke = false
			if chunk_mode == CHUNK_DRAW and not event.ctrl_pressed:
				_commit_ghost()
	if event is InputEventMouseButton and event.pressed and event.button_index == MOUSE_BUTTON_MIDDLE:
		_pick_substance()
	if event is InputEventMouseButton and event.pressed:
		if event.button_index == MOUSE_BUTTON_WHEEL_UP:
			if chunk_mode == CHUNK_STAMP:
				_cycle_stamp(-1)
			elif held_vessel >= 0:
				held_angle += deg_to_rad(TILT_WHEEL_STEP)
			else:
				brush_radius = mini(brush_radius + 1, 40)
		elif event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
			if chunk_mode == CHUNK_STAMP:
				_cycle_stamp(1)
			elif held_vessel >= 0:
				held_angle -= deg_to_rad(TILT_WHEEL_STEP)
			else:
				brush_radius = maxi(brush_radius - 1, 0)
	elif event is InputEventKey and event.pressed and not event.echo:
		match event.physical_keycode:
			KEY_SPACE:
				paused = not paused
			KEY_PERIOD:
				step_once = true
				paused = true
			KEY_O:
				overlay_mode = (overlay_mode + 1) % 3
			KEY_R:
				_load_vessels() # substances reload by themselves
				_load_chunks()
			KEY_B:
				_set_chunk_mode(CHUNK_OFF if chunk_mode == CHUNK_DRAW else CHUNK_DRAW)
			KEY_G:
				if chunk_mode == CHUNK_STAMP:
					_cycle_stamp(-1 if event.shift_pressed else 1)
				else:
					_set_chunk_mode(CHUNK_STAMP)
			KEY_Q, KEY_E:
				if chunk_mode == CHUNK_STAMP:
					stamp_turns = posmod(stamp_turns + (1 if event.physical_keycode == KEY_E else -1), 4)
			KEY_L:
				_loosen_at_mouse()
			KEY_ENTER, KEY_KP_ENTER:
				if chunk_mode == CHUNK_DRAW:
					_commit_ghost()
			KEY_ESCAPE:
				_set_chunk_mode(CHUNK_OFF)
			KEY_X:
				held_vessel = -1
				ghost.clear()
				sim.clear()
				_build_workbench()
			KEY_C:
				if hover_vessel >= 0:
					var stopper := sim.find_material("stone" if event.shift_pressed else "cork")
					if stopper > 0:
						sim.stopper_vessel(hover_vessel, stopper, 3)
			KEY_DELETE, KEY_BACKSPACE:
				if hover_vessel >= 0:
					if hover_vessel == held_vessel:
						held_vessel = -1
					sim.remove_vessel(hover_vessel)
					hover_vessel = -1
			_:
				var k: int = event.physical_keycode
				if k >= KEY_1 and k <= KEY_9 and _mouse_in_view():
					var m := _mouse_world()
					spawn_vessel(k - KEY_1, m.x, m.y)


## Middle click: take the substance under the mouse into the brush and open
## it in the designer.
func _pick_substance() -> void:
	if not _mouse_in_view():
		return
	var c := _mouse_cell()
	var info := sim.get_cell_info(c.x, c.y)
	if info.is_empty() or int(info.material_id) == 0:
		return
	select_material(str(info.material))
	Substances.show_requested.emit(str(info.material))


# ------------------------------------------------------------------ display

func _update_labels() -> void:
	var lines: PackedStringArray = []
	if _mouse_in_view():
		var c := _mouse_cell()
		var info := sim.get_cell_info(c.x, c.y)
		if not info.is_empty():
			lines.append("cell (%d, %d)  %s  [%s]" % [sim.wrap_x(c.x), c.y, info.material, info.phase])
			lines.append("temp %.1f C   life %d   essences %s" % [info.temperature, info.life, str(info.essences)])
			lines.append("chunk %s" % ("awake" if info.chunk_awake else "asleep"))
	if hover_vessel >= 0:
		var v := sim.get_vessel_info(hover_vessel)
		if not v.is_empty():
			var g: Vector2 = v.gravity
			lines.append("vessel %d  angle %.0f deg  contents %d cells  %s%s" % [hover_vessel, rad_to_deg(v.angle), v.contents,
				"held" if v.held else ("resting" if v.resting else "moving"),
				("  sloshing (gravity tipped %.0f deg)" % rad_to_deg(atan2(g.x, g.y))) if v.sloshing else ""])
			if v.sealed:
				lines.append("sealed: %.2f atm   %s" % [v.pressure, _limits_text(v)])
	if not materials_error.is_empty():
		lines.append("substances error: " + materials_error)
	if not vessels_error.is_empty():
		lines.append("vessels.toml error: " + vessels_error)
	if not chunk_error.is_empty():
		lines.append("chunks.toml error: " + chunk_error)
	if chunk_mode == CHUNK_DRAW:
		lines.append("DRAW CHUNK with %s: %d cells (release LMB to drop, Ctrl keeps adding, RMB erases ghost, Esc stops)" % [
			_tool_name(), ghost.size()])
	elif chunk_mode == CHUNK_STAMP and not chunk_types.is_empty():
		lines.append("STAMP %s (%d of %d; G / Shift+G or wheel pick, Q/E turn, Esc stops)" % [
			chunk_types[stamp_index].name, stamp_index + 1, chunk_types.size()])
	if not chunk_note.is_empty():
		lines.append(chunk_note)
	info_label.text = "\n".join(lines)
	var has_error := not materials_error.is_empty() or not vessels_error.is_empty() or not chunk_error.is_empty()
	info_label.add_theme_color_override("font_color", Color(1, 0.5, 0.5) if has_error else Color.WHITE)

	var s := sim.get_stats()
	var overlay_names := ["none", "temperature", "chunks"]
	var lost := sim.get_vessel_lost_cells()
	status_label.text = "tick %d   %s   sim %.2f ms (move %.2f, heat %.2f, vessels %.2f)   awake %d / hot %d of %d chunks   vessels %d%s   brush %d   overlay %s   %d fps" % [
		sim.get_tick(), "PAUSED" if paused else "running",
		s.move_ms + s.heat_ms + s.vessel_ms, s.move_ms, s.heat_ms, s.vessel_ms,
		s.awake_chunks, s.hot_chunks, s.total_chunks,
		sim.get_vessel_ids().size(), ("  (%d cells lost!)" % lost) if lost > 0 else "",
		brush_radius, overlay_names[overlay_mode], Engine.get_frames_per_second()]


## "cork pops at 2.5 atm, glass bursts at 5.0" for a sealed vessel.
func _limits_text(v: Dictionary) -> String:
	var names := sim.get_material_names()
	var parts: PackedStringArray = []
	if float(v.stopper_rating) > 0.0:
		var m := int(v.stopper_material)
		parts.append("%s pops at %.1f atm" % [names[m] if m < names.size() else "stopper", 1.0 + float(v.stopper_rating)])
	if float(v.wall_rating) > 0.0:
		parts.append("walls burst at %.1f atm" % (1.0 + float(v.wall_rating)))
	if parts.is_empty():
		return "nothing gives"
	return ", ".join(parts)


## Pops, bursts and shatters flash on the overlay (placeholder until the cosmetic FX layer).
func _poll_events(delta: float) -> void:
	var r := sim.poll_events(event_cursor, 256)
	event_cursor = int(r.cursor)
	for e in r.events:
		match str(e.type):
			"vessel_pop":
				flashes.append({pos = Vector2(e.x, e.y), age = 0.0, size = 6.0, color = Color(1, 0.95, 0.7)})
			"vessel_burst":
				flashes.append({pos = Vector2(e.x, e.y), age = 0.0, size = 14.0, color = Color(1, 0.75, 0.4)})
			"vessel_shatter":
				flashes.append({pos = Vector2(e.x, e.y), age = 0.0, size = 10.0, color = Color(0.8, 0.95, 1.0)})
	for f in flashes:
		f.age += delta
	flashes = flashes.filter(func(f: Dictionary) -> bool: return f.age < 0.35)


## A small gauge over each sealed vessel in view: how close it is to giving way.
func _draw_pressure_gauges() -> void:
	for id in sim.get_vessel_ids():
		var v := sim.get_vessel_info(id)
		if v.is_empty() or not v.sealed:
			continue
		var limit := INF
		if float(v.stopper_rating) > 0.0:
			limit = minf(limit, float(v.stopper_rating))
		if float(v.wall_rating) > 0.0:
			limit = minf(limit, float(v.wall_rating))
		var frac := 0.0 if limit == INF else clampf((float(v.pressure) - 1.0) / limit, 0.0, 1.0)
		var top := Vector2(_near_view(float(v.x)), float(v.y) - maxf(float(v.w), float(v.h)) * 0.5 - 4.0)
		var p := view_origin + (top - Vector2(cam_x, cam_y)) * pixel_scale
		var size := Vector2(12, 2) * pixel_scale
		var rect := Rect2(p - Vector2(size.x * 0.5, 0), size)
		if not view_rect.get_rect().has_point(p):
			continue
		overlay_layer.draw_rect(rect, Color(0, 0, 0, 0.5), true)
		var col := Color(0.4, 1.0, 0.4).lerp(Color(1.0, 0.25, 0.15), frac)
		overlay_layer.draw_rect(Rect2(rect.position, Vector2(size.x * frac, size.y)), col, true)
		overlay_layer.draw_rect(rect, Color(1, 1, 1, 0.5), false, 1.0)


## Picks the copy of a wrapped world x that is nearest the view.
func _near_view(x: float) -> float:
	var mid := cam_x + VIEW_W * 0.5
	return mid + wrapf(x - mid, -WORLD_W * 0.5, WORLD_W * 0.5)


func _draw_overlay() -> void:
	_draw_pressure_gauges()
	_draw_chunk_ghosts()
	for f in flashes:
		var k: float = f.age / 0.35
		var fp: Vector2 = f.pos
		fp.x = _near_view(fp.x)
		var c: Color = f.color
		c.a = 1.0 - k
		overlay_layer.draw_arc(view_origin + (fp - Vector2(cam_x, cam_y)) * pixel_scale, (2.0 + f.size * k) * pixel_scale, 0, TAU, 24, c, 2.0)
	# Hovered or held vessel: a faint outline of its mask bounds, and the hand.
	if hover_vessel >= 0:
		var v := sim.get_vessel_info(hover_vessel)
		if not v.is_empty():
			var center := Vector2(v.x, v.y)
			var rot := Transform2D(float(v.angle), Vector2.ZERO)
			var corners: PackedVector2Array = []
			for c in [Vector2(0, 0), Vector2(v.w, 0), Vector2(v.w, v.h), Vector2(0, v.h), Vector2(0, 0)]:
				var p: Vector2 = center + rot * (c - Vector2(v.cx, v.cy))
				p.x = _near_view(p.x)
				corners.append(view_origin + (p - Vector2(cam_x, cam_y)) * pixel_scale)
			var col := Color(1, 0.9, 0.5, 0.55) if v.held else Color(1, 1, 1, 0.25)
			overlay_layer.draw_polyline(corners, col, 1.0)
			if v.held:
				var g := Vector2(v.grab_x, v.grab_y)
				g.x = _near_view(g.x)
				overlay_layer.draw_circle(view_origin + (g - Vector2(cam_x, cam_y)) * pixel_scale, 3.0, col)
	# Brush outline.
	if chunk_mode != CHUNK_STAMP and held_vessel < 0 and (hover_vessel < 0 or chunk_mode == CHUNK_DRAW) and _mouse_in_view():
		var c := _mouse_cell()
		var center := view_origin + (Vector2(c) - Vector2(cam_x, cam_y) + Vector2(0.5, 0.5)) * pixel_scale
		overlay_layer.draw_arc(center, (brush_radius + 0.5) * pixel_scale, 0, TAU, 32, Color(1, 1, 1, 0.5), 1.0)
	if overlay_mode != 2:
		return
	# Chunk activity: green = moving, orange = heat flowing.
	var cs := sim.get_chunk_size()
	var cx_n := sim.get_chunks_x()
	var act := sim.get_chunk_activity()
	var first_cx := int(floor(cam_x / cs)) - 1
	for cy in sim.get_chunks_y():
		for k in range(first_cx, first_cx + VIEW_W / cs + 3):
			var cx := posmod(k, cx_n)
			var a := act[cy * cx_n + cx]
			if a == 0:
				continue
			var pos := view_origin + (Vector2(k * cs, cy * cs) - Vector2(cam_x, cam_y)) * pixel_scale
			var rect := Rect2(pos, Vector2(cs, cs) * pixel_scale).intersection(view_rect.get_rect())
			if rect.size.x <= 0 or rect.size.y <= 0:
				continue
			var col := Color(1.0, 0.55, 0.1, 0.18) if (a & 2) else Color(0.2, 1.0, 0.3, 0.14)
			overlay_layer.draw_rect(rect, col, true)
			overlay_layer.draw_rect(rect, Color(col, 0.6), false, 1.0)


# ------------------------------------------------------------------ chunks
# Rigid chunks of substances. A brush stroke in the live sim would start
# falling while it is drawn, so chunks are drawn into a ghost layer (or
# picked from premade stamps) and become one rigid body all at once.

func _load_chunks() -> void:
	chunk_types.clear()
	chunk_error = ""
	var path := CHUNKS_DIR + "/chunks.toml"
	var text := FileAccess.get_file_as_string(path)
	if text.is_empty():
		chunk_error = "could not read " + path
		return
	var parsed := sim.parse_toml(text)
	if not parsed.ok:
		chunk_error = str(parsed.error)
		return
	var data: Dictionary = parsed.data
	var legend := {}
	var leg: Dictionary = data.get("legend", {})
	for k in leg:
		var m := sim.find_material(str(leg[k]))
		if m <= 0:
			chunk_error = "unknown substance " + str(leg[k])
			continue
		legend[str(k).to_lower().trim_prefix("#")] = m
	for c in data.get("chunk", []):
		var img := _load_mask(CHUNKS_DIR + "/" + str(c.get("image", "")))
		if img == null:
			chunk_error = "could not load " + str(c.get("image", ""))
			continue
		img.convert(Image.FORMAT_RGBA8)
		var cells: Array[Vector3i] = []
		var w := img.get_width()
		var h := img.get_height()
		for y in h:
			for x in w:
				var px := img.get_pixel(x, y)
				if px.a < 0.5:
					continue
				var m: int = legend.get(px.to_html(false), -1)
				if m <= 0:
					chunk_error = "%s: color #%s is not in the legend" % [c.get("image", ""), px.to_html(false)]
					continue
				cells.append(Vector3i(x - w / 2, y - h / 2, m))
		if not cells.is_empty():
			chunk_types.append({name = str(c.get("name", c.get("image", "chunk"))), cells = cells})
	stamp_index = clampi(stamp_index, 0, maxi(0, chunk_types.size() - 1))


func _set_chunk_mode(mode: int) -> void:
	chunk_mode = mode
	ghost.clear()
	chunk_note = ""
	if mode == CHUNK_STAMP and chunk_types.is_empty():
		chunk_note = "no chunks in " + CHUNKS_DIR + "/chunks.toml"
		chunk_mode = CHUNK_OFF


func _cycle_stamp(step: int) -> void:
	if not chunk_types.is_empty():
		stamp_index = posmod(stamp_index + step, chunk_types.size())


func _tool_name() -> String:
	var names := sim.get_material_names()
	return names[current_tool] if current_tool > 0 and current_tool < names.size() else "(pick a solid)"


## Solids and powders can be chunks; a lump of water would just be odd.
func _chunkable(m: int) -> bool:
	if m <= 0:
		return false
	var names := sim.get_material_names()
	if m >= names.size() or not Substances.has(names[m]):
		return false
	var phase := str(Substances.get_value(names[m], "phase"))
	return phase == "solid" or phase == "powder"


func _paint_ghost(x: int, y: int, erase: bool) -> void:
	if not erase and not _chunkable(current_tool):
		chunk_note = "chunks are made of solids or powders: pick one in the list"
		return
	chunk_note = ""
	var r := brush_radius
	for dy in range(-r, r + 1):
		for dx in range(-r, r + 1):
			if dx * dx + dy * dy > r * r + r:
				continue
			var c := Vector2i(x + dx, y + dy)
			if c.y < 0 or c.y >= WORLD_H:
				continue
			if erase:
				ghost.erase(c)
			else:
				ghost[c] = current_tool


func _commit_ghost() -> void:
	if ghost.is_empty():
		return
	var arr := PackedInt32Array()
	for c: Vector2i in ghost:
		arr.append(c.x)
		arr.append(c.y)
		arr.append(int(ghost[c]))
	var id := sim.add_chunk(arr)
	chunk_note = "" if id >= 0 else "no room for the chunk there"
	ghost.clear()


func _stamp_cells() -> Array[Vector3i]:
	var out: Array[Vector3i] = []
	if chunk_types.is_empty():
		return out
	var m := _mouse_cell()
	for c: Vector3i in chunk_types[stamp_index].cells:
		var dx := c.x
		var dy := c.y
		for t in stamp_turns:
			var k := dx
			dx = -dy
			dy = k
		out.append(Vector3i(m.x + dx, m.y + dy, c.z))
	return out


func _place_stamp() -> void:
	if not _mouse_in_view() or _mouse_over_ui():
		return
	var arr := PackedInt32Array()
	for c in _stamp_cells():
		arr.append(c.x)
		arr.append(c.y)
		arr.append(c.z)
	if arr.is_empty():
		return
	chunk_note = "" if sim.add_chunk(arr) >= 0 else "no room for the chunk there"


func _loosen_at_mouse() -> void:
	if not _mouse_in_view():
		return
	var c := _mouse_cell()
	var id := sim.loosen(c.x, c.y, 4096)
	if id >= 0:
		chunk_note = ""
	elif sim.vessel_at(c.x, c.y) >= 0:
		chunk_note = "that is already a body"
	else:
		chunk_note = "nothing to loosen there (only solids, and pieces under 4096 cells: not the floor)"


func _mat_color(m: int) -> Color:
	if _mat_colors.has(m):
		return _mat_colors[m]
	var col := Color(0.8, 0.8, 0.8)
	var names := sim.get_material_names()
	if m > 0 and m < names.size() and Substances.has(names[m]):
		var ramp: Array[Color] = Substances.ramp_of(names[m])
		if not ramp.is_empty():
			col = ramp[ramp.size() / 2]
	_mat_colors[m] = col
	return col


## The chunk being drawn, or the stamp under the mouse: translucent cells,
## red where something is already in the way (those cells are left out).
func _draw_chunk_ghosts() -> void:
	var cells: Array[Vector3i] = []
	if chunk_mode == CHUNK_DRAW:
		for c: Vector2i in ghost:
			cells.append(Vector3i(c.x, c.y, int(ghost[c])))
	elif chunk_mode == CHUNK_STAMP and _mouse_in_view():
		cells = _stamp_cells()
	if cells.is_empty():
		return
	var cam := Vector2(cam_x, cam_y)
	var size := Vector2.ONE * pixel_scale
	var pulse := 0.55 + 0.15 * sin(shader_time * 6.0)
	var view := view_rect.get_rect()
	for c in cells:
		var p := Vector2(_near_view(c.x + 0.5) - 0.5, c.y)
		var pos := view_origin + (p - cam) * pixel_scale
		if not view.has_point(pos):
			continue
		var col := _mat_color(c.z)
		if sim.material_at(c.x, c.y) != 0:
			col = Color(1.0, 0.2, 0.2)
		col.a = pulse
		overlay_layer.draw_rect(Rect2(pos, size), col, true)
