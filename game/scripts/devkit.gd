extends Control
## The Devkit: one app for every dev tool. The sandbox ring is workspace F1,
## the substance designer F2. More tools join as workspaces here (vessels,
## reactions, the assay bench) rather than as separate scenes, so they share
## one substance library, one set of controls and one place to switch.

var sandbox: Control
var designer: Designer
var _tabs: Array[Button] = []
var _current := -1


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

	var bar := HBoxContainer.new()
	bar.set_anchors_and_offsets_preset(Control.PRESET_CENTER_TOP)
	bar.offset_top = 6
	bar.grow_horizontal = Control.GROW_DIRECTION_BOTH
	add_child(bar)
	var group := ButtonGroup.new()
	for t in ["F1  Sandbox", "F2  Substances"]:
		var b := Button.new()
		b.text = t
		b.toggle_mode = true
		b.button_group = group
		b.focus_mode = Control.FOCUS_NONE
		var i := _tabs.size()
		b.pressed.connect(func() -> void: show_workspace(i))
		bar.add_child(b)
		_tabs.append(b)
	show_workspace(0)


func show_workspace(i: int) -> void:
	if i == _current:
		return
	_current = i
	var spaces: Array[Control] = [sandbox, designer]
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
