class_name TransitionMap
extends VBoxContainer
## Where a substance can go: state changes, burning, decay and its reactions,
## a few steps deep, drawn left to right. Below it, warnings about the whole
## library: state changes that will flicker, fires that cannot keep going,
## reactions that do nothing.

signal open_substance(name: String)

const DEPTH := 4
const BOX := Vector2(132, 26)
const GAP := Vector2(70, 12)

var substance := ""

var _canvas: Control
var _warnings: RichTextLabel
var _nodes: Dictionary = {} ## name -> Rect2 on the canvas
var _edges: Array = [] ## [from, to, label]


func _ready() -> void:
	var scroll := ScrollContainer.new()
	scroll.size_flags_vertical = Control.SIZE_EXPAND_FILL
	add_child(scroll)
	_canvas = Control.new()
	_canvas.draw.connect(_draw_map)
	_canvas.gui_input.connect(_canvas_input)
	_canvas.mouse_filter = Control.MOUSE_FILTER_STOP
	scroll.add_child(_canvas)
	var head := Label.new()
	head.text = "Warnings"
	add_child(head)
	_warnings = RichTextLabel.new()
	_warnings.custom_minimum_size.y = 140
	_warnings.fit_content = false
	_warnings.scroll_active = true
	_warnings.selection_enabled = true
	add_child(_warnings)
	Substances.changed.connect(func(_o: Object) -> void: refresh())


func show_substance(name: String) -> void:
	substance = name
	refresh()


func refresh() -> void:
	_build_graph()
	_warnings.text = ""
	var w := warnings()
	if w.is_empty():
		_warnings.text = "None. Nice."
	for line in w:
		_warnings.append_text("• " + line + "\n")
	_canvas.queue_redraw()


## The ways a substance turns into others: [[target, label], ...].
static func edges_of(n: String) -> Array:
	var out: Array = []
	var g := func(k: String) -> Variant: return Substances.get_value(n, k)
	var phase := str(g.call("phase"))
	var pairs := []
	if phase in ["solid", "powder"]:
		pairs.append(["melt_into", "melt_above", "melts above %d°"])
	if phase == "liquid":
		pairs.append(["boil_into", "boil_above", "boils above %d°"])
		pairs.append(["freeze_into", "freeze_below", "freezes below %d°"])
	if phase == "gas":
		pairs.append(["condense_into", "condense_below", "condenses below %d°"])
	for p in pairs:
		var to := str(g.call(p[0]))
		if not to.is_empty() and g.call(p[1]) != null:
			out.append([to, p[2] % int(g.call(p[1]))])
	if g.call("ignite_above") != null:
		var to := str(g.call("burn_into"))
		out.append([to if not to.is_empty() else "empty", "burns above %d°" % int(g.call("ignite_above"))])
	if int(g.call("lifetime")) > 0:
		var to := str(g.call("decay_into"))
		out.append([to if not to.is_empty() else "empty", "decays (%d ticks)" % int(g.call("lifetime"))])
	if float(g.call("corrosion")) > 0.0 and float(g.call("corrosion_cost")) > 0.0:
		var to := str(g.call("spent_into"))
		out.append([to if not to.is_empty() else "empty", "spent eating"])
	if float(g.call("corrosion_resistance")) < 1.0 and phase in ["solid", "powder"] and not str(g.call("corroded_into")).is_empty():
		out.append([str(g.call("corroded_into")), "corroded"])
	for r in Substances.reactions:
		var a := str(r.get("a", ""))
		var b := str(r.get("b", ""))
		if a != n and b != n:
			continue
		var other := b if a == n else a
		var into_key := "a_into" if a == n else "b_into"
		var label := "with " + other + (" + " + str(r.catalyst) if r.has("catalyst") else "")
		if r.has(into_key):
			out.append([str(r[into_key]), label])
		if r.has("byproduct") and a == n:
			out.append([str(r.byproduct), label + " (byproduct)"])
	return out


func _build_graph() -> void:
	_nodes.clear()
	_edges.clear()
	if not Substances.has(substance):
		return
	var columns: Array = [[substance]]
	var seen := {substance: 0}
	for d in DEPTH:
		var next: Array = []
		for n in columns[d]:
			if n == "empty":
				continue
			for e in edges_of(n):
				_edges.append([n, e[0], e[1]])
				if not seen.has(e[0]):
					seen[e[0]] = d + 1
					next.append(e[0])
		if next.is_empty():
			break
		columns.append(next)
	var tallest := 0
	for c in columns:
		tallest = maxi(tallest, c.size())
	for d in columns.size():
		for k in columns[d].size():
			var pos := Vector2(12 + d * (BOX.x + GAP.x), 30 + k * (BOX.y + GAP.y))
			_nodes[columns[d][k]] = Rect2(pos, BOX)
	_canvas.custom_minimum_size = Vector2(24 + columns.size() * (BOX.x + GAP.x), 60 + tallest * (BOX.y + GAP.y))


func _canvas_input(event: InputEvent) -> void:
	if event is InputEventMouseButton and event.pressed and event.button_index == MOUSE_BUTTON_LEFT:
		for n in _nodes:
			if _nodes[n].has_point(event.position) and Substances.has(n) and n != "empty":
				open_substance.emit(n)
				return


func _draw_map() -> void:
	var font := _canvas.get_theme_default_font()
	var fs := 12
	_canvas.draw_string(font, Vector2(12, 18), "Where %s can go (click a box to open it)" % substance,
		HORIZONTAL_ALIGNMENT_LEFT, -1, fs, Color(1, 1, 1, 0.5))
	# Edges first. Several edges between the same pair stack their labels.
	var count := {}
	for e in _edges:
		if not _nodes.has(e[0]) or not _nodes.has(e[1]):
			continue
		var a: Rect2 = _nodes[e[0]]
		var b: Rect2 = _nodes[e[1]]
		var key: String = e[0] + ">" + e[1]
		var k: int = count.get(key, 0)
		count[key] = k + 1
		var col := Color(1, 1, 1, 0.45)
		if b.position.x > a.position.x:
			var p0 := Vector2(a.end.x, a.get_center().y)
			var p1 := Vector2(b.position.x, b.get_center().y)
			_canvas.draw_line(p0, p1, col, 1.0, true)
			_arrow(p1, (p1 - p0).normalized(), col)
			var mid := (p0 + p1) * 0.5 + Vector2(-30, -4 - 12 * k)
			_canvas.draw_string(font, mid, e[2], HORIZONTAL_ALIGNMENT_LEFT, -1, 11, Color(1, 0.85, 0.5, 0.8))
		else:
			# Back or same-column edge: loop under the boxes.
			var p0 := Vector2(a.get_center().x, a.end.y)
			var p1 := Vector2(b.get_center().x + 10, b.end.y)
			var low := maxf(a.end.y, b.end.y) + 14 + 10 * k
			var pts := PackedVector2Array([p0, Vector2(p0.x, low), Vector2(p1.x, low), p1])
			_canvas.draw_polyline(pts, col, 1.0, true)
			_arrow(p1, Vector2.UP, col)
			_canvas.draw_string(font, Vector2(minf(p0.x, p1.x) + 6, low + 12), e[2], HORIZONTAL_ALIGNMENT_LEFT, -1, 11, Color(1, 0.85, 0.5, 0.8))
	for n in _nodes:
		var r: Rect2 = _nodes[n]
		var main: bool = n == substance
		_canvas.draw_rect(r, Color(0.16, 0.14, 0.13) if not main else Color(0.28, 0.22, 0.14))
		_canvas.draw_rect(r, Color(1, 0.8, 0.4, 0.9) if main else Color(1, 1, 1, 0.3), false, 1.0)
		if Substances.has(n):
			var ramp := Substances.ramp_of(n)
			for i in ramp.size():
				_canvas.draw_rect(Rect2(r.position + Vector2(4 + i * 4, 6), Vector2(4, r.size.y - 12)), Color(ramp[i], 1))
		_canvas.draw_string(font, r.position + Vector2(10 + 4 * 8, r.size.y - 8), n, HORIZONTAL_ALIGNMENT_LEFT, r.size.x - 44, fs)


func _arrow(tip: Vector2, dir: Vector2, col: Color) -> void:
	var side := Vector2(-dir.y, dir.x)
	_canvas.draw_colored_polygon(PackedVector2Array([tip, tip - dir * 7 + side * 4, tip - dir * 7 - side * 4]), col)


## Problems across the whole library, in plain words.
static func warnings() -> PackedStringArray:
	var out: PackedStringArray = []
	var g := func(n: String, k: String) -> Variant: return Substances.get_value(n, k)
	for n in Substances.names_sorted():
		# State changes that undo each other at nearly the same temperature.
		var melt_to := str(g.call(n, "melt_into"))
		if not melt_to.is_empty() and g.call(n, "melt_above") != null and Substances.has(melt_to):
			var fb: Variant = g.call(melt_to, "freeze_below")
			if str(g.call(melt_to, "freeze_into")) == n and fb != null and float(fb) > float(g.call(n, "melt_above")):
				out.append("%s melts above %d° but %s freezes back below %d°: cells between the two will flip back and forth. Make the freeze point the lower one."
					% [n, int(g.call(n, "melt_above")), melt_to, int(fb)])
		var boil_to := str(g.call(n, "boil_into"))
		if not boil_to.is_empty() and g.call(n, "boil_above") != null and Substances.has(boil_to):
			var cb: Variant = g.call(boil_to, "condense_below")
			if str(g.call(boil_to, "condense_into")) == n and cb != null and float(cb) > float(g.call(n, "boil_above")):
				out.append("%s boils above %d° but %s condenses back below %d°: it will flicker between the two."
					% [n, int(g.call(n, "boil_above")), boil_to, int(cb)])
		# Fire that cannot keep going.
		if g.call(n, "ignite_above") != null:
			if int(g.call(n, "burn_duration")) == 0:
				out.append("%s is flammable but has no fuel (fuel ticks = 0): it vanishes the moment it lights." % n)
			elif float(g.call(n, "burn_temp")) < float(g.call(n, "ignite_above")):
				out.append("%s burns at %d°, below its ignition point (%d°): fire will not spread through it." % [n, int(g.call(n, "burn_temp")), int(g.call(n, "ignite_above"))])
		if not str(g.call(n, "decay_into")).is_empty() and int(g.call(n, "lifetime")) == 0:
			out.append("%s decays into %s, but its lifetime is 0 (forever), so it never does." % [n, g.call(n, "decay_into")])
		var phase := str(g.call(n, "phase"))
		if phase == "gas" and float(g.call(n, "density")) > 1.2:
			out.append("%s is a gas heavier than air (density %s > 1.2): it will sink and pool. Fine if that is the idea." % [n, SubstanceSchema.num(float(g.call(n, "density")))])
	for r in Substances.reactions:
		var nothing: bool = not r.has("a_into") and not r.has("b_into") and not r.has("byproduct") and float(r.get("heat", 0.0)) == 0.0
		if nothing:
			out.append("Reaction \"%s\" (%s + %s) changes nothing: give it a result, a byproduct or some heat." % [str(r.get("name", "")), str(r.get("a", "")), str(r.get("b", ""))])
		if float(r.get("chance", 1.0)) <= 0.0:
			out.append("Reaction \"%s\" has a chance of 0, so it never happens." % str(r.get("name", "")))
		if r.has("min_temp") and r.has("max_temp") and float(r.min_temp) >= float(r.max_temp):
			out.append("Reaction \"%s\" needs a above %d° and below %d°: impossible." % [str(r.get("name", "")), int(r.min_temp), int(r.max_temp)])
	return out
