extends RefCounted
## Draws the workshop's still layers (see workshop.gd) around the simulation's
## view: add `behind` to the scene before it and `front` after it, then call
## show_at each frame. Every layer comes out at one texel per cell, on the same
## grid as the simulation, so nothing is ever off by part of a pixel.

const BASE := Color(0.02, 0.015, 0.015) ## behind everything, where no backdrop reaches

var behind := Control.new()
var front := Control.new()

var _views := {} ## name -> TextureRect
var _shaders: Array[ShaderMaterial] = []
var _key := [] ## what the textures show now
var _cam := Vector2i.ZERO
var _blank := {} ## views that show nothing now
var _pictures := {} ## name -> the Image shown, for the layers that are not cells


func _init() -> void:
	for c: Control in [behind, front]:
		c.mouse_filter = Control.MOUSE_FILTER_IGNORE
		c.clip_contents = true
	var base := ColorRect.new()
	base.color = BASE
	base.set_anchors_preset(Control.PRESET_FULL_RECT)
	base.mouse_filter = Control.MOUSE_FILTER_IGNORE
	behind.add_child(base)
	for n in ["backdrop", "wall", "wall_pictures", "back", "back_pictures"]:
		_add(behind, n)
	for n in ["front", "front_pictures"]:
		_add(front, n)
	setup_shaders()


func _add(parent: Control, n: String) -> void:
	var r := TextureRect.new()
	r.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	r.stretch_mode = TextureRect.STRETCH_SCALE
	r.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	r.mouse_filter = Control.MOUSE_FILTER_IGNORE
	r.set_anchors_preset(Control.PRESET_FULL_RECT)
	if n in Workshop.LAYERS:
		var m := ShaderMaterial.new()
		m.shader = preload("res://shaders/cells.gdshader")
		m.set_shader_parameter("see_through", true)
		r.material = m
		_shaders.append(m)
	parent.add_child(r)
	_views[n] = r


## Call when the substances' looks changed.
func setup_shaders() -> void:
	for m in _shaders:
		Substances.setup_shader(m)


## Shows the window of `cells` cells from world cell `cam`, over `rect` of the
## parent. `hidden`: items the caller draws itself (uid -> true).
func show_at(rect: Rect2, cam: Vector2i, cells: Vector2i, hidden: Dictionary = {}) -> void:
	for c: Control in [behind, front]:
		c.position = rect.position
		c.size = rect.size
	var now := Time.get_ticks_msec() / 1000.0
	for m in _shaders:
		m.set_shader_parameter("time", now)
	var no_wall: bool = not _views.wall.visible
	var key := [cam, cells, Workshop.version, no_wall]
	if key == _key:
		return
	_key = key
	_cam = cam
	for n: String in _views:
		var img: Image
		if n == "backdrop":
			img = Workshop.backdrop_image(cam, cells, no_wall)
		elif n.ends_with("_pictures"):
			img = Workshop.pictures_image(n.trim_suffix("_pictures"), cam, cells, hidden)
		else:
			img = Workshop.layer(n).get_view_image(cam.x, cam.y, cells.x, cells.y)
		if not n in Workshop.LAYERS:
			_pictures[n] = img
		_set_image(_views[n], img, cells)
	for n in ["wall", "back", "front"]:
		var shade := _shade(n)
		var tint := Vector4(shade, shade, shade, 1.0)
		var m: ShaderMaterial = _views[n].material
		m.set_shader_parameter("world_width", int(Workshop.room.width))
		m.set_shader_parameter("world_offset", cam)
		m.set_shader_parameter("layer_tint", tint)
		_views[n + "_pictures"].self_modulate = Color(tint.x, tint.y, tint.z)


func _shade(n: String) -> float:
	return {wall = float(Workshop.room.wall_shade), back = float(Workshop.room.back_shade)}.get(n, 1.0)


## The texture object stays the same while the size does (a GIF recording holds
## on to it), so a layer with nothing to show gets a blank picture.
func _set_image(view: TextureRect, img: Image, cells: Vector2i) -> void:
	var tex: ImageTexture = view.texture
	if img == null:
		if _blank.has(view) and tex.get_size() == Vector2(cells):
			return
		_blank[view] = true
		img = Image.create_empty(cells.x, cells.y, false, Image.FORMAT_RGBA8)
	else:
		_blank.erase(view)
	if tex == null or tex.get_size() != Vector2(img.get_size()):
		view.texture = ImageTexture.create_from_image(img)
	else:
		tex.update(img)


func set_layer_visible(n: String, on: bool) -> void:
	_views[n].visible = on
	if _views.has(n + "_pictures"):
		_views[n + "_pictures"].visible = on


func is_layer_visible(n: String) -> bool:
	return _views[n].visible


## True where something in front (a closed door) hides the world cell.
func front_covers(x: int, y: int) -> bool:
	return front.visible and Workshop.front.material_at(x, y) != 0


## The layers for the Devkit's GIF recording (see devkit.gd): those behind the
## simulation, or those in front of it.
func capture_layers(in_front: bool) -> Array:
	var out: Array = []
	for n: String in _views:
		var v: TextureRect = _views[n]
		if n.begins_with("front") != in_front or not v.is_visible_in_tree():
			continue
		var l := {view = v, origin = _cam, wrap = int(Workshop.room.width), see_through = true}
		if n in Workshop.LAYERS:
			var s := _shade(n)
			l.sim = Workshop.layer(n)
			l.tint = Color(s, s, s)
		else:
			l.image = func() -> Image: return _pictures.get(n)
		out.append(l)
	return out
