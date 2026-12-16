// Turns raw cell data into color. The CPU uploads one RGBA8 texel per cell:
// R,G = material id (lo, hi), B = per-cell seed, A = temperature (-50..1500 C).
// Placeholder look: final shading comes from the substance designer and the
// art palette.
shader_type canvas_item;

uniform sampler2D palette : filter_nearest; // 5 x materials, see SimWorld.get_palette_image
uniform int overlay_mode = 0;               // 0 none, 1 temperature
uniform float time = 0.0;

vec3 heat_ramp(float t) {
	// blue (cold) -> black (room) -> red -> yellow -> white (very hot)
	if (t < 20.0) return mix(vec3(0.1, 0.4, 1.0), vec3(0.05), clamp((t + 50.0) / 70.0, 0.0, 1.0));
	float k = clamp((t - 20.0) / 1200.0, 0.0, 1.0);
	vec3 a = mix(vec3(0.05), vec3(0.9, 0.1, 0.05), smoothstep(0.0, 0.25, k));
	a = mix(a, vec3(1.0, 0.85, 0.1), smoothstep(0.25, 0.7, k));
	return mix(a, vec3(1.0), smoothstep(0.7, 1.0, k));
}

vec3 incandescence(float t) {
	float k = clamp((t - 450.0) / 1000.0, 0.0, 1.0);
	return mix(vec3(0.55, 0.05, 0.0), vec3(1.0, 0.8, 0.4), k);
}

void fragment() {
	vec4 c = texture(TEXTURE, UV);
	int id = int(round(c.r * 255.0)) + int(round(c.g * 255.0)) * 256;
	if (id == 65535) { // outside the world
		COLOR = vec4(0.02, 0.015, 0.015, 1.0);
	} else {
		int seed = int(round(c.b * 255.0));
		float temp = c.a * 1550.0 - 50.0;
		vec4 base = texelFetch(palette, ivec2(seed % 4, id), 0);
		vec4 extra = texelFetch(palette, ivec2(4, id), 0);
		vec4 air = texelFetch(palette, ivec2(seed % 4, 0), 0);
		float glow = extra.r;
		vec3 col = mix(air.rgb, base.rgb, base.a);
		float flicker = 0.85 + 0.15 * sin(time * 7.0 + float(seed) * 0.37);
		col *= mix(1.0, flicker * 1.15, glow);
		if (id != 0 && temp > 450.0) {
			col = mix(col, incandescence(temp), clamp((temp - 450.0) / 700.0, 0.0, 0.85) * (1.0 - glow));
		}
		if (overlay_mode == 1) {
			col = mix(col * 0.3, heat_ramp(temp), 0.75);
		}
		COLOR = vec4(col, 1.0);
	}
}
