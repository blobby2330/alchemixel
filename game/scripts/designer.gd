class_name Designer
extends Control
## The substance designer (Devkit workspace F2): a shelf of substances on the
## left, the test bench in the middle and the inspector on the right. Every
## edit applies at once to the bench and the sandbox; Save writes the files.

signal send_to_sandbox(name: String)

const SPEEDS := [0.25, 0.5, 1.0, 2.0, 4.0]
const SHELF_W := 210
const INSPECTOR_W := 400
const EDITED := Color(1.0, 0.78, 0.3)

var selected := ""
var bench: Bench

var _shelf: VBoxContainer
var _shelf_toggle: Button
var _search: LineEdit
var _list: ItemList
var _list_names: Array = []
var _name_edit: LineEdit
var _id_label: Label
var _tabs: TabContainer
var _behavior: VBoxContainer
var _look: VBoxContainer
var _reactions: VBoxContainer
var _sound: VBoxContainer
var _sound_player: AudioStreamPlayer
var _scroll: Array[ScrollContainer] = []
var _undo_btn: Button
var _redo_btn: Button
var _save_btn: Button
var _revert_btn: Button
var _status: Label
var _message := ""
var _message_time := 0.0
var _scenario_opt: OptionButton
var _slot_b_box: HBoxContainer
var _slot_b_opt: OptionButton
var _play_btn: Button
var _speed_opt: OptionButton
var _bench_info: Label
var _swatch: SwatchCard
var _center_tabs: TabContainer
var _compare_opt: OptionButton
var _scenario_dialog: ConfirmationDialog
var _scenario_name: LineEdit
var _matrix: ReactionMatrix
var _transitions: TransitionMap
var _rows: Dictionary = {} ## field key -> dot Label (shows when edited since the last save)
var _icons: Dictionary = {} ## substance name -> swatch texture


func _ready() -> void:
	set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	_build()
	Substances.changed.connect(_on_library_changed)
	Substances.show_requested.connect(func(n: String) -> void: select(n))
	var names := Substances.names_sorted()
	select("water" if Substances.has("water") else (names[0] if not names.is_empty() else ""))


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

	# Shelf.
	var shelf_col := VBoxContainer.new()
	body.add_child(shelf_col)
	var shelf_head := HBoxContainer.new()
	shelf_col.add_child(shelf_head)
	_shelf_toggle = _button("◀", _toggle_shelf, "Collapse the shelf")
	shelf_head.add_child(_shelf_toggle)
	var shelf_title := Label.new()
	shelf_title.text = "Substances"
	shelf_head.add_child(shelf_title)
	_shelf = VBoxContainer.new()
	_shelf.custom_minimum_size.x = SHELF_W
	_shelf.size_flags_vertical = Control.SIZE_EXPAND_FILL
	shelf_col.add_child(_shelf)
	shelf_col.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_search = LineEdit.new()
	_search.placeholder_text = "Search name or tag"
	_search.clear_button_enabled = true
	_search.tooltip_text = "Matches names and tags: solid, powder, liquid, gas, flammable, glowing, essence"
	_search.text_changed.connect(func(_t: String) -> void: _fill_list())
	_shelf.add_child(_search)
	_list = ItemList.new()
	_list.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_list.fixed_icon_size = Vector2i(16, 16)
	_list.focus_mode = Control.FOCUS_NONE
	_list.item_selected.connect(func(i: int) -> void:
		_open_reaction = -1
		select(_list_names[i]))
	_shelf.add_child(_list)
	var shelf_btns := HBoxContainer.new()
	_shelf.add_child(shelf_btns)
	shelf_btns.add_child(_button("New", func() -> void: select(Substances.create("", self)), "Make a new substance"))
	shelf_btns.add_child(_button("Duplicate", _duplicate, "Copy the selected substance"))
	shelf_btns.add_child(_button("Mutate", _mutate, "Copy the selected substance with a few random changes (try it a few times)"))
	shelf_btns.add_child(_button("Delete", _delete, "Delete the selected substance (undo brings it back; nothing changes on disk until you save)"))

	# Center: bench, reaction matrix and transition map share one tab strip.
	_center_tabs = TabContainer.new()
	_center_tabs.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_center_tabs.size_flags_vertical = Control.SIZE_EXPAND_FILL
	body.add_child(_center_tabs)
	var center := VBoxContainer.new()
	center.name = "Bench"
	_center_tabs.add_child(center)
	var bench_bar := HBoxContainer.new()
	center.add_child(bench_bar)
	var bench_title := Label.new()
	bench_title.text = "Test bench"
	bench_bar.add_child(bench_title)
	_scenario_opt = OptionButton.new()
	_scenario_opt.focus_mode = Control.FOCUS_NONE
	_scenario_opt.tooltip_text = "Scenario. Scenarios live in data/scenarios: a PNG plus a few lines of TOML"
	_scenario_opt.item_selected.connect(func(i: int) -> void:
		bench.set_scenario(i)
		_sync_bench_bar())
	bench_bar.add_child(_scenario_opt)
	_slot_b_box = HBoxContainer.new()
	bench_bar.add_child(_slot_b_box)
	var with_label := Label.new()
	with_label.text = "with"
	_slot_b_box.add_child(with_label)
	_slot_b_opt = OptionButton.new()
	_slot_b_opt.focus_mode = Control.FOCUS_NONE
	_slot_b_opt.tooltip_text = "The second substance in this scenario"
	_slot_b_opt.item_selected.connect(func(i: int) -> void:
		bench.slot_b = _slot_b_opt.get_item_text(i)
		bench.restart())
	_slot_b_box.add_child(_slot_b_opt)
	var spacer := Control.new()
	spacer.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	bench_bar.add_child(spacer)
	_play_btn = _button("Pause", _toggle_play, "Play or pause the bench (Space)")
	bench_bar.add_child(_play_btn)
	bench_bar.add_child(_button("Step", func() -> void:
		bench.step_once()
		_sync_bench_bar(), "Advance one tick (.)"))
	bench_bar.add_child(_button("Restart", func() -> void: bench.restart(), "Start the scenario over (R). Same seed, so it replays the same way"))
	_speed_opt = OptionButton.new()
	_speed_opt.focus_mode = Control.FOCUS_NONE
	for s in SPEEDS:
		_speed_opt.add_item("%s×" % ("¼" if s == 0.25 else ("½" if s == 0.5 else str(int(s)))))
	_speed_opt.select(2)
	_speed_opt.tooltip_text = "Bench speed"
	_speed_opt.item_selected.connect(func(i: int) -> void: bench.speed = SPEEDS[i])
	bench_bar.add_child(_speed_opt)
	var loupe := CheckBox.new()
	loupe.text = "loupe"
	loupe.button_pressed = true
	loupe.focus_mode = Control.FOCUS_NONE
	loupe.tooltip_text = "Magnify the cells under the mouse 8x"
	loupe.toggled.connect(func(on: bool) -> void: bench.show_loupe = on)
	bench_bar.add_child(loupe)

	# Second row: comparison, probes, saving the bench as a scenario.
	var tools_bar := HBoxContainer.new()
	center.add_child(tools_bar)
	var cmp_label := Label.new()
	cmp_label.text = "Compare"
	tools_bar.add_child(cmp_label)
	_compare_opt = OptionButton.new()
	_compare_opt.focus_mode = Control.FOCUS_NONE
	_compare_opt.tooltip_text = "A/B split: run the scenario twice, one above the other.\nSaved version: B uses the substance as it is on disk, so you see what your edits change.\nA substance: B runs that one instead (a mutant, a rival). Painting goes into both."
	_compare_opt.item_selected.connect(func(i: int) -> void:
		var mode := ""
		if i == 1:
			mode = "saved"
		elif i >= 2:
			mode = _compare_opt.get_item_text(i)
		bench.set_split(mode)
		_say("" if mode.is_empty() else "B is below A. Painting goes into both."))
	tools_bar.add_child(_compare_opt)
	tools_bar.add_child(_button("Clear probes", func() -> void: bench.clear_probes(),
		"Ctrl+click the bench to pin a probe (up to 4); Ctrl+click it again to take it away.\nProbes graph temperature over the last 10 seconds, in A and B."))
	var tools_spacer := Control.new()
	tools_spacer.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	tools_bar.add_child(tools_spacer)
	tools_bar.add_child(_button("Save as scenario…", _ask_scenario_name,
		"Save the bench as it is now as a new scenario in data/scenarios. The substance under test becomes slot A."))
	_scenario_dialog = ConfirmationDialog.new()
	_scenario_dialog.title = "Save as scenario"
	var dlg_box := VBoxContainer.new()
	var dlg_label := Label.new()
	dlg_label.text = "Name for the new scenario:"
	dlg_box.add_child(dlg_label)
	_scenario_name = LineEdit.new()
	_scenario_name.custom_minimum_size.x = 280
	_scenario_name.text_submitted.connect(func(_t: String) -> void:
		_scenario_dialog.hide()
		_save_scenario())
	dlg_box.add_child(_scenario_name)
	_scenario_dialog.add_child(dlg_box)
	_scenario_dialog.confirmed.connect(_save_scenario)
	add_child(_scenario_dialog)

	bench = Bench.new()
	bench.size_flags_vertical = Control.SIZE_EXPAND_FILL
	bench.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	center.add_child(bench)
	_bench_info = Label.new()
	_bench_info.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_bench_info.add_theme_color_override("font_color", Color(1, 1, 1, 0.7))
	center.add_child(_bench_info)

	var matrix_scroll := ScrollContainer.new()
	matrix_scroll.name = "Matrix"
	_center_tabs.add_child(matrix_scroll)
	_matrix = ReactionMatrix.new()
	_matrix.tooltip_text = " " # tooltips come from _get_tooltip
	_matrix.open_reaction.connect(_on_open_reaction)
	matrix_scroll.add_child(_matrix)
	_transitions = TransitionMap.new()
	_transitions.name = "Transitions"
	_transitions.open_substance.connect(func(n: String) -> void: select(n))
	_center_tabs.add_child(_transitions)
	_center_tabs.tab_changed.connect(func(_i: int) -> void: _refresh_center())

	# Inspector.
	var insp := VBoxContainer.new()
	insp.custom_minimum_size.x = INSPECTOR_W
	body.add_child(insp)
	var head := HBoxContainer.new()
	insp.add_child(head)
	_name_edit = LineEdit.new()
	_name_edit.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_name_edit.tooltip_text = "Name. Renaming updates every reference to it (press Enter)"
	_name_edit.text_submitted.connect(func(t: String) -> void: _rename(t))
	_name_edit.focus_exited.connect(func() -> void: _rename(_name_edit.text))
	head.add_child(_name_edit)
	_id_label = Label.new()
	_id_label.tooltip_text = "Stable id: cells store this, so it never changes"
	_id_label.add_theme_color_override("font_color", Color(1, 1, 1, 0.5))
	head.add_child(_id_label)
	head.add_child(_button("Use in sandbox", func() -> void: send_to_sandbox.emit(selected), "Put this substance in the sandbox brush"))
	_swatch = SwatchCard.new()
	insp.add_child(_swatch)
	_tabs = TabContainer.new()
	_tabs.size_flags_vertical = Control.SIZE_EXPAND_FILL
	insp.add_child(_tabs)
	_behavior = _tab("Behavior")
	_look = _tab("Look")
	_reactions = _tab("Reactions")
	_sound = _tab("Sound")
	_sound_player = AudioStreamPlayer.new()
	add_child(_sound_player)

	# Footer.
	var foot := HBoxContainer.new()
	root.add_child(foot)
	_undo_btn = _button("Undo", func() -> void: Substances.undo(), "Ctrl+Z")
	_redo_btn = _button("Redo", func() -> void: Substances.redo(), "Ctrl+Shift+Z")
	_save_btn = _button("Save", _save, "Write the edited substances to data/substances (Ctrl+S)")
	_revert_btn = _button("Revert", func() -> void: Substances.revert(selected), "Put the selected substance back the way it was saved")
	for b in [_undo_btn, _redo_btn, _revert_btn, _save_btn]:
		foot.add_child(b)
	_status = Label.new()
	_status.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_status.clip_text = true
	foot.add_child(_status)

	_fill_scenarios()


func _tab(title: String) -> VBoxContainer:
	var scroll := ScrollContainer.new()
	scroll.name = title
	scroll.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
	_tabs.add_child(scroll)
	_scroll.append(scroll)
	var box := VBoxContainer.new()
	box.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	box.add_theme_constant_override("separation", 6)
	scroll.add_child(box)
	return box


func _button(text: String, cb: Callable, tip: String = "") -> Button:
	var b := Button.new()
	b.text = text
	b.focus_mode = Control.FOCUS_NONE
	b.tooltip_text = tip
	b.pressed.connect(cb)
	return b


func _toggle_shelf() -> void:
	_shelf.visible = not _shelf.visible
	_shelf_toggle.text = "◀" if _shelf.visible else "▶"
	_shelf_toggle.tooltip_text = "Collapse the shelf" if _shelf.visible else "Show the shelf"
	_shelf_toggle.get_parent().get_child(1).visible = _shelf.visible


# ------------------------------------------------------------------ selection

func select(name: String) -> void:
	if not Substances.has(name):
		return
	selected = name
	bench.slot_a = name
	_swatch.show_substance(name)
	if bench.slot_b.is_empty() or not Substances.has(bench.slot_b):
		bench.slot_b = "water" if Substances.has("water") else name
	bench.restart()
	_fill_list()
	_rebuild_inspector()
	_sync_bench_bar()
	_refresh_center()


func _on_library_changed(origin: Object) -> void:
	_icons.clear()
	if not Substances.has(selected):
		# Renamed or deleted (or undone): find a sensible neighbor.
		var names := Substances.names_sorted()
		selected = names[0] if not names.is_empty() else ""
		bench.slot_a = selected
		_swatch.show_substance(selected)
	_fill_list()
	if origin != self:
		_rebuild_inspector()
	else:
		_refresh_dots()
	_sync_bench_bar()
	_refresh_center()


func _fill_list() -> void:
	var q := _search.text.strip_edges().to_lower()
	_list.clear()
	_list_names.clear()
	for n in Substances.names_sorted():
		if not q.is_empty() and not _matches(n, q):
			continue
		var label: String = n + ("  •" if Substances.is_dirty(n) else "")
		_list.add_item(label, _icon(n))
		_list.set_item_tooltip(_list.item_count - 1, "%s  (id %d)%s" % [n, int(Substances.get_value(n, "id")),
			"\nunsaved edits" if Substances.is_dirty(n) else ""])
		_list_names.append(n)
		if n == selected:
			_list.select(_list.item_count - 1)
	for i in _list.item_count:
		if _list_names[i] == selected:
			_list.ensure_current_is_visible()


func _matches(n: String, q: String) -> bool:
	if q in n:
		return true
	var tags: PackedStringArray = [str(Substances.get_value(n, "phase"))]
	if Substances.get_value(n, "ignite_above") != null:
		tags.append("flammable")
	if float(Substances.get_value(n, "glow")) > 0.0:
		tags.append("glowing")
	for e in Substances.get_value(n, "essences"):
		if int(e) > 0:
			tags.append("essence")
			break
	for t in tags:
		if t.begins_with(q):
			return true
	return false


func _icon(n: String) -> Texture2D:
	if _icons.has(n):
		return _icons[n]
	var img := Image.create(16, 16, false, Image.FORMAT_RGBA8)
	var cols := Substances.ramp_of(n)
	var bg := Color(0.11, 0.09, 0.07)
	for y in 16:
		for x in 16:
			var c: Color = cols[(x / 4 + y / 4 * 3) % cols.size()]
			img.set_pixel(x, y, bg.lerp(Color(c, 1.0), c.a))
	var tex := ImageTexture.create_from_image(img)
	_icons[n] = tex
	return tex


# ------------------------------------------------------------------ inspector

func _rebuild_inspector() -> void:
	var scroll_pos: Array = []
	for s in _scroll:
		scroll_pos.append(s.scroll_vertical)
	for box in [_behavior, _look, _reactions, _sound]:
		for c in box.get_children():
			c.queue_free()
	_rows.clear()
	if selected.is_empty():
		return
	_name_edit.text = selected
	_name_edit.editable = selected != "empty"
	_id_label.text = "id %d" % int(Substances.get_value(selected, "id"))
	var phase := str(Substances.get_value(selected, "phase"))
	for card in SubstanceSchema.BEHAVIOR_CARDS:
		_add_card(_behavior, card, phase)
	for card in SubstanceSchema.LOOK_CARDS:
		_add_card(_look, card, phase)
	_build_reactions()
	var note := Label.new()
	note.text = "Sound tags for the audio system to come. Play gives a rough programmer preview, not the final sound."
	note.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	note.add_theme_color_override("font_color", Color(1, 1, 1, 0.6))
	_sound.add_child(note)
	_sound.add_child(_button("Play", func() -> void: _play_sound(selected), "Preview this substance's sound (a rough placeholder)"))
	for card in SubstanceSchema.SOUND_CARDS:
		_add_card(_sound, card, phase)
	_refresh_dots()
	await get_tree().process_frame
	for i in _scroll.size():
		_scroll[i].scroll_vertical = scroll_pos[i]


func _add_card(parent: VBoxContainer, card: String, phase: String) -> void:
	var fields: Array = []
	for f in SubstanceSchema.FIELDS:
		if f.card == card and SubstanceSchema.shown_for(f, phase):
			fields.append(f)
	if fields.is_empty():
		return
	var fold := FoldableContainer.new()
	fold.title = card
	parent.add_child(fold)
	var box := VBoxContainer.new()
	fold.add_child(box)
	for f in fields:
		_add_row(box, f)


func _add_row(box: VBoxContainer, f: Dictionary) -> void:
	var key: String = f.key
	if f.type == "essences":
		_add_essence_rows(box, f)
		return
	var row := HBoxContainer.new()
	row.tooltip_text = f.help
	box.add_child(row)
	var label := Label.new()
	label.text = f.label
	label.custom_minimum_size.x = 120
	label.mouse_filter = Control.MOUSE_FILTER_PASS
	label.tooltip_text = f.help
	row.add_child(label)
	var value: Variant = Substances.get_value(selected, key)
	match f.type:
		"float", "int", "temp":
			var enabled := CheckBox.new()
			var slider := HSlider.new()
			var spin := SpinBox.new()
			var is_int: bool = f.type == "int"
			var step: float = f.get("step", 1.0 if is_int else 0.01)
			if f.type == "temp":
				step = 1.0
			for r in [slider, spin]:
				r.min_value = f.min
				r.max_value = f.max
				r.step = step
				r.allow_greater = r == spin
				r.allow_lesser = r == spin
			slider.exp_edit = f.get("exp", false)
			slider.custom_minimum_size.x = 100
			slider.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			slider.size_flags_vertical = Control.SIZE_SHRINK_CENTER
			slider.focus_mode = Control.FOCUS_NONE
			spin.custom_minimum_size.x = 92
			spin.select_all_on_focus = true
			var shown: float = float(value) if value != null else (float(f.min) if f.type == "temp" else float(f.default))
			if f.type == "temp" and value == null:
				shown = 100.0
			slider.set_value_no_signal(shown)
			spin.set_value_no_signal(shown)
			var apply := func(v: float) -> void:
				if f.type == "temp" and not enabled.button_pressed:
					return
				Substances.set_value(selected, key, int(v) if is_int else v, self)
			slider.value_changed.connect(func(v: float) -> void:
				spin.set_value_no_signal(v)
				apply.call(v))
			spin.value_changed.connect(func(v: float) -> void:
				slider.set_value_no_signal(v)
				apply.call(v))
			if f.type == "temp":
				enabled.button_pressed = value != null
				enabled.focus_mode = Control.FOCUS_NONE
				enabled.text = "on"
				enabled.tooltip_text = "Off = never"
				slider.editable = value != null
				spin.editable = value != null
				enabled.toggled.connect(func(on: bool) -> void:
					slider.editable = on
					spin.editable = on
					Substances.set_value(selected, key, spin.value if on else null, self))
				row.add_child(enabled)
			row.add_child(slider)
			row.add_child(spin)
		"bool":
			var cb := CheckBox.new()
			cb.button_pressed = bool(value)
			cb.text = "on"
			cb.focus_mode = Control.FOCUS_NONE
			cb.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			cb.toggled.connect(func(on: bool) -> void: Substances.set_value(selected, key, on, self))
			row.add_child(cb)
		"phase":
			var opt := OptionButton.new()
			opt.focus_mode = Control.FOCUS_NONE
			opt.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			for p in SubstanceSchema.PHASES:
				opt.add_item(p)
			opt.select(maxi(0, SubstanceSchema.PHASES.find(str(value))))
			opt.disabled = selected == "empty"
			# The cards shown depend on the phase: rebuild after the change.
			opt.item_selected.connect(func(i: int) -> void: Substances.set_value(selected, key, SubstanceSchema.PHASES[i], null))
			row.add_child(opt)
		"material":
			var opt := OptionButton.new()
			opt.focus_mode = Control.FOCUS_NONE
			opt.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			opt.add_item("(none)")
			var names := Substances.names_sorted()
			for n in names:
				opt.add_item(n)
			var at := names.find(str(value))
			opt.select(at + 1)
			opt.item_selected.connect(func(i: int) -> void:
				Substances.set_value(selected, key, "" if i == 0 else opt.get_item_text(i), self))
			row.add_child(opt)
		"colors":
			_add_color_row(row, key, value)
		"choice":
			var opt := OptionButton.new()
			opt.focus_mode = Control.FOCUS_NONE
			opt.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			for o in f.options:
				opt.add_item(o)
			opt.select(maxi(0, f.options.find(str(value))))
			opt.item_selected.connect(func(i: int) -> void: Substances.set_value(selected, key, f.options[i], self))
			row.add_child(opt)
		"color":
			var on := CheckBox.new()
			on.text = "on"
			on.focus_mode = Control.FOCUS_NONE
			on.button_pressed = not str(value).is_empty()
			var pick := ColorPickerButton.new()
			pick.custom_minimum_size = Vector2(48, 24)
			pick.focus_mode = Control.FOCUS_NONE
			pick.edit_alpha = false
			pick.color = Color.html(str(value)) if not str(value).is_empty() else Color(1, 0.85, 0.5)
			pick.disabled = str(value).is_empty()
			on.toggled.connect(func(b: bool) -> void:
				pick.disabled = not b
				Substances.set_value(selected, key, "#" + pick.color.to_html(false) if b else "", self))
			pick.color_changed.connect(func(c: Color) -> void:
				if on.button_pressed:
					Substances.set_value(selected, key, "#" + c.to_html(false), self))
			row.add_child(on)
			row.add_child(pick)
			var sp := Control.new()
			sp.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			row.add_child(sp)
		"text":
			var le := LineEdit.new()
			le.text = str(value)
			le.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			le.placeholder_text = "Do not drink after midnight."
			le.text_changed.connect(func(t: String) -> void: Substances.set_value(selected, key, t, self))
			row.add_child(le)
	_finish_row(row, key)


func _finish_row(row: HBoxContainer, key: String) -> void:
	var dot := Label.new()
	dot.text = "●"
	dot.add_theme_color_override("font_color", EDITED)
	dot.tooltip_text = "Edited since the last save"
	dot.mouse_filter = Control.MOUSE_FILTER_PASS
	row.add_child(dot)
	var reset := Button.new()
	reset.text = "↺"
	reset.flat = true
	reset.focus_mode = Control.FOCUS_NONE
	reset.tooltip_text = "Back to the default (removes the line from the file)"
	reset.pressed.connect(func() -> void: Substances.set_value(selected, key, null, null))
	row.add_child(reset)
	_rows[key] = dot


func _add_essence_rows(box: VBoxContainer, f: Dictionary) -> void:
	var value: Array = Substances.get_value(selected, "essences")
	for i in 4:
		var row := HBoxContainer.new()
		row.tooltip_text = f.help
		box.add_child(row)
		var label := Label.new()
		label.text = Substances.essence_names[i]
		label.custom_minimum_size.x = 120
		row.add_child(label)
		var slider := HSlider.new()
		var spin := SpinBox.new()
		for r in [slider, spin]:
			r.min_value = 0
			r.max_value = 255
			r.step = 1
		slider.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		slider.size_flags_vertical = Control.SIZE_SHRINK_CENTER
		slider.focus_mode = Control.FOCUS_NONE
		spin.custom_minimum_size.x = 92
		slider.set_value_no_signal(value[i])
		spin.set_value_no_signal(value[i])
		var apply := func(v: float) -> void:
			var e: Array = Substances.get_value(selected, "essences").duplicate()
			e[i] = int(v)
			Substances.set_value(selected, "essences", e, self)
		slider.value_changed.connect(func(v: float) -> void:
			spin.set_value_no_signal(v)
			apply.call(v))
		spin.value_changed.connect(func(v: float) -> void:
			slider.set_value_no_signal(v)
			apply.call(v))
		row.add_child(slider)
		row.add_child(spin)
		if i == 3:
			_finish_row(row, "essences")


func _add_color_row(row: HBoxContainer, key: String, value: Variant) -> void:
	var cols: Array = value if value is Array else []
	var flow := HFlowContainer.new()
	flow.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	row.add_child(flow)
	for i in cols.size():
		var pick := ColorPickerButton.new()
		pick.custom_minimum_size = Vector2(30, 24)
		pick.color = Color.html(str(cols[i]))
		pick.edit_alpha = true
		pick.focus_mode = Control.FOCUS_NONE
		pick.color_changed.connect(func(c: Color) -> void:
			var now: Array = Substances.get_value(selected, key).duplicate()
			if i < now.size():
				now[i] = "#" + c.to_html(c.a < 0.999)
				Substances.set_value(selected, key, now, self)
				_icons.erase(selected))
		flow.add_child(pick)
	if cols.size() < 8:
		flow.add_child(_button("+", func() -> void:
			var now: Array = Substances.get_value(selected, key).duplicate()
			now.append(now.back() if not now.is_empty() else "#808080")
			Substances.set_value(selected, key, now, null), "Add a color"))
	if cols.size() > 1:
		flow.add_child(_button("−", func() -> void:
			var now: Array = Substances.get_value(selected, key).duplicate()
			now.pop_back()
			Substances.set_value(selected, key, now, null), "Remove the last color"))
	if cols.size() > 1:
		flow.add_child(_button("sort", func() -> void:
			var now: Array = Substances.get_value(selected, key).duplicate()
			now.sort_custom(func(a, b) -> bool: return Color.html(str(a)).get_luminance() < Color.html(str(b)).get_luminance())
			Substances.set_value(selected, key, now, null), "Order the ramp dark to light"))


func _build_reactions() -> void:
	var intro := Label.new()
	intro.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	intro.text = "Reactions that involve %s, on either side. The matrix (center, Matrix tab) shows them all at once." % selected
	intro.add_theme_color_override("font_color", Color(1, 1, 1, 0.6))
	_reactions.add_child(intro)
	var add_row := HBoxContainer.new()
	_reactions.add_child(add_row)
	var partner := OptionButton.new()
	partner.focus_mode = Control.FOCUS_NONE
	partner.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	var names := Substances.names_sorted()
	for n in names:
		partner.add_item(n)
	partner.select(maxi(0, names.find("water")))
	add_row.add_child(_button("New reaction with", func() -> void:
		_open_reaction = Substances.reactions.size()
		Substances.add_reaction(selected, partner.get_item_text(partner.selected), null), "Add a reaction between %s and the substance picked here" % selected))
	add_row.add_child(partner)
	var list := Substances.reactions_involving(selected)
	if list.is_empty():
		var none := Label.new()
		none.text = "None yet."
		_reactions.add_child(none)
	for i in list:
		var r: Dictionary = Substances.reactions[i]
		var fold := FoldableContainer.new()
		fold.title = _reaction_title(r)
		fold.folded = i != _open_reaction if _open_reaction >= 0 else list.size() > 3
		_reactions.add_child(fold)
		var box := VBoxContainer.new()
		fold.add_child(box)
		for f in SubstanceSchema.REACTION_FIELDS:
			_add_reaction_row(box, i, f)
		var tools := HBoxContainer.new()
		box.add_child(tools)
		var idx: int = i
		tools.add_child(_button("Delete reaction", func() -> void: Substances.delete_reaction(idx, null), "Undo brings it back"))
		if str(r.get("b", "")) != selected or str(r.get("a", "")) != selected:
			var other := str(r.get("b", "")) if str(r.get("a", "")) == selected else str(r.get("a", ""))
			if Substances.has(other):
				tools.add_child(_button("Open " + other, func() -> void: select(other), "Show the other substance"))


var _open_reaction := -1


func _reaction_title(r: Dictionary) -> String:
	var a := str(r.get("a", "?"))
	var b := str(r.get("b", "?"))
	var ai := str(r.get("a_into", a))
	var bi := str(r.get("b_into", b))
	var t := "%s + %s → %s + %s" % [a, b, ai, bi]
	if r.has("catalyst"):
		t += "  (with %s)" % r.catalyst
	return t


func _add_reaction_row(box: VBoxContainer, i: int, f: Dictionary) -> void:
	var r: Dictionary = Substances.reactions[i]
	var key: String = f.key
	var row := HBoxContainer.new()
	row.tooltip_text = f.help
	box.add_child(row)
	var label := Label.new()
	label.text = f.label
	label.custom_minimum_size.x = 110
	label.mouse_filter = Control.MOUSE_FILTER_PASS
	label.tooltip_text = f.help
	row.add_child(label)
	var value: Variant = r.get(key, f.default)
	match f.type:
		"text":
			var le := LineEdit.new()
			le.text = str(value)
			le.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			le.text_changed.connect(func(t: String) -> void: Substances.set_reaction(i, key, t, self))
			row.add_child(le)
		"material":
			var opt := OptionButton.new()
			opt.focus_mode = Control.FOCUS_NONE
			opt.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			var required := key == "a" or key == "b"
			if not required:
				opt.add_item("(unchanged)" if key.ends_with("_into") else "(none)")
			var names := Substances.names_sorted()
			if key == "b_into" or key == "a_into":
				names.push_front("empty")
			for n in names:
				opt.add_item(n)
			var at := names.find(str(value))
			opt.select(at + (0 if required else 1) if at >= 0 else 0)
			opt.item_selected.connect(func(k: int) -> void:
				var v := opt.get_item_text(k)
				if v.begins_with("("):
					v = ""
				# Titles and which reactions show depend on these: rebuild.
				Substances.set_reaction(i, key, v, null))
			row.add_child(opt)
		"float", "int", "temp":
			var enabled := CheckBox.new()
			var slider := HSlider.new()
			var spin := SpinBox.new()
			var step: float = f.get("step", 1.0 if f.type != "float" else 0.01)
			for c in [slider, spin]:
				c.min_value = f.min
				c.max_value = f.max
				c.step = step
			spin.allow_greater = true
			spin.allow_lesser = true
			slider.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			slider.size_flags_vertical = Control.SIZE_SHRINK_CENTER
			slider.custom_minimum_size.x = 90
			slider.focus_mode = Control.FOCUS_NONE
			spin.custom_minimum_size.x = 92
			var shown: float = float(value) if value != null else 100.0
			slider.set_value_no_signal(shown)
			spin.set_value_no_signal(shown)
			var apply := func(v: float) -> void:
				if f.type == "temp" and not enabled.button_pressed:
					return
				Substances.set_reaction(i, key, v, self)
			slider.value_changed.connect(func(v: float) -> void:
				spin.set_value_no_signal(v)
				apply.call(v))
			spin.value_changed.connect(func(v: float) -> void:
				slider.set_value_no_signal(v)
				apply.call(v))
			if f.type == "temp":
				enabled.text = "on"
				enabled.focus_mode = Control.FOCUS_NONE
				enabled.button_pressed = value != null
				slider.editable = value != null
				spin.editable = value != null
				enabled.toggled.connect(func(on: bool) -> void:
					slider.editable = on
					spin.editable = on
					Substances.set_reaction(i, key, spin.value if on else null, self))
				row.add_child(enabled)
			row.add_child(slider)
			row.add_child(spin)
		"essence":
			var opt := OptionButton.new()
			opt.focus_mode = Control.FOCUS_NONE
			opt.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			opt.add_item("(none)")
			for n in Substances.essence_names:
				opt.add_item(n)
			opt.select(int(value) + 1)
			opt.item_selected.connect(func(k: int) -> void: Substances.set_reaction(i, key, k - 1, self))
			row.add_child(opt)


func _refresh_dots() -> void:
	for key in _rows:
		var dot: Label = _rows[key]
		if is_instance_valid(dot):
			dot.modulate.a = 1.0 if Substances.is_field_edited(selected, key) else 0.0


# ------------------------------------------------------------------ actions

func _rename(t: String) -> void:
	if selected.is_empty() or t == selected:
		return
	var old := selected
	var e := Substances.rename(old, t, self)
	if not e.is_empty():
		_say(e)
		_name_edit.text = selected
		return
	selected = t.strip_edges().to_lower().replace(" ", "_")
	bench.slot_a = selected
	_swatch.show_substance(selected)
	if bench.slot_b == old:
		bench.slot_b = selected
	_rebuild_inspector()
	_fill_list()


func _duplicate() -> void:
	if not selected.is_empty():
		select(Substances.create(selected, self))


## For the Devkit's GIF recording: the bench views (both, when split).
func capture_rect() -> Rect2:
	return bench.capture_rect()


func capture_layers() -> Array:
	return bench.capture_layers()


func capture_cell_px() -> int:
	return bench.view_scale


func set_recording(on: bool) -> void:
	bench.recording = on


## A rough preview of a sound family: a short burst built from noise and a
## tone, shaped by pitch, loudness and roughness. Placeholder only.
func _play_sound(name: String) -> void:
	var family := str(Substances.get_value(name, "sound"))
	if family == "none":
		_say("This substance has no sound yet: pick one under Voice.")
		return
	var pitch := float(Substances.get_value(name, "sound_pitch"))
	var loud := float(Substances.get_value(name, "sound_loudness"))
	var rough := float(Substances.get_value(name, "sound_roughness"))
	var rate := 22050.0
	var length := 0.45
	var base := {grains = 2400.0, pebbles = 900.0, splash = 500.0, goo = 160.0, hiss = 4000.0, crackle = 1500.0,
		sizzle = 3000.0, glass = 2200.0, stone = 300.0, wood = 420.0, metal = 1300.0, bubble = 600.0, chime = 1760.0}
	var tone_freq: float = base.get(family, 440.0) * pitch
	var tonal := family in ["glass", "metal", "chime", "bubble", "wood", "stone"]
	var bursts := family in ["grains", "pebbles", "crackle", "sizzle"]
	var n := int(rate * length)
	var data := PackedByteArray()
	data.resize(n * 2)
	var rng := RandomNumberGenerator.new()
	rng.seed = hash(name)
	var phase := 0.0
	var lp := 0.0
	var burst_env := 0.0
	for i in n:
		var t := float(i) / rate
		var env := exp(-t * (14.0 if tonal else 6.0))
		var freq := tone_freq
		if family == "bubble":
			freq = tone_freq * (1.0 + 2.5 * t / length)
		elif family == "goo" or family == "splash":
			freq = tone_freq * (1.0 - 0.5 * t / length)
		phase += TAU * freq / rate
		var square := 1.0 if fmod(phase, TAU) < PI else -1.0
		var noise := rng.randf_range(-1.0, 1.0)
		# Low-pass the noise toward the family's pitch.
		var k := clampf(freq / rate * 2.0, 0.02, 1.0)
		lp += (noise - lp) * k
		if bursts:
			if rng.randf() < 0.002 * pitch * (1.0 + 4.0 * rough):
				burst_env = 1.0
			burst_env *= 0.996
			env *= burst_env
		var mix := lerpf(square * 0.6, lp * 1.6, rough if not tonal else rough * 0.4)
		var v := clampf(mix * env * loud, -1.0, 1.0)
		data.encode_s16(i * 2, int(v * 30000.0))
	var stream := AudioStreamWAV.new()
	stream.format = AudioStreamWAV.FORMAT_16_BITS
	stream.mix_rate = int(rate)
	stream.data = data
	_sound_player.stream = stream
	_sound_player.play()


func _ask_scenario_name() -> void:
	_scenario_name.text = "%s test" % selected
	_scenario_dialog.popup_centered()
	_scenario_name.grab_focus()
	_scenario_name.select_all()


func _save_scenario() -> void:
	var id := bench.save_as_scenario(_scenario_name.text)
	if id.is_empty():
		_say("Not saved: " + bench.error)
		bench.error = ""
		return
	_fill_scenarios()
	_sync_bench_bar()
	_say("Saved data/scenarios/%s.toml and .png. Edit the PNG in any paint program." % id)


func _mutate() -> void:
	if selected.is_empty() or selected == "empty":
		return
	var from := selected
	var n := Substances.mutate(from, self)
	if n.is_empty():
		return
	select(n)
	_say("Mutated %s into %s. Undo if it is boring." % [from, n])


## The matrix asked for a reaction: show it in the Reactions tab.
func _on_open_reaction(a: String, index: int) -> void:
	_open_reaction = index
	if a != selected:
		select(a)
	else:
		_rebuild_inspector()
	_tabs.current_tab = 2


func _refresh_center() -> void:
	if _matrix == null:
		return
	_matrix.highlight = selected
	match _center_tabs.current_tab:
		1:
			_matrix.refresh()
		2:
			_transitions.show_substance(selected)


func _delete() -> void:
	var e := Substances.delete(selected, self)
	if not e.is_empty():
		_say(e)
		return
	_say("Deleted. Undo brings it back; the file goes away when you save.")
	var names := Substances.names_sorted()
	if not names.is_empty():
		select(names[0])


func _save() -> void:
	var e := Substances.save()
	_say(e if not e.is_empty() else "Saved.")
	_fill_list()
	_refresh_dots()


func _toggle_play() -> void:
	bench.paused = not bench.paused
	_sync_bench_bar()


func _say(text: String) -> void:
	_message = text
	_message_time = 6.0


# ------------------------------------------------------------------ bench bar

func _fill_scenarios() -> void:
	_scenario_opt.clear()
	for s in bench.scenarios:
		_scenario_opt.add_item(str(s.get("name", s.id)))
	if bench.scenarios.size() > 0:
		_scenario_opt.select(bench.scenario_index)


func _sync_bench_bar() -> void:
	if bench.scenario_index < _scenario_opt.item_count:
		_scenario_opt.select(bench.scenario_index)
	_play_btn.text = "Play" if bench.paused else "Pause"
	_slot_b_box.visible = bench.scenario_uses_slot_b()
	_slot_b_opt.clear()
	var names := Substances.names_sorted()
	for n in names:
		_slot_b_opt.add_item(n)
	var at := names.find(bench.slot_b)
	if at >= 0:
		_slot_b_opt.select(at)
	_compare_opt.clear()
	_compare_opt.add_item("off")
	_compare_opt.add_item("saved version")
	for n in names:
		if n != selected:
			_compare_opt.add_item(n)
	if bench.split == "saved":
		_compare_opt.select(1)
	elif bench.split.is_empty():
		_compare_opt.select(0)
	else:
		for i in range(2, _compare_opt.item_count):
			if _compare_opt.get_item_text(i) == bench.split:
				_compare_opt.select(i)


func _process(delta: float) -> void:
	if not is_visible_in_tree():
		return
	_undo_btn.disabled = not Substances.can_undo()
	_redo_btn.disabled = not Substances.can_redo()
	var dirty := Substances.dirty_count()
	_save_btn.text = "Save (%d)" % dirty if dirty > 0 else "Save"
	_save_btn.disabled = dirty == 0
	_revert_btn.disabled = selected.is_empty() or not Substances.is_dirty(selected)
	_message_time -= delta
	if not Substances.error.is_empty():
		_status.text = "Error: " + Substances.error
		_status.add_theme_color_override("font_color", Color(1, 0.45, 0.4))
	elif not bench.error.is_empty():
		_status.text = "Bench: " + bench.error
		_status.add_theme_color_override("font_color", Color(1, 0.45, 0.4))
	else:
		_status.text = _message if _message_time > 0.0 else "Edits apply at once to the bench and the sandbox. Save writes them to data/substances."
		_status.add_theme_color_override("font_color", Color(1, 1, 1, 0.65))
	var desc := str(bench.scenario().get("description", ""))
	var hover := bench.hover_text()
	_bench_info.text = desc + ("\n" + hover if not hover.is_empty() else "\nLMB paints %s, RMB erases, wheel sets brush size (%d)." % [selected, bench.brush_radius])


func _unhandled_input(event: InputEvent) -> void:
	if not is_visible_in_tree() or not (event is InputEventKey) or not event.pressed:
		return
	var focus := get_viewport().gui_get_focus_owner()
	var typing := focus is LineEdit or focus is TextEdit
	var k: InputEventKey = event
	if k.ctrl_pressed or k.meta_pressed:
		match k.physical_keycode:
			KEY_S:
				_save()
			KEY_Z:
				if k.shift_pressed:
					Substances.redo()
				else:
					Substances.undo()
			KEY_Y:
				Substances.redo()
			_:
				return
		get_viewport().set_input_as_handled()
		return
	if typing or k.echo:
		return
	match k.physical_keycode:
		KEY_SPACE:
			_toggle_play()
		KEY_R:
			bench.restart()
		KEY_PERIOD:
			bench.step_once()
			_sync_bench_bar()
		_:
			return
	get_viewport().set_input_as_handled()
