extends Control
## Draws what the hand has lifted in front of the world (SimWorld.lift_*):
## the thing itself with the same shader as the world, a shadow so it reads as
## nearer, red where it does not fit, and a green outline where it will snap
## to if that is not quite where it is. Everything sits on the world's cells.

const SHADOW_OFFSET := Vector2(3, 4) ## cells

var _shadow: TextureRect
var _clip: TextureRect ## the thing's silhouette: the cells show only through it
var _cells: TextureRect
var _marks: TextureRect
var _mat: ShaderMaterial
var _tex := {} ## image name -> ImageTexture


func _init() -> void:
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	clip_contents = true
	visible = false
	_shadow = _rect(self)
	_shadow.modulate = Color(0, 0, 0, 0.35)
	_clip = _rect(self)
	_clip.clip_children = CanvasItem.CLIP_CHILDREN_ONLY
	_cells = _rect(_clip)
	_marks = _rect(self)
	_mat = ShaderMaterial.new()
	_mat.shader = load("res://shaders/cells.gdshader")
	_mat.set_shader_parameter("use_essences", true)
	_mat.set_shader_parameter("see_through", true) # the room shows through empty glass
	_cells.material = _mat


func _rect(parent: Node) -> TextureRect:
	var r := TextureRect.new()
	r.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	r.stretch_mode = TextureRect.STRETCH_SCALE
	r.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	r.mouse_filter = Control.MOUSE_FILTER_IGNORE
	parent.add_child(r)
	return r


## The substances' looks, after the library changed.
func setup_look(world_width: int) -> void:
	_mat.set_shader_parameter("world_width", world_width)
	Substances.setup_shader(_mat)


## Shows a SimWorld.get_lift_view() ({} hides it). corner is where its
## top-left cell goes, in cells from this control's own corner.
func show_view(v: Dictionary, corner: Vector2, cell_px: float, time: float) -> void:
	visible = not v.is_empty()
	if v.is_empty():
		return
	for k in ["cells", "essences", "mask", "marks"]:
		var img: Image = v[k]
		var t: ImageTexture = _tex.get(k)
		if t == null:
			_tex[k] = ImageTexture.create_from_image(img)
		elif Vector2i(t.get_size()) != img.get_size():
			t.set_image(img)
		else:
			t.update(img)
	_shadow.texture = _tex.mask
	_clip.texture = _tex.mask
	_cells.texture = _tex.cells
	_marks.texture = _tex.marks
	_mat.set_shader_parameter("essences", _tex.essences)
	_mat.set_shader_parameter("world_offset", Vector2i(int(v.x), int(v.y)))
	_mat.set_shader_parameter("time", time)
	var pos := corner * cell_px
	var sz := Vector2(_tex.mask.get_size()) * cell_px
	for r: TextureRect in [_shadow, _clip, _cells, _marks]:
		r.size = sz
	_shadow.position = pos + SHADOW_OFFSET * cell_px
	_clip.position = pos
	_marks.position = pos
