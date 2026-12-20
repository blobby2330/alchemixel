extends Control
## The Devkit: one app for every dev tool. The sandbox ring is workspace F1,
## the substance designer F2, the object editor F3. More tools join as
## workspaces here (the assay bench) rather than as separate scenes, so they
## share one substance library, one set of controls and one place to switch.

var sandbox: Control
var designer: Designer
var object_editor: ObjectEditor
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
var _rec_blank := 0 ## frames in a row that came out one flat color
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

	var bar := HBoxContainer.new()
	bar.set_anchors_and_offsets_preset(Control.PRESET_CENTER_TOP)
	bar.offset_top = 6
	bar.grow_horizontal = Control.GROW_DIRECTION_BOTH
	add_child(bar)
	var group := ButtonGroup.new()
	for t in ["F1  Sandbox", "F2  Substances", "F3  Objects"]:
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
	var spaces: Array[Control] = [sandbox, designer, object_editor]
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
	return [sandbox, designer, object_editor][_current]


func start_recording() -> void:
	var ws := _workspace()
	if not ws.has_method("capture_rect"):
		return
	_rec_rect = ws.capture_rect()
	var cell_px: int = maxi(1, ws.capture_cell_px())
	var cells := Vector2i(_rec_rect.size / cell_px)
	if cells.x <= 0 or cells.y <= 0:
		return
	_rec = GifRecorder.new()
	# Small views (the bench) come out at 2 pixels per cell, big ones at 1.
	_rec.start(cells.x, cells.y, REC_DELAY_CS, 2 if cells.x <= 320 else 1)
	# The picture comes from a viewport of our own that draws the same canvas,
	# moved so the recorded rect fills it. Reading back the window itself gave
	# blank frames on Windows (Forward+), and its own render target is the
	# path Godot supports everywhere.
	_rec_view = SubViewport.new()
	_rec_view.world_2d = get_viewport().world_2d
	_rec_view.size = Vector2i(_rec_rect.size)
	_rec_view.canvas_transform = Transform2D(0.0, -_rec_rect.position)
	_rec_view.transparent_bg = false
	_rec_view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	add_child(_rec_view)
	_rec_blank = 0
	_rec_time = 0.0
	_rec_accum = 1.0 # take the first frame at once
	if ws.has_method("set_recording"):
		ws.set_recording(true)
	# Nothing of ours over the picture: the window title shows the recording.
	_bar.visible = false
	_rec_label.visible = false
	_title = get_window().title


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
	var name := "%s_%s.gif" % ["sandbox" if ws == sandbox else "bench", stamp]
	var path := ProjectSettings.globalize_path(REC_DIR + "/" + name)
	var err := rec.save(path)
	_rec_label.text = ("Saved game/recordings/%s (%d frames). Click to open the folder." % [name, rec.get_frame_count()]) \
		if err.is_empty() else "Recording failed: " + err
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
		var shot := _rec_view.get_texture().get_image() if _rec_view != null else null
		if shot != null and not shot.is_empty():
			if _is_flat(shot):
				_rec_blank += 1
			_rec.add_frame(shot)
	if _rec_time >= REC_MAX_SECONDS:
		stop_recording()
