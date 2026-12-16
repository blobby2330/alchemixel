extends Control
## Developer sandbox for the falling-sand sim.
##
## Paint materials, heat and cool, pan around the ring, inspect cells and
## watch which chunks are awake. Edit res://data/materials.toml while this
## runs: it reloads automatically.

const VIEW_W := 480 ## internal view in cells; 1 cell = 1 art pixel
const VIEW_H := 270
const WORLD_W := 3840 ## the tower ring: 8 screens around
const WORLD_H := 320
const TICK_HZ := 60.0
const MAX_TICKS_PER_FRAME := 4
const PAN_SPEED := 240.0 ## cells per second
const MATERIALS_PATH := "res://data/materials.toml"
const TOOL_HEAT := -2
const TOOL_COOL := -3

var sim: SimWorld
var view_tex: ImageTexture
var palette_tex: ImageTexture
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
var materials_mtime := 0
var reload_check := 0.0
var materials_error := ""
var shader_time := 0.0


func _ready() -> void:
	sim = SimWorld.new()
	sim.create(WORLD_W, WORLD_H, 0)
	_build_ui()
	_load_materials()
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
	view_rect.material = shader_mat
	add_child(view_rect)

	overlay_layer = Control.new()
	overlay_layer.mouse_filter = Control.MOUSE_FILTER_IGNORE
	overlay_layer.set_anchors_preset(Control.PRESET_FULL_RECT)
	overlay_layer.draw.connect(_draw_overlay)
	add_child(overlay_layer)

	var panel := PanelContainer.new()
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
	help_label.text = "LMB paint   RMB erase   Shift+LMB fill empty only   wheel brush size\n" \
		+ "A/D or arrows pan   W/S up/down   Space pause   . step   O overlay   R reload   X reset"
	add_child(help_label)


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


func _load_materials() -> void:
	var text := FileAccess.get_file_as_string(MATERIALS_PATH)
	if text.is_empty():
		materials_error = "could not read " + MATERIALS_PATH
		return
	var err := sim.load_materials(text)
	materials_error = err
	materials_mtime = FileAccess.get_modified_time(MATERIALS_PATH)
	if not err.is_empty():
		push_warning("materials.toml: " + err)
		return
	palette_tex = ImageTexture.create_from_image(sim.get_palette_image())
	shader_mat.set_shader_parameter("palette", palette_tex)
	_fill_material_list()


func _fill_material_list() -> void:
	var keep := current_tool
	mat_list.clear()
	tool_ids.clear()
	mat_list.add_item("[heat]")
	tool_ids.append(TOOL_HEAT)
	mat_list.add_item("[cool]")
	tool_ids.append(TOOL_COOL)
	var names := sim.get_material_names()
	for i in names.size():
		mat_list.add_item("[erase]" if i == 0 else names[i])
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
	# Beakers: open-topped glass U shapes, 2 cells thick.
	for b in [[100, 30, 40], [170, 24, 56], [240, 36, 30], [320, 20, 46]]:
		var bx: int = b[0]
		var bw: int = b[1]
		var bh: int = b[2]
		for y in range(bench_y - bh, bench_y):
			for t in 2:
				sim.paint(bx + t, y, 0, glass)
				sim.paint(bx + bw - 1 - t, y, 0, glass)
		for x in range(bx, bx + bw):
			for t in 2:
				sim.paint(x, bench_y - 1 - t, 0, glass)


# ------------------------------------------------------------------ loop

func _process(delta: float) -> void:
	_handle_pan(delta)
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
		if FileAccess.get_modified_time(MATERIALS_PATH) != materials_mtime:
			_load_materials()

	_upload_view()
	shader_time += delta
	shader_mat.set_shader_parameter("time", shader_time)
	shader_mat.set_shader_parameter("overlay_mode", 1 if overlay_mode == 1 else 0)
	_update_labels()
	overlay_layer.queue_redraw()


func _upload_view() -> void:
	var img := sim.get_view_image(int(cam_x), int(cam_y), VIEW_W, VIEW_H)
	if view_tex == null:
		view_tex = ImageTexture.create_from_image(img)
		view_rect.texture = view_tex
	else:
		view_tex.update(img)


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


func _mouse_cell() -> Vector2i:
	var local := (get_viewport().get_mouse_position() - view_origin) / float(pixel_scale)
	return Vector2i(int(floor(local.x + cam_x)), int(floor(local.y + cam_y)))


func _mouse_in_view() -> bool:
	var p := get_viewport().get_mouse_position() - view_origin
	return p.x >= 0 and p.y >= 0 and p.x < VIEW_W * pixel_scale and p.y < VIEW_H * pixel_scale


func _handle_painting() -> void:
	var lmb := Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT)
	var rmb := Input.is_mouse_button_pressed(MOUSE_BUTTON_RIGHT)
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
	if erase:
		sim.paint(x, y, brush_radius, 0, false)
	elif current_tool == TOOL_HEAT:
		sim.heat(x, y, brush_radius, 25.0)
	elif current_tool == TOOL_COOL:
		sim.heat(x, y, brush_radius, -25.0)
	else:
		sim.paint(x, y, brush_radius, current_tool, only_empty or Input.is_key_pressed(KEY_SHIFT))


func _mouse_over_ui() -> bool:
	var p := get_viewport().get_mouse_position()
	return mat_list.get_global_rect().grow(8).has_point(p)


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventMouseButton and event.pressed:
		if event.button_index == MOUSE_BUTTON_WHEEL_UP:
			brush_radius = mini(brush_radius + 1, 40)
		elif event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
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
				_load_materials()
			KEY_X:
				sim.clear()
				_build_workbench()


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
	if not materials_error.is_empty():
		lines.append("materials.toml error: " + materials_error)
	info_label.text = "\n".join(lines)
	info_label.add_theme_color_override("font_color", Color(1, 0.5, 0.5) if not materials_error.is_empty() else Color.WHITE)

	var s := sim.get_stats()
	var overlay_names := ["none", "temperature", "chunks"]
	status_label.text = "tick %d   %s   sim %.2f ms (move %.2f, heat %.2f)   awake %d / hot %d of %d chunks   brush %d   overlay %s   %d fps" % [
		sim.get_tick(), "PAUSED" if paused else "running",
		s.move_ms + s.heat_ms, s.move_ms, s.heat_ms,
		s.awake_chunks, s.hot_chunks, s.total_chunks, brush_radius,
		overlay_names[overlay_mode], Engine.get_frames_per_second()]


func _draw_overlay() -> void:
	# Brush outline.
	if _mouse_in_view():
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
