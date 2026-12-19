class_name ReactionMatrix
extends Control
## Every substance against every substance: a dot where "row touching column (dot = reaction, ring = the same pair the other way round)"
## has a reaction. Gaps are where to look for missing interactions. Click a
## dot to open that reaction, or a gap to create one.

signal open_reaction(a: String, index: int)

const CELL := 16
const MARGIN := Vector2(120, 110) ## room for row names (left) and column names (top)

var highlight := "" ## the selected substance: its row and column are tinted

var _names: Array = []
var _hover := Vector2i(-1, -1)


func _ready() -> void:
	mouse_filter = Control.MOUSE_FILTER_STOP
	Substances.changed.connect(func(_o: Object) -> void: refresh())
	refresh()


func refresh() -> void:
	_names = Substances.names_sorted()
	custom_minimum_size = MARGIN + Vector2(_names.size(), _names.size()) * CELL + Vector2(8, 8)
	queue_redraw()


func _cell_at(p: Vector2) -> Vector2i:
	var q := (p - MARGIN) / CELL
	var c := Vector2i(int(floor(q.x)), int(floor(q.y)))
	if c.x < 0 or c.y < 0 or c.x >= _names.size() or c.y >= _names.size():
		return Vector2i(-1, -1)
	return c


func _gui_input(event: InputEvent) -> void:
	if event is InputEventMouseMotion:
		var c := _cell_at(event.position)
		if c != _hover:
			_hover = c
			queue_redraw()
	elif event is InputEventMouseButton and event.pressed and event.button_index == MOUSE_BUTTON_LEFT:
		var c := _cell_at(event.position)
		if c.x < 0:
			return
		var a: String = _names[c.y]
		var b: String = _names[c.x]
		var i := Substances.find_reaction(a, b)
		if i < 0 and Substances.find_reaction(b, a) >= 0:
			# The pair already reacts the other way round: open that one.
			i = Substances.find_reaction(b, a)
			a = b
		elif i < 0:
			i = Substances.add_reaction(a, b, null)
		open_reaction.emit(a, i)
		accept_event()


func _get_tooltip(at: Vector2) -> String:
	var c := _cell_at(at)
	if c.x < 0:
		return ""
	var a: String = _names[c.y]
	var b: String = _names[c.x]
	var i := Substances.find_reaction(a, b)
	if i < 0 and Substances.find_reaction(b, a) >= 0:
		var m: Dictionary = Substances.reactions[Substances.find_reaction(b, a)]
		return "%s touching %s already reacts as \"%s\" (the ring across the diagonal). Click to open it." % [a, b, str(m.get("name", ""))]
	if i < 0:
		return "%s touching %s: no reaction. Click to add one." % [a, b]
	var r: Dictionary = Substances.reactions[i]
	return "%s touching %s: %s\n→ %s + %s" % [a, b, str(r.get("name", "")), str(r.get("a_into", a)), str(r.get("b_into", b))]


func _draw() -> void:
	var font := get_theme_default_font()
	var fs := 12
	var n := _names.size()
	var grid := Rect2(MARGIN, Vector2(n, n) * CELL)
	draw_rect(grid, Color(1, 1, 1, 0.03))
	var hi := _names.find(highlight)
	if hi >= 0:
		draw_rect(Rect2(MARGIN + Vector2(0, hi * CELL), Vector2(n * CELL, CELL)), Color(1, 0.8, 0.3, 0.08))
		draw_rect(Rect2(MARGIN + Vector2(hi * CELL, 0), Vector2(CELL, n * CELL)), Color(1, 0.8, 0.3, 0.08))
	if _hover.x >= 0:
		draw_rect(Rect2(MARGIN + Vector2(0, _hover.y * CELL), Vector2(n * CELL, CELL)), Color(1, 1, 1, 0.06))
		draw_rect(Rect2(MARGIN + Vector2(_hover.x * CELL, 0), Vector2(CELL, n * CELL)), Color(1, 1, 1, 0.06))
	for k in n + 1:
		var c := Color(1, 1, 1, 0.08)
		draw_line(MARGIN + Vector2(0, k * CELL), MARGIN + Vector2(n * CELL, k * CELL), c)
		draw_line(MARGIN + Vector2(k * CELL, 0), MARGIN + Vector2(k * CELL, n * CELL), c)
	for k in n:
		var name: String = _names[k]
		var col := Color(1, 1, 1, 0.9 if k == hi or k == _hover.y else 0.6)
		draw_string(font, Vector2(MARGIN.x - 6 - font.get_string_size(name, HORIZONTAL_ALIGNMENT_LEFT, -1, fs).x,
			MARGIN.y + k * CELL + CELL - 4), name, HORIZONTAL_ALIGNMENT_LEFT, -1, fs, col)
		var ramp := Substances.ramp_of(name)
		draw_rect(Rect2(MARGIN.x - 4, MARGIN.y + k * CELL + 4, 3, CELL - 8), Color(ramp[ramp.size() / 2], 1))
	# Column names, written upwards.
	for k in n:
		var name: String = _names[k]
		var col := Color(1, 1, 1, 0.9 if k == hi or k == _hover.x else 0.6)
		draw_set_transform(MARGIN + Vector2(k * CELL + CELL - 4, -6), -PI / 2.0)
		draw_string(font, Vector2.ZERO, name, HORIZONTAL_ALIGNMENT_LEFT, -1, fs, col)
	draw_set_transform(Vector2.ZERO)
	# Dots, in the color of what a turns into (or b, if a stays).
	for r in Substances.reactions:
		var row := _names.find(str(r.get("a", "")))
		var cl := _names.find(str(r.get("b", "")))
		if row < 0 or cl < 0:
			continue
		var into := str(r.get("a_into", r.get("b_into", r.get("a", ""))))
		var c := Color(0.9, 0.9, 0.9)
		if Substances.has(into) and into != "empty":
			var ramp := Substances.ramp_of(into)
			c = Color(ramp[ramp.size() - 1], 1)
		var center := MARGIN + Vector2(cl * CELL, row * CELL) + Vector2(CELL, CELL) * 0.5
		draw_circle(center, 5.0, c)
		draw_arc(center, 5.5, 0, TAU, 16, Color(0, 0, 0, 0.6), 1.0)
		# A faint ring on the mirror cell: the pair is covered from that side too.
		if row != cl and Substances.find_reaction(str(r.get("b", "")), str(r.get("a", ""))) < 0:
			draw_arc(MARGIN + Vector2(row * CELL, cl * CELL) + Vector2(CELL, CELL) * 0.5, 4.0, 0, TAU, 16, Color(c, 0.45), 1.0)
	draw_string(font, Vector2(8, 16), "row touching column (dot = reaction, ring = the same pair the other way round)", HORIZONTAL_ALIGNMENT_LEFT, -1, fs, Color(1, 1, 1, 0.45))
