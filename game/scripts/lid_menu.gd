extends Control
## The lid menu: four choices around the mouse for the vessel under it. Hold
## the key, move towards one and let go; or tap the key and click one. The
## middle is no choice.

signal chosen(vessel: int, kind: int)

const INNER := 22.0 ## pixels: closer to the middle nothing is chosen
const OUTER := 92.0
## Up, right, down, left: [LidKind (see World::set_lid), label, what it does]
const CHOICES := [
	[1, "Cork", "pops out under pressure"],
	[2, "Stopper", "holds until the glass breaks"],
	[0, "Take off", "lets the pressure out"],
	[3, "Valve", "a stopper you can open by turning"],
]

var vessel := -1
var current := 0 ## the lid it has now
var _middle := Vector2.ZERO
var _colors: Array = [] ## one per choice, for its picture


func _init() -> void:
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	set_anchors_preset(Control.PRESET_FULL_RECT)
	visible = false


## at: pixels. colors: what each lid is made of, in the order of CHOICES.
func open(id: int, lid: int, at: Vector2, colors: Array) -> void:
	vessel = id
	current = lid
	_colors = colors
	var win := get_viewport_rect().size
	_middle = at.clamp(Vector2.ONE * (OUTER + 8.0), win - Vector2.ONE * (OUTER + 30.0))
	visible = true
	queue_redraw()


func close() -> void:
	visible = false
	vessel = -1


## The choice the mouse points at (index), or -1.
func pointed() -> int:
	var d := get_viewport().get_mouse_position() - _middle
	if d.length() < INNER:
		return -1
	return posmod(roundi((d.angle() + PI * 0.5) / (PI * 0.5)), 4)


## Takes the choice under the mouse and closes. False (and it stays open) if
## the mouse is in the middle.
func pick() -> bool:
	var i := pointed()
	if i < 0:
		return false
	var id := vessel
	close()
	chosen.emit(id, CHOICES[i][0])
	return true


func _process(_delta: float) -> void:
	if visible:
		queue_redraw()


func _draw() -> void:
	var on := pointed()
	var font := ThemeDB.fallback_font
	for i in 4:
		var mid := -PI * 0.5 + i * PI * 0.5
		var pts: PackedVector2Array = []
		for k in 13:
			pts.append(_middle + Vector2.from_angle(mid + (k / 12.0 - 0.5) * (PI * 0.5 - 0.06)) * OUTER)
		for k in 13:
			pts.append(_middle + Vector2.from_angle(mid - (k / 12.0 - 0.5) * (PI * 0.5 - 0.16)) * INNER)
		var off: bool = CHOICES[i][0] == 0 and current == 0
		draw_colored_polygon(pts, Color(0.32, 0.24, 0.14, 0.95) if i == on and not off else Color(0.1, 0.08, 0.07, 0.88))
		var here: bool = CHOICES[i][0] == current and current != 0
		pts.append(pts[0])
		draw_polyline(pts, Color(1, 0.9, 0.5, 0.95 if i == on or here else 0.3), 2.0 if here else 1.0)
		var at := _middle + Vector2.from_angle(mid) * (INNER + OUTER) * 0.5
		_draw_lid(i, at + Vector2(0, -10), 0.35 if off else 1.0)
		_text(font, at + Vector2(0, 18), CHOICES[i][1], 13, Color(1, 1, 1, 0.35 if off else 0.95))
	if on >= 0:
		var at := _middle + Vector2(0, OUTER + 18)
		var w := font.get_string_size(CHOICES[on][2], HORIZONTAL_ALIGNMENT_LEFT, -1, 13).x
		draw_rect(Rect2(at - Vector2(w * 0.5 + 6, 14), Vector2(w + 12, 19)), Color(0.06, 0.05, 0.04, 0.92))
		_text(font, at, CHOICES[on][2], 13, Color(1, 0.9, 0.5))


func _text(font: Font, at: Vector2, text: String, size: int, col: Color) -> void:
	var w := font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, size).x
	at.x -= w * 0.5
	draw_string_outline(font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, size, 4, Color(0, 0, 0, col.a))
	draw_string(font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, size, col)


## A bottle's neck with that lid, in blocks of 2 pixels.
func _draw_lid(i: int, at: Vector2, alpha: float) -> void:
	var glass := Color(0.62, 0.82, 0.88, 0.8 * alpha)
	var c := Color(_colors[i] if i < _colors.size() else Color.WHITE, alpha)
	var block := func(x: int, y: int, w: int, h: int, col: Color) -> void:
		draw_rect(Rect2(at + Vector2(x, y) * 2.0, Vector2(w, h) * 2.0), col, true)
	block.call(-4, -2, 1, 7, glass)
	block.call(3, -2, 1, 7, glass)
	match CHOICES[i][0]:
		1:
			block.call(-3, -4, 6, 5, c)
		2:
			block.call(-3, -2, 6, 3, c)
			block.call(-5, -4, 10, 2, c)
		3:
			block.call(-3, -2, 6, 3, c)
			block.call(-1, -5, 2, 3, c)
			block.call(-4, -7, 8, 2, c)
		0:
			block.call(-3, -8, 6, 3, c)
