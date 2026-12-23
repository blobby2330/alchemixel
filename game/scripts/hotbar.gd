class_name Hotbar
extends Control
## The player's hotbar: eight slots that each hold one handheld body, whole.
##
## A stowed body leaves the world with everything in it (a vial keeps its
## liquid, its heat, its cracks) and comes back upright in the hand. The sim
## keeps the bodies themselves (SimWorld.stow_vessel); a slot only holds the
## token, a name and an icon. Drawn as a row of slots; the sandbox does the
## input (keys 1-8, dropping a held body on a slot, clicking a slot).

signal slot_clicked(slot: int)

const SLOTS := 8
const MAX_SIZE := 128 ## cells: bodies longer than this on either side do not fit in a slot (a ladle is 65)
const SLOT_CELLS := 20 ## a slot's size in world cells, so icons show at the world's scale or smaller

var sim: SimWorld
var color_of: Callable ## material id -> Color, for icons
var cell_px := 3 ## screen pixels per cell (follows the view)
var selected := -1 ## the slot last used (highlighted)
var _refused := {} ## slot -> seconds left of a red flash (a body that would not go in)
var _slots: Array = [] ## per slot: {} or {token, name, icon (ImageTexture), info}


func _init() -> void:
	for i in SLOTS:
		_slots.append({})
	mouse_filter = Control.MOUSE_FILTER_STOP


func slot_size() -> float:
	return SLOT_CELLS * cell_px * 0.75


func _get_minimum_size() -> Vector2:
	var s := slot_size()
	return Vector2(SLOTS * (s + 4) + 4, s + 8)


func is_empty(slot: int) -> bool:
	return slot < 0 or slot >= SLOTS or _slots[slot].is_empty()


func slot_name(slot: int) -> String:
	return "" if is_empty(slot) else str(_slots[slot].name)


## The slot under a screen point, or -1.
func slot_at(screen: Vector2) -> int:
	var p := screen - global_position
	var s := slot_size()
	if p.y < 4 or p.y > 4 + s:
		return -1
	var i := int(floor((p.x - 4) / (s + 4)))
	if i < 0 or i >= SLOTS or p.x - 4 - i * (s + 4) > s:
		return -1
	return i


## Why the body cannot go in a slot ("" if it can).
func refuse_reason(id: int) -> String:
	var v := sim.get_vessel_info(id)
	if v.is_empty():
		return "nothing to stow"
	return size_reason(int(v.w), int(v.h))


func size_reason(w: int, h: int) -> String:
	if maxi(w, h) > MAX_SIZE:
		return "too big for the hotbar (%d x %d cells; up to %d)" % [w, h, MAX_SIZE]
	return ""


## Puts a body that is already out of the world (a stow token) in an empty slot.
func put_token(slot: int, token: int, display_name: String) -> void:
	var info := sim.get_stowed_info(token)
	_slots[slot] = {token = token, name = display_name, icon = _icon(info), info = info}
	selected = slot
	queue_redraw()


## Empties a slot and returns its token (0 if there was none).
func pull_token(slot: int) -> int:
	if is_empty(slot):
		return 0
	var token := int(_slots[slot].token)
	_slots[slot] = {}
	selected = slot
	queue_redraw()
	return token


## Takes the body out of the world into an empty slot. False if it could not.
func stow(slot: int, id: int, display_name: String) -> bool:
	if not is_empty(slot) or slot < 0 or slot >= SLOTS or refuse_reason(id) != "":
		return false
	var token := sim.stow_vessel(id)
	if token <= 0:
		return false
	put_token(slot, token, display_name)
	return true


## Stows the body into a taken slot and takes what was there out at (x, y)
## (where the stowed body was). Returns the id of what came out, or -1 (and
## nothing changed).
func swap(slot: int, id: int, display_name: String, x: float, y: float) -> int:
	if is_empty(slot) or refuse_reason(id) != "":
		return -1
	var token := sim.stow_vessel(id)
	if token <= 0:
		return -1
	var out := sim.unstow_vessel(int(_slots[slot].token), x, y)
	if out < 0:
		# No room for it here: put the stowed one back where it was.
		sim.unstow_vessel(token, x, y)
		return -1
	put_token(slot, token, display_name)
	return out


## Puts the slot's body back in the world, upright, centred on (x, y).
## Returns its id, or -1 (and the slot keeps it).
func take(slot: int, x: float, y: float) -> int:
	if is_empty(slot):
		return -1
	var id := sim.unstow_vessel(int(_slots[slot].token), x, y)
	if id < 0:
		return -1
	_slots[slot] = {}
	selected = slot
	queue_redraw()
	return id


func clear_all() -> void:
	for i in SLOTS:
		if not _slots[i].is_empty():
			sim.forget_stowed(int(_slots[i].token))
		_slots[i] = {}
	queue_redraw()


func _icon(info: Dictionary) -> ImageTexture:
	var w: int = info.w
	var h: int = info.h
	var img := Image.create(w, h, false, Image.FORMAT_RGBA8)
	var px: PackedInt32Array = info.pixels
	for y in h:
		for x in w:
			var m := px[y * w + x]
			if m > 0:
				img.set_pixel(x, y, color_of.call(m) if color_of.is_valid() else Color.WHITE)
	return ImageTexture.create_from_image(img)


func _gui_input(event: InputEvent) -> void:
	if event is InputEventMouseButton and event.pressed and event.button_index == MOUSE_BUTTON_LEFT:
		var i := slot_at(event.global_position)
		if i >= 0:
			slot_clicked.emit(i)
			accept_event()


func _draw() -> void:
	var s := slot_size()
	draw_rect(Rect2(Vector2.ZERO, size), Color(0, 0, 0, 0.35), true)
	var font := get_theme_default_font()
	var hover := slot_at(get_viewport().get_mouse_position())
	for i in SLOTS:
		var r := Rect2(Vector2(4 + i * (s + 4), 4), Vector2(s, s))
		draw_rect(r, Color(0.12, 0.1, 0.09, 0.8), true)
		if _refused.has(i):
			draw_rect(r, Color(1, 0.2, 0.15, 0.5 * _refused[i] / 0.6), true)
		var edge := Color(1, 0.85, 0.45, 0.9) if i == selected else (Color(1, 1, 1, 0.6) if i == hover else Color(1, 1, 1, 0.25))
		draw_rect(r, edge, false, 1.0)
		if not _slots[i].is_empty():
			var tex: ImageTexture = _slots[i].icon
			var ts := Vector2(tex.get_size())
			# World scale if it fits, smaller if not; whole pixels only.
			var k := minf(float(cell_px), (s - 6) / maxf(ts.x, ts.y))
			if k >= 1.0:
				k = floor(k)
			var dsz := ts * k
			draw_texture_rect(tex, Rect2(r.position + (r.size - dsz) * 0.5, dsz), false)
		draw_string(font, r.position + Vector2(3, 12), str(i + 1), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, Color(1, 1, 1, 0.7))
	if hover >= 0 and not _slots[hover].is_empty():
		var info: Dictionary = _slots[hover].info
		var tip := "%s  (%d cells inside)" % [_slots[hover].name, info.contents]
		draw_string(font, Vector2(4, s + 22), tip, HORIZONTAL_ALIGNMENT_LEFT, -1, 12, Color(1, 1, 1, 0.85))


## A short red flash on a slot (something could not go in or come out).
func flash_refused(slot: int) -> void:
	if slot >= 0 and slot < SLOTS:
		_refused[slot] = 0.6


func _process(delta: float) -> void:
	for k in _refused.keys():
		_refused[k] -= delta
		if _refused[k] <= 0.0:
			_refused.erase(k)
	queue_redraw() # hover highlight
