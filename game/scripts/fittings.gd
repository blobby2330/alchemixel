extends RefCounted
## The shop's fittings at work: cabinet doors, taps, drains, and the valves on
## vessels' lids. Where they are comes from the workshop's layout
## (Workshop.fittings) and what they look like from its front layer; this keeps
## how far each is open, takes the hand's clicks and turns, and tells the
## simulation (ports and covers, see sim/include/alx/world.h).
##
## Doors and plugs: one click. Taps and valves: hold the handle and circle it,
## as if turning it by hand, against the clock to open. Farther out the same
## motion turns it less, so pulling away gives a finer touch. A click without
## turning shuts it, or opens it again as far as it last was.

const REACH := 5.0 ## cells around a handle that count as on it
const TURN_DEAD := 2.0 ## closer to the middle than this, the angle means nothing
const CLICK_TURN := 0.12 ## radians: turned less than this, it was a click
const MOVE_TIME := 0.18 ## seconds a door or plug takes
const FIRST_OPENING := 0.5 ## how far a click opens a tap that was never turned
const VALVE_LID := 3 ## LidKind::Valve

var doors_on := true ## false: doors are hidden (V) and cover nothing
var hover := {} ## the fitting under the hand, or {}
var turning := {} ## the one being turned

var _sim: SimWorld
var _set := {} ## fitting key -> how far it should be open, 0..1
var _last := {} ## key -> how far it was open before it was shut
var _ports := {} ## key -> [port handle, port's fitting]
var _grip := NAN ## the mouse's angle around the handle, last seen
var _turned := 0.0


## Puts the fittings of the layout into a world, after either changed.
func sync(sim: SimWorld) -> void:
	_sim = sim
	var old := _ports
	_ports = {}
	var keys := {}
	for f in Workshop.fittings:
		keys[f.key] = true
		if f.kind == "door":
			continue
		var m := 0
		if f.kind == "tap":
			m = sim.find_material(Objects.resolve(f).name)
			if m <= 0:
				continue
		_ports[f.key] = [sim.add_port(f.port, m, 0.0), f]
		if old.has(f.key): # a line on it stays on
			sim.move_line_port(old[f.key][0], _ports[f.key][0])
	for k in old:
		sim.remove_port(old[k][0])
	for k in _set.keys():
		if not keys.has(k):
			_set.erase(k)
	if not turning.is_empty() and not turning.has("vessel") and not keys.has(turning.key):
		turning = {}
	hover = {}
	_apply()


## Before the simulation makes a new world: the handles mean nothing in it.
func forget_ports() -> void:
	_ports.clear()


## Where lines could go on: the mouths of the taps, and valves on lids.
func line_ports() -> Array:
	var out: Array = []
	for k in _ports:
		var f: Dictionary = _ports[k][1]
		if f.kind == "tap":
			out.append(Rect2(f.port).get_center())
	for id in _sim.get_vessel_ids():
		var v := _sim.get_vessel_info(id)
		if int(v.lid) == VALVE_LID:
			out.append(v.valve_pos)
	return out


## How far a place is from a fitting's handle, in cells.
func distance(f: Dictionary, p: Vector2) -> float:
	return _away(p, handle(f))


## Everything as the layout starts it.
func reset() -> void:
	_set.clear()
	_last.clear()
	turning = {}
	Workshop.reset_poses()


## How far a fitting is open (or, for a door on the move, will be), 0..1.
func setting(f: Dictionary) -> float:
	if f.has("vessel"):
		return float(_sim.get_vessel_info(f.vessel).get("valve", 0.0))
	return _set.get(f.key, f.start)


func set_setting(f: Dictionary, v: float) -> void:
	v = clampf(v, 0.0, 1.0)
	if f.has("vessel"):
		_sim.set_valve(f.vessel, v)
		return
	_set[f.key] = v
	_apply()


func set_doors_on(on: bool) -> void:
	doors_on = on
	_apply()


## Tells the simulation: how hard the taps run, and what the doors hide.
func _apply() -> void:
	if _sim == null:
		return
	for k in _ports:
		var f: Dictionary = _ports[k][1]
		_sim.set_port_rate(_ports[k][0], float(f.flow) * setting(f))
	var covers: Array = []
	for f in Workshop.fittings:
		if f.kind == "door" and doors_on and setting(f) < 0.5:
			covers.append(Rect2i(Workshop.wrap_x(f.part.position.x), f.part.position.y, f.part.size.x, f.part.size.y))
	_sim.set_covers(covers)


## A shut door hides this cell.
func covers(cell: Vector2i) -> bool:
	return _sim != null and _sim.is_covered(cell.x, cell.y)


static func is_turned(f: Dictionary) -> bool:
	return f.has("vessel") or f.get("kind", "") == "tap"


## Once per frame. mouse: in world cells. free: the hand could take a fitting
## now. pace: how much of the motion counts (the careful key).
func update(delta: float, mouse: Vector2, free: bool, pace: float) -> void:
	for f in Workshop.fittings:
		var to := setting(f)
		var now := Workshop.pose(f)
		if now != to:
			Workshop.set_pose(f, to if is_turned(f) else move_toward(now, to, delta / MOVE_TIME))
	if not turning.is_empty():
		var at := handle(turning)
		if at == Vector2.INF:
			turning = {}
			return
		var d := mouse - at
		d.x = _wrap(d.x)
		if d.length() < TURN_DEAD:
			_grip = NAN
			return
		if not is_nan(_grip):
			var by := wrapf(d.angle() - _grip, -PI, PI)
			_turned += absf(by)
			if _turned > CLICK_TURN:
				set_setting(turning, setting(turning) - by * pace / TAU)
		_grip = d.angle()
		return
	hover = at_cell(mouse) if free else {}


## Where a fitting's handle is, or INF if it is gone.
func handle(f: Dictionary) -> Vector2:
	if not f.has("vessel"):
		return Workshop.handle_of(f)
	var v := _sim.get_vessel_info(f.vessel)
	return v.valve_pos if int(v.get("lid", 0)) == VALVE_LID else Vector2.INF


## The fitting a click at this place would take, or {}.
func at_cell(p: Vector2) -> Dictionary:
	var best := {}
	var near := REACH
	var hidden := covers(Vector2i(p.floor()))
	if not hidden:
		for id in _sim.get_vessel_ids():
			var v := _sim.get_vessel_info(id)
			if int(v.lid) != VALVE_LID:
				continue
			var d := _away(p, v.valve_pos)
			if d < near:
				near = d
				best = {vessel = id, kind = "valve", title = "valve"}
	for f in Workshop.fittings:
		if f.kind == "door":
			if not doors_on:
				continue
			var x: float = _wrap(p.x - f.part.position.x - f.part.size.x * 0.5) + f.part.size.x * 0.5
			if setting(f) < 0.5 and x >= 0.0 and x < f.part.size.x and p.y >= f.part.position.y and p.y < f.part.end.y:
				return f # shut: there is nothing else to click there
		elif hidden:
			continue
		var d := _away(p, Workshop.handle_of(f))
		if d < near:
			near = d
			best = f
	return best


## The left button went down: true if a fitting took it.
func press(mouse: Vector2) -> bool:
	hover = at_cell(mouse)
	if hover.is_empty():
		return false
	if is_turned(hover):
		turning = hover
		_grip = NAN
		_turned = 0.0
	else:
		toggle(hover)
	return true


## Opens the shut door at this place. False if there is none.
func open_door(mouse: Vector2) -> bool:
	var f := at_cell(mouse)
	if f.is_empty() or f.kind != "door" or setting(f) >= 0.5:
		return false
	toggle(f)
	return true


func release() -> void:
	if not turning.is_empty() and _turned <= CLICK_TURN:
		toggle(turning)
	turning = {}


func toggle(f: Dictionary) -> void:
	var now := setting(f)
	if not is_turned(f):
		set_setting(f, 0.0 if now >= 0.5 else 1.0)
		return
	var k: Variant = f.vessel if f.has("vessel") else f.key
	if now > 0.0:
		_last[k] = now
		set_setting(f, 0.0)
	else:
		set_setting(f, _last.get(k, FIRST_OPENING))


## The wheel over a tap or valve nudges it. False if the hand is on none.
func nudge(by: float) -> bool:
	var f := turning if not turning.is_empty() else hover
	if f.is_empty() or not is_turned(f):
		return false
	_turned = maxf(_turned, CLICK_TURN * 2.0) # letting go after this is no click
	set_setting(f, setting(f) + by)
	return true


func _wrap(dx: float) -> float:
	var w := float(Workshop.room.width)
	return wrapf(dx, -w * 0.5, w * 0.5)


func _away(a: Vector2, b: Vector2) -> float:
	return Vector2(_wrap(a.x - b.x), a.y - b.y).length()


# ------------------------------------------------------------------ drawing

const HOT := Color(1, 0.9, 0.5)


## The ring around a tap or valve in hand, and a word on what a click does.
## to_screen: world cells -> pixels of `on`.
func draw(on: Control, to_screen: Callable, mouse: Vector2) -> void:
	var f := turning if not turning.is_empty() else hover
	if f.is_empty():
		return
	var world := handle(f)
	if world == Vector2.INF:
		return
	var at: Vector2 = to_screen.call(world)
	var text := ""
	if not is_turned(f):
		var is_open := setting(f) >= 0.5
		if f.kind == "door":
			text = "click to shut" if is_open else "click to open"
		else:
			text = "click to drop the plug" if is_open else "click to pull the plug"
		on.draw_arc(at, 11.0, 0, TAU, 24, Color(HOT, 0.8), 1.5)
	else:
		var v := setting(f)
		const R := 24.0
		on.draw_arc(at, R, 0, TAU, 40, Color(0, 0, 0, 0.5), 7.0)
		on.draw_arc(at, R, 0, TAU, 40, Color(1, 1, 1, 0.25), 4.0)
		if v > 0.0:
			on.draw_arc(at, R, -PI * 0.5 - TAU * v, -PI * 0.5, 40, HOT, 4.0)
		# Which way opens it: an arrow against the clock.
		var tip := at + Vector2.from_angle(-PI * 0.5 - TAU * v) * R
		var along := Vector2.from_angle(-PI - TAU * v)
		var out := (tip - at).normalized()
		if v < 1.0:
			on.draw_colored_polygon([tip + along * 9.0, tip + out * 6.0, tip - out * 6.0], HOT)
		if not turning.is_empty():
			on.draw_line(at, mouse, Color(HOT, 0.5), 1.0)
			on.draw_circle(mouse, 3.0, HOT)
		text = "%d%%" % roundi(v * 100.0) if v > 0.0 else "shut"
		if turning.is_empty():
			text += "   hold and circle to turn"
	var font := ThemeDB.fallback_font
	var size := font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, 13)
	var p := at + Vector2(-size.x * 0.5, 48.0)
	on.draw_rect(Rect2(p + Vector2(-5, -size.y), size + Vector2(10, 5)), Color(0, 0, 0, 0.6), true)
	on.draw_string(font, p, text, HORIZONTAL_ALIGNMENT_LEFT, -1, 13, HOT)
