extends Control
## Developer sandbox for the falling-sand sim.
##
## Paint materials, heat and cool, pan around the ring, inspect cells and
## watch which chunks are awake. Grab vessels with the mouse to carry, swirl,
## tilt and pour them. Place objects (vessels and solid ingredients) from the
## palette on the right; make them in the object editor (F3). Substances come
## from the substance library (edit them in the designer, F2, or in
## res://data/substances); res://data/vessels.toml reloads automatically too.
## This is workspace F1 of the Devkit.

signal edit_object_requested(obj: Dictionary)

const VIEW_W := 480 ## internal view in cells; 1 cell = 1 art pixel
const VIEW_H := 270
const TICK_HZ := 60.0
const MAX_TICKS_PER_FRAME := 4
const PAN_SPEED := 240.0 ## cells per second
const VESSELS_PATH := "res://data/vessels.toml"
const TILT_KEY_SPEED := 150.0 ## degrees per second with Q / E
const TILT_WHEEL_STEP := 12.0 ## degrees per wheel notch while holding
const TILT_DRAG_SPEED := 3.0 ## degrees per cell of sideways mouse motion with RMB held, while holding
const TOOL_HEAT := -2
const TOOL_COOL := -3
const TOOL_HAND := -5 ## H: LMB picks up a handful of powder (Shift: a pinch); never paints
const TOOL_BELLOWS := -4 ## LMB: press at the nozzle, drag to aim and blow; RMB: a puff of pressure
const BELLOWS_MAX := 3.5 ## cells per tick of wind at full drag
const TOOL_LINE := -6 ## J: press where a fluid or gas line starts, drag to where it ends; never paints
const CHUNK_OFF := 0
const CHUNK_DRAW := 1 ## B: the brush paints a ghost; releasing LMB makes it one rigid body
const CHUNK_STAMP := 2 ## G or a click in the palette: click in the world to place the object
const LOUPE_PX := 216 ## the magnifier's size on screen
const LOUPE_ZOOMS := [2, 3, 4, 6, 8, 12] ## magnification over the view's own scale
const PALETTE_W := 196
## Preloaded rather than found by class_name: a script new to the project is
## missing from Godot's class cache until the editor has rescanned, and the
## sandbox would fail to load until then.
const HotbarScript := preload("res://scripts/hotbar.gd")
const WorkshopView := preload("res://scripts/workshop_view.gd")
const LiftViewScript := preload("res://scripts/lift_view.gd")
const CarefulHandScript := preload("res://scripts/careful_hand.gd")
const FittingsScript := preload("res://scripts/fittings.gd")
const LinesScript := preload("res://scripts/lines.gd")
const LineViewScript := preload("res://scripts/line_view.gd")
const LidMenuScript := preload("res://scripts/lid_menu.gd")
## What the lid menu's lids are made of, by LidKind.
const LID_SUBSTANCES := ["", "cork", "stone", "iron"]

## The tower ring's size, from the workshop's layout (Workshop.room). Set only
## when the world is made.
var WORLD_W := 3840
var WORLD_H := 320

var sim: SimWorld
var view_tex: ImageTexture
var essence_tex: ImageTexture
var shader_mat: ShaderMaterial

var view_rect: TextureRect
var layers: WorkshopView ## the workshop's still layers, behind and in front of the simulation
var workshop_main: CellLayer ## the fixtures as last put into the world
var workshop_loose := {} ## uids of the loose objects already put into the world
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
var brush := Brush.new()
var only_empty := false ## N: paint only where there is nothing
var loupe_on := false ## M: a magnifier by the mouse
var loupe_zoom := 2 ## index into LOUPE_ZOOMS (Ctrl+wheel)
var paused := false
var step_once := false
var overlay_mode := 0 ## 0 none, 1 temperature, 2 chunk activity, 3 air (pressure and wind)
var accum := 0.0
var reload_check := 0.0
var materials_error := ""
var shader_time := 0.0

var vessels_mtime := 0
var vessels_error := ""
var held_vessel := -1
var held_angle := 0.0
var hover_vessel := -1
var lifted := 0 ## handle of what the hand carries in front of the world (0 = nothing)
var lifted_name := ""
var lifted_powder := false ## it is a handful of powder, not a body
var lift_drop := Vector2.INF ## where the lifted thing was let go, while it gets there
var clamps := {} ## body id -> {rect, cell} for bodies clamped to a stand (see Workshop.rail_near)
var clamp_ghost := {} ## the same plus {point} where letting go would clamp what the hand holds, or {}
var lift_view: LiftViewScript
var fittings := FittingsScript.new() ## doors, taps, drains and valves
var lines := LinesScript.new() ## fluid and gas lines under the hand
var line_view: LineViewScript ## they hang behind the simulation
var line_front: LineViewScript ## the one under the hand again, faintly in front, for where it runs behind things
var lid_menu: LidMenuScript
var hand := CarefulHandScript.new()
var _lift_shown := {} ## the lifted thing as last drawn (SimWorld.get_lift_view)
var _rec_lift_view: LiftViewScript ## its copy in the GIF recorder's viewport
var grab_stroke := false ## the current left press started on a vessel: do not paint
var held_sticky := false ## taken out of the hotbar: held without a button until the next click
var tilt_drag_x := NAN ## RMB drag while holding tilts: the mouse x where the drag was last seen
var body_names := {} ## body id -> object name (for hotbar slots)
var hotbar: HotbarScript
var event_cursor := 0 ## sim event reader (pops, bursts, blasts)
var flashes: Array = [] ## [{pos: Vector2, age: float, size: float, color: Color}] for pops and bursts
var _ui_panel: Control
var _air_clip: Control ## clips the air overlay to the view
var _air_rect: TextureRect
var _air_tex: ImageTexture
var _air_img: Image ## the window of the air grid last shown
var _air_origin := Vector2i.ZERO ## air cell at the overlay's top-left
var bellows_on := false
var bellows_nozzle := Vector2.ZERO ## world cell where the press began

var chunk_mode := CHUNK_OFF
var ghost := {} ## Vector2i world cell (x not wrapped) -> material id: the chunk being drawn
var stamp_turns := 0 ## quarter turns clockwise (Q / E while placing)
var palette_category := "" ## "" is every category
var palette_objects: Array = [] ## the objects shown in the palette, in order
var palette_path := "" ## the selected object (its file)
var _palette_panel: PanelContainer
var _palette_box: VBoxContainer
var _palette_cat: OptionButton
var _palette_list: ItemList
var _palette_problems: Label
var _palette_toggle: Button
var _tool_buttons := {} ## "shape" / "empty" / "loupe" -> Button
var _loupe: TextureRect
var _loupe_tex: ImageTexture
var _loupe_shader: ShaderMaterial
var _loupe_origin := Vector2i.ZERO ## world cell at the loupe's top-left
var _loupe_cells := 0
var chunk_note := "" ## last message from the chunk tools
var _mat_colors := {} ## material id -> Color, for ghosts


func _ready() -> void:
	# This root Control covers the whole window. With the default mouse filter
	# (STOP) it would swallow every click and wheel event as GUI input, so
	# _unhandled_input below would never see them. IGNORE lets them through;
	# the material list still gets its own clicks.
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	sim = SimWorld.new()
	WORLD_W = int(Workshop.room.width)
	WORLD_H = int(Workshop.room.height)
	sim.create(WORLD_W, WORLD_H, 0)
	_build_ui()
	Substances.changed.connect(func(_o: Object) -> void: _on_library_changed())
	Substances.attach(sim)
	_on_library_changed()
	_load_vessels()
	Objects.changed.connect(_fill_palette)
	_fill_palette()
	_build_workbench()
	Workshop.changed.connect(_follow_workshop)
	Workshop.changed.connect(_drop_loose_clamps)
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
	shader_mat.set_shader_parameter("see_through", true)
	view_rect.material = shader_mat
	# Back to front: backdrops, wall, back fixtures, the simulation, front
	# fixtures (doors), then overlays. See workshop.gd.
	layers = WorkshopView.new()
	add_child(layers.behind)
	line_view = LineViewScript.new()
	add_child(line_view)
	add_child(view_rect)
	line_front = LineViewScript.new()
	line_front.modulate = Color(1, 1, 1, 0.45)
	add_child(line_front)
	add_child(layers.front)

	_air_clip = Control.new()
	_air_clip.clip_contents = true
	_air_clip.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_air_clip.visible = false
	add_child(_air_clip)
	_air_rect = TextureRect.new()
	_air_rect.texture_filter = CanvasItem.TEXTURE_FILTER_LINEAR
	_air_rect.stretch_mode = TextureRect.STRETCH_SCALE
	_air_rect.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	_air_rect.mouse_filter = Control.MOUSE_FILTER_IGNORE
	var air_mat := ShaderMaterial.new()
	air_mat.shader = load("res://shaders/air_overlay.gdshader")
	_air_rect.material = air_mat
	_air_clip.add_child(_air_rect)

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

	# Brush and precision tools: buttons for the mouse, keys for speed.
	var tools := GridContainer.new()
	tools.columns = 2
	box.add_child(tools)
	_tool_buttons.shape = _tool_button(tools, "Round", "Brush shape, round or square (T). The wheel sizes it; size 0 is one cell.",
		func() -> void:
			brush.toggle_shape()
			_sync_tool_buttons())
	_tool_buttons.empty = _tool_button(tools, "Only empty", "Paint only into empty cells, leaving what is there (N)",
		func() -> void:
			only_empty = not only_empty
			_sync_tool_buttons())
	_tool_buttons.loupe = _tool_button(tools, "Magnifier", "A magnifier by the mouse for pixel-exact edits (M). Ctrl+wheel zooms it.",
		func() -> void:
			loupe_on = not loupe_on
			_sync_tool_buttons())
	var lock_hint := Label.new()
	lock_hint.text = "Shift: straight"
	lock_hint.tooltip_text = "Hold Shift while drawing to keep the stroke on one row or column"
	lock_hint.mouse_filter = Control.MOUSE_FILTER_PASS
	lock_hint.add_theme_font_size_override("font_size", 12)
	tools.add_child(lock_hint)
	_sync_tool_buttons()

	_build_palette()

	hotbar = HotbarScript.new()
	hotbar.sim = sim
	hotbar.color_of = _mat_color
	hotbar.slot_clicked.connect(_on_slot_clicked)
	add_child(hotbar)

	_loupe = TextureRect.new()
	_loupe.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_loupe.stretch_mode = TextureRect.STRETCH_SCALE
	_loupe.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	_loupe.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_loupe_shader = ShaderMaterial.new()
	_loupe_shader.shader = shader_mat.shader
	_loupe_shader.set_shader_parameter("world_width", WORLD_W)
	_loupe_shader.set_shader_parameter("use_essences", false)
	_loupe.material = _loupe_shader
	_loupe.visible = false
	add_child(_loupe)
	lift_view = LiftViewScript.new()
	add_child(lift_view)
	move_child(lift_view, _ui_panel.get_index()) # over everything in the world, under the panels
	move_child(overlay_layer, get_child_count() - 1) # outlines and the brush draw over the loupe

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
	help_label.add_theme_font_size_override("font_size", 12)
	help_label.text = "LMB paint or grab a body (wheel, Q/E or RMB drag tilts it; jiggle to shake; let go mid-swing to throw)   F lift it in front of the world, F again to lower it   Shift careful hand\n" \
		+ "H hand tool: LMB takes a handful of powder (Shift a pinch)   RMB erase   MMB pick   wheel brush size   Shift+drag straight   T round/square   N only empty   M magnifier (Ctrl+wheel)\n" \
		+ "Hotbar (top): 1-8 stow the held body or the one under the mouse (or drop it on a slot); 1-8 or a click on a slot takes it out into the hand, click to set it down\n" \
		+ "Palette: click an object, click to place (Q/E turn, wheel next, Esc stop)   Shift+1-9 place at mouse   P fold palette   Ctrl+E open the body under the mouse in the editor\n" \
		+ "Stands: bring a flask's neck near a rod and let go to clamp it (Ctrl: do not); grab it to take it off\n" \
		+ "Fittings: click a door or a drain's plug; hold a tap or valve and circle it to turn (farther out is finer; wheel nudges, click shuts)   C lid menu: cork, stopper, valve, take off\n" \
		+ "Lines: J, then drag from a tap or valve lid to another, or into a vessel. Any tool: drag a brass end (wheel: longer), click it to push it on, hold a clog and shake it   C one-way valve   Del remove\n" \
		+ "B draw a chunk (release LMB drops it; Ctrl keeps adding)   L loosen a solid   Del remove body\n" \
		+ "[bellows] tool: press LMB at the nozzle and drag to aim and blow, RMB a puff of pressure   O cycles overlays (temperature, chunks, air)\n" \
		+ "A/D/W/S pan   Space pause   . step   O overlay   R reload vessels.toml   X reset   V doors on/off   F2 substances   F3 objects   F4 workshop   F9 record GIF"
	add_child(help_label)
	lid_menu = LidMenuScript.new() # over everything
	lid_menu.chosen.connect(_put_lid)
	add_child(lid_menu)


func _tool_button(parent: Control, text: String, tip: String, cb: Callable) -> Button:
	var b := Button.new()
	b.text = text
	b.tooltip_text = tip
	b.toggle_mode = true
	b.focus_mode = Control.FOCUS_NONE
	b.pressed.connect(cb)
	b.add_theme_font_size_override("font_size", 12)
	parent.add_child(b)
	return b


func _sync_tool_buttons() -> void:
	if _tool_buttons.is_empty():
		return
	_tool_buttons.shape.text = "■ Square" if brush.shape == Brush.Shape.SQUARE else "● Round"
	_tool_buttons.shape.set_pressed_no_signal(brush.shape == Brush.Shape.SQUARE)
	_tool_buttons.empty.set_pressed_no_signal(only_empty)
	_tool_buttons.loupe.set_pressed_no_signal(loupe_on)


## For the Devkit's GIF recording: the view on screen and its pixels per cell.
func capture_rect() -> Rect2:
	return Rect2(view_rect.global_position, view_rect.size)


func capture_cell_px() -> int:
	return pixel_scale


## The views to record, with the world each one shows (see devkit.gd).
func capture_layers() -> Array:
	return layers.capture_layers(false) + line_view.capture_layers(WORLD_W) \
		+ [{view = view_rect, sim = sim, origin = Vector2i(int(cam_x), int(cam_y)), wrap = WORLD_W, see_through = true}] \
		+ layers.capture_layers(true)


## The lifted object in the recording: a second view of it at one pixel per cell.
func capture_extra(viewport: SubViewport) -> void:
	_rec_lift_view = LiftViewScript.new()
	_rec_lift_view.size = viewport.size
	_rec_lift_view.setup_look(WORLD_W)
	viewport.add_child(_rec_lift_view)


## ... and for frames colored on the CPU.
func capture_extra_cpu(img: Image, rec: GifRecorder) -> void:
	if _lift_shown.is_empty():
		return
	var col := rec.colorize(_lift_shown.cells, Substances.look_image, int(_lift_shown.x), int(_lift_shown.y), WORLD_W, true)
	if col != null:
		img.blend_rect_mask(col, _lift_shown.mask, Rect2i(Vector2i.ZERO, col.get_size()), Vector2i(_lift_corner()))


## While recording, the panel and text lines step aside so the GIF shows the
## world only (middle-click still picks a substance from the world).
func set_recording(on: bool) -> void:
	for c in [_ui_panel, _palette_panel, info_label, status_label, help_label, hotbar]:
		if c:
			c.visible = not on


func _layout() -> void:
	var win := get_viewport_rect().size
	pixel_scale = maxi(1, mini(int(win.x) / VIEW_W, int(win.y) / VIEW_H))
	var size_px := Vector2(VIEW_W, VIEW_H) * pixel_scale
	view_origin = ((win - size_px) * 0.5).floor()
	view_rect.position = view_origin
	view_rect.size = size_px
	_air_clip.position = view_origin
	_air_clip.size = size_px
	lift_view.position = view_origin
	lift_view.size = size_px
	if _palette_panel:
		_palette_list.custom_minimum_size.y = clampf(win.y - 330, 120, 480)
		_palette_panel.reset_size()
		_palette_panel.position = Vector2(win.x - _palette_panel.get_combined_minimum_size().x - 8, 8)
	help_label.reset_size()
	help_label.position = Vector2(196, win.y - help_label.get_combined_minimum_size().y - 4)
	status_label.position = Vector2(196, help_label.position.y - 24)
	# The hotbar: centred at the top of the view, under the Devkit's
	# workspace tabs (things on the floor stay in sight).
	hotbar.cell_px = pixel_scale
	hotbar.update_minimum_size()
	hotbar.reset_size()
	var hb := hotbar.get_combined_minimum_size()
	hotbar.position = Vector2(view_origin.x + (size_px.x - hb.x) * 0.5, maxf(view_origin.y, 0.0) + 44.0).floor()
	info_label.position = Vector2(196, hotbar.position.y + hb.y + 24) # under the hotbar and its hover label


## The library has already pushed itself into the world: refresh the look
## and the list.
func _on_library_changed() -> void:
	_mat_colors.clear()
	materials_error = Substances.error
	Substances.setup_shader(shader_mat)
	layers.setup_shaders()
	line_view.setup_look(WORLD_W)
	line_front.setup_look(WORLD_W)
	if _loupe_shader:
		Substances.setup_shader(_loupe_shader)
	if lift_view:
		lift_view.setup_look(WORLD_W)
	if is_instance_valid(_rec_lift_view):
		_rec_lift_view.setup_look(WORLD_W)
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


## Places an object from the library centered on (x, y). Returns the body id or -1.
func spawn_object(o: Dictionary, x: float, y: float, turns: int = 0) -> int:
	var why := []
	var id := Objects.spawn(sim, o, x, y, turns, why)
	chunk_note = "" if why.is_empty() else str(why[0])
	if id >= 0:
		body_names[id] = str(o.name)
		sim.set_vessel_name(id, str(o.name))
	return id


## Places an object by hand: not behind a shut door.
func _place_object(o: Dictionary, at: Vector2, turns: int = 0) -> void:
	if fittings.covers(Vector2i(at.floor())):
		chunk_note = "the door is shut: open it to put something in"
	else:
		spawn_object(o, at.x, at.y, turns)


func _fill_material_list() -> void:
	var keep := current_tool
	mat_list.clear()
	tool_ids.clear()
	mat_list.add_item("[hand]")
	tool_ids.append(TOOL_HAND)
	mat_list.add_item("[heat]")
	tool_ids.append(TOOL_HEAT)
	mat_list.add_item("[cool]")
	tool_ids.append(TOOL_COOL)
	mat_list.add_item("[bellows]")
	tool_ids.append(TOOL_BELLOWS)
	mat_list.add_item("[line]")
	tool_ids.append(TOOL_LINE)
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


## Fills the empty world from the workshop's layout: floor, furniture and the
## loose objects that start in it.
func _build_workbench() -> void:
	workshop_main = null
	workshop_loose.clear()
	_follow_workshop()


## Brings the world in line with the workshop's layout after an edit, touching
## only what changed: experiments elsewhere carry on. Furniture leaves with the
## cells it still has; what stood on it falls.
func _follow_workshop() -> void:
	if int(Workshop.room.width) != WORLD_W or int(Workshop.room.height) != WORLD_H:
		_resize_world()
		return
	var names := sim.get_material_names()
	var erase := PackedInt32Array()
	var paint := {} ## material id -> x, y pairs
	var d := Workshop.main.changes_since(workshop_main)
	workshop_main = Workshop.main.copy()
	for k in range(0, d.size(), 4):
		var x := d[k]
		var y := d[k + 1]
		if d[k + 2] != 0 and sim.material_at(x, y) == d[k + 2] and sim.vessel_at(x, y) < 0:
			erase.append(x)
			erase.append(y)
		if d[k + 3] > 0 and d[k + 3] < names.size():
			if not paint.has(d[k + 3]):
				paint[d[k + 3]] = PackedInt32Array()
			paint[d[k + 3]].append(x)
			paint[d[k + 3]].append(y)
	sim.paint_cells(erase, 0, false)
	for m: int in paint:
		sim.paint_cells(paint[m], m, false)
	for it in Workshop.loose_items():
		if workshop_loose.has(it.uid):
			continue
		workshop_loose[it.uid] = true
		var r := Workshop.rect_of(it)
		spawn_object(Workshop.object_of(it), r.position.x + r.size.x * 0.5, r.position.y + r.size.y * 0.5)
	fittings.sync(sim)
	chunk_note = ""


## A new room size needs a new world: everything loose in the old one is gone,
## except what is in the hotbar.
func _resize_world() -> void:
	WORLD_W = int(Workshop.room.width)
	WORLD_H = int(Workshop.room.height)
	held_vessel = -1
	hover_vessel = -1
	held_sticky = false
	lifted = 0
	_lift_shown = {}
	event_cursor = 0
	flashes.clear()
	body_names.clear()
	clamps.clear()
	ghost.clear()
	fittings.forget_ports()
	lines.reset()
	sim.create(WORLD_W, WORLD_H, 0)
	Substances.apply_to(sim)
	line_view.setup_look(WORLD_W)
	line_front.setup_look(WORLD_W)
	shader_mat.set_shader_parameter("world_width", WORLD_W)
	_loupe_shader.set_shader_parameter("world_width", WORLD_W)
	lift_view.setup_look(WORLD_W)
	cam_x = fposmod(cam_x, float(WORLD_W))
	cam_y = float(WORLD_H - VIEW_H)
	_build_workbench()


## Shows a part of the workshop: the world cell x in the middle of the view.
func look_at_x(x: float) -> void:
	cam_x = fposmod(x - VIEW_W * 0.5, float(WORLD_W))
	cam_y = float(WORLD_H - VIEW_H)


# ------------------------------------------------------------------ loop

func _process(delta: float) -> void:
	_handle_pan(delta)
	hand.update(get_viewport(), Input.is_key_pressed(KEY_SHIFT) and _hand_full(), _careful_scale())
	if lid_menu.visible and sim.get_vessel_info(lid_menu.vessel).is_empty():
		lid_menu.close()
	if not fittings.turning.is_empty() and not Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT):
		fittings.release() # let go outside the window
	if lines.busy() and not Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT):
		lines.release(_mouse_world())
	lines.update(sim, delta, _mouse_world(), _hand_free() and fittings.turning.is_empty())
	fittings.update(delta, _mouse_world(), _hand_free() and not lines.busy() and not _line_first(_mouse_world()), _careful_scale() if Input.is_key_pressed(KEY_SHIFT) else 1.0)
	_handle_vessel(delta)
	_update_clamps()
	_handle_bellows()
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
	_upload_lift()
	_upload_air()
	_update_loupe()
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
	var cam := Vector2i(int(cam_x), int(cam_y))
	var cells := Vector2i(VIEW_W, VIEW_H)
	layers.show_at(view_rect.get_rect(), cam, cells)
	line_view.show_at(sim, view_rect.get_rect(), cam, cells, shader_time)
	line_front.show_at(sim, view_rect.get_rect(), cam, cells, shader_time, lines.in_front())


func _upload_lift() -> void:
	_lift_shown = sim.get_lift_view(lifted) if lifted > 0 else {}
	var corner := Vector2.ZERO if _lift_shown.is_empty() else _lift_corner()
	lift_view.show_view(_lift_shown, corner, pixel_scale, shader_time)
	if is_instance_valid(_rec_lift_view):
		_rec_lift_view.show_view(_lift_shown, corner, 1.0, shader_time)


## Top-left of the lifted thing's picture, in cells from the view's corner.
func _lift_corner() -> Vector2:
	var half: float = _lift_shown.mask.get_width() * 0.5
	return Vector2(roundf(_near_view(float(_lift_shown.x) + half) - half) - floorf(cam_x), float(_lift_shown.y) - floorf(cam_y))


## The air overlay: pressure as a red (over) / blue (under) tint, hatched
## where air cannot flow. Arrows for the wind are drawn in _draw_overlay.
func _upload_air() -> void:
	_air_clip.visible = overlay_mode == 3
	if overlay_mode != 3:
		return
	var ac := sim.get_air_cell()
	_air_origin = Vector2i(floori(cam_x / ac), floori(cam_y / ac))
	var aw := VIEW_W / ac + 2
	var ah := VIEW_H / ac + 2
	_air_img = sim.get_air_image(_air_origin.x, _air_origin.y, aw, ah)
	if _air_tex == null or _air_tex.get_size() != Vector2(aw, ah):
		_air_tex = ImageTexture.create_from_image(_air_img)
		_air_rect.texture = _air_tex
	else:
		_air_tex.update(_air_img)
	_air_rect.position = (Vector2(_air_origin * ac) - Vector2(cam_x, cam_y)) * pixel_scale
	_air_rect.size = Vector2(aw, ah) * ac * pixel_scale


## Wind arrows over the air overlay, one per 2 x 2 air cells.
func _draw_air_arrows() -> void:
	if _air_img == null:
		return
	var ac := sim.get_air_cell()
	var view := view_rect.get_rect()
	for y in range(0, _air_img.get_height(), 2):
		for x in range(0, _air_img.get_width(), 2):
			var c := _air_img.get_pixel(x, y)
			if c.a < 0.5:
				continue
			var wind := Vector2(c.g * 255.0 - 128.0, c.b * 255.0 - 128.0) / 40.0
			var speed := wind.length()
			if speed < 0.15:
				continue
			var p := view_origin + (Vector2(_air_origin + Vector2i(x, y)) * ac + Vector2(ac, ac) * 0.5 - Vector2(cam_x, cam_y)) * pixel_scale
			if not view.has_point(p):
				continue
			var tip := p + wind / speed * minf(speed * 4.0, 7.0) * pixel_scale
			var col := Color(1, 1, 1, clampf(0.25 + speed * 0.4, 0.25, 0.9))
			overlay_layer.draw_line(p, tip, col, 1.0)
			overlay_layer.draw_circle(tip, 1.5, col)


## The bellows: the nozzle sits where LMB went down; dragging aims it and
## sets how hard it blows.
func _handle_bellows() -> void:
	var lmb := Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT) and not grab_stroke and not _hand_full()
	if current_tool != TOOL_BELLOWS or not lmb:
		bellows_on = false
		return
	var m := _mouse_world()
	if not bellows_on:
		if not _mouse_in_view() or _mouse_over_ui():
			return
		bellows_on = true
		bellows_nozzle = m
	var aim := m - bellows_nozzle
	if aim.length() < 1.0:
		return
	var v := aim.normalized() * clampf(aim.length() / 24.0, 0.0, 1.0) * BELLOWS_MAX
	sim.push_air(bellows_nozzle.x, bellows_nozzle.y, brush.radius + 3.0, v.x, v.y, 0.35)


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


## Something is in the hand: a body in the world, or something lifted.
func _hand_full() -> bool:
	return held_vessel >= 0 or lifted > 0


## The hand could take a door's knob or a tap.
func _hand_free() -> bool:
	return not _hand_full() and not lid_menu.visible and chunk_mode == CHUNK_OFF and not brush.is_stroking() \
		and not bellows_on and _mouse_in_view() and not _mouse_over_ui()


## Whether a click here is for a line rather than for the tap, valve, plug or
## door under the mouse: an end or clog that is nearer, or (with the [line] tool) a
## place where one could go.
func _line_first(m: Vector2) -> bool:
	var f := fittings.at_cell(m)
	if f.is_empty():
		return true
	if not FittingsScript.is_turned(f):
		return false
	var gap := fittings.distance(f, m)
	if current_tool == TOOL_LINE and not sim.line_port_near(m, gap + 2.0).is_empty():
		return true
	var l := lines.at(m)
	return l.has("away") and float(l.away) < gap


## Taps and valves in the world that a line could go on, for the [line] tool.
func _free_ports() -> Array:
	var out: Array = []
	for p: Vector2 in fittings.line_ports():
		var at := sim.line_port_near(p, 3.0)
		if not at.is_empty():
			out.append(at.pos)
	return out


## Where the hand is in the world: the mouse, or behind it with the careful key.
func _hand_world() -> Vector2:
	return (hand.pos - view_origin) / float(pixel_scale) + Vector2(cam_x, cam_y)


func _careful_scale() -> float:
	return float(sim.get_hand().careful)


## How far the hand moves and turns for the same input (1, or less when careful).
func _hand_pace() -> float:
	return _careful_scale() if hand.active else 1.0


## Q, E and right drag turn what the hand holds.
func _turn_held(delta: float) -> void:
	var pace := _hand_pace()
	if Input.is_physical_key_pressed(KEY_Q):
		held_angle -= deg_to_rad(TILT_KEY_SPEED) * delta * pace
	if Input.is_physical_key_pressed(KEY_E):
		held_angle += deg_to_rad(TILT_KEY_SPEED) * delta * pace
	# Right drag tilts: sideways motion of the hand turns it (already slow
	# with the careful key).
	var mx := hand.pos.x
	if Input.is_mouse_button_pressed(MOUSE_BUTTON_RIGHT):
		if not is_nan(tilt_drag_x):
			held_angle += deg_to_rad(TILT_DRAG_SPEED) * (mx - tilt_drag_x) / float(pixel_scale)
		tilt_drag_x = mx
	else:
		tilt_drag_x = NAN


func _handle_vessel(delta: float) -> void:
	hover_vessel = -1
	if lid_menu.visible: # everything waits for the choice
		hover_vessel = lid_menu.vessel
		return
	if lifted > 0:
		_name_riders() # tubes that fell out of a lifted rack are bodies of the world again
		if sim.get_lift_info(lifted).is_empty(): # it burst, broke up or melted away
			chunk_note = "the %s came apart in your hand" % lifted_name
			lifted = 0
			held_sticky = false
			return
		if not Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT) and not held_sticky:
			var slot := hotbar.slot_at(hand.pos) if hotbar.visible else -1
			# It trails the mouse a little: let it arrive where it was let go.
			if lift_drop == Vector2.INF:
				lift_drop = _hand_world()
			var l := sim.get_lift_info(lifted)
			var gap := Vector2(_near_view(float(l.grab_x)) - _near_view(lift_drop.x), float(l.grab_y) - lift_drop.y)
			if slot >= 0:
				_stow_held(slot)
			elif gap.length() > 0.75 and not paused:
				sim.set_lift_target(lifted, lift_drop.x, lift_drop.y, held_angle)
			else:
				var id := _put_down()
				if id >= 0:
					_clamp(id)
		else:
			lift_drop = Vector2.INF
			_turn_held(delta)
			var at := _hand_world()
			sim.set_lift_target(lifted, at.x, at.y, held_angle, _hand_pace())
		return
	if held_vessel >= 0:
		var lmb := Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT)
		if sim.get_vessel_info(held_vessel).is_empty():
			held_vessel = -1
			held_sticky = false
		elif not lmb and not held_sticky:
			# Let go over a hotbar slot: into the slot. Anywhere else: dropped
			# (or thrown, with the hand's speed).
			var slot := hotbar.slot_at(hand.pos) if hotbar.visible else -1
			if slot >= 0:
				_stow_held(slot)
			else:
				if not _clamp(held_vessel):
					sim.release_vessel(held_vessel)
				held_vessel = -1
		else:
			_turn_held(delta)
			var m := _hand_world()
			sim.set_vessel_target(held_vessel, m.x, m.y, held_angle, _hand_pace())
			hover_vessel = held_vessel
			return
	if _mouse_in_view() and not _mouse_over_ui():
		var c := _mouse_cell()
		if fittings.hover.is_empty() and fittings.turning.is_empty() and not lines.takes() and not fittings.covers(c):
			hover_vessel = sim.vessel_at(c.x, c.y)


## The hotbar slot for a key (1 to 8 on the number row or the keypad), or -1.
func _hotbar_key(k: int) -> int:
	if k >= KEY_1 and k < KEY_1 + HotbarScript.SLOTS:
		return k - KEY_1
	if k >= KEY_KP_1 and k < KEY_KP_1 + HotbarScript.SLOTS:
		return k - KEY_KP_1
	return -1


## A hotbar key: stows what the hand holds, or else the body under the mouse;
## with nothing to stow, takes the slot's body out into the hand.
func _on_hotbar_key(slot: int) -> void:
	if not _hand_full() and hover_vessel >= 0:
		var v := sim.get_vessel_info(hover_vessel)
		if not v.is_empty():
			var m := _mouse_world()
			sim.grab_vessel(hover_vessel, m.x, m.y)
			held_vessel = hover_vessel
			held_angle = float(v.angle)
	if _hand_full():
		_stow_held(slot)
	elif hotbar.is_empty(slot):
		chunk_note = "slot %d is empty: hold or point at a body and press %d to put it there" % [slot + 1, slot + 1]
		hotbar.flash_refused(slot)
	else:
		_take_from_slot(slot)


## Puts the held body into a hotbar slot. If the slot is taken, the two
## swap: what was in it comes out into the hand.
func _stow_held(slot: int) -> void:
	if lifted > 0:
		_stow_lifted(slot)
		return
	var id := held_vessel
	var why := hotbar.refuse_reason(id)
	if why != "":
		chunk_note = why
		hotbar.flash_refused(slot)
		sim.release_vessel(id)
		held_vessel = -1
		held_sticky = false
		return
	var g := sim.get_vessel_info(id)
	var name := str(body_names.get(id, "body"))
	sim.release_vessel(id)
	held_vessel = -1
	held_sticky = false
	if hotbar.is_empty(slot):
		if hotbar.stow(slot, id, name):
			body_names.erase(id)
		else:
			chunk_note = "could not stow %s" % name
			hotbar.flash_refused(slot)
		return
	# Taken: the two swap, and what was in the slot comes out into the hand.
	var other_name := hotbar.slot_name(slot)
	var out := hotbar.swap(slot, id, name, float(g.x), float(g.y))
	if out < 0:
		chunk_note = "no room to take %s out here" % other_name
		hotbar.flash_refused(slot)
		return
	body_names.erase(id)
	body_names[out] = other_name
	_name_riders()
	_hold_sticky(out)


## The same for something lifted: it never touches the world on the way.
func _stow_lifted(slot: int) -> void:
	held_sticky = true # whatever is in the hand afterwards stays there until a click
	var info := sim.get_lift_info(lifted)
	var why := "powder needs a jar: a loose handful does not go in the hotbar" if lifted_powder \
		else hotbar.size_reason(int(info.w), int(info.h))
	if why != "":
		chunk_note = why
		hotbar.flash_refused(slot)
		return
	var name := lifted_name
	var token := sim.stow_lift(lifted)
	var other_name := hotbar.slot_name(slot)
	var other := hotbar.pull_token(slot)
	hotbar.put_token(slot, token, name)
	if other > 0:
		var h := _hand_world()
		_carry(sim.lift_stowed(other, h.x, h.y), other_name, 0.0)
	else:
		lifted = 0
		held_sticky = false


# ------------------------------------------------------------------ clamps
# A body with connection points (object editor, F3) that comes near a stand's
# rod or the ceiling lattice shows a ghost clamp; letting go there makes it
# solid and the body hangs where it is, at the tilt it has. Taking it in the
# hand again takes it off. Ctrl keeps clamps away.

const CLAMP_MAX_SPEED := 1.5 ## cells per tick: anything faster is being thrown past


## The clamp for the nearest of these connection points to a rail, or {}.
func _find_clamp(points: PackedVector2Array) -> Dictionary:
	var best := {}
	var reach := int(sim.get_hand().clamp_reach)
	for i in points.size():
		var at := Vector2i(points[i].floor())
		var c := Workshop.rail_near(at, reach)
		if c.is_empty():
			continue
		c.gap = (Vector2(c.cell - at)).length()
		c.point = i
		if best.is_empty() or c.gap < best.gap:
			best = c
	return best


## Clamps a body where it is, if a stand is near enough.
func _clamp(id: int) -> bool:
	if Input.is_key_pressed(KEY_CTRL):
		return false
	var v := sim.get_vessel_info(id)
	if v.is_empty() or v.velocity.length() > CLAMP_MAX_SPEED:
		return false
	var c := _find_clamp(sim.get_clamp_points(id))
	if c.is_empty() or not sim.clamp_vessel(id, c.point):
		return false
	clamps[id] = c
	return true


## Forgets clamps whose body was taken or whose grip broke, and looks for a
## place to clamp what the hand holds.
func _update_clamps() -> void:
	for id: int in clamps.keys():
		if not sim.get_vessel_info(id).get("clamped", false):
			clamps.erase(id)
	clamp_ghost = {}
	if not Input.is_key_pressed(KEY_CTRL):
		if lifted > 0 and not lifted_powder and _lift_shown.get("fits", true):
			clamp_ghost = _find_clamp(sim.get_lift_clamp_points(lifted))
		elif held_vessel >= 0 and sim.get_vessel_info(held_vessel).get("velocity", Vector2.INF).length() <= CLAMP_MAX_SPEED:
			clamp_ghost = _find_clamp(sim.get_clamp_points(held_vessel))
	var solid: Array = clamps.values().map(func(c: Dictionary) -> Rect2i: return c.rect)
	layers.show_clamps(solid, [clamp_ghost.rect] if not clamp_ghost.is_empty() else [])


## The workshop changed: what hung on a stand that is gone falls.
func _drop_loose_clamps() -> void:
	for id: int in clamps:
		var cell: Vector2i = clamps[id].cell
		if Workshop.rails.material_at(cell.x, cell.y) == 0:
			sim.unclamp_vessel(id)


## A word at the ghost clamp on what letting go does.
func _draw_clamp_hint() -> void:
	if clamp_ghost.is_empty():
		return
	var r: Rect2i = clamp_ghost.rect
	var at := Vector2(_near_view(r.position.x + r.size.x * 0.5) - cam_x, r.position.y - cam_y - 4.0) * pixel_scale + view_origin
	var text := "click to clamp" if held_sticky else "let go to clamp"
	var font := ThemeDB.fallback_font
	var size := font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, 13)
	at.x -= size.x * 0.5
	overlay_layer.draw_rect(Rect2(at + Vector2(-5, -size.y), size + Vector2(10, 5)), Color(0, 0, 0, 0.6), true)
	overlay_layer.draw_string(font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, 13, Color(1, 0.9, 0.5))


# ------------------------------------------------------------------ lifting
# F brings a body in front of the world, where it touches nothing and its
# contents live on, and lowers it again. What spills or falls out of it lands in the
# world. Letting go puts it down if there
# is room; if not, it stays in the hand until a click where it fits.

func _carry(lift: int, name: String, angle: float, powder: bool = false) -> void:
	lifted = lift
	lift_drop = Vector2.INF
	lifted_name = name
	lifted_powder = powder
	held_angle = angle
	brush.end()


## F: lifts what the hand holds, or the body under the mouse; lowers what is lifted.
func _toggle_lift() -> void:
	if lifted > 0:
		if lifted_powder:
			_put_down()
			return
		var sticky := held_sticky
		var info := sim.get_lift_info(lifted)
		var id := _put_down()
		held_sticky = sticky
		if id >= 0: # still in the hand, now among the other things
			sim.grab_vessel(id, float(info.grab_x), float(info.grab_y))
			held_vessel = id
		return
	var id := held_vessel if held_vessel >= 0 else hover_vessel
	var v := sim.get_vessel_info(id)
	if v.is_empty():
		chunk_note = "F: hold or point at a body to lift it"
		return
	var at := Vector2(v.grab_x, v.grab_y) if v.held else _mouse_world()
	var name := str(body_names.get(id, "body"))
	if held_vessel < 0:
		held_angle = float(v.angle)
		held_sticky = true # picked up without the button: held until the next click
	held_vessel = -1
	hover_vessel = -1
	body_names.erase(id)
	_carry(sim.lift_vessel(id, at.x, at.y), name, held_angle)
	chunk_note = ""


## Puts the lifted thing into the world. Returns the body's id, or -1 for
## powder and when there is no room (then it stays in the hand).
func _put_down() -> int:
	var r := sim.lower_lift(lifted)
	if not r.ok:
		held_sticky = true
		chunk_note = "the door is shut: click it to open it" if fittings.covers(Vector2i(_hand_world().floor())) \
			else "no room for the %s there: click where it is not red" % lifted_name
		return -1
	lifted = 0
	held_sticky = false
	chunk_note = ""
	if int(r.vessel) >= 0:
		body_names[int(r.vessel)] = lifted_name
		_name_riders()
	return int(r.vessel)


## Bodies that sat in something put back into the world have new ids: the sim
## kept their names.
func _name_riders() -> void:
	for id in sim.get_vessel_ids():
		var name := sim.get_vessel_name(id)
		if name != "":
			body_names[id] = name


func _grab_diameter() -> float:
	var h := sim.get_hand()
	return float(h.pinch) if Input.is_key_pressed(KEY_SHIFT) else float(h.handful)


## Loose powder the hand tool would take here: the powder under the mouse, or
## near it if no body is there. A jar of sand is taken by its glass.
func _powder_at_mouse() -> PackedInt32Array:
	var m := _mouse_world()
	var cells := sim.get_powder_in_reach(m.x, m.y, _grab_diameter())
	var c := _mouse_cell()
	if sim.vessel_at(c.x, c.y) < 0:
		return cells
	for k in range(0, cells.size(), 2):
		if cells[k] == c.x and cells[k + 1] == c.y:
			return cells
	return PackedInt32Array()


func _try_grab_powder() -> bool:
	if _powder_at_mouse().is_empty():
		return false
	var m := _mouse_world()
	var h := sim.lift_powder(m.x, m.y, _grab_diameter())
	if h <= 0:
		return false
	_carry(h, "pinch of powder" if Input.is_key_pressed(KEY_SHIFT) else "handful of powder", 0.0, true)
	chunk_note = ""
	return true


## Takes the slot's body out at the mouse and puts it in the hand (held
## until the next click, so it can be carried without holding the button).
func _take_from_slot(slot: int) -> void:
	if hotbar.is_empty(slot):
		return
	var m := _mouse_world()
	if not _mouse_in_view() or hotbar.slot_at(get_viewport().get_mouse_position()) >= 0:
		# From a click on the slot: come out just under the hotbar.
		m = Vector2(cam_x + VIEW_W * 0.5, cam_y + 40.0)
		if hotbar.slot_at(get_viewport().get_mouse_position()) >= 0:
			m.x = cam_x + (get_viewport().get_mouse_position().x - view_origin.x) / float(pixel_scale)
	var name := hotbar.slot_name(slot)
	var id := -1 if fittings.covers(Vector2i(m.floor())) else hotbar.take(slot, m.x, m.y)
	if id < 0: # no room among the things there, or a shut door: hold it in front of them
		_carry(sim.lift_stowed(hotbar.pull_token(slot), m.x, m.y), name, 0.0)
		held_sticky = true
		return
	body_names[id] = name
	_name_riders()
	_hold_sticky(id)


func _hold_sticky(id: int) -> void:
	var v := sim.get_vessel_info(id)
	if v.is_empty():
		return
	sim.grab_vessel(id, float(v.x), float(v.y))
	held_vessel = id
	held_angle = float(v.angle)
	held_sticky = true
	brush.end()


func _on_slot_clicked(slot: int) -> void:
	if _hand_full():
		_stow_held(slot)
	else:
		_take_from_slot(slot)
	grab_stroke = true # the click is spent: do not paint until the button is up


func _try_grab() -> bool:
	if not _mouse_in_view() or _mouse_over_ui():
		return false
	if current_tool == TOOL_HAND and _try_grab_powder():
		return true
	var c := _mouse_cell()
	var id := sim.vessel_at(c.x, c.y)
	if id < 0:
		return false
	var m := _mouse_world()
	sim.grab_vessel(id, m.x, m.y)
	held_vessel = id
	held_angle = sim.get_vessel_info(id).angle
	brush.end()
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
	if _hand_full() or grab_stroke or chunk_mode == CHUNK_STAMP or lid_menu.visible:
		lmb = false
	if _hand_full() or lid_menu.visible:
		rmb = false # RMB drag tilts what the hand holds
	if current_tool in [TOOL_BELLOWS, TOOL_HAND, TOOL_LINE] and chunk_mode == CHUNK_OFF:
		brush.end()
		return
	if chunk_mode == CHUNK_STAMP:
		rmb = false
	if (not lmb and not rmb) or not _mouse_in_view() or (_mouse_over_ui() and not brush.is_stroking()):
		brush.end()
		return
	var cell := _mouse_cell()
	# Dabs along the way from the last position, so fast strokes have no gaps;
	# Shift keeps the stroke on one row or column.
	var lock := Input.is_key_pressed(KEY_SHIFT)
	var centers := brush.drag(cell, lock) if brush.is_stroking() else brush.begin(cell)
	# Holding the mouse still keeps pouring (and heating) where it is, every
	# frame, as before the stroke tracking. Chunk ghosts need only one dab.
	if centers.is_empty() and chunk_mode != CHUNK_DRAW:
		var here: Array[Vector2i] = [brush.constrain(cell, lock)]
		centers = here
	if centers.is_empty():
		return
	_apply_tool(brush.footprint(centers), rmb)


func _apply_tool(cells: PackedInt32Array, erase: bool) -> void:
	if chunk_mode == CHUNK_DRAW:
		_paint_ghost(cells, erase)
	elif erase:
		sim.paint_cells(cells, 0, false)
	elif current_tool == TOOL_HEAT:
		sim.heat_cells(cells, 25.0)
	elif current_tool == TOOL_COOL:
		sim.heat_cells(cells, -25.0)
	else:
		sim.paint_cells(cells, current_tool, only_empty)


func _mouse_over_ui() -> bool:
	var p := get_viewport().get_mouse_position()
	if _ui_panel.get_global_rect().grow(4).has_point(p) or (_palette_panel.visible and _palette_panel.get_global_rect().grow(4).has_point(p)):
		return true
	return get_viewport().gui_get_hovered_control() != null


func _unhandled_input(event: InputEvent) -> void:
	if lid_menu.visible and _lid_menu_input(event):
		return
	if event is InputEventMouseButton and event.button_index == MOUSE_BUTTON_LEFT:
		if event.pressed:
			if lifted > 0 and held_sticky and fittings.open_door(_mouse_world()):
				pass # with something in the other hand
			elif _hand_free() and _line_first(_mouse_world()) and lines.press(_mouse_world(), current_tool == TOOL_LINE):
				grab_stroke = true
			elif _hand_free() and fittings.press(_mouse_world()):
				grab_stroke = true
			elif held_sticky:
				# A body carried from the hotbar: this press takes it in the
				# hand properly, so letting go sets it down (or throws it).
				held_sticky = false
				grab_stroke = true
			elif chunk_mode == CHUNK_STAMP:
				_place_stamp()
			elif chunk_mode == CHUNK_OFF:
				grab_stroke = _try_grab()
		else:
			grab_stroke = false
			fittings.release()
			lines.release(_mouse_world())
			if chunk_mode == CHUNK_DRAW and not event.ctrl_pressed:
				_commit_ghost()
	if event is InputEventMouseButton and event.pressed and event.button_index == MOUSE_BUTTON_RIGHT \
			and current_tool == TOOL_BELLOWS and chunk_mode == CHUNK_OFF and _mouse_in_view():
		var m := _mouse_world()
		sim.add_air_pressure(m.x, m.y, brush.radius + 4.0, 3.0)
	if event is InputEventMouseButton and event.pressed and event.button_index == MOUSE_BUTTON_MIDDLE:
		_pick_substance()
	if event is InputEventMouseButton and event.pressed and event.ctrl_pressed and loupe_on \
			and event.button_index in [MOUSE_BUTTON_WHEEL_UP, MOUSE_BUTTON_WHEEL_DOWN]:
		loupe_zoom = clampi(loupe_zoom + (1 if event.button_index == MOUSE_BUTTON_WHEEL_UP else -1), 0, LOUPE_ZOOMS.size() - 1)
	elif event is InputEventMouseButton and event.pressed:
		if event.button_index == MOUSE_BUTTON_WHEEL_UP:
			if chunk_mode == CHUNK_STAMP:
				_cycle_stamp(-1)
			elif lines.nudge(1) or fittings.nudge(0.01 if event.shift_pressed else 0.05):
				pass
			elif _hand_full():
				held_angle += deg_to_rad(TILT_WHEEL_STEP) * _hand_pace()
			else:
				brush.radius = mini(brush.radius + 1, 40)
		elif event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
			if chunk_mode == CHUNK_STAMP:
				_cycle_stamp(1)
			elif lines.nudge(-1) or fittings.nudge(-0.01 if event.shift_pressed else -0.05):
				pass
			elif _hand_full():
				held_angle -= deg_to_rad(TILT_WHEEL_STEP) * _hand_pace()
			else:
				brush.radius = maxi(brush.radius - 1, 0)
	elif event is InputEventKey and event.pressed and not event.echo:
		match event.physical_keycode:
			KEY_SPACE:
				paused = not paused
			KEY_PERIOD:
				step_once = true
				paused = true
			KEY_O:
				overlay_mode = (overlay_mode + 1) % 4
			KEY_R:
				_load_vessels() # substances and objects reload by themselves
			KEY_T:
				brush.toggle_shape()
				_sync_tool_buttons()
			KEY_N:
				only_empty = not only_empty
				_sync_tool_buttons()
			KEY_M:
				loupe_on = not loupe_on
				_sync_tool_buttons()
			KEY_P:
				_toggle_palette()
			KEY_B:
				_set_chunk_mode(CHUNK_OFF if chunk_mode == CHUNK_DRAW else CHUNK_DRAW)
			KEY_G:
				if chunk_mode == CHUNK_STAMP:
					_cycle_stamp(-1 if event.shift_pressed else 1)
				else:
					_set_chunk_mode(CHUNK_STAMP)
			KEY_Q, KEY_E:
				if event.ctrl_pressed and event.physical_keycode == KEY_E:
					_send_to_editor()
				elif chunk_mode == CHUNK_STAMP:
					stamp_turns = posmod(stamp_turns + (1 if event.physical_keycode == KEY_E else -1), 4)
			KEY_L:
				_loosen_at_mouse()
			KEY_F:
				_toggle_lift()
			KEY_H:
				current_tool = TOOL_HAND
				mat_list.select(tool_ids.find(TOOL_HAND))
			KEY_J:
				current_tool = TOOL_LINE
				mat_list.select(tool_ids.find(TOOL_LINE))
			KEY_ENTER, KEY_KP_ENTER:
				if chunk_mode == CHUNK_DRAW:
					_commit_ghost()
			KEY_ESCAPE:
				_set_chunk_mode(CHUNK_OFF)
			KEY_X:
				held_vessel = -1
				lifted = 0 # sim.clear() drops it
				held_sticky = false
				body_names.clear()
				ghost.clear()
				sim.clear()
				fittings.reset()
				lines.reset()
				_build_workbench()
			KEY_V:
				layers.front.visible = not layers.front.visible
				fittings.set_doors_on(layers.front.visible)
			KEY_C:
				if hover_vessel >= 0 or not lines.cycle_one_way():
					_open_lid_menu()
			KEY_DELETE, KEY_BACKSPACE:
				if lifted > 0:
					sim.forget_lift(lifted)
					lifted = 0
					held_sticky = false
				elif hover_vessel < 0 and not lines.busy() and lines.remove():
					pass
				elif hover_vessel >= 0:
					if hover_vessel == held_vessel:
						held_vessel = -1
						held_sticky = false
					sim.remove_vessel(hover_vessel)
					hover_vessel = -1
			_:
				var k: int = event.physical_keycode
				if event.shift_pressed and not _hand_full(): # Shift is the careful key while holding
					if k >= KEY_1 and k <= KEY_9 and _mouse_in_view() and k - KEY_1 < palette_objects.size():
						_place_object(palette_objects[k - KEY_1], _mouse_world())
				else:
					var slot := _hotbar_key(k)
					if slot >= 0:
						_on_hotbar_key(slot)


# ------------------------------------------------------------------ lids

## C over a vessel (or with one in the hand): the menu of lids.
func _open_lid_menu() -> void:
	if lifted > 0:
		chunk_note = "lower it first (F) to put a lid on"
		return
	var v := sim.get_vessel_info(hover_vessel)
	if v.is_empty():
		chunk_note = "C: point at a vessel to put a lid on it"
		return
	var colors := LidMenuScript.CHOICES.map(func(c: Array) -> Color:
		return _mat_color(sim.find_material(LID_SUBSTANCES[c[0] if c[0] > 0 else maxi(1, int(v.lid))])))
	var lid := int(v.lid)
	if lid == 0 and v.sealed and int(v.stopper_material) > 0:
		lid = 1 # corked with the brush: it comes off the same way
	fittings.release()
	lid_menu.open(hover_vessel, lid, get_viewport().get_mouse_position(), colors)
	chunk_note = ""


## While the menu is open: letting go of the key or a click takes the choice
## under the mouse. True if the event was for the menu.
func _lid_menu_input(event: InputEvent) -> bool:
	if event is InputEventKey and event.physical_keycode == KEY_C and not event.echo:
		if not event.pressed:
			lid_menu.pick() # still in the middle: it stays open for a click
		else:
			lid_menu.close()
		return true
	if event is InputEventKey and event.physical_keycode == KEY_ESCAPE:
		lid_menu.close()
		return true
	if event is InputEventMouseButton and event.pressed:
		if event.button_index == MOUSE_BUTTON_LEFT:
			grab_stroke = true # the click is spent
			if not lid_menu.pick():
				lid_menu.close()
		return true
	return false


func _put_lid(id: int, kind: int) -> void:
	var v := sim.get_vessel_info(id)
	if v.is_empty() or (kind == int(v.lid) and kind != 0):
		return
	var m := 0 if kind == 0 else sim.find_material(LID_SUBSTANCES[kind])
	if m < 0:
		chunk_note = "lids need the substance %s" % LID_SUBSTANCES[kind]
	elif not sim.set_lid(id, kind, m):
		chunk_note = "it has no lid" if kind == 0 else "there is no mouth to put a lid on"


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
	var text: PackedStringArray = []
	if _mouse_in_view():
		var c := _mouse_cell()
		var info := sim.get_cell_info(c.x, c.y)
		if not info.is_empty():
			text.append("cell (%d, %d)  %s  [%s]" % [sim.wrap_x(c.x), c.y, info.material, info.phase])
			text.append("temp %.1f C   life %d   essences %s" % [info.temperature, info.life, str(info.essences)])
			text.append("chunk %s" % ("awake" if info.chunk_awake else "asleep"))
			var air := sim.get_air_at(c.x, c.y)
			var wind: Vector2 = air.wind
			text.append("air %.2f atm   wind %.2f cells/tick%s" % [air.pressure, wind.length(), "" if air.open else "   (closed)"])
	if hover_vessel >= 0:
		var v := sim.get_vessel_info(hover_vessel)
		if not v.is_empty():
			var g: Vector2 = v.gravity
			text.append("vessel %d  angle %.0f deg  contents %d cells  %s%s" % [hover_vessel, rad_to_deg(v.angle), v.contents,
				"held" if v.held else "clamped" if v.clamped else ("resting" if v.resting else "moving"),
				("  sloshing (gravity tipped %.0f deg)" % rad_to_deg(atan2(g.x, g.y))) if v.sloshing else ""])
			text.append("mass %.0f   %s" % [v.mass, ("shaking %.1f   swing %.0f deg   push %.1f%s%s" % [v.agitation, rad_to_deg(v.swing),
				v.push, ("   grinding %d" % int(v.grinding)) if float(v.grinding) > 0.0 else "",
				("   fizz %.0f" % v.fizz) if float(v.fizz) > 0.5 else ""]) if v.held else ""])
			if v.sealed:
				text.append("sealed: %.2f atm inside, %.2f outside   %s" % [v.pressure, v.outside_pressure, _limits_text(v)])
			if int(v.lid) == FittingsScript.VALVE_LID:
				text.append("valve %d%% open   %.1f cells per tick" % [roundi(float(v.valve) * 100.0), v.valve_flow])
	if lifted > 0:
		var l := sim.get_lift_info(lifted)
		if not l.is_empty():
			if l.get("sealed", false):
				text.append("sealed: %.2f atm inside, %.2f outside   %s" % [l.pressure, l.outside_pressure, _limits_text(l)])
			text.append("lifted: %s%s   %d cells%s   %s" % [lifted_name, " and %d in it" % int(l.riders) if int(l.riders) > 0 else "", int(l.contents), "" if lifted_powder else " inside",
				"let go or click to put it down%s" % ("" if lifted_powder else ", F lowers it into the hand") if _lift_shown.get("fits", true) else "no room here"])
			if int(l.get("lid", 0)) == FittingsScript.VALVE_LID:
				text.append("valve %d%% open   %.1f cells per tick   lower it to turn the valve" % [roundi(float(l.valve) * 100.0), l.valve_flow])
	if hand.active:
		text.append("careful hand")
	text.append_array(lines.describe())
	if not materials_error.is_empty():
		text.append("substances error: " + materials_error)
	if not vessels_error.is_empty():
		text.append("vessels.toml error: " + vessels_error)
	if not Objects.error.is_empty():
		text.append("objects error: " + Objects.error)
	if not Workshop.error.is_empty():
		text.append(Workshop.error)
	if chunk_mode == CHUNK_DRAW:
		text.append("DRAW CHUNK with %s: %d cells (release LMB to drop, Ctrl keeps adding, RMB erases ghost, Esc stops)" % [
			_tool_name(), ghost.size()])
	elif chunk_mode == CHUNK_STAMP and not _selected_object().is_empty():
		var o := _selected_object()
		text.append("PLACE %s (%s; click places, Q/E turn, wheel or G / Shift+G next, Esc stops)" % [o.name, o.kind])
	if not chunk_note.is_empty():
		text.append(chunk_note)
	info_label.text = "\n".join(text)
	var has_error := not materials_error.is_empty() or not vessels_error.is_empty() or not Objects.error.is_empty()
	info_label.add_theme_color_override("font_color", Color(1, 0.5, 0.5) if has_error else Color.WHITE)

	var s := sim.get_stats()
	var overlay_names := ["none", "temperature", "chunks", "air"]
	var lost := sim.get_vessel_lost_cells()
	status_label.text = "tick %d   %s   sim %.2f ms (move %.2f, heat %.2f, vessels %.2f, air %.2f)   awake %d / hot %d of %d chunks   air %d cells   bodies %d%s   brush %s %d%s   overlay %s   %d fps" % [
		sim.get_tick(), "PAUSED" if paused else "running",
		s.move_ms + s.heat_ms + s.vessel_ms + s.air_ms, s.move_ms, s.heat_ms, s.vessel_ms, s.air_ms,
		s.awake_chunks, s.hot_chunks, s.total_chunks, s.air_cells,
		sim.get_vessel_ids().size(), ("  (%d cells lost!)" % lost) if lost > 0 else "",
		brush.shape_name(), brush.radius, "  only empty" if only_empty else "", overlay_names[overlay_mode], Engine.get_frames_per_second()]


## "cork pops at 2.5 atm, glass bursts at 5.0" for a sealed vessel.
func _limits_text(v: Dictionary) -> String:
	var names := sim.get_material_names()
	var parts: PackedStringArray = []
	if float(v.stopper_rating) > 0.0:
		var m := int(v.stopper_material)
		parts.append("%s pops at %.1f atm" % [names[m] if m < names.size() else "stopper", float(v.outside_pressure) + float(v.stopper_rating)])
	if float(v.wall_rating) > 0.0:
		parts.append("walls burst at %.1f atm" % (float(v.outside_pressure) + float(v.wall_rating)))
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
			"vessel_implode":
				flashes.append({pos = Vector2(e.x, e.y), age = 0.0, size = -10.0, color = Color(0.6, 0.8, 1.0)})
			"line_pop":
				flashes.append({pos = Vector2(e.x, e.y), age = 0.0, size = 10.0, color = Color(1, 0.8, 0.4)})
			"line_rattle": # small and quick, like the hiss it stands for
				flashes.append({pos = Vector2(e.x, e.y), age = 0.15, size = 5.0, color = Color(1, 0.6, 0.4, 0.8)})
			"line_clog":
				flashes.append({pos = Vector2(e.x, e.y), age = 0.0, size = -7.0, color = Color(1, 0.75, 0.45)})
			"line_clear", "line_on":
				flashes.append({pos = Vector2(e.x, e.y), age = 0.0, size = 5.0, color = Color(0.7, 1, 0.8)})
			"air_puff":
				flashes.append({pos = Vector2(e.x, e.y), age = 0.0, size = clampf(4.0 + sqrt(float(e.value)) * 2.0, 4.0, 30.0),
					color = Color(1, 1, 1, 0.6)})
	for f in flashes:
		f.age += delta
	flashes = flashes.filter(func(f: Dictionary) -> bool: return f.age < 0.35)


## A small gauge over each sealed vessel in view: how close it is to giving way.
func _draw_pressure_gauges() -> void:
	var shown: Array[Dictionary] = []
	for id in sim.get_vessel_ids():
		var info := sim.get_vessel_info(id)
		if not info.is_empty() and not fittings.covers(Vector2i(int(info.x), int(info.y))):
			shown.append(info)
	if lifted > 0:
		shown.append(sim.get_lift_info(lifted))
	for v in shown:
		if not v.get("sealed", false):
			continue
		var limit := INF
		if float(v.stopper_rating) > 0.0:
			limit = minf(limit, float(v.stopper_rating))
		if float(v.wall_rating) > 0.0:
			limit = minf(limit, float(v.wall_rating))
		var frac := 0.0 if limit == INF else clampf((float(v.pressure) - float(v.outside_pressure)) / limit, 0.0, 1.0)
		var top := Vector2(_near_view(float(v.x)), float(v.y) - maxf(float(v.w), float(v.h)) * 0.5 - (12.0 if int(v.get("lid", 0)) == FittingsScript.VALVE_LID else 4.0))
		var p := view_origin + (top - Vector2(cam_x, cam_y)) * pixel_scale
		var size := Vector2(12, 2) * pixel_scale
		var rect := Rect2(p - Vector2(size.x * 0.5, 0), size)
		if not view_rect.get_rect().has_point(p):
			continue
		overlay_layer.draw_rect(rect, Color(0, 0, 0, 0.5), true)
		var col := Color(0.4, 1.0, 0.4).lerp(Color(1.0, 0.25, 0.15), frac)
		overlay_layer.draw_rect(Rect2(rect.position, Vector2(size.x * frac, size.y)), col, true)
		overlay_layer.draw_rect(rect, Color(1, 1, 1, 0.5), false, 1.0)


## World cells (x may be wrapped) -> pixels.
func _to_screen(p: Vector2) -> Vector2:
	return view_origin + (Vector2(_near_view(p.x), p.y) - Vector2(cam_x, cam_y)) * pixel_scale


## Picks the copy of a wrapped world x that is nearest the view.
func _near_view(x: float) -> float:
	var mid := cam_x + VIEW_W * 0.5
	return mid + wrapf(x - mid, -WORLD_W * 0.5, WORLD_W * 0.5)


func _draw_overlay() -> void:
	_draw_pressure_gauges()
	_draw_chunk_ghosts()
	fittings.draw(overlay_layer, _to_screen, get_viewport().get_mouse_position())
	lines.draw(overlay_layer, _to_screen, pixel_scale, _free_ports() if current_tool == TOOL_LINE or not lines.drag.is_empty() else [])
	_draw_clamp_hint()
	for f in flashes:
		var k: float = f.age / 0.35
		var fp: Vector2 = f.pos
		fp.x = _near_view(fp.x)
		var c: Color = f.color
		c.a = 1.0 - k
		# Negative sizes shrink inwards (an implosion).
		var r: float = (2.0 + f.size * k) if f.size >= 0.0 else (2.0 - f.size * (1.0 - k))
		overlay_layer.draw_arc(view_origin + (fp - Vector2(cam_x, cam_y)) * pixel_scale, r * pixel_scale, 0, TAU, 24, c, 2.0)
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
	# With the careful key the mouse runs ahead of the hand: show the hand.
	if hand.active and hand.pos.distance_to(get_viewport().get_mouse_position()) > 4.0:
		overlay_layer.draw_arc(hand.pos, 5.0, 0, TAU, 16, Color(0.6, 0.95, 1.0, 0.8), 1.5)
		overlay_layer.draw_line(hand.pos, get_viewport().get_mouse_position(), Color(0.6, 0.95, 1.0, 0.2), 1.0)
	# The hand tool: the grains a click would take, and its reach.
	var hand_tool := current_tool == TOOL_HAND and chunk_mode == CHUNK_OFF
	if hand_tool and not _hand_full() and _mouse_in_view() and not _mouse_over_ui():
		var grains := _powder_at_mouse()
		for k in range(0, grains.size(), 2):
			var gp := Vector2(_near_view(grains[k] + 0.5) - 0.5, grains[k + 1])
			overlay_layer.draw_rect(Rect2(view_origin + (gp - Vector2(cam_x, cam_y)) * pixel_scale, Vector2.ONE * pixel_scale),
				Color(1, 1, 1, 0.35), true)
		if hover_vessel < 0 or not grains.is_empty():
			overlay_layer.draw_arc(get_viewport().get_mouse_position(), _grab_diameter() * 0.5 * pixel_scale, 0, TAU, 32, Color(1, 1, 1, 0.6), 1.0)
	# Brush outline, and the row or column a Shift stroke is locked to.
	if not hand_tool and current_tool != TOOL_LINE and not lines.takes() and chunk_mode != CHUNK_STAMP and not _hand_full() and fittings.hover.is_empty() and fittings.turning.is_empty() and (hover_vessel < 0 or chunk_mode == CHUNK_DRAW) and _mouse_in_view():
		var lock := Input.is_key_pressed(KEY_SHIFT)
		var c := brush.constrain(_mouse_cell(), lock) if brush.is_stroking() else _mouse_cell()
		var cam := Vector2(cam_x, cam_y)
		var center := view_origin + (Vector2(c) - cam + Vector2(0.5, 0.5)) * pixel_scale
		if brush.shape == Brush.Shape.SQUARE:
			var half := (brush.radius + 0.5) * pixel_scale
			overlay_layer.draw_rect(Rect2(center - Vector2(half, half), Vector2(half, half) * 2.0), Color(1, 1, 1, 0.5), false, 1.0)
		else:
			overlay_layer.draw_arc(center, (brush.radius + 0.5) * pixel_scale, 0, TAU, 32, Color(1, 1, 1, 0.5), 1.0)
		var guide := brush.lock_guide()
		if not guide.is_empty() and guide[1] != 0:
			var a: Vector2i = guide[0]
			var view := view_rect.get_rect()
			var col := Color(0.5, 0.9, 1.0, 0.45)
			if guide[1] == 1:
				var y := view_origin.y + (a.y - cam_y + 0.5) * pixel_scale
				overlay_layer.draw_line(Vector2(view.position.x, y), Vector2(view.end.x, y), col, 1.0)
			else:
				var x := view_origin.x + (_near_view(a.x + 0.5) - cam_x) * pixel_scale
				overlay_layer.draw_line(Vector2(x, view.position.y), Vector2(x, view.end.y), col, 1.0)
	if overlay_mode == 3:
		_draw_air_arrows()
	# The bellows' nozzle and where it blows.
	if bellows_on:
		var n := Vector2(_near_view(bellows_nozzle.x), bellows_nozzle.y)
		var a := view_origin + (n - Vector2(cam_x, cam_y)) * pixel_scale
		var m := _mouse_world()
		var b := view_origin + (Vector2(_near_view(m.x), m.y) - Vector2(cam_x, cam_y)) * pixel_scale
		overlay_layer.draw_circle(a, 3.0, Color(0.8, 0.95, 1.0, 0.8))
		overlay_layer.draw_line(a, b, Color(0.8, 0.95, 1.0, 0.6), 2.0)
	_draw_loupe_frame()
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

func _set_chunk_mode(mode: int) -> void:
	chunk_mode = mode
	ghost.clear()
	chunk_note = ""
	if mode == CHUNK_STAMP and _selected_object().is_empty():
		if palette_objects.is_empty():
			chunk_note = "no objects in the palette: make some in the object editor (F3)"
			chunk_mode = CHUNK_OFF
		else:
			_select_palette(0)


func _cycle_stamp(step: int) -> void:
	if palette_objects.is_empty():
		return
	var i := palette_objects.find(_selected_object())
	_select_palette(posmod(i + step, palette_objects.size()))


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


func _paint_ghost(cells: PackedInt32Array, erase: bool) -> void:
	if not erase and not _chunkable(current_tool):
		chunk_note = "chunks are made of solids or powders: pick one in the list"
		return
	chunk_note = ""
	for k in range(0, cells.size(), 2):
		var c := Vector2i(cells[k], cells[k + 1])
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


## The object being placed, under the mouse: [Vector3i(x, y, legend value)].
func _stamp_cells() -> Array[Vector3i]:
	var out: Array[Vector3i] = []
	var o := _selected_object()
	if o.is_empty():
		return out
	var m := _mouse_cell()
	var ids := []
	for n in Objects.check(o).names:
		ids.append(sim.find_material(n) if n != "" else -1)
	for c in Objects.preview_cells(o, stamp_turns):
		out.append(Vector3i(m.x + c.x, m.y + c.y, ids[c.z - 1]))
	return out


func _place_stamp() -> void:
	if not _mouse_in_view() or _mouse_over_ui():
		return
	var o := _selected_object()
	if o.is_empty():
		return
	_place_object(o, Vector2(_mouse_cell()) + Vector2(0.5, 0.5), stamp_turns)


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
	var col := Color(0.8, 0.8, 0.8) if m >= 0 else Color(1, 0, 1)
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


# ------------------------------------------------------------------ palette
# Objects from the library (data/objects, made in the object editor, F3):
# pick one and click in the world to place it. A badge marks objects whose
# substances were deleted (they cannot be placed until fixed) or changed.

func _build_palette() -> void:
	_palette_panel = PanelContainer.new()
	_palette_panel.modulate = Color(1, 1, 1, 0.92)
	add_child(_palette_panel)
	var col := VBoxContainer.new()
	_palette_panel.add_child(col)
	var head := HBoxContainer.new()
	col.add_child(head)
	var title := Label.new()
	title.text = "Objects"
	title.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	head.add_child(title)
	_palette_toggle = Button.new()
	_palette_toggle.text = "▶"
	_palette_toggle.tooltip_text = "Fold the palette away (P)"
	_palette_toggle.focus_mode = Control.FOCUS_NONE
	_palette_toggle.pressed.connect(_toggle_palette)
	head.add_child(_palette_toggle)
	_palette_box = VBoxContainer.new()
	_palette_box.custom_minimum_size.x = PALETTE_W
	col.add_child(_palette_box)
	_palette_cat = OptionButton.new()
	_palette_cat.focus_mode = Control.FOCUS_NONE
	_palette_cat.tooltip_text = "Category (a folder in data/objects). Shift+1-9 place the first nine shown here at the mouse."
	_palette_cat.item_selected.connect(func(i: int) -> void:
		palette_category = "" if i == 0 else _palette_cat.get_item_text(i)
		_fill_palette())
	_palette_box.add_child(_palette_cat)
	_palette_list = ItemList.new()
	_palette_list.icon_mode = ItemList.ICON_MODE_TOP
	_palette_list.fixed_icon_size = Vector2i(Objects.THUMB, Objects.THUMB)
	_palette_list.max_columns = 3
	_palette_list.same_column_width = true
	_palette_list.fixed_column_width = 58
	_palette_list.max_text_lines = 2
	_palette_list.custom_minimum_size = Vector2(PALETTE_W, 320)
	_palette_list.focus_mode = Control.FOCUS_NONE
	_palette_list.add_theme_font_size_override("font_size", 11)
	_palette_list.item_selected.connect(func(i: int) -> void:
		_select_palette(i)
		_set_chunk_mode(CHUNK_STAMP))
	_palette_list.item_activated.connect(func(i: int) -> void: edit_object_requested.emit(palette_objects[i]))
	_palette_box.add_child(_palette_list)
	_palette_problems = Label.new()
	_palette_problems.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_palette_problems.custom_minimum_size.x = PALETTE_W
	_palette_problems.add_theme_font_size_override("font_size", 12)
	_palette_box.add_child(_palette_problems)
	var btns := HBoxContainer.new()
	_palette_box.add_child(btns)
	var edit := Button.new()
	edit.text = "Edit"
	edit.tooltip_text = "Open the selected object in the object editor (F3). Double-click does the same."
	edit.focus_mode = Control.FOCUS_NONE
	edit.pressed.connect(func() -> void:
		var o := _selected_object()
		if not o.is_empty():
			edit_object_requested.emit(o))
	btns.add_child(edit)
	var new_btn := Button.new()
	new_btn.text = "New"
	new_btn.tooltip_text = "Draw a new object in the object editor (F3)"
	new_btn.focus_mode = Control.FOCUS_NONE
	new_btn.pressed.connect(func() -> void: edit_object_requested.emit({}))
	btns.add_child(new_btn)


func _toggle_palette() -> void:
	_palette_box.visible = not _palette_box.visible
	_palette_toggle.text = "▶" if _palette_box.visible else "◀"
	_palette_panel.reset_size()
	_layout()


func _fill_palette() -> void:
	if _palette_list == null:
		return
	var cats := Objects.categories(true)
	if not palette_category.is_empty() and not cats.has(palette_category):
		palette_category = ""
	_palette_cat.clear()
	_palette_cat.add_item("All objects")
	for c in cats:
		_palette_cat.add_item(c)
		if c == palette_category:
			_palette_cat.select(_palette_cat.item_count - 1)
	if palette_category.is_empty():
		_palette_cat.select(0)
	palette_objects = Objects.loose_objects(palette_category)
	_palette_list.clear()
	var sel := -1
	for i in palette_objects.size():
		var o: Dictionary = palette_objects[i]
		var label := ("%d %s" % [i + 1, o.name]) if i < 9 else str(o.name)
		_palette_list.add_item(label, Objects.thumbnail(o))
		var c := Objects.check(o)
		var tip := "%s (%s, %s)\n%d x %d cells" % [o.name, o.kind, o.category, o.w, o.h]
		if not c.problems.is_empty():
			tip += "\n\n" + "\n".join(c.problems)
		_palette_list.set_item_tooltip(i, tip)
		if o.path == palette_path:
			sel = i
	if sel >= 0:
		_palette_list.select(sel)
	elif chunk_mode == CHUNK_STAMP:
		_set_chunk_mode(CHUNK_OFF)
	_show_palette_problems()


func _select_palette(i: int) -> void:
	if i < 0 or i >= palette_objects.size():
		return
	palette_path = palette_objects[i].path
	_palette_list.select(i)
	_palette_list.ensure_current_is_visible()
	_show_palette_problems()


## Selects an object by file (after the editor saves one, or "Try in sandbox").
func select_object(path: String) -> void:
	var o := Objects.find(path)
	if o.is_empty():
		return
	if not palette_category.is_empty() and o.category != palette_category:
		palette_category = ""
	palette_path = path
	_fill_palette()
	_set_chunk_mode(CHUNK_STAMP)


func _selected_object() -> Dictionary:
	for o in palette_objects:
		if o.path == palette_path:
			return o
	return {}


func _show_palette_problems() -> void:
	var o := _selected_object()
	var c := {} if o.is_empty() else Objects.check(o)
	_palette_problems.text = "" if c.is_empty() else "\n".join(c.problems)
	_palette_problems.visible = not _palette_problems.text.is_empty()
	_palette_problems.add_theme_color_override("font_color",
		Color(1, 0.45, 0.4) if not c.is_empty() and c.level == Objects.Level.ERROR else Color(1, 0.8, 0.4))


## Ctrl+E: opens the chunk being drawn, or the body under the mouse, in the
## object editor as a new object.
func _send_to_editor() -> void:
	var cells := {} ## Vector2i -> material id, or -1 for a vessel's inside
	var kind := "chunk"
	if chunk_mode == CHUNK_DRAW and not ghost.is_empty():
		for c: Vector2i in ghost:
			cells[c] = int(ghost[c])
	elif hover_vessel >= 0:
		var r := sim.get_vessel_raster(hover_vessel)
		for k in range(0, r.size(), 4):
			var c := Vector2i(r[k], r[k + 1])
			if r[k + 2] == 1:
				cells[c] = sim.material_at(c.x, c.y)
			elif r[k + 2] == 2:
				kind = "vessel"
				if not cells.has(c):
					cells[c] = -1
	if cells.is_empty():
		chunk_note = "Ctrl+E: draw a chunk (B) or point at a body first"
		return
	# Bodies wrap around the ring: measure x near the first cell.
	var first: Vector2i = cells.keys()[0]
	var pts := {}
	for c: Vector2i in cells:
		pts[Vector2i(first.x + wrapi(c.x - first.x, -WORLD_W / 2, WORLD_W / 2), c.y)] = cells[c]
	var x0 := 1 << 30
	var y0 := 1 << 30
	var x1 := -(1 << 30)
	var y1 := -(1 << 30)
	for c: Vector2i in pts:
		x0 = mini(x0, c.x)
		y0 = mini(y0, c.y)
		x1 = maxi(x1, c.x)
		y1 = maxi(y1, c.y)
	var names := sim.get_material_names()
	var o := {name = "", category = palette_category if not palette_category.is_empty() else "captured",
		kind = kind, w = x1 - x0 + 1, h = y1 - y0 + 1, grid = PackedByteArray(), legend = [], path = "", error = ""}
	o.grid.resize(o.w * o.h)
	var index := {} ## material id -> legend value
	for c: Vector2i in pts:
		var m: int = pts[c]
		var v := Objects.INSIDE
		if m > 0 and m < names.size():
			if not index.has(m):
				o.legend.append({substance = names[m], id = int(Substances.get_value(names[m], "id")) if Substances.has(names[m]) else -1})
				index[m] = o.legend.size()
			v = index[m]
		elif m >= 0:
			continue
		o.grid[(c.y - y0) * o.w + (c.x - x0)] = v
	chunk_note = ""
	edit_object_requested.emit(o)


# ------------------------------------------------------------------ magnifier

func _update_loupe() -> void:
	var on := loupe_on and _ui_panel.visible and _mouse_in_view() and not _mouse_over_ui()
	_loupe.visible = on
	if not on:
		return
	var cell_px: int = pixel_scale * LOUPE_ZOOMS[loupe_zoom]
	var n := maxi(5, LOUPE_PX / cell_px) | 1 # odd, so the mouse cell sits in the middle
	_loupe_cells = n
	_loupe_origin = _mouse_cell() - Vector2i(n / 2, n / 2)
	var img := sim.get_view_image(_loupe_origin.x, _loupe_origin.y, n, n)
	if _loupe_tex == null or _loupe_tex.get_size() != Vector2(n, n):
		_loupe_tex = ImageTexture.create_from_image(img)
		_loupe.texture = _loupe_tex
	else:
		_loupe_tex.update(img)
	_loupe_shader.set_shader_parameter("world_offset", Vector2i(posmod(_loupe_origin.x, WORLD_W), _loupe_origin.y))
	_loupe_shader.set_shader_parameter("time", shader_time)
	_loupe_shader.set_shader_parameter("overlay_mode", 1 if overlay_mode == 1 else 0)
	_loupe.size = Vector2(n, n) * cell_px
	# Beside the mouse, flipped away from the window's edges.
	var win := get_viewport_rect().size
	var m := get_viewport().get_mouse_position()
	var pos := m + Vector2(28, 28)
	if pos.x + _loupe.size.x > win.x - 4:
		pos.x = m.x - 28 - _loupe.size.x
	if pos.y + _loupe.size.y > win.y - 4:
		pos.y = m.y - 28 - _loupe.size.y
	_loupe.position = pos


func _draw_loupe_frame() -> void:
	if not _loupe.visible:
		return
	var cell_px: float = _loupe.size.x / _loupe_cells
	var r := Rect2(_loupe.position, _loupe.size)
	var o := r.position
	# The cells the brush would paint, then a grid, then the frame.
	if chunk_mode != CHUNK_STAMP and not _hand_full() and not current_tool in [TOOL_HAND, TOOL_LINE]:
		var mid := _mouse_cell()
		if brush.is_stroking():
			mid = brush.constrain(mid, Input.is_key_pressed(KEY_SHIFT))
		for y in _loupe_cells:
			for x in _loupe_cells:
				if brush.covers(_loupe_origin + Vector2i(x, y) - mid):
					overlay_layer.draw_rect(Rect2(o + Vector2(x, y) * cell_px, Vector2(cell_px, cell_px)), Color(1, 1, 1, 0.14), true)
	elif chunk_mode == CHUNK_STAMP:
		for c in _stamp_cells():
			var d := Vector2i(c.x, c.y) - _loupe_origin
			if d.x >= 0 and d.y >= 0 and d.x < _loupe_cells and d.y < _loupe_cells:
				var col := _mat_color(c.z)
				col.a = 0.5
				overlay_layer.draw_rect(Rect2(o + Vector2(d) * cell_px, Vector2(cell_px, cell_px)), col, true)
	if cell_px >= 8.0:
		var gc := Color(0, 0, 0, 0.22)
		for k in range(1, _loupe_cells):
			overlay_layer.draw_line(o + Vector2(k * cell_px, 0), o + Vector2(k * cell_px, r.size.y), gc, 1.0)
			overlay_layer.draw_line(o + Vector2(0, k * cell_px), o + Vector2(r.size.x, k * cell_px), gc, 1.0)
	var c0 := o + Vector2(_loupe_cells / 2, _loupe_cells / 2) * cell_px
	overlay_layer.draw_rect(Rect2(c0, Vector2(cell_px, cell_px)), Color(1, 1, 1, 0.9), false, 1.0)
	overlay_layer.draw_rect(r.grow(1), Color(1, 1, 1, 0.7), false, 1.0)
	overlay_layer.draw_string(get_theme_default_font(), r.position + Vector2(4, r.size.y - 5),
		"x%d" % (LOUPE_ZOOMS[loupe_zoom]), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, Color(1, 1, 1, 0.8))
