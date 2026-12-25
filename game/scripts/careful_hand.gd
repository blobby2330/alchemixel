extends RefCounted
## Where the hand is on screen. Normally that is the mouse. While the careful
## key is held, the hand covers only a fraction of the mouse's motion; when it
## is let go, the mouse is moved to the hand instead of the hand jumping to
## the mouse, so a careful pour does not end in a jerk.

const CATCH_UP_FRAMES := 6 ## how long to wait for the moved mouse to report back

var active := false
var pos := Vector2.ZERO ## screen pixels
var _mouse := Vector2.ZERO
var _wait := 0


## Call once per frame. scale: the share of the mouse's motion the hand makes.
func update(viewport: Viewport, careful: bool, scale: float) -> void:
	var m := viewport.get_mouse_position()
	if careful:
		if not active:
			active = true
			if _wait == 0:
				pos = m
		else:
			pos += (m - _mouse) * scale
		_wait = 0
	elif active:
		active = false
		if pos.distance_to(m) > 1.0:
			viewport.warp_mouse(pos)
			_wait = CATCH_UP_FRAMES
		else:
			pos = m
	elif _wait > 0 and m.is_equal_approx(_mouse):
		_wait -= 1 # the moved mouse has not reported back yet
	else:
		_wait = 0
		pos = m
	_mouse = m
