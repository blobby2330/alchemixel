// Turns raw cell data into color with each substance's look layers.
//
// TEXTURE: one RGBA8 texel per cell: R,G = substance id (lo, hi), B = seed
// (smooth noise that travels with the cell), A = temperature (-50..1500 C).
// look: one row per substance id, 16 texels (built by substance_library.gd):
//   0..7  palette ramp, dark to light (alpha = see-through)
//   8     ramp size, grain kind, grain scale, grain sticks to world (0/1)
//   9     top highlight levels, edge darken levels, outline (0/1), depth darken levels
//   10    glow, flicker / 3, flicker speed (x10 Hz), quantize (0/1)
//   11    glow color rgb, has glow color (0/1)
//   12    incandescence from, frost below, shimmer above (temperature bytes, 0 = off), depth cells
//   13    sparkle, bubbles, essence tint, relief
//   14    phase (1 solid, 2 powder, 3 liquid, 4 gas)
// Every layer works in ramp steps or per whole cell, never sub-pixel: one
// cell is one pixel of pixel art.
shader_type canvas_item;

uniform sampler2D look : filter_nearest;
uniform sampler2D essences : filter_nearest; // same size as TEXTURE: 4 essences per cell
uniform bool use_essences = false;
uniform vec4 essence_colors[4];
uniform ivec2 world_offset = ivec2(0, 0); // world cell of TEXTURE's top-left texel
uniform int world_width = 0;              // ring width for wrapping world patterns (0 = no wrap)
uniform int overlay_mode = 0;             // 0 none, 1 temperature
uniform float time = 0.0;
uniform bool see_through = false;         // empty cells show what is drawn behind (for stacked layers)
uniform vec4 layer_tint = vec4(1.0);      // darkens (rgb) or fades (a) a whole layer

const int GRAIN_SPECKLE = 0;
const int GRAIN_BLOTCHES = 1;
const int GRAIN_STRATA = 2;
const int GRAIN_VEINS = 3;
const int GRAIN_STRIPES = 4;

float hash12(vec2 p) {
	vec3 p3 = fract(vec3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.x + p3.y) * p3.z);
}

float vnoise(vec2 p) {
	vec2 i = floor(p);
	vec2 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	float a = hash12(i), b = hash12(i + vec2(1.0, 0.0));
	float c = hash12(i + vec2(0.0, 1.0)), d = hash12(i + vec2(1.0, 1.0));
	return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

vec3 heat_ramp(float t) {
	// blue (cold) -> black (room) -> red -> yellow -> white (very hot)
	if (t < 20.0) return mix(vec3(0.1, 0.4, 1.0), vec3(0.05), clamp((t + 50.0) / 70.0, 0.0, 1.0));
	float k = clamp((t - 20.0) / 1200.0, 0.0, 1.0);
	vec3 a = mix(vec3(0.05), vec3(0.9, 0.1, 0.05), smoothstep(0.0, 0.25, k));
	a = mix(a, vec3(1.0, 0.85, 0.1), smoothstep(0.25, 0.7, k));
	return mix(a, vec3(1.0), smoothstep(0.7, 1.0, k));
}

vec3 incandescence(float t, float from) {
	float k = clamp((t - from) / 1000.0, 0.0, 1.0);
	return mix(vec3(0.55, 0.05, 0.0), vec3(1.0, 0.8, 0.4), k);
}

float temp_of_byte(float b) { return b * 1550.0 - 50.0; } // b in 0..1

int cell_id(vec4 c) { return int(round(c.r * 255.0)) + int(round(c.g * 255.0)) * 256; }

vec4 L(int id, int col) { return texelFetch(look, ivec2(col, id), 0); }
ivec4 Lb(int id, int col) { return ivec4(round(L(id, col) * 255.0)); }

void fragment() {
	ivec2 size = textureSize(TEXTURE, 0);
	ivec2 p = clamp(ivec2(UV * vec2(size)), ivec2(0), size - 1);
	vec4 c = texelFetch(TEXTURE, p, 0);
	int id = cell_id(c);
	if (id == 65535) { // outside the world
		COLOR = vec4(0.02, 0.015, 0.015, see_through ? 0.0 : 1.0);
	} else {
		float seed = c.b;
		float temp = temp_of_byte(c.a);
		ivec2 wp = p + world_offset;
		if (world_width > 0) wp.x = ((wp.x % world_width) + world_width) % world_width;
		vec2 w = vec2(wp);

		ivec4 g = Lb(id, 8);
		int n = max(1, g.x);
		int grain = g.y;
		float scale = max(1.0, float(g.z));
		bool world_grain = g.w > 0;

		// Grain: where on the ramp this cell sits.
		float t;
		if (world_grain) {
			if (grain == GRAIN_SPECKLE) t = hash12(w);
			else if (grain == GRAIN_BLOTCHES) t = vnoise(w / scale);
			else if (grain == GRAIN_STRATA) t = fract(w.y / scale + 0.35 * vnoise(w / (scale * 2.5)));
			else if (grain == GRAIN_VEINS) t = 1.0 - abs(2.0 * vnoise(w / scale) - 1.0);
			else t = fract((w.x + w.y) / scale);
		} else {
			if (grain == GRAIN_SPECKLE) t = hash12(vec2(seed * 255.0, float(id)));
			else if (grain == GRAIN_BLOTCHES) t = seed;
			else if (grain == GRAIN_STRATA) t = fract(seed * scale * 0.25);
			else if (grain == GRAIN_VEINS) t = 1.0 - clamp(abs(seed - 0.5) * scale * 0.5, 0.0, 1.0);
			else t = step(0.5, fract(seed * scale * 0.5));
		}
		int idx = clamp(int(t * float(n)), 0, n - 1);

		if (id != 0) {
			// Surface and edges, from the four neighbors.
			int up = cell_id(texelFetch(TEXTURE, ivec2(p.x, max(p.y - 1, 0)), 0));
			int dn = cell_id(texelFetch(TEXTURE, ivec2(p.x, min(p.y + 1, size.y - 1)), 0));
			int lf = cell_id(texelFetch(TEXTURE, ivec2(max(p.x - 1, 0), p.y), 0));
			int rt = cell_id(texelFetch(TEXTURE, ivec2(min(p.x + 1, size.x - 1), p.y), 0));
			bool edge = up != id || dn != id || lf != id || rt != id;
			ivec4 s = Lb(id, 9);
			if (s.z > 0 && edge) {
				idx = 0; // outline
			} else if (s.x > 0 && up != id) {
				idx += s.x; // top highlight (meniscus, crust)
			} else if (s.y > 0 && edge) {
				idx -= s.y;
			}
			// Depth: darker the more of itself sits above.
			ivec4 h = Lb(id, 12);
			if (s.w > 0) {
				int cells = max(1, h.w);
				int k = 0;
				for (int i = 1; i <= 16; i++) {
					if (i > cells) break;
					if (cell_id(texelFetch(TEXTURE, ivec2(p.x, max(p.y - i, 0)), 0)) != id) break;
					k = i;
				}
				idx -= (s.w * k) / cells;
			}
			idx = clamp(idx, 0, n - 1);

			// Sparkle and bubbles: whole-cell flashes of the lightest ramp step.
			vec4 m2 = L(id, 13);
			int phase = Lb(id, 14).x;
			if (m2.x > 0.0 && hash12(w + vec2(floor(time * 6.0) * 17.0, 3.0)) < m2.x * 0.03) idx = n - 1;
			if (m2.y > 0.0 && phase == 3 && up == id) {
				float row = floor(w.y + time * 18.0);
				if (hash12(vec2(w.x, row)) < m2.y * 0.025) idx = n - 1;
			}
		}

		vec4 base = L(id, idx);
		vec4 air = L(0, int(hash12(vec2(seed * 255.0, 0.0)) * float(max(1, Lb(0, 8).x))));
		vec3 col = see_through ? base.rgb : mix(air.rgb, base.rgb, base.a);
		float alpha = !see_through ? 1.0 : (id == 0 ? 0.0 : base.a);

		if (id != 0) {
			vec4 m2 = L(id, 13);
			// Mixture tint: the cell's essences pull it toward their colors.
			if (use_essences && m2.z > 0.0) {
				vec4 e = texelFetch(essences, p, 0);
				float total = e.x + e.y + e.z + e.w;
				if (total > 0.0) {
					vec3 tint = (essence_colors[0].rgb * e.x + essence_colors[1].rgb * e.y
						+ essence_colors[2].rgb * e.z + essence_colors[3].rgb * e.w) / total;
					col = mix(col, tint, m2.z * clamp(total, 0.0, 1.0));
				}
			}
			// Glow and flicker.
			vec4 gl = L(id, 10);
			float glow = gl.x;
			if (glow > 0.0) {
				float flicker = 1.0 + gl.y * 3.0 * 0.15 * sin(time * gl.z * 25.5 * 6.2831 + seed * 255.0 * 0.37);
				col *= mix(1.0, flicker * 1.15, glow);
				vec4 gc = L(id, 11);
				if (gc.a > 0.5) col = mix(col, gc.rgb, glow * 0.35);
			}
			// Heat response.
			vec4 hb = L(id, 12);
			if (hb.x > 0.0) {
				float from = temp_of_byte(hb.x);
				if (temp > from) {
					float strength = clamp((temp - from) / 700.0, 0.0, 0.85) * (1.0 - glow);
					col = mix(col, incandescence(temp, from), strength);
					alpha = mix(alpha, 1.0, strength);
				}
			}
			if (hb.y > 0.0) {
				float below = temp_of_byte(hb.y);
				if (temp < below) col = mix(col, vec3(0.82, 0.92, 1.0), clamp((below - temp) / 40.0, 0.0, 0.6));
			}
			if (hb.z > 0.0 && temp > temp_of_byte(hb.z)) {
				col *= 1.0 + 0.12 * (hash12(w + vec2(floor(time * 12.0), 0.0)) - 0.5);
			}
			// Relief: a fake height from the ramp step, lit from the top left.
			float relief = m2.w;
			if (relief > 0.0) {
				int ul = cell_id(texelFetch(TEXTURE, max(p - ivec2(1), ivec2(0)), 0));
				if (ul == id) {
					// The neighbor's step, recomputed the cheap way: its grain only.
					float tn = world_grain ? vnoise((w - 1.0) / scale) : texelFetch(TEXTURE, max(p - ivec2(1), ivec2(0)), 0).b;
					float dh = float(idx) / float(n) - tn;
					col *= 1.0 + relief * 0.35 * clamp(dh, -1.0, 1.0);
				} else {
					col *= 1.0 + relief * 0.2; // top-left edges catch the light
				}
			}
			// Quantize: snap the final color back onto the ramp.
			if (gl.w > 0.5) {
				vec3 best = col;
				float bd = 1e9;
				for (int i = 0; i < 8; i++) {
					if (i >= n) break;
					vec4 r = L(id, i);
					vec3 rc = see_through ? r.rgb : mix(air.rgb, r.rgb, r.a);
					vec3 dv = rc - col;
					float d = dot(dv, dv);
					if (d < bd) { bd = d; best = rc; }
				}
				col = best;
			}
		}

		if (overlay_mode == 1) {
			col = mix(col * 0.3, heat_ramp(temp), 0.75);
			alpha = 1.0;
		}
		COLOR = vec4(col * layer_tint.rgb, alpha * layer_tint.a);
	}
}
