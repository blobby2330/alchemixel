class_name ObjectEditor
extends Control
## The object editor (Devkit workspace F3): draw vessels and solid ingredients
## cell by cell, sort them into categories and save them for the sandbox's
## palette. A shelf of objects on the left, the canvas in the middle and the
## inspector on the right, with the substances an object is made of and a way
## to swap one for another (for substances that were deleted or changed).
##
## The canvas is a small SimWorld that never steps, so every cell looks just
## as it will in the sandbox.
##
## Fixtures (furniture for the workshop, placed in F4) are drawn on three
## layers: behind the simulation, in it, and in front of it. One layer is edited
## at a time; the others show through. Vessels and chunks have layers for how
## they look while clamped to a stand or corked, and connection points where a
## clamp can take hold of them.
##
## References: other objects shown beside the one being edited, at the same
## scale and standing on the same floor line, to judge proportions. Double-
## click one to edit it (the current object takes its place among the
## references), right-click one to put it away.

signal try_in_sandbox(path: String)
signal place_in_workshop(path: String) ## the same button, for fixtures

const SHELF_W := 220
const INSPECTOR_W := 330
const CANVAS := {vessel = Vector2i(256, 128), chunk = Vector2i(256, 128), fixture = Vector2i(512, 256)} ## cells (SimWorld sizes round to 128 x 64)
const LAYERS := [["back", "Back", "Behind the simulation: nothing touches it"],
	["grid", "Sim", "In the simulation: solid, real cells that can burn, melt and break"],
	["front", "Front", "In front of the simulation: doors and trim. Nothing touches it"],
	["clamped", "Clamped", "Drawn over it only while a clamp holds it: a band around the neck, say. Nothing touches it"],
	["corked", "Corked", "Drawn over it only while a stopper closes it. The stopper itself stays real and can pop out"]]
const ZOOMS := [2, 3, 4, 5, 6, 8, 10, 12, 16, 20, 24, 32]
const UNDO_LIMIT := 100
const REF_GAP := 6 ## cells between the object and its references, and between references
const REF_MAX := 8
## What can be placed of a fitting: [field, button, tooltip, color]
const FIT_FIELDS := [
	["handle", "Handle", "Click where the hand takes it", Color(1.0, 0.75, 0.2)],
	["part", "Moving part", "Drag a box around the cells of the Front layer that move with it: the door, the tap's handle, the plug and its rod", Color(0.5, 0.95, 1.0)],
	["port", "Port", "Drag a box around the cells it fills (a tap) or empties (a drain)", Color(0.45, 0.6, 1.0)],
]

enum Tool { BRUSH, LINE, RECT, FILL, POINTS, FITTINGS }
const TOOL_INFO := [
	["Brush", "B", "Paint with the brush. Shift keeps the stroke straight. Wheel: size."],
	["Line", "L", "Drag a line. Shift snaps it to horizontal, vertical or 45 degrees."],
	["Rect", "R", "Drag a rectangle. Shift makes it square; Ctrl draws only its outline."],
	["Fill", "F", "Fill the touching area of the same substance."],
	["Points", "C", "Connection points, where a clamp can take hold: click to add one, right-click one to remove it. They are invisible in the game. Only the points count when it is brought to a stand, so put them on the neck and the bottom will not catch."],
	["Fittings", "C", "Doors, taps and drains: pick one on the right, then click its handle or drag a box around its moving part or its port."],
]

var CW := 256 ## canvas size in cells, by the object's kind
var CH := 128
var layer := "grid" ## which of the object's grids is being drawn on (see LAYERS)
var obj := {} ## the object being edited: {name, category, kind, w, h, grid, legend, path, error}
var dirty := false
var tool := Tool.BRUSH
var brush := Brush.new()
var paint_value := 1 ## legend value to paint (Objects.INSIDE for a vessel's inside)
var paint_substance := "stone"
var mirror := false
var show_grid := true
var zoom := 6 ## index into ZOOMS

var _sim: SimWorld
var _tex: ImageTexture
var _shader: ShaderMaterial
var _canvas: Control ## clips the view, takes the mouse
var _view: TextureRect
var _around := {} ## layer other than "grid" -> {view, shader, cells: CellLayer}
var _layer_btns := {}
var _bounds_now := Rect2()
var _bounds_ok := false
var _overlay: Control
var _need_fit := true
var _auto_fit := true ## the view was fitted and not moved by hand since: refit when the canvas changes size
var _pan := Vector2.ZERO ## the view's top-left in canvas pixels
var _undo: Array = []
var _redo: Array = []
var _drag_from := Vector2i(-1, -1) ## line / rect start
var _drag_erase := false
var _mmb_from := Vector2(-1, -1)
var _mmb_moved := false
var _stroke_erase := false
var _missing_value := {} ## legend values whose substance is gone (drawn as a checker)
var _icons := {}
var _pending: Array[Vector2i] = [] ## cells changed since the canvas world was last painted
var _ids: Array = [] ## legend value - 1 -> material id in the canvas world (-1 missing)

var _tree: Tree
var _search: LineEdit
var _name_edit: LineEdit
var _cat_edit: LineEdit
var _cat_menu: MenuButton
var _kind_opt: OptionButton
var _kind_note: Label
var _size_label: Label
var _clamp_check: CheckBox
var _clamp_note: Label
var _subs_box: VBoxContainer
var _fit_box: VBoxContainer
var _fit_sel := 0 ## the fitting being edited (index)
var _fit_field := "handle" ## what the Fittings tool places (FIT_FIELDS)
var _paint_list: ItemList
var _paint_values: Array = [] ## paint list index -> substance name, or "" for inside
var _tool_btns: Array[Button] = []
var _shape_btn: Button
var _mirror_btn: Button
var _grid_btn: Button
var _zoom_label: Label
var _status: Label
var _message := ""
var _message_time := 0.0
var _save_btn: Button
var _try_btn: Button
var _confirm: ConfirmationDialog
var _confirm_action := Callable()
var _refs: Array[String] = [] ## reference objects (file paths), left to right
var _ref_sim: SimWorld
var _ref_tex: ImageTexture
var _ref_view: TextureRect
var _ref_shader: ShaderMaterial
var _ref_origin := Vector2.ZERO ## canvas cell of the reference strip's top-left
var _ref_boxes: Array = [] ## [{path, name, rect: Rect2i in strip cells}]
var _ref_menu: MenuButton


func _ready() -> void:
	set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	_sim = SimWorld.new()
	_sim.create(CANVAS.fixture.x, CANVAS.fixture.y, 1)
	Substances.attach(_sim)
	_build()
	Substances.changed.connect(func(_o: Object) -> void:
		_setup_shaders()
		_icons.clear()
		_refresh_all())
	Objects.changed.connect(func() -> void:
		_fill_tree()
		_refresh_refs())
	_setup_shaders()
	if Objects.objects.is_empty():
		_new_object("vessel")
	else:
		_load(Objects.objects[0])
	_fill_tree()


func _setup_shaders() -> void:
	Substances.setup_shader(_shader)
	Substances.setup_shader(_ref_shader)
	for k in _around:
		Substances.setup_shader(_around[k].shader)


func _exit_tree() -> void:
	_sim = null


# ------------------------------------------------------------------ layout

func _build() -> void:
	var bg := ColorRect.new()
	bg.color = Color(0.09, 0.08, 0.08)
	bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(bg)
	var root := VBoxContainer.new()
	root.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	root.offset_left = 8
	root.offset_right = -8
	root.offset_top = 44 # room for the Devkit's workspace tabs
	root.offset_bottom = -6
	add_child(root)
	var body := HBoxContainer.new()
	body.size_flags_vertical = Control.SIZE_EXPAND_FILL
	body.add_theme_constant_override("separation", 10)
	root.add_child(body)

	# Shelf: objects by category.
	var shelf := VBoxContainer.new()
	shelf.custom_minimum_size.x = SHELF_W
	body.add_child(shelf)
	var shelf_title := Label.new()
	shelf_title.text = "Objects"
	shelf.add_child(shelf_title)
	_search = LineEdit.new()
	_search.placeholder_text = "Search"
	_search.clear_button_enabled = true
	_search.text_changed.connect(func(_t: String) -> void: _fill_tree())
	shelf.add_child(_search)
	_tree = Tree.new()
	_tree.hide_root = true
	_tree.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_tree.focus_mode = Control.FOCUS_NONE
	_tree.item_selected.connect(_on_tree_selected)
	shelf.add_child(_tree)
	var sb := GridContainer.new()
	sb.columns = 2
	shelf.add_child(sb)
	sb.add_child(_button("New vessel", func() -> void: _guard(func() -> void: _new_object("vessel")), "Start a new vessel: walls that carry what is inside"))
	sb.add_child(_button("New chunk", func() -> void: _guard(func() -> void: _new_object("chunk")), "Start a new solid ingredient: a rigid lump of one or more substances"))
	sb.add_child(_button("New fixture", func() -> void: _guard(func() -> void: _new_object("fixture")), "Start a new piece of furniture for the workshop, with parts behind and in front of the simulation"))
	sb.add_child(_button("Duplicate", _duplicate, "Copy this object (save to keep the copy)"))
	sb.add_child(_button("Delete", _ask_delete, "Delete this object's file"))

	# Center: tools above the canvas.
	var center := VBoxContainer.new()
	center.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	body.add_child(center)
	var bar := HFlowContainer.new() # wraps in narrow windows
	center.add_child(bar)
	var group := ButtonGroup.new()
	for i in TOOL_INFO.size():
		var b := _button("%s  %s" % [TOOL_INFO[i][0], TOOL_INFO[i][1]], func() -> void: _set_tool(i), TOOL_INFO[i][2])
		b.toggle_mode = true
		b.button_group = group
		bar.add_child(b)
		_tool_btns.append(b)
	for l in LAYERS:
		var k: String = l[0]
		var b := _button(l[1], func() -> void: _set_layer(k), l[2])
		b.toggle_mode = true
		bar.add_child(b)
		_layer_btns[k] = b
	bar.add_child(VSeparator.new())
	_shape_btn = _button("● Round  T", func() -> void:
		brush.toggle_shape()
		_sync_bar(), "Brush shape, round or square (T). Wheel: size; size 0 is one cell.")
	bar.add_child(_shape_btn)
	_mirror_btn = _button("Mirror  X", func() -> void:
		mirror = not mirror
		_sync_bar(), "Paint both halves at once, mirrored left to right (X)")
	_mirror_btn.toggle_mode = true
	bar.add_child(_mirror_btn)
	_grid_btn = _button("Grid  G", func() -> void:
		show_grid = not show_grid
		_sync_bar(), "Cell grid lines when zoomed in (G)")
	_grid_btn.toggle_mode = true
	bar.add_child(_grid_btn)
	bar.add_child(_button("Fit", _fit_view, "Zoom to fit the object and its references (Home)"))
	_ref_menu = MenuButton.new()
	_ref_menu.text = "Compare ▾"
	_ref_menu.tooltip_text = "Show other objects beside this one, at the same scale and on the same floor line.\nDouble-click a reference to edit it; right-click one to put it away."
	_ref_menu.about_to_popup.connect(_fill_ref_menu)
	_ref_menu.get_popup().index_pressed.connect(_on_ref_menu)
	bar.add_child(_ref_menu)
	_zoom_label = Label.new()
	bar.add_child(_zoom_label)

	_canvas = Control.new()
	_canvas.clip_contents = true
	_canvas.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_canvas.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_canvas.mouse_filter = Control.MOUSE_FILTER_STOP
	_canvas.gui_input.connect(_canvas_input)
	_canvas.resized.connect(func() -> void:
		if _need_fit or _auto_fit:
			_fit_view()
		_place_view())
	visibility_changed.connect(func() -> void:
		if _need_fit and is_visible_in_tree():
			_fit_view.call_deferred())
	center.add_child(_canvas)
	var canvas_bg := ColorRect.new()
	canvas_bg.color = Color(0.05, 0.045, 0.045)
	canvas_bg.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	canvas_bg.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_canvas.add_child(canvas_bg)
	_view = TextureRect.new()
	_view.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_view.stretch_mode = TextureRect.STRETCH_SCALE
	_view.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	_view.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_shader = ShaderMaterial.new()
	_shader.shader = load("res://shaders/cells.gdshader")
	_shader.set_shader_parameter("world_width", 0)
	_shader.set_shader_parameter("use_essences", false)
	_view.material = _shader
	_add_layer_view("back")
	_canvas.add_child(_view)
	for k in ["front", "clamped", "corked"]:
		_add_layer_view(k)
	_ref_view = TextureRect.new()
	_ref_view.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_ref_view.stretch_mode = TextureRect.STRETCH_SCALE
	_ref_view.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	_ref_view.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_ref_shader = ShaderMaterial.new()
	_ref_shader.shader = _shader.shader
	_ref_shader.set_shader_parameter("world_width", 0)
	_ref_shader.set_shader_parameter("use_essences", false)
	_ref_view.material = _ref_shader
	_ref_view.visible = false
	_canvas.add_child(_ref_view)
	_overlay = Control.new()
	_overlay.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	_overlay.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_overlay.draw.connect(_draw_overlay)
	_canvas.add_child(_overlay)
	var help := Label.new()
	help.text = "LMB paint   RMB erase   MMB drag pan, click pick   wheel brush size   Ctrl+wheel zoom   Shift straight   Ctrl+Z / Ctrl+Y undo   Ctrl+S save   References: double-click edit, right-click remove"
	help.add_theme_font_size_override("font_size", 12)
	help.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	help.custom_minimum_size.x = 200
	help.add_theme_color_override("font_color", Color(1, 1, 1, 0.6))
	center.add_child(help)
	_status = Label.new()
	center.add_child(_status)

	# Inspector.
	var scroll := ScrollContainer.new()
	scroll.custom_minimum_size.x = INSPECTOR_W
	scroll.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
	body.add_child(scroll)
	var ins := VBoxContainer.new()
	ins.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	scroll.add_child(ins)
	_name_edit = LineEdit.new()
	_name_edit.placeholder_text = "Name"
	_name_edit.text_changed.connect(func(t: String) -> void:
		obj.name = t
		_set_dirty())
	ins.add_child(_row("Name", _name_edit))
	var cat_row := HBoxContainer.new()
	_cat_edit = LineEdit.new()
	_cat_edit.placeholder_text = "glassware, ingredients..."
	_cat_edit.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_cat_edit.tooltip_text = "The palette groups objects by category; on disk it is the folder in data/objects"
	_cat_edit.text_changed.connect(func(t: String) -> void:
		obj.category = t
		_set_dirty())
	cat_row.add_child(_cat_edit)
	_cat_menu = MenuButton.new()
	_cat_menu.text = "▾"
	_cat_menu.tooltip_text = "Pick an existing category"
	_cat_menu.about_to_popup.connect(_fill_cat_menu)
	_cat_menu.get_popup().index_pressed.connect(func(i: int) -> void:
		_cat_edit.text = _cat_menu.get_popup().get_item_text(i)
		obj.category = _cat_edit.text
		_set_dirty())
	cat_row.add_child(_cat_menu)
	ins.add_child(_row("Category", cat_row))
	_kind_opt = OptionButton.new()
	_kind_opt.add_item("Vessel")
	_kind_opt.add_item("Chunk")
	_kind_opt.add_item("Fixture")
	_kind_opt.focus_mode = Control.FOCUS_NONE
	_kind_opt.item_selected.connect(func(i: int) -> void:
		_change_kind(Objects.KINDS[i]))
	ins.add_child(_row("Kind", _kind_opt))
	_kind_note = _note("")
	ins.add_child(_kind_note)
	_size_label = _note("")
	ins.add_child(_size_label)
	_clamp_check = CheckBox.new()
	_clamp_check.focus_mode = Control.FOCUS_NONE
	_clamp_check.toggled.connect(_set_clamp)
	ins.add_child(_clamp_check)
	_clamp_note = _note("")
	ins.add_child(_clamp_note)
	_fit_box = VBoxContainer.new()
	ins.add_child(_fit_box)
	var btns := HBoxContainer.new()
	ins.add_child(btns)
	_save_btn = _button("Save", _save, "Write data/objects/<category>/<name>.toml (Ctrl+S)")
	btns.add_child(_save_btn)
	btns.add_child(_button("Revert", func() -> void: _guard(_revert), "Back to the saved file"))
	_try_btn = _button("Try in sandbox", _try, "Save, then place it: in the sandbox (F1), or in the workshop editor (F4) for a fixture")
	btns.add_child(_try_btn)

	ins.add_child(HSeparator.new())
	var subs_title := Label.new()
	subs_title.text = "Made of"
	ins.add_child(subs_title)
	ins.add_child(_note("Replace swaps every cell of one substance for another: for substances that were deleted, renamed or changed."))
	_subs_box = VBoxContainer.new()
	ins.add_child(_subs_box)

	ins.add_child(HSeparator.new())
	var paint_title := Label.new()
	paint_title.text = "Paint with"
	ins.add_child(paint_title)
	_paint_list = ItemList.new()
	_paint_list.custom_minimum_size.y = 260
	_paint_list.fixed_icon_size = Vector2i(16, 16)
	_paint_list.focus_mode = Control.FOCUS_NONE
	_paint_list.item_selected.connect(func(i: int) -> void: _pick_paint(_paint_values[i]))
	ins.add_child(_paint_list)

	_confirm = ConfirmationDialog.new()
	_confirm.confirmed.connect(func() -> void:
		if _confirm_action.is_valid():
			_confirm_action.call())
	add_child(_confirm)
	_sync_bar()


func _add_layer_view(k: String) -> void:
	var v := TextureRect.new()
	v.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	v.stretch_mode = TextureRect.STRETCH_SCALE
	v.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	v.mouse_filter = Control.MOUSE_FILTER_IGNORE
	var m := ShaderMaterial.new()
	m.shader = _shader.shader
	m.set_shader_parameter("see_through", true)
	v.material = m
	v.visible = false
	_canvas.add_child(v)
	var cells := CellLayer.new()
	cells.create(CANVAS.fixture.x, CANVAS.fixture.y)
	_around[k] = {view = v, shader = m, cells = cells}


func _button(text: String, cb: Callable, tip: String = "") -> Button:
	var b := Button.new()
	b.text = text
	b.tooltip_text = tip
	b.focus_mode = Control.FOCUS_NONE
	b.pressed.connect(cb)
	return b


func _row(label: String, field: Control) -> HBoxContainer:
	var row := HBoxContainer.new()
	var l := Label.new()
	l.text = label
	l.custom_minimum_size.x = 76
	row.add_child(l)
	field.size_flags_horizontal = Control.SIZE_EXPAND_FILL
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


func _sync_bar() -> void:
	for i in _tool_btns.size():
		_tool_btns[i].set_pressed_no_signal(i == tool)
	_shape_btn.text = ("■ Square" if brush.shape == Brush.Shape.SQUARE else "● Round") + "  T"
	_mirror_btn.set_pressed_no_signal(mirror)
	_grid_btn.set_pressed_no_signal(show_grid)
	_tool_btns[Tool.POINTS].visible = _has_points()
	_tool_btns[Tool.FITTINGS].visible = obj.get("kind", "") == "fixture"
	var mine := _my_layers()
	for l in LAYERS:
		var b: Button = _layer_btns[l[0]]
		b.visible = l[0] in mine
		b.text = "%s  %d" % ["Object" if l[0] == "grid" and obj.get("kind", "") != "fixture" else l[1], mine.find(l[0]) + 1]
		b.set_pressed_no_signal(l[0] == layer)
	_zoom_label.text = "  x%d   brush %d" % [ZOOMS[zoom], brush.radius]


## The layers of the object's kind, in the order of the buttons and keys.
func _my_layers() -> Array:
	var kind := str(obj.get("kind", "chunk"))
	return ["back", "grid", "front"] if kind == "fixture" else ["grid"] + Objects.KIND_LAYERS[kind]


## A clamp can hold it, so it has connection points.
func _has_points() -> bool:
	return obj.get("clamp", false) and obj.get("kind", "") != "fixture"


func _set_clamp(on: bool) -> void:
	if on == bool(obj.get("clamp", false)):
		return
	_push_undo()
	obj.clamp = on
	if not on and tool == Tool.POINTS:
		tool = Tool.BRUSH
	elif on and _has_points() and obj.points.is_empty():
		tool = Tool.POINTS
		_say("Click where a clamp can take hold")
	_sync_bar()
	_set_dirty()
	_overlay.queue_redraw()


## Adds a connection point at the cell, or removes the one nearest to it.
func _edit_point(cell: Vector2i, remove: bool) -> void:
	var cells: Array[Vector2i] = [cell]
	if mirror and cell.x != CW - 1 - cell.x:
		cells.append(Vector2i(CW - 1 - cell.x, cell.y))
	for c in cells:
		if remove:
			var best := -1
			for i in obj.points.size():
				var d := Vector2(obj.points[i] - c).length()
				if d <= 2.5 and (best < 0 or d < Vector2(obj.points[best] - c).length()):
					best = i
			if best >= 0:
				obj.points.remove_at(best)
		elif c.x >= 0 and c.y >= 0 and c.x < CW and c.y < CH and not obj.points.has(c):
			obj.points.append(c)
	_set_dirty()
	_overlay.queue_redraw()


func _set_tool(t: int) -> void:
	if t == Tool.POINTS and not _has_points() or t == Tool.FITTINGS and obj.kind != "fixture":
		return
	tool = t
	_drag_from = Vector2i(-1, -1)
	_sync_bar()
	if t == Tool.FITTINGS:
		_say("Add a fitting on the right first" if obj.fittings.is_empty() else _fit_hint())
	_overlay.queue_redraw()


# ------------------------------------------------------------------ fittings

func _fit_hint() -> String:
	for i in FIT_FIELDS:
		if i[0] == _fit_field:
			return i[2]
	return ""


## The fields a kind of fitting has.
func _fit_fields(kind: String) -> Array:
	return ["handle", "part"] if kind == "door" else ["handle", "part", "port"]


func _add_fitting(kind: String) -> void:
	_push_undo()
	var f := Objects.FITTING_DEFAULTS.duplicate()
	f.kind = kind
	f.handle = Vector2i(_bounds().get_center()) if _bounds().size.x > 0 else Vector2i(CW, CH) / 2
	if kind == "tap":
		if Substances.has("water"):
			f.substance = "water"
			f.id = int(Substances.get_value("water", "id"))
	elif kind == "drain":
		f.flow = 4.0
	obj.fittings.append(f)
	_fit_sel = obj.fittings.size() - 1
	_fit_field = "handle"
	_set_tool(Tool.FITTINGS)
	_fitting_changed()


func _remove_fitting(i: int) -> void:
	_push_undo()
	obj.fittings.remove_at(i)
	_fit_sel = clampi(_fit_sel, 0, maxi(0, obj.fittings.size() - 1))
	_fitting_changed()


func _edit_fitting(field: String, value: Variant) -> void:
	_push_undo()
	obj.fittings[_fit_sel][field] = value
	if field == "substance":
		obj.fittings[_fit_sel].id = int(Substances.get_value(value, "id"))
	_fitting_changed()


func _fitting_changed() -> void:
	_set_dirty()
	_fill_fittings()
	_overlay.queue_redraw()


## Puts what the tool places at a click or a dragged box, and goes on to the next.
func _place_fitting(box: Rect2i) -> void:
	if _fit_sel >= obj.fittings.size():
		return
	_edit_fitting(_fit_field, box.position if _fit_field == "handle" else box)
	var fields := _fit_fields(obj.fittings[_fit_sel].kind)
	var next := fields.find(_fit_field) + 1
	if next < fields.size() and not obj.fittings[_fit_sel][fields[next]].has_area():
		_fit_field = fields[next]
		_say(_fit_hint())
		_fill_fittings()


func _fill_fittings() -> void:
	for c in _fit_box.get_children():
		c.queue_free()
	_fit_box.visible = obj.kind == "fixture"
	if obj.kind != "fixture":
		return
	_fit_sel = clampi(_fit_sel, 0, maxi(0, obj.fittings.size() - 1))
	var head := HBoxContainer.new()
	_fit_box.add_child(head)
	var l := Label.new()
	l.text = "Fittings"
	l.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	head.add_child(l)
	for k: String in Objects.FITTINGS:
		head.add_child(_button("+ " + k, _add_fitting.bind(k), Objects.FITTINGS[k]))
	if obj.fittings.is_empty():
		_fit_box.add_child(_note("Working parts: doors, taps and drains. None on this one."))
		return
	for i in obj.fittings.size():
		var f: Dictionary = obj.fittings[i]
		var row := HBoxContainer.new()
		_fit_box.add_child(row)
		var problem := Objects.fitting_problem(obj, f)
		var b := _button("%d  %s%s" % [i + 1, f.kind, "  (!)" if not problem.is_empty() else ""], func() -> void:
			_fit_sel = i
			_set_tool(Tool.FITTINGS)
			_fill_fittings(), problem if not problem.is_empty() else Objects.FITTINGS.get(f.kind, ""))
		b.toggle_mode = true
		b.set_pressed_no_signal(i == _fit_sel)
		b.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		row.add_child(b)
		row.add_child(_button("Remove", _remove_fitting.bind(i), "Take this fitting off (its drawing stays)"))
	var f: Dictionary = obj.fittings[_fit_sel]
	var problem := Objects.fitting_problem(obj, f)
	if not problem.is_empty():
		var n := _note(problem)
		n.add_theme_color_override("font_color", Color(1, 0.8, 0.4))
		_fit_box.add_child(n)
	var place := HBoxContainer.new()
	for i in FIT_FIELDS:
		if not i[0] in _fit_fields(f.kind):
			continue
		var b := _button(i[1], func() -> void:
			_fit_field = i[0]
			_set_tool(Tool.FITTINGS)
			_fill_fittings(), i[2])
		b.toggle_mode = true
		b.set_pressed_no_signal(i[0] == _fit_field)
		b.add_theme_color_override("font_color", i[3])
		b.add_theme_color_override("font_pressed_color", i[3])
		place.add_child(b)
	_fit_box.add_child(_row("Place", place))
	if f.kind == "door":
		var hinge := OptionButton.new()
		hinge.focus_mode = Control.FOCUS_NONE
		hinge.add_item("left")
		hinge.add_item("right")
		hinge.select(1 if f.hinge == "right" else 0)
		hinge.item_selected.connect(func(i: int) -> void: _edit_fitting("hinge", hinge.get_item_text(i)))
		_fit_box.add_child(_row("Hinge", hinge))
	if f.kind == "tap":
		var sub := OptionButton.new()
		sub.focus_mode = Control.FOCUS_NONE
		var now: String = Objects.resolve(f).name
		if now.is_empty():
			sub.add_item("(pick one)")
		for n in Substances.names_sorted():
			if n != "empty" and str(Substances.get_value(n, "phase")) != "solid":
				sub.add_icon_item(_icon(n), n)
				if n == now:
					sub.select(sub.item_count - 1)
		sub.item_selected.connect(func(i: int) -> void:
			if Substances.has(sub.get_item_text(i)):
				_edit_fitting("substance", sub.get_item_text(i)))
		_fit_box.add_child(_row("Gives", sub))
	if f.kind != "door":
		_fit_box.add_child(_row("Flow", _fit_number("flow", 0.1, 40.0, 0.1, "Cells per tick when fully open (60 ticks a second)")))
	_fit_box.add_child(_row("Starts", _fit_number("start", 0.0, 1.0, 0.05 if f.kind == "tap" else 1.0, "How far open it is at the start: 0 shut, 1 open")))


func _fit_number(field: String, from: float, to: float, step: float, tip: String) -> SpinBox:
	var s := SpinBox.new()
	s.min_value = from
	s.max_value = to
	s.step = step
	s.value = obj.fittings[_fit_sel][field]
	s.tooltip_text = tip
	s.value_changed.connect(func(v: float) -> void: _edit_fitting(field, v))
	return s


## The fittings over the canvas: the chosen one bright, the others faint.
func _draw_fittings(o: Vector2, z: int) -> void:
	if obj.kind != "fixture":
		return
	for i in obj.fittings.size():
		var f: Dictionary = obj.fittings[i]
		var alpha := 0.35 if tool != Tool.FITTINGS or i != _fit_sel else 1.0
		for k in FIT_FIELDS:
			if not k[0] in _fit_fields(f.kind):
				continue
			var c := Color(k[3], alpha)
			if k[0] == "handle":
				var at := o + (Vector2(f.handle) + Vector2(0.5, 0.5)) * z
				_overlay.draw_arc(at, maxf(6.0, z * 1.5), 0, TAU, 20, c, 2.0)
				_overlay.draw_circle(at, 2.0, c)
			elif f[k[0]].has_area():
				_overlay.draw_rect(Rect2(o + Vector2(f[k[0]].position) * z, Vector2(f[k[0]].size) * z), c, false, 2.0)


## Which layer to draw on.
func _set_layer(k: String) -> void:
	if not k in _my_layers():
		k = "grid"
	layer = k
	brush.end()
	_drag_from = Vector2i(-1, -1)
	if not obj.has(k):
		var g := PackedByteArray()
		g.resize(CW * CH)
		obj[k] = g
	_sync_bar()
	_tint_layers()
	_upload()


## The layer being drawn on is bright, the others fade.
func _tint_layers() -> void:
	var fixture: bool = obj.get("kind", "") == "fixture"
	_shader.set_shader_parameter("see_through", fixture)
	_shader.set_shader_parameter("layer_tint", Vector4(1, 1, 1, 1.0 if layer == "grid" else (0.45 if fixture else 0.65)))
	for k in _around:
		# How it looks clamped or corked shows only while that is drawn.
		_around[k].view.visible = k == layer or (fixture and k in _my_layers())
		_around[k].shader.set_shader_parameter("layer_tint", Vector4(1, 1, 1, 1.0 if layer == k else (0.45 if k == "back" else 0.3)))


## Another kind can have another canvas size: the drawing moves to its middle.
## Layers the new kind does not have are dropped (undo does not bring them back).
func _change_kind(kind: String) -> void:
	if kind == obj.kind:
		return
	var o := Objects.trimmed(obj)
	for k in Objects.EXTRA_LAYERS:
		if k in Objects.KIND_LAYERS[kind]:
			continue
		if o.has(k) and o[k].count(0) < o[k].size():
			_say("A %s has no %s layer: it was dropped. Revert brings it back." % [kind, k])
		o.erase(k)
	o.kind = kind
	var message := _message
	_load(o)
	_set_dirty()
	if not message.is_empty():
		_say(message)


# ------------------------------------------------------------------ objects

func _blank(kind: String) -> Dictionary:
	CW = CANVAS[kind].x
	CH = CANVAS[kind].y
	var g := PackedByteArray()
	g.resize(CW * CH)
	return {name = "", category = "", kind = kind, w = CW, h = CH, grid = g, legend = [], clamp = false,
		points = [] as Array[Vector2i], fittings = [], path = "", error = ""}


## Opens an object (from the shelf, the palette or a capture from the world).
## {} starts a new one.
func open(o: Dictionary) -> void:
	_guard(func() -> void:
		if o.is_empty():
			_new_object("vessel")
		elif int(o.get("w", 0)) == 0:
			_new_object(str(o.get("kind", "vessel")))
		elif str(o.get("path", "")).is_empty():
			_load(o)
			obj.name = _free_name(str(o.name) if not str(o.name).is_empty() else "captured " + str(o.kind))
			_name_edit.text = obj.name
			_set_dirty()
		else:
			_load(Objects.find(o.path) if not Objects.find(o.path).is_empty() else o))


func _new_object(kind: String) -> void:
	_load(_blank(kind))
	obj.name = _free_name("new " + kind)
	obj.category = {vessel = "glassware", chunk = "ingredients", fixture = "furniture"}[kind]
	_sync_fields()
	_pick_paint({vessel = "glass", chunk = "stone", fixture = "wood"}[kind])
	dirty = true
	_refresh_all()


func _free_name(base: String) -> String:
	var names := {}
	for o in Objects.objects:
		names[str(o.name)] = true
	if not names.has(base):
		return base
	var k := 2
	while names.has("%s %d" % [base, k]):
		k += 1
	return "%s %d" % [base, k]


## Puts an object on the canvas, centered.
func _load(o: Dictionary) -> void:
	var b := _blank(str(o.get("kind", "chunk")))
	b.name = str(o.get("name", ""))
	b.category = str(o.get("category", ""))
	b.path = str(o.get("path", ""))
	b.legend = (o.get("legend", []) as Array).duplicate(true)
	var w := mini(int(o.get("w", 0)), CW)
	var h := mini(int(o.get("h", 0)), CH)
	var x0 := (CW - w) / 2
	var y0 := (CH - h) / 2
	b.clamp = bool(o.get("clamp", false))
	for p: Vector2i in o.get("points", []):
		b.points.append(p + Vector2i(x0, y0))
	if b.kind == "fixture":
		for f in o.get("fittings", []):
			b.fittings.append(Objects.moved_fitting(f, Vector2i(x0, y0)))
	_fit_sel = 0
	_fit_field = "handle"
	if w > 0:
		for k in Objects.layer_keys(o):
			var src: PackedByteArray = o[k]
			var g := PackedByteArray()
			g.resize(CW * CH)
			for y in h:
				for x in w:
					g[(y + y0) * CW + x + x0] = src[y * int(o.w) + x]
			b[k] = g
	if int(o.get("w", 0)) > CW or int(o.get("h", 0)) > CH:
		_say("%s is bigger than the canvas (%d x %d): the edges were cut" % [b.name, CW, CH])
	obj = b
	layer = "grid"
	if tool == Tool.POINTS and not _has_points() or tool == Tool.FITTINGS and obj.kind != "fixture":
		tool = Tool.BRUSH
	_bounds_ok = false
	_tint_layers()
	_undo.clear()
	_redo.clear()
	dirty = false
	_sync_fields()
	var c := Objects.check(obj)
	var first := ""
	for i in obj.legend.size():
		if c.names[i] != "" and c.counts[i] > 0:
			first = c.names[i]
			break
	_pick_paint(first if not first.is_empty() else ("glass" if obj.kind == "vessel" else "stone"))
	_refresh_all()
	_refresh_refs()
	_fit_view()
	_select_in_tree()


func _sync_fields() -> void:
	_name_edit.text = obj.name
	_cat_edit.text = obj.category
	_kind_opt.select(Objects.KINDS.find(obj.kind))


func _set_dirty() -> void:
	dirty = true
	_update_status()


## Runs action now, or after asking, when there are unsaved changes.
func _guard(action: Callable) -> void:
	if not dirty:
		action.call()
		return
	_confirm_action = action
	_confirm.dialog_text = "%s has unsaved changes. Discard them?" % (obj.name if not str(obj.name).is_empty() else "This object")
	_confirm.ok_button_text = "Discard"
	_confirm.popup_centered()


func _save() -> void:
	var old: String = obj.path
	var err := Objects.save_object(obj, old)
	if not err.is_empty():
		_say("Not saved: " + err)
		return
	obj.path = Objects.path_for(obj.name, obj.category)
	# Keep the saved legend (ids filled in, unused entries dropped).
	var saved := Objects.find(obj.path)
	if not saved.is_empty():
		_load(saved)
	dirty = false
	_say("Saved " + obj.path.trim_prefix("res://"))
	_update_status()


func _revert() -> void:
	var saved := Objects.find(obj.path)
	if saved.is_empty():
		_new_object(obj.kind)
	else:
		_load(saved)


func _try() -> void:
	if dirty or str(obj.path).is_empty():
		_save()
		if dirty:
			return
	if obj.kind == "fixture":
		place_in_workshop.emit(obj.path)
	else:
		try_in_sandbox.emit(obj.path)


func _duplicate() -> void:
	var o := obj.duplicate(true)
	o.path = ""
	_load(o)
	obj.name = _free_name(str(o.name) + " copy")
	_name_edit.text = obj.name
	_set_dirty()
	_say("Copied: save to keep it")


func _ask_delete() -> void:
	if str(obj.path).is_empty():
		_new_object(obj.kind)
		return
	_confirm_action = func() -> void:
		var err := Objects.delete_object(obj.path)
		if not err.is_empty():
			_say(err)
			return
		_say("Deleted " + obj.name)
		dirty = false
		if Objects.objects.is_empty():
			_new_object("vessel")
		else:
			_load(Objects.objects[0])
	_confirm.dialog_text = "Delete %s (%s)? This removes its file." % [obj.name, obj.path.trim_prefix("res://")]
	_confirm.ok_button_text = "Delete"
	_confirm.popup_centered()


func _fill_cat_menu() -> void:
	var p := _cat_menu.get_popup()
	p.clear()
	for c in Objects.categories():
		p.add_item(c)
	for c in ["glassware", "ingredients", "tools", "furniture"]:
		if not Objects.categories().has(c):
			p.add_item(c)


func _fill_tree() -> void:
	if _tree == null:
		return
	_tree.clear()
	var root := _tree.create_item()
	var q := _search.text.strip_edges().to_lower()
	var cats := {}
	for o in Objects.objects:
		if not q.is_empty() and not str(o.name).to_lower().contains(q) and not str(o.category).to_lower().contains(q):
			continue
		if not cats.has(o.category):
			var ci := _tree.create_item(root)
			ci.set_text(0, o.category)
			ci.set_selectable(0, false)
			ci.set_custom_color(0, Color(1, 1, 1, 0.6))
			cats[o.category] = ci
		var it := _tree.create_item(cats[o.category])
		it.set_text(0, o.name)
		it.set_icon(0, Objects.thumbnail(o))
		it.set_icon_max_width(0, 28)
		it.set_metadata(0, o.path)
		var c := Objects.check(o)
		if not c.problems.is_empty():
			it.set_tooltip_text(0, "\n".join(c.problems))
			it.set_custom_color(0, Color(1, 0.45, 0.4) if c.level == Objects.Level.ERROR else Color(1, 0.8, 0.4))
	_select_in_tree()


func _select_in_tree() -> void:
	if _tree == null or _tree.get_root() == null:
		return
	var it := _tree.get_root().get_first_child()
	while it != null:
		var ch := it.get_first_child()
		while ch != null:
			if str(ch.get_metadata(0)) == str(obj.get("path", "")) and not str(obj.get("path", "")).is_empty():
				ch.select(0)
				_tree.scroll_to_item(ch)
				return
			ch = ch.get_next()
		it = it.get_next()
	_tree.deselect_all()


func _on_tree_selected() -> void:
	var it := _tree.get_selected()
	if it == null or it.get_metadata(0) == null:
		return
	var path := str(it.get_metadata(0))
	if path == str(obj.path):
		return
	_guard(func() -> void: _load(Objects.find(path)))
	if dirty:
		_select_in_tree.call_deferred() # stays on the current one until the dialog says otherwise


# ------------------------------------------------------------------ substances

func _icon(n: String) -> Texture2D:
	if _icons.has(n):
		return _icons[n]
	var img := Image.create_empty(16, 16, false, Image.FORMAT_RGBA8)
	var cols := Substances.ramp_of(n) if Substances.has(n) else ([] as Array[Color])
	for y in 16:
		for x in 16:
			if cols.is_empty():
				img.set_pixel(x, y, Color(1, 0, 1) if (x / 4 + y / 4) % 2 == 0 else Color(0.15, 0, 0.15))
			else:
				img.set_pixel(x, y, Color(cols[(x / 4 + y / 4 * 3) % cols.size()], 1.0))
	var tex := ImageTexture.create_from_image(img)
	_icons[n] = tex
	return tex


func _fill_paint_list() -> void:
	_paint_list.clear()
	_paint_values.clear()
	if obj.kind == "vessel":
		_paint_list.add_item("Inside (carries contents)")
		_paint_list.set_item_tooltip(0, "Mark where a vessel carries its contents. Leave it out and the inside is found by itself: cells with wall left, right and below.")
		_paint_list.set_item_custom_fg_color(0, Color(0.55, 0.7, 1.0))
		_paint_values.append("")
	var names := Substances.names_sorted()
	# Solids and powders first: they are what objects are made of.
	var rigid := names.filter(func(n: String) -> bool: return str(Substances.get_value(n, "phase")) in ["solid", "powder"])
	var rest := names.filter(func(n: String) -> bool: return n != "empty" and not str(Substances.get_value(n, "phase")) in ["solid", "powder"])
	for n in rigid + rest:
		var i := _paint_list.add_item(n, _icon(n))
		_paint_list.set_item_tooltip(i, str(Substances.get_value(n, "phase")))
		if n in rest:
			_paint_list.set_item_custom_fg_color(i, Color(1, 1, 1, 0.5))
		_paint_values.append(n)
	var sel := _paint_values.find("" if paint_value == Objects.INSIDE else paint_substance)
	if sel >= 0:
		_paint_list.select(sel)


## Paint with a substance ("" for a vessel's inside).
func _pick_paint(n: String) -> void:
	if n.is_empty():
		paint_value = Objects.INSIDE
	else:
		paint_substance = n
		paint_value = _legend_value(n)
	var sel := _paint_values.find(n)
	if sel >= 0:
		_paint_list.select(sel)


## The legend value of a substance in this object, adding it when new.
func _legend_value(n: String) -> int:
	for i in obj.legend.size():
		if str(obj.legend[i].substance) == n:
			return i + 1
	var c := Objects.check(obj)
	for i in obj.legend.size(): # a renamed entry that now means n
		if c.names[i] == n:
			return i + 1
	obj.legend.append({substance = n, id = int(Substances.get_value(n, "id")) if Substances.has(n) else -1})
	return obj.legend.size()


func _fill_substances() -> void:
	for c in _subs_box.get_children():
		c.queue_free()
	var c := Objects.check(obj)
	var any := false
	for i in obj.legend.size():
		if c.counts[i] == 0:
			continue
		any = true
		var e: Dictionary = obj.legend[i]
		var now: String = c.names[i]
		var row := HBoxContainer.new()
		_subs_box.add_child(row)
		var icon := TextureRect.new()
		icon.texture = _icon(now)
		icon.stretch_mode = TextureRect.STRETCH_KEEP_CENTERED
		row.add_child(icon)
		var l := Label.new()
		l.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		l.clip_text = true
		var cells := "%d cells" % c.counts[i]
		if now.is_empty():
			l.text = "⚠ %s (missing)  %s" % [e.substance, cells]
			l.add_theme_color_override("font_color", Color(1, 0.45, 0.4))
			l.tooltip_text = "%s no longer exists. Replace it with another substance, or the object cannot be placed." % e.substance
		elif now != str(e.substance):
			l.text = "%s (was %s)  %s" % [now, e.substance, cells]
			l.add_theme_color_override("font_color", Color(1, 0.8, 0.4))
			l.tooltip_text = "Found by its id after a rename. Save to write the new name."
		else:
			l.text = "%s  %s" % [now, cells]
			var phase := str(Substances.get_value(now, "phase"))
			if not phase in ["solid", "powder"] and obj.kind != "fixture":
				l.text += "  (%s!)" % phase
				l.add_theme_color_override("font_color", Color(1, 0.8, 0.4))
				l.tooltip_text = "%s is a %s: it is held rigid as part of the object" % [now, phase]
		row.add_child(l)
		var rep := OptionButton.new()
		rep.focus_mode = Control.FOCUS_NONE
		rep.fit_to_longest_item = false
		rep.custom_minimum_size.x = 104
		rep.tooltip_text = "Replace every %s cell with another substance" % (now if not now.is_empty() else str(e.substance))
		rep.add_item("Replace...")
		for n in Substances.names_sorted():
			if n != "empty" and n != now:
				rep.add_icon_item(_icon(n), n)
		rep.select(0)
		var value: int = i + 1
		rep.item_selected.connect(func(k: int) -> void:
			if k > 0:
				_replace(value, rep.get_item_text(k)))
		row.add_child(rep)
	if not any:
		_subs_box.add_child(_note("Nothing drawn yet."))


## Every cell of legend value `from` becomes substance `to`.
func _replace(from: int, to: String) -> void:
	_push_undo()
	var c := Objects.check(obj)
	var target := -1
	for i in obj.legend.size():
		if i + 1 != from and (str(obj.legend[i].substance) == to or c.names[i] == to):
			target = i + 1
			break
	var was := str(obj.legend[from - 1].substance)
	if target < 0:
		obj.legend[from - 1] = {substance = to, id = int(Substances.get_value(to, "id"))}
	else:
		for g in Objects.layer_keys(obj):
			for k in obj[g].size():
				if obj[g][k] == from:
					obj[g][k] = target
	if paint_value == from:
		paint_value = target if target > 0 else from
	_set_dirty()
	_say("Replaced %s with %s" % [was, to])
	_refresh_all()


# ------------------------------------------------------------------ drawing

func _snapshot() -> Dictionary:
	var s := {legend = obj.legend.duplicate(true), clamp = obj.clamp, points = obj.points.duplicate(),
		fittings = obj.fittings.duplicate(true)}
	for k in Objects.layer_keys(obj):
		s[k] = obj[k].duplicate()
	return s


func _push_undo() -> void:
	_undo.append(_snapshot())
	if _undo.size() > UNDO_LIMIT:
		_undo.pop_front()
	_redo.clear()


func _undo_step(from: Array, to: Array) -> void:
	if from.is_empty():
		return
	to.append(_snapshot())
	var s: Dictionary = from.pop_back()
	for k in Objects.EXTRA_LAYERS:
		obj.erase(k)
	obj.merge(s, true)
	if tool == Tool.POINTS and not _has_points():
		tool = Tool.BRUSH
	_set_layer(layer)
	_set_dirty()
	_refresh_all()


func _set_cell(x: int, y: int, v: int) -> void:
	if x < 0 or y < 0 or x >= CW or y >= CH:
		return
	_bounds_ok = false
	obj[layer][y * CW + x] = v
	_pending.append(Vector2i(x, y))
	if mirror:
		obj[layer][y * CW + (CW - 1 - x)] = v
		_pending.append(Vector2i(CW - 1 - x, y))


func _paint_cells(cells: PackedInt32Array, v: int) -> void:
	for k in range(0, cells.size(), 2):
		_set_cell(cells[k], cells[k + 1], v)


func _line_end(a: Vector2i, b: Vector2i, snap: bool) -> Vector2i:
	if not snap:
		return b
	var d := b - a
	var ax := absi(d.x)
	var ay := absi(d.y)
	if ax > ay * 2:
		return Vector2i(b.x, a.y)
	if ay > ax * 2:
		return Vector2i(a.x, b.y)
	var m := maxi(ax, ay)
	return a + Vector2i(signi(d.x) * m, signi(d.y) * m)


func _rect_cells(a: Vector2i, b: Vector2i, square: bool, outline: bool) -> Array[Vector2i]:
	if square:
		var m := maxi(absi(b.x - a.x), absi(b.y - a.y))
		b = a + Vector2i(m if b.x >= a.x else -m, m if b.y >= a.y else -m)
	var out: Array[Vector2i] = []
	for y in range(mini(a.y, b.y), maxi(a.y, b.y) + 1):
		for x in range(mini(a.x, b.x), maxi(a.x, b.x) + 1):
			if not outline or x == a.x or x == b.x or y == a.y or y == b.y:
				out.append(Vector2i(x, y))
	return out


## The cells a line or rectangle drag would paint now.
func _shape_cells(to: Vector2i) -> Array[Vector2i]:
	if tool == Tool.FITTINGS:
		return _rect_cells(_drag_from, to, false, true)
	if tool == Tool.LINE:
		return Brush.line(_drag_from, _line_end(_drag_from, to, Input.is_key_pressed(KEY_SHIFT)))
	return _rect_cells(_drag_from, to, Input.is_key_pressed(KEY_SHIFT), Input.is_key_pressed(KEY_CTRL))


func _fill(at: Vector2i, v: int) -> void:
	if at.x < 0 or at.y < 0 or at.x >= CW or at.y >= CH:
		return
	_bounds_ok = false
	var old: int = obj[layer][at.y * CW + at.x]
	if old == v:
		return
	var stack: Array[Vector2i] = [at]
	while not stack.is_empty():
		var p: Vector2i = stack.pop_back()
		if p.x < 0 or p.y < 0 or p.x >= CW or p.y >= CH or obj[layer][p.y * CW + p.x] != old:
			continue
		obj[layer][p.y * CW + p.x] = v
		stack.append(p + Vector2i.LEFT)
		stack.append(p + Vector2i.RIGHT)
		stack.append(p + Vector2i.UP)
		stack.append(p + Vector2i.DOWN)
	if mirror:
		var m := Vector2i(CW - 1 - at.x, at.y)
		if obj[layer][m.y * CW + m.x] == old:
			var keep := mirror
			mirror = false
			_fill(m, v)
			mirror = keep


func _cell_at(local: Vector2) -> Vector2i:
	return Vector2i(((local - _pan) / ZOOMS[zoom]).floor())


func _canvas_input(event: InputEvent) -> void:
	if event is InputEventMouseButton:
		var cell := _cell_at(event.position)
		if event.button_index == MOUSE_BUTTON_WHEEL_UP or event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
			if not event.pressed:
				return
			var up: bool = event.button_index == MOUSE_BUTTON_WHEEL_UP
			if event.ctrl_pressed:
				_zoom_at(event.position, 1 if up else -1)
			else:
				brush.radius = clampi(brush.radius + (1 if up else -1), 0, 40)
				_sync_bar()
			_canvas.accept_event()
			return
		if event.button_index == MOUSE_BUTTON_MIDDLE:
			if event.pressed:
				_mmb_from = event.position
				_mmb_moved = false
			else:
				if not _mmb_moved:
					_pick_at(cell)
				_mmb_from = Vector2(-1, -1)
			return
		if event.button_index != MOUSE_BUTTON_LEFT and event.button_index != MOUSE_BUTTON_RIGHT:
			return
		var ref := _ref_at(event.position)
		if ref >= 0 and event.pressed and not brush.is_stroking() and _drag_from.x < 0:
			if event.button_index == MOUSE_BUTTON_LEFT and event.double_click:
				_open_ref(ref)
			elif event.button_index == MOUSE_BUTTON_RIGHT:
				_remove_ref(ref)
			_canvas.accept_event()
			return
		var erase: bool = event.button_index == MOUSE_BUTTON_RIGHT
		var v := 0 if erase else paint_value
		if event.pressed:
			if erase and Input.is_mouse_button_pressed(MOUSE_BUTTON_LEFT) or not erase and Input.is_mouse_button_pressed(MOUSE_BUTTON_RIGHT):
				return # one button at a time
			if tool == Tool.POINTS:
				_push_undo()
				_edit_point(cell, erase)
				return
			if tool == Tool.FITTINGS:
				if erase or obj.fittings.is_empty():
					return
				if _fit_field == "handle":
					_place_fitting(Rect2i(cell, Vector2i.ONE))
				else:
					_drag_from = cell
					_drag_erase = false
				return
			if v == Objects.INSIDE and layer != "grid":
				_say("The inside is painted on the object itself: go back to its layer (1)")
				return
			if v != 0 and v != Objects.INSIDE:
				v = _legend_value(paint_substance)
				paint_value = v
			_push_undo()
			match tool:
				Tool.BRUSH:
					_stroke_erase = erase
					_paint_cells(brush.footprint(brush.begin(cell)), v)
				Tool.LINE, Tool.RECT:
					_drag_from = cell
					_drag_erase = erase
				Tool.FILL:
					_fill(cell, v)
			_set_dirty()
			_refresh_canvas()
		else:
			if tool == Tool.BRUSH:
				if brush.is_stroking():
					brush.end()
					_refresh_all()
			elif tool == Tool.FITTINGS:
				if _drag_from.x >= 0 and not erase:
					var a := Vector2i(mini(_drag_from.x, cell.x), mini(_drag_from.y, cell.y))
					var b := Vector2i(maxi(_drag_from.x, cell.x), maxi(_drag_from.y, cell.y))
					_drag_from = Vector2i(-1, -1)
					_place_fitting(Rect2i(a, b - a + Vector2i.ONE).intersection(Rect2i(0, 0, CW, CH)))
			elif _drag_from.x >= 0 and erase == _drag_erase:
				for p in _shape_cells(cell):
					_set_cell(p.x, p.y, 0 if _drag_erase else paint_value)
				_drag_from = Vector2i(-1, -1)
				_refresh_all()
	elif event is InputEventMouseMotion:
		if _mmb_from.x >= 0 and Input.is_mouse_button_pressed(MOUSE_BUTTON_MIDDLE):
			if event.position.distance_to(_mmb_from) > 3.0:
				_mmb_moved = true
			if _mmb_moved:
				_pan += event.relative
				_auto_fit = false
				_place_view()
			return
		if tool == Tool.BRUSH and brush.is_stroking():
			var centers := brush.drag(_cell_at(event.position), Input.is_key_pressed(KEY_SHIFT))
			if not centers.is_empty():
				_paint_cells(brush.footprint(centers), 0 if _stroke_erase else paint_value)
				_refresh_canvas()
		_overlay.queue_redraw()


func _pick_at(cell: Vector2i) -> void:
	if cell.x < 0 or cell.y < 0 or cell.x >= CW or cell.y >= CH:
		return
	var v: int = obj[layer][cell.y * CW + cell.x]
	if v == 0:
		return
	if v == Objects.INSIDE:
		_pick_paint("")
		return
	var n: String = Objects.check(obj).names[v - 1]
	if not n.is_empty():
		_pick_paint(n)


func _zoom_at(at: Vector2, step: int) -> void:
	_auto_fit = false
	var before: Vector2 = (at - _pan) / ZOOMS[zoom]
	zoom = clampi(zoom + step, 0, ZOOMS.size() - 1)
	_pan = (at - before * ZOOMS[zoom]).round()
	_place_view()
	_sync_bar()


func _fit_view() -> void:
	if _canvas == null or _canvas.size.x <= 0 or not is_visible_in_tree():
		_need_fit = true # when the canvas gets its size
		return
	_need_fit = false
	_auto_fit = true
	# The drawn cells (or the canvas middle, when empty), and the references.
	var bb := _bounds()
	if bb.size.x <= 0:
		bb = Rect2(Vector2(CW, CH) * 0.5 - Vector2(12, 12), Vector2(24, 24))
	_place_refs()
	if _ref_view.visible and _ref_tex != null:
		bb = bb.merge(Rect2(_ref_origin, _ref_tex.get_size()))
	var w := maxf(bb.size.x, 24.0)
	var h := maxf(bb.size.y, 24.0) + 4.0 # room for the labels
	zoom = 0
	for i in ZOOMS.size():
		if w * ZOOMS[i] <= _canvas.size.x * 0.85 and h * ZOOMS[i] <= _canvas.size.y * 0.8:
			zoom = i
	var mid := bb.get_center()
	_pan = (_canvas.size * 0.5 - mid * ZOOMS[zoom]).round()
	_place_view()
	_sync_bar()


## The box around the drawn cells, on every layer.
func _bounds() -> Rect2:
	if _bounds_ok:
		return _bounds_now
	var all := Rect2i()
	for k in Objects.layer_keys(obj):
		var g: PackedByteArray = obj[k]
		for y in CH:
			var row := g.slice(y * CW, (y + 1) * CW)
			if row.count(0) == CW:
				continue
			var x0 := 0
			while row[x0] == 0:
				x0 += 1
			var x1 := CW - 1
			while row[x1] == 0:
				x1 -= 1
			var r := Rect2i(x0, y, x1 - x0 + 1, 1)
			all = r if all.size.x == 0 else all.merge(r)
	_bounds_now = Rect2(all)
	_bounds_ok = true
	return _bounds_now


func _place_view() -> void:
	if _view == null:
		return
	_view.position = _pan
	_view.size = Vector2(CW, CH) * ZOOMS[zoom]
	for k in _around:
		_around[k].view.position = _view.position
		_around[k].view.size = _view.size
	if _ref_view.visible and _ref_tex != null:
		_ref_view.position = _pan + _ref_origin * ZOOMS[zoom]
		_ref_view.size = _ref_tex.get_size() * ZOOMS[zoom]
	_overlay.queue_redraw()


func _material_of(v: int) -> int:
	if v == 0 or v == Objects.INSIDE or v > _ids.size():
		return 0
	return maxi(0, _ids[v - 1])


## Paints the cells changed while drawing into the canvas world.
func _refresh_canvas() -> void:
	if _sim == null:
		return
	if _ids.size() != obj.legend.size(): # a new substance joined: repaint all
		_refresh_all()
		return
	for p in _pending:
		var m := _material_of(obj[layer][p.y * CW + p.x])
		if layer == "grid":
			_sim.paint(p.x, p.y, 0, m)
		else:
			_around[layer].cells.fill_rect(p.x, p.y, 1, 1, m)
	_pending.clear()
	_upload()


func _upload() -> void:
	var img := _sim.get_view_image(0, 0, CW, CH)
	if _tex == null or _tex.get_size() != Vector2(CW, CH):
		_tex = ImageTexture.create_from_image(img)
		_view.texture = _tex
	else:
		_tex.update(img)
	for k in _around:
		if _around[k].view.visible:
			_around[k].view.texture = ImageTexture.create_from_image(_around[k].cells.get_view_image(0, 0, CW, CH))
	_overlay.queue_redraw()


## Redraws the canvas world and the inspector from obj.
func _refresh_all() -> void:
	if _sim == null or obj.is_empty():
		return
	var c := Objects.check(obj)
	_sim.clear()
	_pending.clear()
	_bounds_ok = false
	_missing_value.clear()
	_ids.clear()
	for i in obj.legend.size():
		var id := _sim.find_material(c.names[i]) if c.names[i] != "" else -1
		_ids.append(id)
		if id <= 0:
			_missing_value[i + 1] = true
	var per := {} ## material id -> PackedInt32Array of x, y
	for y in CH:
		for x in CW:
			var id := _material_of(obj.grid[y * CW + x])
			if id <= 0:
				continue
			if not per.has(id):
				per[id] = PackedInt32Array()
			per[id].append(x)
			per[id].append(y)
	for id in per:
		_sim.paint_cells(per[id], id)
	for k in _around:
		_around[k].cells.clear()
		if obj.has(k):
			var mats := PackedInt32Array()
			for v in obj[k]:
				mats.append(_material_of(v))
			_around[k].cells.stamp(0, 0, CW, CH, mats)
	_tint_layers()
	_sync_bar()
	_upload()
	_place_refs()
	_fill_substances()
	_fill_paint_list()
	_fill_fittings()
	_update_status()


func _update_status() -> void:
	if _size_label == null:
		return
	var t := Objects.trimmed(obj)
	var inside := 0
	var cells := 0
	for k in Objects.layer_keys(t):
		inside += t[k].count(Objects.INSIDE)
		cells += t[k].size() - t[k].count(0) - t[k].count(Objects.INSIDE)
	_size_label.text = "%d x %d, %d cells%s" % [t.w, t.h, cells,
		("" if obj.kind != "vessel" else (", inside painted: %d cells" % inside if inside > 0 else ", inside found automatically"))]
	_kind_note.text = "Furniture for the workshop: fixed in place, no physics. Its Sim layer becomes real cells (they burn, melt and hold things up); Back and Front are only drawn. Place it in the workshop editor (F4)." \
		if obj.kind == "fixture" else "A vessel's walls carry what is inside it (pour, scoop, cork). Paint the inside for odd shapes such as a retort's neck." \
		if obj.kind == "vessel" else "A chunk is one rigid lump: a rock, a log, a block of wax. It breaks up when its substances burn, melt or dissolve."
	var fixture: bool = obj.kind == "fixture"
	_clamp_check.set_pressed_no_signal(obj.clamp)
	_clamp_check.text = "Clamps can be fixed to it" if fixture else "Can be clamped"
	_clamp_check.tooltip_text = "Clamps hold on to the cells of its Back layer: a stand's rod, a lattice" if fixture \
		else "Brought to a stand, it can be clamped there by one of its connection points"
	_clamp_note.visible = obj.clamp
	var n: int = obj.points.size()
	_clamp_note.text = "Clamps hold on to its Back layer." if fixture \
		else "%s: mark where a clamp can hold it with the Points tool (C). Draw on the Clamped layer what shows only while it hangs there." % [
			"No connection points yet" if n == 0 else ("1 connection point" if n == 1 else "%d connection points" % n)]
	_save_btn.text = "Save*" if dirty else "Save"
	_try_btn.text = "Place in workshop" if obj.kind == "fixture" else "Try in sandbox"
	var where := ("data/objects/%s/%s.toml" % [Objects.slug(obj.category), Objects.slug(obj.name)])
	_status.text = (_message + "   " if not _message.is_empty() else "") + (where + (" (unsaved)" if dirty else ""))


func _say(text: String) -> void:
	_message = text
	_message_time = 6.0
	_update_status()


func _process(delta: float) -> void:
	if _message_time > 0.0:
		_message_time -= delta
		if _message_time <= 0.0:
			_message = ""
			_update_status()
	_shader.set_shader_parameter("time", Time.get_ticks_msec() / 1000.0)


func _draw_overlay() -> void:
	var z: int = ZOOMS[zoom]
	var o := _pan
	var area := Rect2(o, Vector2(CW, CH) * z)
	_overlay.draw_rect(area.grow(1), Color(1, 1, 1, 0.15), false, 1.0)
	# The visible cells only.
	var vx0 := maxi(0, int(-o.x / z))
	var vy0 := maxi(0, int(-o.y / z))
	var vx1 := mini(CW, int((_canvas.size.x - o.x) / z) + 1)
	var vy1 := mini(CH, int((_canvas.size.y - o.y) / z) + 1)
	var marks: bool = obj.kind == "vessel" or not _missing_value.is_empty()
	for y in range(vy0, vy1 if marks else vy0):
		for x in range(vx0, vx1):
			var v: int = obj[layer][y * CW + x]
			if v == Objects.INSIDE:
				_overlay.draw_rect(Rect2(o + Vector2(x, y) * z, Vector2(z, z)), Color(0.3, 0.5, 1.0, 0.35), true)
			elif _missing_value.has(v):
				_overlay.draw_rect(Rect2(o + Vector2(x, y) * z, Vector2(z, z)),
					Color(1, 0, 1, 0.85) if (x + y) % 2 == 0 else Color(0.25, 0, 0.25, 0.85), true)
	if show_grid and z >= 6:
		var gc := Color(1, 1, 1, 0.07)
		for x in range(vx0, vx1 + 1):
			_overlay.draw_line(o + Vector2(x * z, vy0 * z), o + Vector2(x * z, vy1 * z), gc, 1.0)
		for y in range(vy0, vy1 + 1):
			_overlay.draw_line(o + Vector2(vx0 * z, y * z), o + Vector2(vx1 * z, y * z), gc, 1.0)
	if mirror:
		var mx := o.x + CW * 0.5 * z
		_overlay.draw_line(Vector2(mx, area.position.y), Vector2(mx, area.end.y), Color(0.5, 0.9, 1.0, 0.4), 1.0)
	var bb := _bounds()
	if bb.size.x > 0:
		_overlay.draw_rect(Rect2(o + bb.position * z, bb.size * z).grow(2), Color(1, 0.9, 0.5, 0.35), false, 1.0)
	if _has_points():
		for p: Vector2i in obj.points:
			var at := o + (Vector2(p) + Vector2(0.5, 0.5)) * z
			var r := maxf(5.0, z * 0.9)
			var c := Color(1.0, 0.75, 0.2) if tool == Tool.POINTS else Color(1.0, 0.75, 0.2, 0.5)
			_overlay.draw_arc(at, r, 0, TAU, 20, c, 2.0)
			_overlay.draw_line(at - Vector2(r * 1.6, 0), at + Vector2(r * 1.6, 0), c, 1.0)
			_overlay.draw_line(at - Vector2(0, r * 1.6), at + Vector2(0, r * 1.6), c, 1.0)
	_draw_fittings(o, z)
	_draw_refs()
	if not _canvas.get_global_rect().has_point(get_viewport().get_mouse_position()):
		return
	var mouse := _cell_at(_canvas.get_local_mouse_position())
	var col := Color(1, 1, 1, 0.35)
	if _drag_from.x >= 0 and tool in [Tool.LINE, Tool.RECT, Tool.FITTINGS]:
		for p in _shape_cells(mouse):
			_overlay.draw_rect(Rect2(o + Vector2(p) * z, Vector2(z, z)), col, true)
			if mirror and tool != Tool.FITTINGS:
				_overlay.draw_rect(Rect2(o + Vector2(CW - 1 - p.x, p.y) * z, Vector2(z, z)), col, true)
		return
	if tool == Tool.BRUSH:
		var c := brush.constrain(mouse, Input.is_key_pressed(KEY_SHIFT)) if brush.is_stroking() else mouse
		for d in brush.offsets():
			_overlay.draw_rect(Rect2(o + Vector2(c + d) * z, Vector2(z, z)), Color(1, 1, 1, 0.1), true)
		var guide := brush.lock_guide()
		if not guide.is_empty() and guide[1] != 0:
			var a: Vector2i = guide[0]
			var gcol := Color(0.5, 0.9, 1.0, 0.5)
			if guide[1] == 1:
				_overlay.draw_line(Vector2(area.position.x, o.y + (a.y + 0.5) * z), Vector2(area.end.x, o.y + (a.y + 0.5) * z), gcol, 1.0)
			else:
				_overlay.draw_line(Vector2(o.x + (a.x + 0.5) * z, area.position.y), Vector2(o.x + (a.x + 0.5) * z, area.end.y), gcol, 1.0)
	else:
		_overlay.draw_rect(Rect2(o + Vector2(mouse) * z, Vector2(z, z)), Color(1, 1, 1, 0.8), false, 1.0)


func _unhandled_input(event: InputEvent) -> void:
	if not visible or not (event is InputEventKey and event.pressed and not event.echo):
		return
	if get_viewport().gui_get_focus_owner() is LineEdit:
		return
	var handled := true
	match event.physical_keycode:
		KEY_Z when event.ctrl_pressed and event.shift_pressed:
			_undo_step(_redo, _undo)
		KEY_Z when event.ctrl_pressed:
			_undo_step(_undo, _redo)
		KEY_Y when event.ctrl_pressed:
			_undo_step(_redo, _undo)
		KEY_S when event.ctrl_pressed:
			_save()
		KEY_1, KEY_2, KEY_3:
			var mine := _my_layers()
			if event.physical_keycode - KEY_1 < mine.size():
				_set_layer(mine[event.physical_keycode - KEY_1])
		KEY_B:
			_set_tool(Tool.BRUSH)
		KEY_L:
			_set_tool(Tool.LINE)
		KEY_R:
			_set_tool(Tool.RECT)
		KEY_F:
			_set_tool(Tool.FILL)
		KEY_C when not event.ctrl_pressed:
			_set_tool(Tool.FITTINGS if obj.kind == "fixture" else Tool.POINTS)
		KEY_T:
			brush.toggle_shape()
			_sync_bar()
		KEY_X:
			mirror = not mirror
			_sync_bar()
		KEY_G:
			show_grid = not show_grid
			_sync_bar()
		KEY_HOME:
			_fit_view()
		_:
			handled = false
	if handled:
		_overlay.queue_redraw()
		get_viewport().set_input_as_handled()


## For the Devkit's GIF recording: the canvas.
func capture_rect() -> Rect2:
	return _canvas.get_global_rect()


func capture_cell_px() -> int:
	return ZOOMS[zoom]


func capture_layers() -> Array:
	return [{view = _view, sim = _sim, origin = Vector2i.ZERO, wrap = 0}]


# ------------------------------------------------------------------ references

var _ref_menu_paths: Array[String] = []


func _fill_ref_menu() -> void:
	var p := _ref_menu.get_popup()
	p.clear()
	_ref_menu_paths.clear()
	var cat := ""
	for o in Objects.objects:
		if o.path == obj.path or _refs.has(o.path):
			continue
		if o.category != cat:
			cat = o.category
			p.add_separator(cat)
		p.add_item("%s   %d x %d" % [o.name, o.w, o.h], _ref_menu_paths.size())
		_ref_menu_paths.append(o.path)
	if not _refs.is_empty():
		p.add_separator()
		p.add_item("Remove all references", 9999)
	if _ref_menu_paths.is_empty() and _refs.is_empty():
		p.add_item("(no other objects yet)", -1)
		p.set_item_disabled(p.item_count - 1, true)


func _on_ref_menu(index: int) -> void:
	var id := _ref_menu.get_popup().get_item_id(index)
	if id == 9999:
		_refs.clear()
	elif id >= 0 and id < _ref_menu_paths.size():
		if _refs.size() >= REF_MAX:
			_refs.pop_front()
		_refs.append(_ref_menu_paths[id])
	_refresh_refs()
	_fit_view()


## Paints the references, bottoms in line, into a strip world of their own.
func _refresh_refs() -> void:
	if _ref_view == null:
		return
	_refs = _refs.filter(func(path: String) -> bool: return path != obj.get("path", "") and not Objects.find(path).is_empty())
	_ref_boxes.clear()
	if _refs.is_empty():
		_ref_view.visible = false
		_overlay.queue_redraw()
		return
	var w := 0
	var h := 1
	for path in _refs:
		var o := Objects.find(path)
		w += o.w + (REF_GAP if w > 0 else 0)
		h = maxi(h, o.h)
	if _ref_sim == null or _ref_sim.get_width() < w or _ref_sim.get_height() < h:
		_ref_sim = SimWorld.new()
		_ref_sim.create(maxi(w, 128), maxi(h, 64), 1)
		Substances.attach(_ref_sim)
	else:
		_ref_sim.clear()
	var x := 0
	for path in _refs:
		var o := Objects.find(path)
		var names: Array = Objects.check(o).names
		var y0: int = h - o.h
		var per := {}
		for yy in o.h:
			for xx in o.w:
				var v: int = o.grid[yy * o.w + xx]
				if v == 0 or v == Objects.INSIDE or names[v - 1] == "":
					continue
				var id := _ref_sim.find_material(names[v - 1])
				if id <= 0:
					continue
				if not per.has(id):
					per[id] = PackedInt32Array()
				per[id].append(x + xx)
				per[id].append(y0 + yy)
		for id in per:
			_ref_sim.paint_cells(per[id], id)
		_ref_boxes.append({path = path, name = o.name, rect = Rect2i(x, y0, o.w, o.h)})
		x += o.w + REF_GAP
	var img := _ref_sim.get_view_image(0, 0, w, h)
	if _ref_tex == null or _ref_tex.get_size() != Vector2(w, h):
		_ref_tex = ImageTexture.create_from_image(img)
		_ref_view.texture = _ref_tex
	else:
		_ref_tex.update(img)
	_ref_view.visible = true
	_place_refs()


## The strip stands to the right of what is drawn, on its floor line.
func _place_refs() -> void:
	if _ref_tex == null or not _ref_view.visible:
		return
	var bb := _bounds()
	if bb.size.x <= 0:
		bb = Rect2(Vector2(CW, CH) * 0.5, Vector2.ZERO)
	_ref_origin = Vector2(bb.end.x + REF_GAP, bb.end.y - _ref_tex.get_height())
	_place_view()


## The reference under a point on the canvas, or -1.
func _ref_at(local: Vector2) -> int:
	if not _ref_view.visible:
		return -1
	var c: Vector2 = (local - _pan) / ZOOMS[zoom] - _ref_origin
	for i in _ref_boxes.size():
		var r: Rect2i = _ref_boxes[i].rect
		if Rect2(r).grow(1).has_point(c):
			return i
	return -1


## Edits a reference; the object that was open joins the references in its place.
func _open_ref(i: int) -> void:
	var path: String = _ref_boxes[i].path
	var was: String = obj.get("path", "")
	_guard(func() -> void:
		var k := _refs.find(path)
		if k >= 0:
			if was.is_empty():
				_refs.remove_at(k)
			else:
				_refs[k] = was
		_load(Objects.find(path)))


func _remove_ref(i: int) -> void:
	_refs.erase(_ref_boxes[i].path)
	_refresh_refs()


func _draw_refs() -> void:
	if not _ref_view.visible:
		return
	var z: int = ZOOMS[zoom]
	var font := get_theme_default_font()
	var bb := _bounds()
	var left := bb.position.x if bb.size.x > 0 else _ref_origin.x
	var floor_y := _pan.y + (_ref_origin.y + _ref_tex.get_height()) * z
	var right := _pan.x + (_ref_origin.x + _ref_tex.get_width()) * z
	_overlay.draw_line(Vector2(_pan.x + left * z - 8, floor_y), Vector2(right + 8, floor_y), Color(1, 0.9, 0.5, 0.35), 1.0)
	var hover := _ref_at(_canvas.get_local_mouse_position())
	for i in _ref_boxes.size():
		var r: Rect2i = _ref_boxes[i].rect
		var rect := Rect2(_pan + (_ref_origin + Vector2(r.position)) * z, Vector2(r.size) * z)
		_overlay.draw_rect(rect.grow(2), Color(0.6, 0.8, 1.0, 0.5 if i == hover else 0.18), false, 1.0)
		_overlay.draw_string(font, rect.position + Vector2(0, -6), "%s  %d x %d" % [_ref_boxes[i].name, r.size.x, r.size.y],
			HORIZONTAL_ALIGNMENT_LEFT, -1, 12, Color(0.75, 0.85, 1.0, 0.85))
	if bb.size.x > 0:
		var orect := Rect2(_pan + bb.position * z, bb.size * z)
		_overlay.draw_string(font, orect.position + Vector2(0, -6), "%d x %d" % [int(bb.size.x), int(bb.size.y)],
			HORIZONTAL_ALIGNMENT_LEFT, -1, 12, Color(1, 0.9, 0.5, 0.85))
