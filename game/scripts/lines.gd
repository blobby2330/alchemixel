extends RefCounted
## Fluid and gas lines under the hand: laying them between taps, valve lids and
## open vessels, moving their ends, and putting right what goes wrong with them
## (see World's notes on lines in sim/include/alx/world.h).
##
## [line] tool: press where a line starts and drag to where it ends. With any
## tool: drag a brass end to move it, click it to push it on tight, and hold a
## clog and shake it to work it loose.

const END_REACH := 5.0 ## cells around a brass end that count as on it
const TUBE_REACH := 4.0 ## ... and around the tube
const CLOG_REACH := 8.0 ## ... and around the middle of a clog
const PORT_REACH := 10.0 ## an end let go this near a tap or valve goes on it
const MIN_WAY := 10.0 ## a drag shorter than this lays no line
const CLICK_WAY := 2.0 ## an end moved less than this was clicked
const WORK_REST := 0.25 ## how much of a clog's grip squeezing it for a second undoes
const WORK_SHAKE := 0.025 ## ... and moving it by one cell
const SLACK_STEP := 0.05

enum Kind { OPEN, HAND, LOOSE, VALVE, TAP } ## LineEndKind in sim/include/alx/line.h

var hover := {} ## {line, end}, {line, clog} or {line} (just the tube), or {}
var drag := {} ## the end in hand: {line, end, from, was, moved, fresh}
var working := 0 ## the line being shaken
var port := {} ## where the end in hand would go on, or {}
var note := "" ## why the last thing did not work

var _sim: SimWorld
var _last := Vector2.ZERO


func reset() -> void:
	hover = {}
	drag = {}
	port = {}
	working = 0
	note = ""


## The hand is busy with a line.
func busy() -> bool:
	return not drag.is_empty() or working > 0


## A click here would take hold of a line, not of what is in front of it.
func takes() -> bool:
	return busy() or hover.has("end") or hover.has("clog")


## The line to show in front of everything: -1 for none.
func in_front() -> int:
	return int(drag.get("line", working if working > 0 else hover.get("line", -1)))


## Once per frame. mouse: in world cells. free: the hand could take a line now.
func update(sim: SimWorld, delta: float, mouse: Vector2, free: bool) -> void:
	_sim = sim
	if not drag.is_empty():
		if sim.get_line_info(drag.line).is_empty():
			reset()
			return
		if _away(mouse, drag.from) > CLICK_WAY:
			drag.moved = true
		if drag.moved:
			port = sim.line_port_near(mouse, PORT_REACH)
			sim.set_line_end(drag.line, drag.end, Kind.HAND, -1, mouse)
		return
	port = {}
	if working > 0:
		if not sim.work_line(working, mouse, delta * WORK_REST + _away(mouse, _last) * WORK_SHAKE):
			working = 0 # it runs again (or the hand slipped off)
		_last = mouse
		return
	hover = at(mouse) if free else {}


## What of a line is at this place, or {}.
func at(p: Vector2) -> Dictionary:
	if _sim == null or _sim.is_covered(floori(p.x), floori(p.y)):
		return {}
	var best := {}
	var near := END_REACH
	for id in _sim.get_line_ids():
		var l := _sim.get_line_info(id)
		for e in 2:
			var d := _away(p, l.ends[e].pos)
			if d < near:
				near = d
				best = {line = id, end = e, away = d}
		# A clog right at an end: whichever is nearer.
		if int(l.clog) >= 0 and _away(p, l.clog_pos) < near:
			near = _away(p, l.clog_pos)
			best = {line = id, clog = true, material = l.clog_material, away = near}
	if not best.is_empty():
		return best
	var t := _sim.line_at(p, TUBE_REACH)
	if t.is_empty():
		return {}
	var l := _sim.get_line_info(t.line)
	if int(l.clog) >= 0 and absi(int(l.clog) - int(t.slot)) <= maxi(int(CLOG_REACH), int(l.clog_length) / 2 + 2):
		return {line = t.line, clog = true, material = t.material, away = 0.0}
	return {line = t.line, material = t.material}


## The left button went down: true if a line took it. laying: with the [line] tool.
func press(mouse: Vector2, laying: bool) -> bool:
	note = ""
	hover = at(mouse)
	_last = mouse
	if hover.has("end"):
		var e: Dictionary = _sim.get_line_info(hover.line).ends[hover.end]
		drag = {line = hover.line, end = hover.end, from = mouse, was = e, moved = false, fresh = false}
		return true
	if hover.has("clog"):
		working = hover.line
		return true
	if not laying:
		return false
	if _sim.is_covered(floori(mouse.x), floori(mouse.y)):
		note = "the door is shut"
		return true
	var from := _sim.line_port_near(mouse, PORT_REACH)
	if from.is_empty():
		from = {kind = Kind.OPEN, id = -1, pos = mouse}
	var id := _sim.add_line(from.kind, from.id, from.pos, Kind.HAND, -1, mouse)
	if id > 0:
		drag = {line = id, end = 1, from = mouse, was = {}, moved = true, fresh = true}
	return true


func release(mouse: Vector2) -> void:
	working = 0
	if drag.is_empty():
		return
	var d := drag
	drag = {}
	var to := port
	port = {}
	if not d.moved:
		if d.was.kind == Kind.LOOSE or d.was.kind == Kind.HAND:
			_sim.set_line_end(d.line, d.end, Kind.OPEN, -1, d.was.pos)
		else:
			_sim.seat_line_end(d.line, d.end)
		return
	if d.fresh and _away(mouse, d.from) < MIN_WAY:
		_sim.remove_line(d.line)
		note = "drag from where the line starts to where it ends"
		return
	if not to.is_empty() and _sim.set_line_end(d.line, d.end, to.kind, to.id, to.pos):
		return
	if _sim.is_covered(floori(mouse.x), floori(mouse.y)): # not through a shut door
		_sim.set_line_end(d.line, d.end, Kind.LOOSE, -1, mouse)
		note = "the door is shut"
		return
	_sim.set_line_end(d.line, d.end, Kind.OPEN, -1, mouse)


## The wheel over an end, or with one in hand, makes the line longer or shorter.
func nudge(by: int) -> bool:
	var d := drag if not drag.is_empty() else hover
	if not d.has("end"):
		return false
	var l := _sim.get_line_info(d.line)
	_sim.set_line_slack(d.line, clampf(snappedf(float(l.slack), SLACK_STEP) + by * SLACK_STEP, 1.0, 2.0))
	return true


## Puts a one-way valve in the line under the hand, turns it round, takes it out.
func cycle_one_way() -> bool:
	if hover.is_empty():
		return false
	var now := int(_sim.get_line_info(hover.line).one_way)
	_sim.set_line_one_way(hover.line, {0: 1, 1: -1, -1: 0}[now])
	return true


func remove() -> bool:
	if hover.is_empty():
		return false
	_sim.remove_line(hover.line)
	hover = {}
	return true


func _away(a: Vector2, b: Vector2) -> float:
	var w := float(Workshop.room.width)
	return Vector2(wrapf(a.x - b.x, -w * 0.5, w * 0.5), a.y - b.y).length()


# ------------------------------------------------------------------ words

func _name(m: int) -> String:
	var names := _sim.get_material_names()
	return names[m].replace("_", " ") if m > 0 and m < names.size() else "air"


## What is the matter with a line and what helps, or "".
func trouble(l: Dictionary) -> String:
	for e: Dictionary in l.ends:
		var what := "valve" if e.kind == Kind.VALVE else "tap"
		if float(e.strain) > 0.05:
			return "about to blow off the %s: let the pressure out, or keep clicking the end on" % what
		if e.kind == Kind.LOOSE:
			return "an end came off: drag the brass end back on"
	if int(l.clog) >= 0:
		var stuff := _name(l.clog_material)
		if l.clog_frozen:
			return "blocked by solid %s: warm the tube there until it melts" % stuff
		return "clogged with %s: hold the clog and shake it" % stuff
	for e: Dictionary in l.ends:
		if e.leaking:
			return "leaking at the %s: click the end to push it on" % ("valve" if e.kind == Kind.VALVE else "tap")
	return ""


## For the status lines at the top of the view.
func describe() -> PackedStringArray:
	var out := PackedStringArray()
	if note != "":
		out.append(note)
	var id := in_front()
	if id <= 0:
		return out
	var l := _sim.get_line_info(id)
	if l.is_empty():
		return out
	var flow := float(l.flow)
	out.append("line: %s   %d of %d cells full   %s%s" % [_name(int(hover.get("material", 0))), l.filled, int(l.length) * 2,
		"%.1f cells per tick" % absf(flow) if absf(flow) > 0.02 else "nothing moves",
		"   one-way valve" if int(l.one_way) != 0 else ""])
	out.append("pressure at its ends: %.2f and %.2f atm over the room   C one-way valve   Del remove" % [l.ends[0].over, l.ends[1].over])
	return out


# ------------------------------------------------------------------ drawing

const HOT := Color(1, 0.9, 0.5)


## Rings on what the hand is on or could reach, and a word on what helps.
func draw(on: Control, to_screen: Callable, cell_px: float, ports: Array) -> void:
	for p: Vector2 in ports:
		on.draw_arc(to_screen.call(p), 5.0 * cell_px, 0, TAU, 24, Color(HOT, 0.35), 1.5)
	if not port.is_empty():
		on.draw_arc(to_screen.call(port.pos), 6.0 * cell_px, 0, TAU, 24, HOT, 2.5)
	var id := in_front()
	if id <= 0:
		return
	var l := _sim.get_line_info(id)
	if l.is_empty():
		return
	var text := trouble(l)
	var spot := Vector2.INF
	if not drag.is_empty():
		spot = l.ends[drag.end].pos
		text = "let go to push it on" if not port.is_empty() else "let go to leave the end here   wheel: longer or shorter"
	elif working > 0:
		spot = l.clog_pos if int(l.clog) >= 0 else _last
		text = "blocked by solid %s: only heat helps" % _name(l.clog_material) if l.clog_frozen else "shake it"
	elif hover.has("end"):
		spot = l.ends[hover.end].pos
		if text == "":
			var on_port: bool = l.ends[hover.end].kind in [Kind.VALVE, Kind.TAP]
			text = "drag to move   " + ("click to push it on tight" if on_port else "wheel: longer or shorter")
	elif hover.has("clog"):
		spot = l.clog_pos
	if spot == Vector2.INF:
		if text == "":
			return
		spot = l.clog_pos if int(l.clog) >= 0 else _worst_end(l).pos
	var at_px: Vector2 = to_screen.call(spot)
	on.draw_arc(at_px, 6.0 * cell_px, 0, TAU, 24, Color(HOT, 0.8), 1.5)
	var font := ThemeDB.fallback_font
	var size := font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, 13)
	var p := at_px + Vector2(-size.x * 0.5, 6.0 * cell_px + 22.0)
	on.draw_rect(Rect2(p + Vector2(-5, -size.y), size + Vector2(10, 5)), Color(0, 0, 0, 0.6), true)
	on.draw_string(font, p, text, HORIZONTAL_ALIGNMENT_LEFT, -1, 13, HOT)


func _worst_end(l: Dictionary) -> Dictionary:
	var a: Dictionary = l.ends[0]
	var b: Dictionary = l.ends[1]
	var bad := func(e: Dictionary) -> float:
		return 2.0 if e.kind == Kind.LOOSE else float(e.strain) + (0.5 if e.leaking else 0.0)
	return a if bad.call(a) >= bad.call(b) else b
