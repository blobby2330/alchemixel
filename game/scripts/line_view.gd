extends Control
## Draws the fluid and gas lines (SimWorld.get_line_view): what is in them with
## the same shader as the world, and the tubes' walls, brass ends and drifting
## bands over it. Everything sits on the world's cells.

var _cells: TextureRect
var _tubes: TextureRect
var _mat: ShaderMaterial
var _tex := {} ## image name -> ImageTexture
var _img := {} ## image name -> the Image shown
var _shown := false
var _cam := Vector2i.ZERO


func _init() -> void:
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	clip_contents = true
	_mat = ShaderMaterial.new()
	_mat.shader = preload("res://shaders/cells.gdshader")
	_mat.set_shader_parameter("use_essences", true)
	_mat.set_shader_parameter("see_through", true)
	_cells = _rect()
	_cells.material = _mat
	_tubes = _rect()


func _rect() -> TextureRect:
	var r := TextureRect.new()
	r.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	r.stretch_mode = TextureRect.STRETCH_SCALE
	r.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	r.mouse_filter = Control.MOUSE_FILTER_IGNORE
	r.set_anchors_preset(Control.PRESET_FULL_RECT)
	add_child(r)
	return r


## The substances' looks, after the library changed.
func setup_look(world_width: int) -> void:
	_mat.set_shader_parameter("world_width", world_width)
	Substances.setup_shader(_mat)


## Shows the lines in the window of `cells` cells from world cell `cam`
## (only: just that one; -1: none).
func show_at(sim: SimWorld, rect: Rect2, cam: Vector2i, cells: Vector2i, time: float, only: int = 0) -> void:
	position = rect.position
	size = rect.size
	_cam = cam
	var v := sim.get_line_view(cam.x, cam.y, cells.x, cells.y, only) if only >= 0 else {}
	var resized: bool = _tex.is_empty() or Vector2i(_tex.cells.get_size()) != cells
	if v.is_empty() and not _shown and not resized:
		return # still nothing to show
	_shown = not v.is_empty()
	for k in ["cells", "essences", "tubes"]:
		# The texture objects stay: a GIF recording holds on to them.
		_img[k] = v.get(k, null)
		if _img[k] == null:
			_img[k] = Image.create_empty(cells.x, cells.y, false, Image.FORMAT_RGBA8)
		if not _tex.has(k):
			_tex[k] = ImageTexture.create_from_image(_img[k])
		elif resized:
			_tex[k].set_image(_img[k])
		else:
			_tex[k].update(_img[k])
	_cells.texture = _tex.cells
	_tubes.texture = _tex.tubes
	_mat.set_shader_parameter("essences", _tex.essences)
	_mat.set_shader_parameter("world_offset", cam)
	_mat.set_shader_parameter("time", time)


## For the Devkit's GIF recording (see devkit.gd).
func capture_layers(world_width: int) -> Array:
	var tint := GifRecorder.new()
	return [
		{view = _cells, image = func() -> Image:
			return tint.colorize(_img.cells, Substances.look_image, _cam.x, _cam.y, world_width, true) if _shown else null},
		{view = _tubes, image = func() -> Image: return _img.tubes if _shown else null},
	]
