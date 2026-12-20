class_name Brush
extends RefCounted
## The brush shared by the sandbox and the object editor: its shape and size,
## the cells it covers, and strokes, with an optional lock to a straight
## horizontal or vertical line (hold Shift while drawing).

enum Shape { ROUND, SQUARE }

const SHAPE_NAMES := ["round", "square"]
const LOCK_DEADZONE := 2 ## cells the mouse moves before a locked stroke picks its axis

var shape := Shape.ROUND
var radius := 4

var _offsets: Array[Vector2i] = []
var _offsets_key := ""
var _anchor := Vector2i.ZERO ## where the stroke started
var _axis := 0 ## locked stroke: 0 not decided yet, 1 horizontal, 2 vertical
var _last := Vector2i.ZERO
var _active := false
var _locking := false


func shape_name() -> String:
	return SHAPE_NAMES[shape]


func toggle_shape() -> void:
	shape = Shape.SQUARE if shape == Shape.ROUND else Shape.ROUND


## The cells the brush covers around (0, 0). Round matches the sim's circles
## (dx² + dy² <= r²); square is (2r + 1) cells a side.
func offsets() -> Array[Vector2i]:
	var key := "%d:%d" % [shape, radius]
	if key == _offsets_key:
		return _offsets
	_offsets_key = key
	_offsets.clear()
	var r := radius
	for dy in range(-r, r + 1):
		for dx in range(-r, r + 1):
			if shape == Shape.ROUND and dx * dx + dy * dy > r * r:
				continue
			_offsets.append(Vector2i(dx, dy))
	return _offsets


func covers(d: Vector2i) -> bool:
	if shape == Shape.SQUARE:
		return absi(d.x) <= radius and absi(d.y) <= radius
	return d.x * d.x + d.y * d.y <= radius * radius


# ------------------------------------------------------------------ strokes

func is_stroking() -> bool:
	return _active


## Starts a stroke at cell. Returns the cells to paint (the first dab).
func begin(cell: Vector2i) -> Array[Vector2i]:
	_active = true
	_anchor = cell
	_last = cell
	_axis = 0
	_locking = false
	return [cell]


## Continues the stroke to cell: the dab centers along the way, without gaps.
## With lock on, the stroke stays on the row or column it started on, along
## whichever way the mouse first moved.
func drag(cell: Vector2i, lock: bool) -> Array[Vector2i]:
	if not _active:
		return begin(cell)
	var to := constrain(cell, lock)
	var out := line(_last, to)
	if not out.is_empty():
		out.remove_at(0) # _last was painted already
	_last = to
	return out


func end() -> void:
	_active = false
	_axis = 0


## Where the stroke would go for a mouse at cell (for previews and drags).
func constrain(cell: Vector2i, lock: bool) -> Vector2i:
	if not lock or not _active:
		_locking = false
		_axis = 0
		return cell
	if not _locking: # Shift went down: lock from where the stroke is now
		_locking = true
		_anchor = _last
		_axis = 0
	if _axis == 0:
		var d := cell - _anchor
		if maxi(absi(d.x), absi(d.y)) < LOCK_DEADZONE:
			return _anchor
		_axis = 1 if absi(d.x) >= absi(d.y) else 2
	return Vector2i(cell.x, _anchor.y) if _axis == 1 else Vector2i(_anchor.x, cell.y)


## The locked stroke's row or column, to draw a guide: [anchor, axis] with
## axis 0 (not decided yet), 1 horizontal or 2 vertical; [] when not locked.
func lock_guide() -> Array:
	return [_anchor, _axis] if _active and _locking else []


## Every cell on the line from a to b (Bresenham), both ends included.
static func line(a: Vector2i, b: Vector2i) -> Array[Vector2i]:
	var out: Array[Vector2i] = []
	var dx := absi(b.x - a.x)
	var dy := -absi(b.y - a.y)
	var sx := 1 if a.x < b.x else -1
	var sy := 1 if a.y < b.y else -1
	var err := dx + dy
	var p := a
	while true:
		out.append(p)
		if p == b:
			break
		var e2 := 2 * err
		if e2 >= dy:
			err += dy
			p.x += sx
		if e2 <= dx:
			err += dx
			p.y += sy
	return out


## The cells under dabs at each center, each once, as x, y pairs for
## SimWorld.paint_cells.
func footprint(centers: Array[Vector2i]) -> PackedInt32Array:
	var out := PackedInt32Array()
	var offs := offsets()
	if centers.size() == 1:
		out.resize(offs.size() * 2)
		var k := 0
		for o in offs:
			out[k] = centers[0].x + o.x
			out[k + 1] = centers[0].y + o.y
			k += 2
		return out
	var seen := {}
	for c in centers:
		for o in offs:
			var p := c + o
			if seen.has(p):
				continue
			seen[p] = true
			out.append(p.x)
			out.append(p.y)
	return out
