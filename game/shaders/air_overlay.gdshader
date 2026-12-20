// Debug view of the open air (sandbox overlay O -> air). The texture is
// SimWorld.get_air_image: R = pressure (128 + 40 x atm over the room),
// G, B = wind, A = 255 where air can flow.
shader_type canvas_item;

void fragment() {
	vec4 a = texture(TEXTURE, UV);
	float p = (a.r * 255.0 - 128.0) / 40.0;
	vec3 col = p > 0.0 ? vec3(1.0, 0.35, 0.15) : vec3(0.2, 0.5, 1.0);
	vec4 c = vec4(col, clamp(abs(p) * 1.2, 0.0, 0.7));
	// Where air cannot flow (solids, liquids, bodies, sealed insides): a faint hatch.
	float closed = 1.0 - a.a;
	float hatch = step(0.5, fract((FRAGCOORD.x + FRAGCOORD.y) * 0.125));
	c = mix(c, vec4(0.0, 0.0, 0.0, 0.25 * hatch), closed * 0.8);
	COLOR = c;
}
