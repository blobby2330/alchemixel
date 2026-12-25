extends Control
## The Devkit: one app for every dev tool. The sandbox ring is workspace F1,
## the substance designer F2, the object editor F3, the workshop editor F4.
## More tools join as workspaces here (the assay bench) rather than as separate
## scenes, so they share one substance library, one set of controls and one
## place to switch.

var sandbox: Control
var designer: Designer
var object_editor: ObjectEditor
var workshop_editor: Control
var _tabs: Array[Button] = []
var _current := -1

## F9 records the active workspace's view (the sandbox, or the bench) to an
## animated GIF in game/recordings/: for bug reports and showing substances.
const REC_DIR := "res://recordings"
const REC_DELAY_CS := 4 ## 25 frames a second
const REC_MAX_SECONDS := 20.0
var _rec: GifRecorder
var _rec_rect := Rect2()
var _rec_time := 0.0
var _rec_accum := 0.0
var _rec_label: LinkButton
var _rec_message_time := 0.0
var _rec_view: SubViewport ## renders the recorded rect on its own, to read back
var _rec_blank := 0 ## frames that came out one flat color
var _rec_cell_px := 1
var _rec_layers: Array = [] ## the workspace's capture_layers(), each with its rect in cells
var _rec_cpu := false ## color frames on the CPU (the GPU picture came back blank)
var _rec_flat := 0 ## GPU frames in a row that were flat while the world was not
var _bar: Control
var _title := ""


func _ready() -> void:
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	sandbox = preload("res://scenes/sandbox.tscn").instantiate()
	add_child(sandbox)
	designer = Designer.new()
	add_child(designer)
	designer.send_to_sandbox.connect(func(n: String) -> void:
		sandbox.select_material(n)
		show_workspace(0))
	Substances.show_requested.connect(func(_n: String) -> void: show_workspace(1))
	object_editor = ObjectEditor.new()
	add_child(object_editor)
	sandbox.edit_object_requested.connect(func(o: Dictionary) -> void:
		object_editor.open(o)
		show_workspace(2))
	object_editor.try_in_sandbox.connect(func(path: String) -> void:
		sandbox.select_object(path)
		show_workspace(0))

	workshop_editor = preload("res://scripts/workshop_editor.gd").new()
	add_child(workshop_editor)
	workshop_editor.edit_object_requested.connect(func(o: Dictionary) -> void:
		object_editor.open(o)
		show_workspace(2))
	object_editor.place_in_workshop.connect(func(path: String) -> void:
		show_workspace(3)
		workshop_editor.place_object(path))
	workshop_editor.go_to_sandbox.connect(func(x: float) -> void:
		sandbox.look_at_x(x)
		show_workspace(0))

	var bar := HBoxContainer.new()
	bar.set_anchors_and_offsets_preset(Control.PRESET_CENTER_TOP)
	bar.offset_top = 6
	bar.grow_horizontal = Control.GROW_DIRECTION_BOTH
	add_child(bar)
	var group := ButtonGroup.new()
	for t in ["F1  Sandbox", "F2  Substances", "F3  Objects", "F4  Workshop"]:
		var b := Button.new()
		b.text = t
		b.toggle_mode = true
		b.button_group = group
		b.focus_mode = Control.FOCUS_NONE
		var i := _tabs.size()
		b.pressed.connect(func() -> void: show_workspace(i))
		bar.add_child(b)
		_tabs.append(b)
	_rec_label = LinkButton.new()
	_rec_label.focus_mode = Control.FOCUS_NONE
	_rec_label.underline = LinkButton.UNDERLINE_MODE_ON_HOVER
	_rec_label.tooltip_text = "Open the recordings folder"
	_rec_label.text = ""
	_rec_label.pressed.connect(func() -> void: OS.shell_open(ProjectSettings.globalize_path(REC_DIR)))
	var rec_btn := Button.new()
	rec_btn.text = "F9  Record GIF"
	rec_btn.focus_mode = Control.FOCUS_NONE
	rec_btn.tooltip_text = "Record the sandbox view, or the test bench, to an animated GIF in game/recordings (F9 again to stop; at most 20 s)"
	rec_btn.pressed.connect(toggle_recording)
	bar.add_child(rec_btn)
	bar.add_child(_rec_label)
	_bar = bar

	show_workspace(0)


func show_workspace(i: int) -> void:
	if i == _current:
		return
	if _rec != null:
		stop_recording()
	_current = i
	var spaces: Array[Control] = [sandbox, designer, object_editor, workshop_editor]
	for k in spaces.size():
		var on := k == i
		spaces[k].visible = on
		spaces[k].process_mode = Node.PROCESS_MODE_INHERIT if on else Node.PROCESS_MODE_DISABLED
	_tabs[i].button_pressed = true


func _input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and not event.echo:
		match event.physical_keycode:
			KEY_F1:
				show_workspace(0)
				get_viewport().set_input_as_handled()
			KEY_F2:
				show_workspace(1)
				get_viewport().set_input_as_handled()
			KEY_F3:
				show_workspace(2)
				get_viewport().set_input_as_handled()
			KEY_F4:
				show_workspace(3)
				get_viewport().set_input_as_handled()
			KEY_F9:
				toggle_recording()
				get_viewport().set_input_as_handled()


# ------------------------------------------------------------------ recording

## True if a few spread-out pixels are all the same color (a blank capture).
static func _is_flat(img: Image) -> bool:
	var w := img.get_width()
	var h := img.get_height()
	var c0 := img.get_pixel(0, 0)
	for k in range(1, 17):
		if not img.get_pixel((w * k * 7 / 17) % w, (h * k * 5 / 17) % h).is_equal_approx(c0):
			return false
	return true


func toggle_recording() -> void:
	if _rec == null:
		start_recording()
	else:
		stop_recording()


func _workspace() -> Control:
	return [sandbox, designer, object_editor, workshop_editor][_current]


func start_recording() -> void:
	var ws := _workspace()
	if not ws.has_method("capture_layers"):
		return
	_rec_rect = ws.capture_rect()
	_rec_cell_px = maxi(1, ws.capture_cell_px())
	var cells := Vector2i(_rec_rect.size / _rec_cell_px)
	if cells.x <= 0 or cells.y <= 0:
		return
	_rec = GifRecorder.new()
	# Small views (the bench) come out at 2 pixels per cell, big ones at 1.
	_rec.start(cells.x, cells.y, REC_DELAY_CS, 2 if cells.x <= 320 else 1)
	# Frames are drawn at one pixel per cell in a viewport of our own: the
	# workspace's views again, with the same textures and shader. Reading the
	# window back gave blank frames on Windows. If this comes out flat too
	# while the world is not, frames are colored on the CPU instead (the
	# shader's still layers, see GifRecorder.colorize).
	_rec_view = SubViewport.new()
	_rec_view.size = cells
	_rec_view.transparent_bg = false
	_rec_view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	_rec_layers = ws.capture_layers()
	for l in _rec_layers:
		var v: TextureRect = l.view
		var r := TextureRect.new()
		r.texture = v.texture
		r.material = v.material
		r.self_modulate = v.self_modulate
		r.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
		r.stretch_mode = TextureRect.STRETCH_SCALE
		r.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
		r.position = ((v.global_position - _rec_rect.position) / _rec_cell_px).round()
		r.size = (v.size / _rec_cell_px).round()
		l.rect = Rect2i(Vector2i(r.position), Vector2i(r.size))
		_rec_view.add_child(r)
	if ws.has_method("capture_extra"):
		ws.capture_extra(_rec_view)
	add_child(_rec_view)
	_rec_cpu = false
	_rec_flat = 0
	_rec_blank = 0
	_rec_time = 0.0
	_rec_accum = 0.0 # the first frame once our viewport has drawn
	if ws.has_method("set_recording"):
		ws.set_recording(true)
	# Nothing of ours over the picture: the window title shows the recording.
	_bar.visible = false
	_rec_label.visible = false
	_title = get_window().title


## The frame colored on the CPU from the worlds' cells.
func _cpu_frame() -> Image:
	var size := _rec_view.size
	var img := Image.create_empty(size.x, size.y, false, Image.FORMAT_RGBA8)
	img.fill(Color(0.02, 0.015, 0.015))
	var look := Substances.look_image
	for l in _rec_layers:
		var r: Rect2i = l.rect
		if look == null or r.size.x <= 0 or r.size.y <= 0:
			continue
		if l.has("image"): # already a picture (backdrops)
			var pic: Image = l.image.call()
			if pic != null:
				img.blend_rect(pic, Rect2i(Vector2i.ZERO, r.size), r.position)
			continue
		var sim: RefCounted = l.sim # a SimWorld or a CellLayer
		if sim == null:
			continue
		# The view's own origin may have moved since recording started (panning).
		var o: Vector2i = l.origin
		var ws := _workspace()
		if ws == sandbox:
			o = Vector2i(int(sandbox.cam_x), int(sandbox.cam_y))
		var cells: Image = sim.get_view_image(o.x, o.y, r.size.x, r.size.y)
		var col := _rec.colorize(cells, look, o.x, o.y, int(l.wrap), l.get("see_through", false), l.get("tint", Color.WHITE))
		if col != null:
			img.blend_rect(col, Rect2i(Vector2i.ZERO, r.size), r.position)
	if _workspace().has_method("capture_extra_cpu"):
		_workspace().capture_extra_cpu(img, _rec)
	return img


func stop_recording() -> void:
	if _rec == null:
		return
	var rec := _rec
	_rec = null
	var blank := _rec_blank >= rec.get_frame_count() and rec.get_frame_count() > 0
	if _rec_view != null:
		_rec_view.queue_free()
		_rec_view = null
	var ws := _workspace()
	if ws.has_method("set_recording"):
		ws.set_recording(false)
	_bar.visible = true
	_rec_label.visible = true
	get_window().title = _title
	DirAccess.make_dir_recursive_absolute(ProjectSettings.globalize_path(REC_DIR))
	var stamp := Time.get_datetime_string_from_system().replace(":", "").replace("-", "").replace("T", "-")
	var name := "%s_%s.gif" % [["sandbox", "bench", "object", "workshop"][_current], stamp]
	var path := ProjectSettings.globalize_path(REC_DIR + "/" + name)
	var err := rec.save(path)
	_rec_label.text = ("Saved game/recordings/%s (%d frames%s). Click to open the folder." % [name, rec.get_frame_count(),
		", colored on the CPU: no glow flicker or essence tints" if _rec_cpu else ""]) if err.is_empty() else "Recording failed: " + err
	if err.is_empty() and blank:
		_rec_label.text += " Every frame came out one flat color: please report this."
		push_warning("GIF recording: every frame was one flat color")
	_rec_message_time = 10.0


func _process(delta: float) -> void:
	if _rec == null:
		if _rec_message_time > 0.0:
			_rec_message_time -= delta
			if _rec_message_time <= 0.0:
				_rec_label.text = ""
		return
	_rec_time += delta
	_rec_accum += delta
	get_window().title = "● REC %.1f s (F9 to stop) - %s" % [_rec_time, _title]
	if _rec_accum >= REC_DELAY_CS / 100.0:
		_rec_accum = fmod(_rec_accum, REC_DELAY_CS / 100.0)
		var shot: Image = null
		if not _rec_cpu:
			shot = _rec_view.get_texture().get_image()
			if shot == null or shot.is_empty() or _is_flat(shot):
				# Twice in a row flat while the cells are not: the GPU picture
				# does not come back on this machine. Color on the CPU from now on.
				var cpu := _cpu_frame()
				if not _is_flat(cpu):
					_rec_flat += 1
					shot = cpu
					if _rec_flat >= 2:
						_rec_cpu = true
						push_warning("GIF recording: the GPU frames came back blank, so frames are colored on the CPU")
			else:
				_rec_flat = 0
		else:
			shot = _cpu_frame()
		if shot != null and not shot.is_empty():
			if _is_flat(shot):
				_rec_blank += 1
			_rec.add_frame(shot)
	if _rec_time >= REC_MAX_SECONDS:
		stop_recording()
