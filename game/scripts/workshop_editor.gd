extends Control
## The workshop editor (Devkit workspace F4): sets the room's size and wall,
## cuts windows, and places furniture, pictures and loose objects on the
## layers. The layout lives in the Workshop autoload; every edit shows in the
## sandbox at once, and Ctrl+S writes data/workshop.toml.
##
## Every placed piece keeps its box, so it can be picked up whole and moved.

signal edit_object_requested(obj: Dictionary)
signal go_to_sandbox(x: float)

const WorkshopView := preload("res://scripts/workshop_view.gd")

const SHELF_W := 220
const INSPECTOR_W := 330
const MAP_H := 44 ## the strip that shows the whole ring
const AREA_H := 20 ## the ribbon of areas over the room, in pixels
const ZOOMS := [0.25, 0.5, 1.0, 2.0, 3.0, 4.0, 6.0, 8.0]
const SNAP := 5 ## cells within which edges snap
const HANDLE := 9.0 ## pixels
const UNDO_LIMIT := 100
const PAN_SPEED := 900.0 ## pixels per second with A / D / W / S
const LAYER_TOGGLES := [["backdrop", "Backdrop"], ["wall", "Wall"], ["back", "Back"], ["main", "Sim"], ["front", "Front"]]
const COLORS := {area = Color(0.75, 0.6, 1.0), opening = Color(0.45, 0.75, 1.0), picture = Color(1.0, 0.6, 0.8), object = Color(1.0, 0.85, 0.45)}

var zoom := 2 ## index into ZOOMS
var cam := Vector2(0, 0) ## world cell at the canvas's top-left (x not wrapped)
var selected := {} ## uid -> true
var snapping := true
var show_boxes := true
var show_screen := true

var _view: WorkshopView
var _main_view: TextureRect
var _loose_view: TextureRect
var _main_shader: ShaderMaterial
var _canvas: Control
var _overlay: Control
var _map: Control
var _main_key := []
var _undo: Array = []
var _redo: Array = []
var _need_home := true

var _placing := {} ## an item that follows the mouse until the next click
var _press := Vector2(-1, -1) ## canvas point where the left button went down
var _drag := "" ## "" none, "wait" (pressed on a piece), "move", "size", "box", "area"
var _drag_rects := {} ## uid -> Rect2i before the drag
var _drag_edge := Vector2i.ZERO ## which edges a size drag moves (-1, 0, 1)
var _drag_before := {} ## the layout before the drag, for undo
var _mmb := false
var _guides: Array = [] ## snapped lines to draw: [vertical, cell]
var _ghosts := {} ## object path + flip -> ImageTexture

var _search: LineEdit
var _tree: Tree
var _zoom_label: Label
var _status: Label
var _room_box: VBoxContainer
var _item_box: VBoxContainer
var _problems: Label
var _save_btn: Button
var _layer_btns := {}
var _fields := {} ## item field -> SpinBox shown in the inspector
var _message := ""
var _message_time := 0.0


func _ready() -> void:
	set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	_build()
	Substances.changed.connect(func(_o: Object) -> void: _setup_shaders())
	Objects.changed.connect(func() -> void:
		_ghosts.clear()
		_fill_tree())
	Workshop.changed.connect(_on_layout_changed)
	_setup_shaders()
	_fill_tree()
	_on_layout_changed()


func _setup_shaders() -> void:
	_view.setup_shaders()
	Substances.setup_shader(_main_shader)


# ------------------------------------------------------------------ layout

func _build() -> void:
	var bg := ColorRect.new()
	bg.color = Color(0.09, 0.08, 0.08)
	bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(bg)
	var body := HBoxContainer.new()
	body.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	body.offset_left = 8
	body.offset_right = -8
	body.offset_top = 44 # room for the Devkit's workspace tabs
	body.offset_bottom = -6
	body.add_theme_constant_override("separation", 10)
	add_child(body)

	# Shelf: what can be placed.
	var shelf := VBoxContainer.new()
	shelf.custom_minimum_size.x = SHELF_W
	body.add_child(shelf)
	shelf.add_child(_title("Place"))
	var kinds := GridContainer.new()
	kinds.columns = 3
	shelf.add_child(kinds)
	kinds.add_child(_button("Window", func() -> void: _place({type = "opening", w = 96, h = 80, up = 100, shape = "arch", frame = "wood"}),
		"A hole in the wall that shows the backdrops"))
	kinds.add_child(_button("Area", func() -> void: _place({type = "area", w = 480, name = "new area"}),
		"A named stretch of the room, with a wall of its own if you like. Areas show in the ribbon along the top."))
	kinds.add_child(_button("Picture", _place_picture, "A PNG from data/pictures on the wall, back or front layer"))
	_search = LineEdit.new()
	_search.placeholder_text = "Search"
	_search.clear_button_enabled = true
	_search.text_changed.connect(func(_t: String) -> void: _fill_tree())
	shelf.add_child(_search)
	_tree = Tree.new()
	_tree.hide_root = true
	_tree.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_tree.focus_mode = Control.FOCUS_NONE
	_tree.tooltip_text = "Click an object, then click in the room. Double-click opens it in the object editor."
	_tree.item_selected.connect(_on_tree_selected)
	_tree.item_activated.connect(func() -> void:
		var o := Objects.find(str(_tree.get_selected().get_metadata(0)))
		if not o.is_empty():
			_stop_placing()
			edit_object_requested.emit(o))
	shelf.add_child(_tree)
	shelf.add_child(_button("New fixture", func() -> void:
		var o := {name = "", category = "furniture", kind = "fixture", w = 0, h = 0, grid = PackedByteArray(), legend = [], path = "", error = ""}
		edit_object_requested.emit(o), "Draw a new piece of furniture in the object editor (F3)"))

	# Center: tools, the room, the map of the ring.
	var center := VBoxContainer.new()
	center.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	body.add_child(center)
	var bar := HFlowContainer.new() # wraps in narrow windows
	center.add_child(bar)
	for i in LAYER_TOGGLES.size():
		var n: String = LAYER_TOGGLES[i][0]
		var b := _toggle("%s  %d" % [LAYER_TOGGLES[i][1], i + 1], true, func(on: bool) -> void: _show_layer(n, on),
			"Show or hide this layer (%d). Hidden layers cannot be clicked." % (i + 1))
		bar.add_child(b)
		_layer_btns[n] = b
	bar.add_child(VSeparator.new())
	_layer_btns.snap = _toggle("Snap  E", true, func(on: bool) -> void: snapping = on,
		"Edges snap to the floor and to other pieces while dragging (E; hold Alt to turn it off for a moment)")
	bar.add_child(_layer_btns.snap)
	_layer_btns.boxes = _toggle("Boxes  B", true, func(on: bool) -> void: show_boxes = on, "Every piece's bounding box (B)")
	bar.add_child(_layer_btns.boxes)
	_layer_btns.screen = _toggle("Screen  C", true, func(on: bool) -> void: show_screen = on,
		"What the player sees at once (%d x %d cells), at the mouse (C)" % [Workshop.SCREEN_W, Workshop.SCREEN_H])
	bar.add_child(_layer_btns.screen)
	bar.add_child(_button("Fit", _home, "The whole height of the room (Home)"))
	_zoom_label = Label.new()
	bar.add_child(_zoom_label)

	_canvas = Control.new()
	_canvas.clip_contents = true
	_canvas.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_canvas.mouse_filter = Control.MOUSE_FILTER_STOP
	_canvas.gui_input.connect(_canvas_input)
	center.add_child(_canvas)
	var canvas_bg := ColorRect.new()
	canvas_bg.color = Color(0.05, 0.045, 0.045)
	canvas_bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	canvas_bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_canvas.add_child(canvas_bg)
	_view = WorkshopView.new()
	_canvas.add_child(_view.behind)
	_main_shader = ShaderMaterial.new()
	_main_shader.shader = preload("res://shaders/cells.gdshader")
	_main_shader.set_shader_parameter("see_through", true)
	_main_view = _cell_view()
	_loose_view = _cell_view()
	_canvas.add_child(_view.front)
	_overlay = Control.new()
	_overlay.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	_overlay.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_overlay.draw.connect(_draw_overlay)
	_canvas.add_child(_overlay)

	_map = Control.new()
	_map.custom_minimum_size.y = MAP_H
	_map.clip_contents = true
	_map.tooltip_text = "The whole ring. Click to go there."
	_map.draw.connect(_draw_map)
	_map.gui_input.connect(func(e: InputEvent) -> void:
		if (e is InputEventMouseButton or e is InputEventMouseMotion) and Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT):
			cam.x = e.position.x / _map.size.x * float(Workshop.room.width) - _canvas.size.x / _z() * 0.5)
	center.add_child(_map)
	var help := Label.new()
	help.text = "LMB select, drag moves, handles resize   Shift+click adds   drag on empty wall box-selects   arrows nudge (Shift 8)   wheel zoom   MMB drag or A/D/W/S pan\n" \
		+ "Del remove   Ctrl+D duplicate   F flip   PgUp / PgDn in front / behind   Ctrl+Z / Ctrl+Y undo   Ctrl+S save   double-click opens the object   Esc or RMB cancels"
	help.add_theme_font_size_override("font_size", 12)
	help.add_theme_color_override("font_color", Color(1, 1, 1, 0.6))
	help.clip_text = true
	center.add_child(help)
	_status = Label.new()
	_status.clip_text = true
	center.add_child(_status)

	# Inspector.
	var scroll := ScrollContainer.new()
	scroll.custom_minimum_size.x = INSPECTOR_W
	scroll.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
	body.add_child(scroll)
	var ins := VBoxContainer.new()
	ins.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	scroll.add_child(ins)
	var btns := HBoxContainer.new()
	ins.add_child(btns)
	_save_btn = _button("Save", _save, "Write data/workshop.toml (Ctrl+S)")
	btns.add_child(_save_btn)
	btns.add_child(_button("Revert", func() -> void:
		_push_undo()
		selected.clear()
		Workshop.reload(), "Back to the saved file (undo brings your edits back)"))
	btns.add_child(_button("See in sandbox", func() -> void: go_to_sandbox.emit(cam.x + _canvas.size.x / _z() * 0.5),
		"Go to this part of the workshop in the sandbox (F1)"))
	_problems = Label.new()
	_problems.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_problems.custom_minimum_size.x = INSPECTOR_W - 16
	_problems.add_theme_color_override("font_color", Color(1, 0.45, 0.4))
	_problems.add_theme_font_size_override("font_size", 12)
	ins.add_child(_problems)
	_item_box = VBoxContainer.new()
	ins.add_child(_item_box)
	ins.add_child(HSeparator.new())
	_room_box = VBoxContainer.new()
	ins.add_child(_room_box)


func _cell_view() -> TextureRect:
	var r := TextureRect.new()
	r.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	r.stretch_mode = TextureRect.STRETCH_SCALE
	r.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	r.mouse_filter = Control.MOUSE_FILTER_IGNORE
	r.material = _main_shader
	_canvas.add_child(r)
	return r


func _title(text: String) -> Label:
	var l := Label.new()
	l.text = text
	return l


func _button(text: String, cb: Callable, tip: String = "") -> Button:
	var b := Button.new()
	b.text = text
	b.tooltip_text = tip
	b.focus_mode = Control.FOCUS_NONE
	b.pressed.connect(cb)
	return b


func _toggle(text: String, on: bool, cb: Callable, tip: String) -> Button:
	var b := Button.new()
	b.text = text
	b.tooltip_text = tip
	b.focus_mode = Control.FOCUS_NONE
	b.toggle_mode = true
	b.button_pressed = on
	b.toggled.connect(cb)
	return b


func _row(label: String, field: Control, tip: String = "") -> HBoxContainer:
	var row := HBoxContainer.new()
	var l := Label.new()
	l.text = label
	l.custom_minimum_size.x = 104
	l.tooltip_text = tip
	l.mouse_filter = Control.MOUSE_FILTER_PASS
	row.add_child(l)
	field.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	field.tooltip_text = tip
	row.add_child(field)
	return row


func _note(text: String) -> Label:
	var l := Label.new()
	l.text = text
	l.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	l.custom_minimum_size.x = INSPECTOR_W - 16
	l.add_theme_font_size_override("font_size", 12)
	l.add_theme_color_override("font_color", Color(1, 1, 1, 0.65))
	return l


func _spin(value: float, lo: float, hi: float, step: float, cb: Callable) -> SpinBox:
	var s := SpinBox.new()
	s.min_value = lo
	s.max_value = hi
	s.step = step
	s.value = value
	s.value_changed.connect(cb)
	return s


## A drop-down of texts. `cb` gets the chosen text.
func _options(choices: Array, current: String, cb: Callable, labels: Dictionary = {}) -> OptionButton:
	var b := OptionButton.new()
	b.focus_mode = Control.FOCUS_NONE
	b.fit_to_longest_item = false
	b.clip_text = true
	if not choices.has(current):
		choices = choices + [current]
	for c in choices:
		b.add_item(str(labels.get(c, c)))
	b.select(choices.find(current))
	b.item_selected.connect(func(i: int) -> void: cb.call(choices[i]))
	return b


## Solids and powders, for walls, floors and frames.
func _solids(none: bool = false) -> Array:
	var out: Array = [""] if none else []
	for n in Substances.names_sorted():
		if str(Substances.get_value(n, "phase")) in ["solid", "powder"]:
			out.append(n)
	return out


func _fill_tree() -> void:
	_tree.clear()
	var root := _tree.create_item()
	var q := _search.text.strip_edges().to_lower()
	# Fixtures first: they are what this editor is for.
	for fixtures in [true, false]:
		var head: TreeItem = null
		for o in Objects.objects:
			if (o.kind == "fixture") != fixtures or (not q.is_empty() and not str(o.name).to_lower().contains(q)):
				continue
			if head == null:
				head = _tree.create_item(root)
				head.set_text(0, "Fixtures" if fixtures else "Loose objects and decor")
				head.set_selectable(0, false)
				head.set_custom_color(0, Color(1, 1, 1, 0.6))
			var it := _tree.create_item(head)
			it.set_text(0, o.name)
			it.set_icon(0, Objects.thumbnail(o))
			it.set_icon_max_width(0, 28)
			it.set_metadata(0, o.path)
			it.set_tooltip_text(0, "%s, %d x %d cells" % [o.category, o.w, o.h])


# ------------------------------------------------------------------ inspector

func _on_layout_changed() -> void:
	for uid in selected.keys():
		if Workshop.find(uid).is_empty():
			selected.erase(uid)
	_fill_room()
	_fill_item()
	_problems.text = "\n".join(Workshop.problems().map(func(p: Dictionary) -> String: return p.text)) \
		if Workshop.error.is_empty() else Workshop.error
	_problems.visible = not _problems.text.is_empty()
	_update_status()


func _clear(box: Control) -> void:
	for c in box.get_children():
		box.remove_child(c)
		c.queue_free()


func _set_room(key: String, value: Variant) -> void:
	if Workshop.room[key] == value:
		return
	_push_undo()
	Workshop.room[key] = value
	Workshop.commit()


func _fill_room() -> void:
	_clear(_room_box)
	var room := Workshop.room
	_room_box.add_child(_title("Room"))
	_room_box.add_child(_row("Length", _spin(room.width, Workshop.MIN_W, Workshop.MAX_W, Workshop.STEP_W, _set_length),
		"How long the ring is, in cells. The end joins the start."))
	_room_box.add_child(_row("Height", _spin(room.height, Workshop.MIN_H, Workshop.MAX_H, Workshop.STEP_H, func(v: float) -> void:
		_set_room("height", Workshop.snap_height(int(v)))), "Floor to ceiling, in cells"))
	_room_box.add_child(_note("%.1f screens long, %.1f high. Changing the size starts the sandbox over." % [
		float(room.width) / Workshop.SCREEN_W, float(room.height) / Workshop.SCREEN_H]))
	_room_box.add_child(_row("Floor", _spin(room.floor, 1, 64, 1, func(v: float) -> void: _set_room("floor", int(v))), "Thickness in cells"))
	_room_box.add_child(_row("made of", _options(_solids(), room.floor_substance, func(n: String) -> void: _set_room("floor_substance", n))))
	_room_box.add_child(_row("Ceiling", _spin(room.ceiling, 0, 64, 1, func(v: float) -> void: _set_room("ceiling", int(v))),
		"Thickness in cells; 0 is open (smoke leaves at the top)"))
	_room_box.add_child(_row("made of", _options(_solids(), room.ceiling_substance, func(n: String) -> void: _set_room("ceiling_substance", n))))
	_room_box.add_child(_row("Wall", _options(_solids(), room.wall_substance, func(n: String) -> void: _set_room("wall_substance", n)),
		"Areas can have a wall of their own"))
	_room_box.add_child(_row("Pattern", _options(Workshop.PATTERNS, room.wall_pattern, func(n: String) -> void: _set_room("wall_pattern", n))))
	_room_box.add_child(_row("Wall light", _slider(room.wall_shade, "wall_shade"), "Darker walls let the simulation stand out"))
	_room_box.add_child(_row("Back light", _slider(room.back_shade, "back_shade"), "The same for fixtures on the back layer"))
	_room_box.add_child(HSeparator.new())
	_room_box.add_child(_title("Backdrops"))
	_room_box.add_child(_note("PNGs from data/backdrops, seen through the windows, farthest first. They repeat sideways. Parallax 0 stands still, 1 moves with the room."))
	for i in Workshop.backdrops.size():
		_room_box.add_child(_backdrop_row(i))
	var btns := HBoxContainer.new()
	btns.add_child(_button("Add", func() -> void:
		var files := Workshop.images_in(Workshop.BACKDROP_DIR)
		if files.is_empty():
			_say("Put PNGs in game/data/backdrops first")
			return
		_push_undo()
		Workshop.backdrops.append({image = files[0], parallax = 0.1, up = 0})
		Workshop.commit(), "Add a backdrop in front of the others"))
	btns.add_child(_button("Reread images", func() -> void:
		Workshop.refresh_images()
		_on_layout_changed(), "Pick up PNGs that changed on disk"))
	_room_box.add_child(btns)


func _slider(value: float, key: String) -> HSlider:
	var s := HSlider.new()
	s.min_value = 0.1
	s.max_value = 1.0
	s.step = 0.05
	s.value = value
	s.size_flags_vertical = Control.SIZE_SHRINK_CENTER
	s.focus_mode = Control.FOCUS_NONE
	s.drag_ended.connect(func(moved: bool) -> void:
		if moved:
			_set_room(key, s.value))
	return s


func _backdrop_row(i: int) -> Control:
	var b: Dictionary = Workshop.backdrops[i]
	var row := HBoxContainer.new()
	var set_it := func(key: String, v: Variant) -> void:
		_push_undo()
		Workshop.backdrops[i][key] = v
		Workshop.commit()
	var pick := _options(Array(Workshop.images_in(Workshop.BACKDROP_DIR)), b.image, func(n: String) -> void: set_it.call("image", n))
	pick.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	row.add_child(pick)
	var par := _spin(b.parallax, 0, 1, 0.005, func(v: float) -> void: set_it.call("parallax", v))
	par.tooltip_text = "Parallax. Rounded so the picture meets itself at the ring's seam."
	row.add_child(par)
	var up := _spin(b.up, -512, 1024, 1, func(v: float) -> void: set_it.call("up", int(v)))
	up.tooltip_text = "Cells above the floor"
	row.add_child(up)
	row.add_child(_button("×", func() -> void:
		_push_undo()
		Workshop.backdrops.remove_at(i)
		Workshop.commit(), "Remove"))
	return row


## A shorter ring must still hold every piece.
func _set_length(v: float) -> void:
	var w := Workshop.snap_width(int(v))
	var need := 0
	var last := ""
	for it in Workshop.items:
		var r := Workshop.rect_of(it)
		if r.end.x > need and it.x < int(Workshop.room.width) and r.end.x <= int(Workshop.room.width):
			need = r.end.x
			last = Workshop.title(it)
	if w < need and w < int(Workshop.room.width):
		_say("%s ends at %d: move it first, or make the room no shorter than %d" % [last, need, Workshop.snap_width(need)])
		_fill_room.call_deferred()
		return
	_set_room("width", w)


func _picked() -> Array:
	return Workshop.items.filter(func(it: Dictionary) -> bool: return selected.has(it.uid))


## Changes one field of the selected piece.
func _set_field(it: Dictionary, key: String, value: Variant) -> void:
	if it[key] == value:
		return
	_push_undo()
	it[key] = value
	Workshop.commit()


func _fill_item() -> void:
	_clear(_item_box)
	_fields.clear()
	var picked := _picked()
	if picked.is_empty():
		_item_box.add_child(_note("Nothing selected. Pick something on the left to place it, or click a piece in the room."))
		return
	if picked.size() > 1:
		_item_box.add_child(_title("%d pieces" % picked.size()))
		_item_box.add_child(_item_buttons())
		return
	var it: Dictionary = picked[0]
	_item_box.add_child(_title({area = "Area", opening = "Window", picture = "Picture", object = "Loose object" if Workshop.is_loose(it) else "Piece"}[it.type]))
	var name_edit := LineEdit.new()
	name_edit.text = it.name
	name_edit.placeholder_text = Workshop.title(it)
	var set_name := func(_t: String = "") -> void: _set_field(it, "name", name_edit.text)
	name_edit.text_submitted.connect(func(t: String) -> void:
		name_edit.release_focus()
		set_name.call(t))
	name_edit.focus_exited.connect(set_name)
	_item_box.add_child(_row("Name", name_edit, "Its role in the shop. Game code finds a piece by this name, for upgrades."))
	_field(it, "x", "Left edge", 0, Workshop.MAX_W)
	if it.type != "area":
		if it.down >= 0:
			_field(it, "down", "Below ceiling", 0, Workshop.MAX_H)
		else:
			_field(it, "up", "Above floor", -Workshop.MAX_H, Workshop.MAX_H)
		_item_box.add_child(_row("Fixed to", _options(["floor", "ceiling"], "ceiling" if it.down >= 0 else "floor", func(n: String) -> void:
			var at := Workshop.rect_of(it).position
			_push_undo()
			it.down = 0 if n == "ceiling" else -1
			it.up = 0
			Workshop.place_at(it, at)
			Workshop.commit()), "What it stays with when the room's height changes"))
	if it.type in ["area", "opening"]:
		_field(it, "w", "Width", 8, Workshop.MAX_W)
	if it.type == "area":
		_item_box.add_child(_row("Wall", _options(_solids(true), it.wall, func(n: String) -> void: _set_field(it, "wall", n), {"": "(as the room)"})))
	if it.type == "opening":
		_field(it, "h", "Height", 4, Workshop.MAX_H)
		_item_box.add_child(_row("Shape", _options(Workshop.SHAPES, it.shape, func(n: String) -> void: _set_field(it, "shape", n))))
		_item_box.add_child(_row("Frame", _options(_solids(true), it.frame, func(n: String) -> void: _set_field(it, "frame", n), {"": "(none)"})))
		_field(it, "frame_size", "Frame width", 0, 16)
	if it.type == "picture":
		_item_box.add_child(_row("Picture", _options(Array(Workshop.images_in(Workshop.PICTURE_DIR)), it.image,
			func(n: String) -> void: _set_field(it, "image", n))))
		_item_box.add_child(_row("Layer", _options(["wall", "back", "front"], it.layer if it.layer != "" else "wall",
			func(n: String) -> void: _set_field(it, "layer", n))))
	if it.type == "object":
		var o := Workshop.object_of(it)
		var fixture: bool = o.get("kind", "fixture") == "fixture"
		var same := Objects.objects.filter(func(x: Dictionary) -> bool: return (x.kind == "fixture") == fixture)
		var slugs := same.map(func(x: Dictionary) -> String: return _slug_of(x))
		_item_box.add_child(_row("Object", _options(slugs, it.object, func(n: String) -> void:
			_push_undo()
			Workshop.swap(it, n)
			Workshop.commit()), "Swap it for another, standing on the same spot: this is what an upgrade does"))
		if not fixture:
			var loose := CheckBox.new()
			loose.text = "real, starts here"
			loose.focus_mode = Control.FOCUS_NONE
			loose.button_pressed = it.loose
			loose.toggled.connect(func(on: bool) -> void:
				_push_undo()
				it.loose = on
				it.layer = "" if on else "back"
				Workshop.commit())
			_item_box.add_child(_row("Loose", loose, "On: a real body the player can pick up, put there when the sandbox starts (X). Off: decor on a layer."))
		if not Workshop.is_loose(it):
			var names := {"": "as drawn", "main": "all in the simulation", "wall": "all on the wall", "back": "all behind", "front": "all in front"}
			_item_box.add_child(_row("Layer", _options(["", "wall", "back", "main", "front"], it.layer,
				func(n: String) -> void: _set_field(it, "layer", n), names), "A fixture has cells on up to three layers. This puts all of them on one."))
	_item_box.add_child(_item_buttons())


func _field(it: Dictionary, key: String, label: String, lo: int, hi: int) -> void:
	var s := _spin(it[key], lo, hi, 1, func(v: float) -> void: _set_field(it, key, int(v)))
	_fields[key] = s
	_item_box.add_child(_row(label, s))


func _item_buttons() -> Control:
	var g := GridContainer.new()
	g.columns = 3
	g.add_child(_button("Duplicate", _duplicate, "Ctrl+D"))
	g.add_child(_button("Flip", _flip, "Mirror left to right (F)"))
	g.add_child(_button("Delete", _delete, "Del"))
	g.add_child(_button("In front", func() -> void: _reorder(true), "Draw over its neighbors on the same layer (PgUp)"))
	g.add_child(_button("Behind", func() -> void: _reorder(false), "PgDn"))
	var picked := _picked()
	if picked.size() == 1 and picked[0].type == "object":
		g.add_child(_button("Edit object", func() -> void: _edit_object(picked[0]), "Open it in the object editor (double-click)"))
	return g


func _slug_of(o: Dictionary) -> String:
	return str(o.path).trim_prefix(Objects.DIR + "/").trim_suffix(".toml")


func _update_status() -> void:
	_save_btn.text = "Save*" if Workshop.dirty else "Save"
	_zoom_label.text = "  x%s" % str(ZOOMS[zoom])
	var parts: PackedStringArray = []
	if not _message.is_empty():
		parts.append(_message)
	if not _placing.is_empty():
		parts.append("PLACE %s: click to put it down, Shift+click for more, F flips, Esc stops" % Workshop.title(_placing))
	else:
		parts.append("data/workshop.toml" + (" (unsaved; the sandbox shows it already)" if Workshop.dirty else ""))
	_status.text = "   ".join(parts)


func _say(text: String) -> void:
	_message = text
	_message_time = 6.0
	_update_status()


# ------------------------------------------------------------------ edits

func _push_undo(before: Dictionary = {}) -> void:
	_undo.append(before if not before.is_empty() else Workshop.snapshot())
	if _undo.size() > UNDO_LIMIT:
		_undo.pop_front()
	_redo.clear()


func _undo_step(from: Array, to: Array) -> void:
	if from.is_empty() or _drag != "":
		return
	to.append(Workshop.snapshot())
	Workshop.restore(from.pop_back())


func _save() -> void:
	var err := Workshop.save()
	_say("Saved data/workshop.toml" if err.is_empty() else "Not saved: " + err)


func _delete() -> void:
	if selected.is_empty():
		return
	_push_undo()
	Workshop.items = Workshop.items.filter(func(it: Dictionary) -> bool: return not selected.has(it.uid))
	selected.clear()
	Workshop.commit()


func _duplicate() -> void:
	var picked := _picked()
	if picked.is_empty():
		return
	_push_undo()
	selected.clear()
	for it in picked:
		var d := Workshop.make_item(it.type, it)
		d.name = "" if it.type != "area" else it.name # names are for finding one piece
		d.x = Workshop.wrap_x(it.x + mini(Workshop.rect_of(it).size.x + 4, 64))
		Workshop.items.append(d)
		selected[d.uid] = true
	Workshop.commit()


## Mirrors the selection as a group.
func _flip() -> void:
	if not _placing.is_empty():
		_placing.flip = not _placing.flip
		return
	var picked := _picked().filter(func(it: Dictionary) -> bool: return it.type != "area")
	if picked.is_empty():
		return
	_push_undo()
	var x0: int = picked[0].x
	var x1 := x0
	for it in picked:
		x0 = mini(x0, it.x)
		x1 = maxi(x1, Workshop.rect_of(it).end.x)
	for it in picked:
		it.x = Workshop.wrap_x(x0 + x1 - Workshop.rect_of(it).end.x)
		it.flip = not it.flip
	Workshop.commit()


## Items later in the list draw over earlier ones on the same layer.
func _reorder(to_front: bool) -> void:
	var picked := _picked()
	if picked.is_empty():
		return
	_push_undo()
	var rest := Workshop.items.filter(func(it: Dictionary) -> bool: return not selected.has(it.uid))
	Workshop.items = rest + picked if to_front else picked + rest
	Workshop.commit()


func _nudge(d: Vector2i) -> void:
	var picked := _picked()
	if picked.is_empty():
		return
	_push_undo()
	for it in picked:
		Workshop.place_at(it, Workshop.rect_of(it).position + d)
	Workshop.commit()


func _edit_object(it: Dictionary) -> void:
	var o := Workshop.object_of(it)
	if not o.is_empty():
		edit_object_requested.emit(o)


# ------------------------------------------------------------------ placing

func _place(fields: Dictionary) -> void:
	_placing = Workshop.make_item(fields.type, fields)
	selected.clear()
	_fill_item()
	_update_status()


## Puts an object (by file) at the mouse, ready to place.
func place_object(path: String) -> void:
	var o := Objects.find(path)
	if not o.is_empty():
		_place({type = "object", object = _slug_of(o), loose = o.kind != "fixture"})


func _place_picture() -> void:
	var files := Workshop.images_in(Workshop.PICTURE_DIR)
	if files.is_empty():
		_say("Put PNGs in game/data/pictures first")
		return
	_place({type = "picture", image = files[0], layer = "wall"})


func _on_tree_selected() -> void:
	var it := _tree.get_selected()
	if it == null or it.get_metadata(0) == null:
		return
	place_object(str(it.get_metadata(0)))


func _stop_placing() -> void:
	_placing = {}
	_tree.deselect_all()
	_update_status()


## Puts the item being placed with its middle at the mouse, snapped.
func _follow_mouse() -> void:
	var size := Workshop.rect_of(_placing).size
	var at := Vector2i((_cell(_canvas.get_local_mouse_position()) - Vector2(size) * 0.5).round())
	if _placing.type == "area":
		at.y = 0
	var r := Rect2i(at, size)
	Workshop.place_at(_placing, at + _snap(r, {}, Vector2i.ZERO))


func _put_down(more: bool) -> void:
	_push_undo()
	var it := _placing
	Workshop.items.append(it)
	if more:
		_placing = Workshop.make_item(it.type, it)
	else:
		_stop_placing()
		selected = {it.uid: true}
	Workshop.commit()


# ------------------------------------------------------------------ canvas

func _z() -> float:
	return ZOOMS[zoom]


func _cell(local: Vector2) -> Vector2:
	return local / _z() + cam


## Canvas rect of a world rect, on the copy of the ring nearest the view.
func _on_canvas(r: Rect2i) -> Rect2:
	var mid := cam.x + _canvas.size.x / _z() * 0.5
	var half := float(Workshop.room.width) * 0.5
	var x: float = mid + wrapf(r.position.x + r.size.x * 0.5 - mid, -half, half) - r.size.x * 0.5
	return Rect2((Vector2(x, r.position.y) - cam) * _z(), Vector2(r.size) * _z())


func _home() -> void:
	if _canvas.size.x <= 0:
		return
	var mid := cam.x + _canvas.size.x / _z() * 0.5
	if _need_home:
		mid = Workshop.SCREEN_W * 0.5
	zoom = 0
	for i in ZOOMS.size():
		if Workshop.room.height * ZOOMS[i] <= _canvas.size.y - AREA_H:
			zoom = i
	cam.x = mid - _canvas.size.x / _z() * 0.5
	cam.y = Workshop.room.height * 0.5 - _canvas.size.y / _z() * 0.5
	_need_home = false
	_update_status()


func _zoom_at(at: Vector2, step: int) -> void:
	var before := _cell(at)
	zoom = clampi(zoom + step, 0, ZOOMS.size() - 1)
	cam = before - at / _z()
	_update_status()


func _show_layer(n: String, on: bool) -> void:
	if n == "main":
		_main_view.visible = on
		_loose_view.visible = on
	else:
		_view.set_layer_visible(n, on)


func _layer_shown(n: String) -> bool:
	return _main_view.visible if n in ["main", "loose"] else _view.is_layer_visible(n)


## True if any part of the item is on a layer that shows.
func _is_shown(it: Dictionary) -> bool:
	match it.type:
		"area":
			return true
		"opening":
			return _layer_shown("wall")
		"picture":
			return _layer_shown(it.layer if it.layer != "" else "wall")
	var parts := Workshop.parts_of(it)
	return parts.is_empty() or parts.any(func(p: Array) -> bool: return _layer_shown(p[0]))


## The piece under a canvas point: one whose own cells are there if possible,
## else the smallest whose box is.
func _item_at(local: Vector2) -> Dictionary:
	if local.y < AREA_H:
		for it in Workshop.items:
			if it.type == "area" and _on_canvas(Workshop.rect_of(it)).has_point(Vector2(local.x, maxf(local.y, -cam.y * _z()))):
				return it
		return {}
	var boxed := {}
	var boxed_area := 1 << 40
	for i in range(Workshop.items.size() - 1, -1, -1):
		var it: Dictionary = Workshop.items[i]
		if it.type == "area" or not _is_shown(it):
			continue
		var r := Workshop.rect_of(it)
		var on := _on_canvas(r)
		if not on.has_point(local):
			continue
		if it.type == "object":
			var c := Vector2i((local - on.position) / _z()).clamp(Vector2i.ZERO, r.size - Vector2i.ONE)
			for p in Workshop.parts_of(it):
				if _layer_shown(p[0]) and p[1][c.y * r.size.x + c.x] != 0:
					return it
		if r.get_area() < boxed_area:
			boxed_area = r.get_area()
			boxed = it
	return boxed


## The selected window's or area's handle under a point: which edges it moves.
func _handle_at(local: Vector2) -> Vector2i:
	var picked := _picked()
	if picked.size() != 1 or not picked[0].type in ["opening", "area"]:
		return Vector2i.ZERO
	var r := _on_canvas(Workshop.rect_of(picked[0]))
	for h in _handles(picked[0].type, r):
		if Rect2(h[1] - Vector2.ONE * HANDLE, Vector2.ONE * HANDLE * 2.0).has_point(local):
			return h[0]
	return Vector2i.ZERO


func _handles(type: String, r: Rect2) -> Array:
	var out: Array = []
	if type == "area":
		return [[Vector2i(-1, 0), Vector2(r.position.x, AREA_H * 0.5)], [Vector2i(1, 0), Vector2(r.end.x, AREA_H * 0.5)]]
	for y in [-1, 0, 1]:
		for x in [-1, 0, 1]:
			if x != 0 or y != 0:
				out.append([Vector2i(x, y), r.position + r.size * Vector2(x + 1, y + 1) * 0.5])
	return out


## How far to shift r so an edge meets the floor, the ceiling or another
## piece. `edges` limits it to the edges being dragged (zero: the whole rect).
func _snap(r: Rect2i, skip: Dictionary, edges: Vector2i) -> Vector2i:
	_guides.clear()
	if not snapping or Input.is_key_pressed(KEY_ALT):
		return Vector2i.ZERO
	var xs: Array = []
	var ys: Array = [Workshop.floor_y(), int(Workshop.room.ceiling)]
	var w := int(Workshop.room.width)
	for it in Workshop.items:
		if skip.has(it.uid):
			continue
		var o := Workshop.rect_of(it)
		# The copy of the ring next to r.
		var shift := roundi(float(r.position.x - o.position.x) / w) * w
		xs.append_array([o.position.x + shift, o.end.x + shift])
		if it.type != "area" and o.end.x + shift > r.position.x - 64 and o.position.x + shift < r.end.x + 64:
			ys.append_array([o.position.y, o.end.y])
	var d := Vector2i.ZERO
	for axis in 2:
		if edges != Vector2i.ZERO and edges[axis] == 0:
			continue
		var lines: Array = [r.position[axis], r.end[axis]]
		if edges != Vector2i.ZERO:
			lines = [r.position[axis] if edges[axis] < 0 else r.end[axis]]
		var best := SNAP + 1
		var line := 0
		for a in lines:
			for b in (xs if axis == 0 else ys):
				if absi(b - a) < absi(best):
					best = b - a
					line = b
		if absi(best) <= SNAP:
			d[axis] = best
			_guides.append([axis == 0, line])
	return d


func _canvas_input(event: InputEvent) -> void:
	if event is InputEventMouseButton:
		match event.button_index:
			MOUSE_BUTTON_WHEEL_UP, MOUSE_BUTTON_WHEEL_DOWN:
				if event.pressed:
					_zoom_at(event.position, 1 if event.button_index == MOUSE_BUTTON_WHEEL_UP else -1)
				_canvas.accept_event()
			MOUSE_BUTTON_MIDDLE:
				_mmb = event.pressed
			MOUSE_BUTTON_RIGHT:
				if event.pressed:
					_cancel()
			MOUSE_BUTTON_LEFT:
				if event.pressed:
					var focus := get_viewport().gui_get_focus_owner()
					if focus != null:
						focus.release_focus()
					_left_down(event)
				else:
					_left_up(event)
	elif event is InputEventMouseMotion:
		if _mmb:
			cam -= event.relative / _z()
		elif _drag != "":
			_drag_to(event.position)


func _left_down(event: InputEventMouseButton) -> void:
	if not _placing.is_empty():
		_follow_mouse()
		_put_down(event.shift_pressed)
		return
	_press = event.position
	_drag_before = Workshop.snapshot()
	_drag_edge = _handle_at(event.position)
	if _drag_edge != Vector2i.ZERO:
		_drag = "size"
		_remember_rects()
		return
	var it := _item_at(event.position)
	if it.is_empty():
		_drag = "box"
		if not event.shift_pressed:
			selected.clear()
			_fill_item()
		return
	if event.double_click and it.type == "object":
		_edit_object(it)
		return
	if event.shift_pressed:
		if selected.has(it.uid):
			selected.erase(it.uid)
		else:
			selected[it.uid] = true
	elif not selected.has(it.uid):
		selected = {it.uid: true}
	_fill_item()
	_drag = "wait"


func _remember_rects() -> void:
	_drag_rects.clear()
	for it in _picked():
		_drag_rects[it.uid] = Workshop.rect_of(it)


func _drag_to(local: Vector2) -> void:
	if _drag == "wait" and local.distance_to(_press) > 4.0 and not selected.is_empty():
		_drag = "move"
		_remember_rects()
		Workshop.rebuild(selected) # out of the layers: drawn as ghosts while they move
	var d := Vector2i(((local - _press) / _z()).round())
	if _drag == "move":
		var picked := _picked()
		if picked.all(func(it: Dictionary) -> bool: return it.type == "area"):
			d.y = 0
		var all: Rect2i = _drag_rects[picked[0].uid]
		for it in picked:
			all = all.merge(_drag_rects[it.uid])
		all.position += d
		d += _snap(all, selected, Vector2i.ZERO)
		for it in picked:
			Workshop.place_at(it, _drag_rects[it.uid].position + d)
		_sync_fields()
	elif _drag == "size":
		var it: Dictionary = _picked()[0]
		var r: Rect2i = _drag_rects[it.uid]
		var least := Vector2i(8, 4)
		for pass_no in 2: # move the edges, then once more with the snap
			var t := r
			for axis in 2:
				if _drag_edge[axis] > 0:
					t.size[axis] = maxi(least[axis], r.size[axis] + d[axis])
				elif _drag_edge[axis] < 0:
					t.size[axis] = maxi(least[axis], r.size[axis] - d[axis])
					t.position[axis] = r.end[axis] - t.size[axis]
			if pass_no == 0:
				d += _snap(t, selected, _drag_edge)
				continue
			it.w = t.size.x
			if it.type == "opening":
				it.h = t.size.y
			Workshop.place_at(it, t.position)
		Workshop.rebuild()
		_sync_fields()


func _left_up(event: InputEventMouseButton) -> void:
	var was := _drag
	_drag = ""
	_guides.clear()
	if was in ["move", "size"]:
		_push_undo(_drag_before)
		Workshop.commit()
	elif was == "wait" and not event.shift_pressed and selected.size() > 1:
		var it := _item_at(event.position) # a click in a group picks that one
		if not it.is_empty():
			selected = {it.uid: true}
			_fill_item()
	elif was == "box" and event.position.distance_to(_press) > 4.0:
		var box := Rect2(_press, event.position - _press).abs()
		for it in Workshop.items:
			if it.type != "area" and _is_shown(it) and box.encloses(_on_canvas(Workshop.rect_of(it))):
				selected[it.uid] = true
		_fill_item()


## Esc or right mouse: stop placing, or put a drag back.
func _cancel() -> void:
	if not _placing.is_empty():
		_stop_placing()
	elif _drag in ["move", "size"]:
		_drag = ""
		_guides.clear()
		var was_dirty := Workshop.dirty
		Workshop.restore(_drag_before)
		Workshop.dirty = was_dirty
		_update_status()
	else:
		_drag = ""
		selected.clear()
		_fill_item()


## The inspector's numbers follow a drag.
func _sync_fields() -> void:
	var picked := _picked()
	if picked.size() == 1:
		for k in _fields:
			_fields[k].set_value_no_signal(picked[0][k])


func _unhandled_input(event: InputEvent) -> void:
	if not visible or not (event is InputEventKey and event.pressed):
		return
	if get_viewport().gui_get_focus_owner() is LineEdit:
		return
	var step := 8 if event.shift_pressed else 1
	var handled := true
	match event.physical_keycode: # the nudges repeat while held
		KEY_LEFT:
			_nudge(Vector2i(-step, 0))
		KEY_RIGHT:
			_nudge(Vector2i(step, 0))
		KEY_UP:
			_nudge(Vector2i(0, -step))
		KEY_DOWN:
			_nudge(Vector2i(0, step))
		_:
			handled = not event.echo and _shortcut(event)
	if handled:
		get_viewport().set_input_as_handled()


func _shortcut(event: InputEventKey) -> bool:
	match event.physical_keycode:
		KEY_Z when event.ctrl_pressed and event.shift_pressed:
			_undo_step(_redo, _undo)
		KEY_Z when event.ctrl_pressed:
			_undo_step(_undo, _redo)
		KEY_Y when event.ctrl_pressed:
			_undo_step(_redo, _undo)
		KEY_S when event.ctrl_pressed:
			_save()
		KEY_D when event.ctrl_pressed:
			_duplicate()
		KEY_DELETE, KEY_BACKSPACE:
			_delete()
		KEY_F:
			_flip()
		KEY_PAGEUP:
			_reorder(true)
		KEY_PAGEDOWN:
			_reorder(false)
		KEY_HOME:
			_home()
		KEY_ESCAPE:
			_cancel()
		KEY_1, KEY_2, KEY_3, KEY_4, KEY_5:
			var b: Button = _layer_btns[LAYER_TOGGLES[event.physical_keycode - KEY_1][0]]
			b.button_pressed = not b.button_pressed
		KEY_E:
			_layer_btns.snap.button_pressed = not snapping
		KEY_B:
			_layer_btns.boxes.button_pressed = not show_boxes
		KEY_C:
			_layer_btns.screen.button_pressed = not show_screen
		_:
			return false
	return true


func _process(delta: float) -> void:
	if _need_home and is_visible_in_tree() and _canvas.size.x > 0:
		_home()
	if _message_time > 0.0:
		_message_time -= delta
		if _message_time <= 0.0:
			_message = ""
			_update_status()
	if not get_viewport().gui_get_focus_owner() is LineEdit and not Input.is_key_pressed(KEY_CTRL):
		var pan := Vector2(
			float(Input.is_physical_key_pressed(KEY_D)) - float(Input.is_physical_key_pressed(KEY_A)),
			float(Input.is_physical_key_pressed(KEY_S)) - float(Input.is_physical_key_pressed(KEY_W)))
		cam += pan * PAN_SPEED * delta / _z()
	# The ring wraps; up and down stops at half a view past the room.
	if _drag == "":
		cam.x = fposmod(cam.x, float(Workshop.room.width))
	var tall := _canvas.size.y / _z()
	cam.y = clampf(cam.y, -tall * 0.5, float(Workshop.room.height) - tall * 0.5)
	if not _placing.is_empty():
		_follow_mouse()
	_show_view()
	_overlay.queue_redraw()
	_map.queue_redraw()


## The layers over the part of the canvas the room covers.
func _show_view() -> void:
	var z := _z()
	var from := Vector2i(cam.floor())
	from.y = maxi(from.y, 0)
	var to := Vector2i((cam + _canvas.size / z).ceil())
	to.y = mini(to.y, int(Workshop.room.height))
	var cells := to - from
	if cells.x <= 0 or cells.y <= 0:
		return
	var rect := Rect2(((Vector2(from) - cam) * z).round(), Vector2(cells) * z)
	var hidden := selected if _drag == "move" else {}
	_view.show_at(rect, from, cells, hidden)
	for v: TextureRect in [_main_view, _loose_view]:
		v.position = rect.position
		v.size = rect.size
	_main_shader.set_shader_parameter("time", Time.get_ticks_msec() / 1000.0)
	var key := [from, cells, Workshop.version]
	if key == _main_key:
		return
	_main_key = key
	_main_view.texture = ImageTexture.create_from_image(Workshop.main.get_view_image(from.x, from.y, cells.x, cells.y))
	_loose_view.texture = ImageTexture.create_from_image(Workshop.loose.get_view_image(from.x, from.y, cells.x, cells.y))
	_main_shader.set_shader_parameter("world_width", int(Workshop.room.width))
	_main_shader.set_shader_parameter("world_offset", from)


# ------------------------------------------------------------------ overlay

func _draw_overlay() -> void:
	var font := get_theme_default_font()
	var z := _z()
	var size := _overlay.size
	# The floor and ceiling lines, and the seam where the ring closes.
	for y in [0, int(Workshop.room.height)]:
		_overlay.draw_line(Vector2(0, (y - cam.y) * z), Vector2(size.x, (y - cam.y) * z), Color(1, 1, 1, 0.3), 1.0)
	var seam := _on_canvas(Rect2i(0, 0, 1, int(Workshop.room.height)))
	_overlay.draw_dashed_line(seam.position, Vector2(seam.position.x, seam.end.y), Color(1, 1, 1, 0.35), 1.0, 6.0)
	for it in Workshop.items:
		if it.type != "area" and _is_shown(it):
			_draw_item(it, font)
	if not _placing.is_empty() and _canvas.get_global_rect().has_point(get_viewport().get_mouse_position()):
		_draw_ghost(_placing)
	for g in _guides:
		var col := Color(0.4, 1.0, 1.0, 0.7)
		if g[0]:
			var x := _on_canvas(Rect2i(g[1], 0, 0, 1)).position.x
			_overlay.draw_line(Vector2(x, 0), Vector2(x, size.y), col, 1.0)
		else:
			_overlay.draw_line(Vector2(0, (g[1] - cam.y) * z), Vector2(size.x, (g[1] - cam.y) * z), col, 1.0)
	if _drag == "box":
		var box := Rect2(_press, _canvas.get_local_mouse_position() - _press).abs()
		_overlay.draw_rect(box, Color(1, 1, 1, 0.08), true)
		_overlay.draw_rect(box, Color(1, 1, 1, 0.5), false, 1.0)
	# What the player sees, around the mouse, with the camera all the way down.
	if show_screen and _drag == "":
		var mouse := _canvas.get_local_mouse_position()
		if Rect2(Vector2.ZERO, size).has_point(mouse):
			var s := Vector2(Workshop.SCREEN_W, Workshop.SCREEN_H) * z
			var bottom: float = (clampf(_cell(mouse).y + Workshop.SCREEN_H * 0.5, Workshop.SCREEN_H, Workshop.room.height) - cam.y) * z
			_overlay.draw_rect(Rect2(Vector2(mouse.x - s.x * 0.5, bottom - s.y), s), Color(1, 1, 1, 0.28), false, 1.0)
	_draw_ribbon(font)


func _draw_ribbon(font: Font) -> void:
	_overlay.draw_rect(Rect2(0, 0, _overlay.size.x, AREA_H), Color(0, 0, 0, 0.6), true)
	for it in Workshop.items + ([_placing] if _placing.get("type", "") == "area" else []):
		if it.type != "area":
			continue
		var r := _on_canvas(Workshop.rect_of(it))
		var on: bool = selected.has(it.uid) or it == _placing
		var bar := Rect2(r.position.x, 0, r.size.x, AREA_H).intersection(Rect2(Vector2.ZERO, _overlay.size))
		if bar.size.x <= 0:
			continue
		var col: Color = COLORS.area
		_overlay.draw_rect(bar.grow(-1), Color(col, 0.45 if on else 0.2), true)
		_overlay.draw_string(font, Vector2(maxf(r.position.x, 0) + 6, 15), "%s  %d" % [Workshop.title(it), it.w],
			HORIZONTAL_ALIGNMENT_LEFT, maxf(1.0, bar.size.x - 10), 12, Color(1, 1, 1, 0.9))
		for x: float in [r.position.x, r.end.x]:
			_overlay.draw_line(Vector2(x, 0), Vector2(x, _overlay.size.y), Color(col, 0.7 if on else 0.18), 1.0)
		if on:
			_draw_handles("area", r, col)


func _draw_item(it: Dictionary, font: Font) -> void:
	var on := selected.has(it.uid)
	if on and _drag == "move":
		_draw_ghost(it)
		return
	var r := _on_canvas(Workshop.rect_of(it))
	if not r.intersects(Rect2(Vector2.ZERO, _overlay.size)):
		return
	var col: Color = COLORS[it.type]
	if it.type == "object" and Workshop.object_of(it).is_empty():
		_overlay.draw_rect(r, Color(1, 0, 1, 0.6), true)
	if on:
		_overlay.draw_rect(r, col, false, 2.0)
		_overlay.draw_string(font, r.position + Vector2(0, -5), "%s  %d x %d" % [Workshop.title(it), int(r.size.x / _z()), int(r.size.y / _z())],
			HORIZONTAL_ALIGNMENT_LEFT, -1, 12, col)
		if it.type == "opening" and selected.size() == 1:
			_draw_handles("opening", r, col)
	elif show_boxes:
		_overlay.draw_rect(r, Color(col, 0.35), false, 1.0)


func _draw_handles(type: String, r: Rect2, col: Color) -> void:
	for h in _handles(type, r):
		_overlay.draw_rect(Rect2(h[1] - Vector2.ONE * 4, Vector2.ONE * 8), Color.BLACK, true)
		_overlay.draw_rect(Rect2(h[1] - Vector2.ONE * 3, Vector2.ONE * 6), col, true)


## A piece on the move: red where its solid cells would share the simulation
## with something else (allowed, but one of the two loses those cells).
func _draw_ghost(it: Dictionary) -> void:
	var cells := Workshop.rect_of(it)
	var r := _on_canvas(cells)
	if it.type == "area":
		return
	var hit := 0
	for p in Workshop.parts_of(it):
		if p[0] in ["main", "loose"]:
			hit += Workshop.main.overlap(cells.position.x, cells.position.y, cells.size.x, cells.size.y, p[1])
	var tex := _ghost(it)
	if tex != null:
		_overlay.draw_texture_rect(tex, r, false, Color(1, 0.4, 0.4, 0.8) if hit > 0 else Color(1, 1, 1, 0.8))
	elif it.type == "opening":
		for row in Workshop.opening_rows(it):
			_overlay.draw_rect(_on_canvas(Rect2i(row[0], row[1], row[2], 1)), Color(0.45, 0.75, 1.0, 0.45), true)
	_overlay.draw_rect(r, Color(1, 0.3, 0.3) if hit > 0 else COLORS[it.type], false, 2.0)


func _ghost(it: Dictionary) -> Texture2D:
	var key := "%s|%s|%s" % [it.type, it.object if it.type == "object" else it.image, it.flip]
	if _ghosts.has(key):
		return _ghosts[key]
	var img: Image = null
	if it.type == "object":
		var o := Workshop.object_of(it)
		if not o.is_empty():
			img = Objects.image_of(o, Objects.check(o).names)
	elif it.type == "picture":
		img = Workshop.image(Workshop.PICTURE_DIR, it.image)
	if img == null:
		return null
	if it.flip:
		img = img.duplicate()
		img.flip_x()
	_ghosts[key] = ImageTexture.create_from_image(img)
	return _ghosts[key]


func _draw_map() -> void:
	var size := _map.size
	var k := size.x / float(Workshop.room.width)
	var ky := size.y / float(Workshop.room.height)
	_map.draw_rect(Rect2(Vector2.ZERO, size), Color(0.05, 0.045, 0.045), true)
	for pass_no in 2: # areas under the rest
		for it in Workshop.items:
			if (it.type == "area") != (pass_no == 0):
				continue
			var r := Rect2(Workshop.rect_of(it))
			for shift in [0.0, -size.x]: # a piece over the seam shows at both ends
				var on := Rect2(r.position * Vector2(k, ky) + Vector2(shift, 0), r.size * Vector2(k, ky))
				var col: Color = COLORS[it.type]
				_map.draw_rect(on, Color(col, 0.14 if it.type == "area" else 0.6), true)
				if it.type == "area":
					_map.draw_string(get_theme_default_font(), on.position + Vector2(4, 13), Workshop.title(it),
						HORIZONTAL_ALIGNMENT_LEFT, maxf(1.0, on.size.x - 6), 11, Color(1, 1, 1, 0.7))
	_map.draw_rect(Rect2(0, Workshop.floor_y() * ky, size.x, size.y), Color(1, 1, 1, 0.25), true)
	var w := _canvas.size.x / _z() * k
	for shift in [0.0, -size.x]:
		_map.draw_rect(Rect2(cam.x * k + shift, 0, w, size.y).grow(-1), Color.WHITE, false, 1.0)
