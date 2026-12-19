class_name SwatchCard
extends VBoxContainer
## Four standard poses of one substance, drawn with its real look: a pool or
## pile, a falling stream, a block against air and the same block hot. Static
## (nothing simulates), redrawn whenever the substance changes.

const W := 128 ## the card's tiny world (a multiple of 128 by 64)
const H := 64
const SHOWN := 32 ## rows shown (the bottom of the world)
const SCALE := 3

var substance := ""

var _sim: SimWorld
var _view: TextureRect
var _tex: ImageTexture
var _shader: ShaderMaterial
var _dirty := true
var _time := 0.0


func _ready() -> void:
	_sim = SimWorld.new()
	_sim.create(W, H, 1)
	Substances.attach(_sim)
	_view = TextureRect.new()
	_view.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_view.stretch_mode = TextureRect.STRETCH_SCALE
	_view.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	_view.custom_minimum_size = Vector2(W, SHOWN) * SCALE
	_view.size_flags_horizontal = Control.SIZE_SHRINK_BEGIN
	_shader = ShaderMaterial.new()
	_shader.shader = load("res://shaders/cells.gdshader")
	_shader.set_shader_parameter("world_offset", Vector2i(0, H - SHOWN))
	_view.material = _shader
	_view.tooltip_text = "Pool or pile, stream, block, block at 900 °C"
	add_child(_view)
	var labels := HBoxContainer.new()
	for t in ["pool / pile", "stream", "block", "hot"]:
		var l := Label.new()
		l.text = t
		l.custom_minimum_size.x = 32 * SCALE
		l.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
		l.add_theme_color_override("font_color", Color(1, 1, 1, 0.55))
		l.add_theme_font_size_override("font_size", 12)
		labels.add_child(l)
	labels.add_theme_constant_override("separation", 0)
	add_child(labels)
	Substances.changed.connect(func(_o: Object) -> void: _dirty = true)


func show_substance(name: String) -> void:
	substance = name
	_dirty = true


func _process(delta: float) -> void:
	if not is_visible_in_tree():
		return
	_time += delta
	_shader.set_shader_parameter("time", _time)
	if _dirty:
		_dirty = false
		_redraw()


func _redraw() -> void:
	Substances.setup_shader(_shader)
	_sim.clear()
	var m := _sim.find_material(substance)
	if m > 0:
		var top := H - SHOWN
		var phase := str(Substances.get_value(substance, "phase"))
		# Pool (liquids, gases) or pile (powders, solids).
		if phase == "powder" or phase == "solid":
			for i in 12:
				for x in range(16 - (14 - i), 16 + (14 - i)):
					_sim.paint(x, H - 1 - i, 0, m, false)
		else:
			for y in range(H - 10, H):
				for x in range(2, 30):
					_sim.paint(x, y, 0, m, false)
		# Stream with a splash.
		for y in range(top, H):
			for x in range(46, 50):
				_sim.paint(x, y, 0, m, false)
		for x in range(40, 56):
			_sim.paint(x, H - 1, 0, m, false)
		# Block, and the same block hot.
		for y in range(top + 8, H):
			for x in range(68, 92):
				_sim.paint(x, y, 0, m, false)
			for x in range(100, 124):
				_sim.paint(x, y, 0, m, false)
				_sim.heat(x, y, 0, 900.0 - Substances.get_value(substance, "spawn_temp"))
	var img := _sim.get_view_image(0, H - SHOWN, W, SHOWN)
	if _tex == null:
		_tex = ImageTexture.create_from_image(img)
		_view.texture = _tex
	else:
		_tex.update(img)
