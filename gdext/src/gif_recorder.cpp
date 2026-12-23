#include "gif_recorder.h"

#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/core/class_db.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace alx_gif {
namespace {

// Builds a palette of at most 256 colors: every color if they fit, else the
// most used 5-5-5 buckets (each the average of its colors).
std::vector<uint32_t> make_palette(const std::vector<std::vector<uint32_t>> &frames) {
	std::unordered_map<uint32_t, uint32_t> counts;
	for (const auto &f : frames)
		for (uint32_t c : f) {
			counts[c]++;
			if (counts.size() > 4096) break;
		}
	std::vector<uint32_t> pal;
	if (counts.size() <= 255) {
		for (auto &kv : counts) pal.push_back(kv.first);
		std::sort(pal.begin(), pal.end());
		return pal;
	}
	struct Bucket { uint64_t r = 0, g = 0, b = 0, n = 0; };
	std::vector<Bucket> buckets(32768);
	for (const auto &f : frames)
		for (uint32_t c : f) {
			uint32_t r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
			Bucket &k = buckets[((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)];
			k.r += r; k.g += g; k.b += b; k.n++;
		}
	std::vector<int> order;
	for (int i = 0; i < 32768; i++)
		if (buckets[size_t(i)].n) order.push_back(i);
	std::sort(order.begin(), order.end(), [&](int a, int b) { return buckets[size_t(a)].n > buckets[size_t(b)].n; });
	if (order.size() > 255) order.resize(255); // index 255 is "unchanged"
	for (int i : order) {
		const Bucket &k = buckets[size_t(i)];
		pal.push_back(uint32_t((k.r / k.n) << 16 | (k.g / k.n) << 8 | (k.b / k.n)));
	}
	return pal;
}

struct BitWriter {
	std::vector<uint8_t> &out;
	std::vector<uint8_t> block;
	uint32_t acc = 0;
	int bits = 0;
	void put(uint32_t code, int size) {
		acc |= code << bits;
		bits += size;
		while (bits >= 8) {
			byte(uint8_t(acc & 255));
			acc >>= 8;
			bits -= 8;
		}
	}
	void byte(uint8_t b) {
		block.push_back(b);
		if (block.size() == 255) flush_block();
	}
	void flush_block() {
		if (block.empty()) return;
		out.push_back(uint8_t(block.size()));
		out.insert(out.end(), block.begin(), block.end());
		block.clear();
	}
	void finish() {
		if (bits > 0) byte(uint8_t(acc & 255));
		acc = 0;
		bits = 0;
		flush_block();
		out.push_back(0); // block terminator
	}
};

// LZW-compresses palette indices (min code size 8).
void lzw(std::vector<uint8_t> &out, const std::vector<uint8_t> &idx) {
	const int min_size = 8;
	const uint32_t clear = 1u << min_size, eoi = clear + 1;
	out.push_back(uint8_t(min_size));
	BitWriter bw{ out };
	std::unordered_map<uint32_t, uint32_t> dict; // (prefix << 8 | byte) -> code
	dict.reserve(8192);
	uint32_t next = eoi + 1;
	int size = min_size + 1;
	bw.put(clear, size);
	if (idx.empty()) {
		bw.put(eoi, size);
		bw.finish();
		return;
	}
	uint32_t prefix = idx[0];
	for (size_t i = 1; i < idx.size(); i++) {
		uint32_t key = (prefix << 8) | idx[i];
		auto it = dict.find(key);
		if (it != dict.end()) {
			prefix = it->second;
			continue;
		}
		bw.put(prefix, size);
		if (next < 4096) {
			dict.emplace(key, next++);
			if (next > (1u << size) && size < 12) size++;
		} else {
			bw.put(clear, size);
			dict.clear();
			next = eoi + 1;
			size = min_size + 1;
		}
		prefix = idx[i];
	}
	bw.put(prefix, size);
	bw.put(eoi, size);
	bw.finish();
}

void u16(std::vector<uint8_t> &o, int v) {
	o.push_back(uint8_t(v & 255));
	o.push_back(uint8_t((v >> 8) & 255));
}

} // namespace

std::vector<uint8_t> encode(const std::vector<std::vector<uint32_t>> &frames, int w, int h, int delay_cs, int scale) {
	std::vector<uint8_t> o;
	if (frames.empty() || w <= 0 || h <= 0) return o;
	scale = std::max(1, scale);
	const int W = w * scale, H = h * scale;
	std::vector<uint32_t> pal = make_palette(frames);
	const size_t used = pal.size();
	pal.resize(256, 0);
	const uint8_t kSame = 255; // transparent: the pixel did not change
	std::unordered_map<uint32_t, uint8_t> lookup;
	auto index_of = [&](uint32_t c) -> uint8_t {
		auto it = lookup.find(c);
		if (it != lookup.end()) return it->second;
		int best = 0;
		long bd = 1L << 40;
		for (int i = 0; i < int(used); i++) {
			long dr = long((c >> 16) & 255) - long((pal[size_t(i)] >> 16) & 255);
			long dg = long((c >> 8) & 255) - long((pal[size_t(i)] >> 8) & 255);
			long db = long(c & 255) - long(pal[size_t(i)] & 255);
			long d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
			if (d < bd) { bd = d; best = i; }
		}
		lookup.emplace(c, uint8_t(best));
		return uint8_t(best);
	};
	const char *head = "GIF89a";
	o.insert(o.end(), head, head + 6);
	u16(o, W);
	u16(o, H);
	o.push_back(0xF7); // global color table, 8 bits, 256 entries
	o.push_back(0);
	o.push_back(0);
	for (uint32_t c : pal) {
		o.push_back(uint8_t((c >> 16) & 255));
		o.push_back(uint8_t((c >> 8) & 255));
		o.push_back(uint8_t(c & 255));
	}
	// Loop forever.
	const uint8_t loop[] = { 0x21, 0xFF, 0x0B, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 0x03, 0x01, 0x00, 0x00, 0x00 };
	o.insert(o.end(), loop, loop + sizeof(loop));
	std::vector<uint8_t> idx(size_t(W) * size_t(H));
	const std::vector<uint32_t> *prev = nullptr;
	for (const auto &f : frames) {
		// After the first frame, pixels that did not change are transparent
		// over the frame before (kept: disposal 1). Still backgrounds then
		// cost next to nothing.
		const uint8_t flags = prev ? 0x05 : 0x04;
		const uint8_t gce[] = { 0x21, 0xF9, 0x04, flags, uint8_t(delay_cs & 255), uint8_t((delay_cs >> 8) & 255), kSame, 0x00 };
		o.insert(o.end(), gce, gce + sizeof(gce));
		o.push_back(0x2C);
		u16(o, 0);
		u16(o, 0);
		u16(o, W);
		u16(o, H);
		o.push_back(0);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				const size_t src = size_t(y / scale) * size_t(w) + size_t(x / scale);
				const uint32_t c = f[src];
				// Same palette entry as before counts as unchanged too.
				uint8_t k = index_of(c);
				if (prev && index_of((*prev)[src]) == k) k = kSame;
				idx[size_t(y) * size_t(W) + size_t(x)] = k;
			}
		lzw(o, idx);
		prev = &f;
	}
	o.push_back(0x3B);
	return o;
}

} // namespace alx_gif

namespace godot {

void GifRecorder::start(int width, int height, int delay_cs, int scale) {
	w_ = std::max(1, width);
	h_ = std::max(1, height);
	delay_ = std::clamp(delay_cs, 2, 100);
	scale_ = std::clamp(scale, 1, 8);
	frames_.clear();
}

void GifRecorder::add_frame(const Ref<Image> &image) {
	if (image.is_null() || image->is_empty()) return;
	Ref<Image> img = image->duplicate();
	if (img->get_width() != w_ || img->get_height() != h_) img->resize(w_, h_, Image::INTERPOLATE_NEAREST);
	img->convert(Image::FORMAT_RGB8);
	PackedByteArray data = img->get_data();
	std::vector<uint32_t> f(size_t(w_) * size_t(h_));
	const uint8_t *p = data.ptr();
	for (size_t i = 0; i < f.size(); i++) f[i] = uint32_t(p[i * 3]) << 16 | uint32_t(p[i * 3 + 1]) << 8 | p[i * 3 + 2];
	frames_.push_back(std::move(f));
}

// ------------------------------------------------------------------ colorize
// A CPU port of game/shaders/cells.gdshader. Keep the two in step.

namespace {

struct V3 {
	float r, g, b;
};

float fract(float x) { return x - std::floor(x); }

float hash12(float px, float py) {
	float x = fract(px * 0.1031f), y = fract(py * 0.1031f), z = fract(px * 0.1031f);
	const float d = x * (y + 33.33f) + y * (z + 33.33f) + z * (x + 33.33f);
	x += d;
	y += d;
	z += d;
	return fract((x + y) * z);
}

float vnoise(float px, float py) {
	const float ix = std::floor(px), iy = std::floor(py);
	float fx = px - ix, fy = py - iy;
	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);
	const float a = hash12(ix, iy), b = hash12(ix + 1, iy), c = hash12(ix, iy + 1), d = hash12(ix + 1, iy + 1);
	const float ab = a + (b - a) * fx, cd = c + (d - c) * fx;
	return ab + (cd - ab) * fy;
}

V3 mix(V3 a, V3 b, float t) { return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t }; }

float clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }

} // namespace

Ref<Image> GifRecorder::colorize(const Ref<Image> &cells_in, const Ref<Image> &look_in, int origin_x, int origin_y,
		int world_width, bool see_through, const Color &tint) const {
	Ref<Image> out;
	if (cells_in.is_null() || look_in.is_null() || cells_in->is_empty() || look_in->is_empty()) return out;
	Ref<Image> cells = cells_in->duplicate();
	cells->convert(Image::FORMAT_RGBA8);
	Ref<Image> look = look_in->duplicate();
	if (look->is_compressed()) look->decompress();
	look->convert(Image::FORMAT_RGBA8);
	const int W = cells->get_width(), H = cells->get_height();
	const int LW = look->get_width(), LH = look->get_height();
	const PackedByteArray cd = cells->get_data();
	const PackedByteArray ld = look->get_data();
	const uint8_t *C = cd.ptr();
	const uint8_t *Lp = ld.ptr();
	auto id_at = [&](int x, int y) -> int {
		x = std::clamp(x, 0, W - 1);
		y = std::clamp(y, 0, H - 1);
		const uint8_t *c = C + (size_t(y) * W + x) * 4;
		return int(c[0]) + int(c[1]) * 256;
	};
	auto Lb = [&](int id, int col, int k) -> int {
		if (id < 0 || id >= LH || col >= LW) return 0;
		return Lp[(size_t(id) * LW + col) * 4 + k];
	};
	auto Lf = [&](int id, int col, int k) -> float { return Lb(id, col, k) / 255.0f; };
	auto ramp = [&](int id, int i) -> V3 { return { Lf(id, i, 0), Lf(id, i, 1), Lf(id, i, 2) }; };
	PackedByteArray od;
	od.resize(int64_t(W) * H * 4);
	uint8_t *O = od.ptrw();
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			const uint8_t *c = C + (size_t(y) * W + x) * 4;
			const int id = int(c[0]) + int(c[1]) * 256;
			V3 col{ 0.02f, 0.015f, 0.015f };
			float alpha = see_through ? 0.0f : 1.0f;
			if (id != 65535) {
				const float seed = c[2] / 255.0f;
				const float temp = (c[3] / 255.0f) * 1550.0f - 50.0f;
				int wx = x + origin_x, wy = y + origin_y;
				if (world_width > 0) wx = ((wx % world_width) + world_width) % world_width;
				const int n = std::max(1, Lb(id, 8, 0));
				const int grain = Lb(id, 8, 1);
				const float scale = std::max(1.0f, float(Lb(id, 8, 2)));
				const bool world_grain = Lb(id, 8, 3) > 0;
				float t;
				if (world_grain) {
					if (grain == 0) t = hash12(float(wx), float(wy));
					else if (grain == 1) t = vnoise(wx / scale, wy / scale);
					else if (grain == 2) t = fract(wy / scale + 0.35f * vnoise(wx / (scale * 2.5f), wy / (scale * 2.5f)));
					else if (grain == 3) t = 1.0f - std::fabs(2.0f * vnoise(wx / scale, wy / scale) - 1.0f);
					else t = fract((wx + wy) / scale);
				} else {
					if (grain == 0) t = hash12(seed * 255.0f, float(id));
					else if (grain == 1) t = seed;
					else if (grain == 2) t = fract(seed * scale * 0.25f);
					else if (grain == 3) t = 1.0f - clamp01(std::fabs(seed - 0.5f) * scale * 0.5f);
					else t = (fract(seed * scale * 0.5f) >= 0.5f) ? 1.0f : 0.0f;
				}
				int idx = std::clamp(int(t * float(n)), 0, n - 1);
				if (id != 0) {
					const int up = id_at(x, y - 1), dn = id_at(x, y + 1), lf = id_at(x - 1, y), rt = id_at(x + 1, y);
					const bool edge = up != id || dn != id || lf != id || rt != id;
					const int sx = Lb(id, 9, 0), sy = Lb(id, 9, 1), sz = Lb(id, 9, 2), sw = Lb(id, 9, 3);
					if (sz > 0 && edge) idx = 0;
					else if (sx > 0 && up != id) idx += sx;
					else if (sy > 0 && edge) idx -= sy;
					if (sw > 0) {
						const int depth = std::max(1, Lb(id, 12, 3));
						int k = 0;
						for (int i = 1; i <= 16 && i <= depth; i++) {
							if (id_at(x, y - i) != id) break;
							k = i;
						}
						idx -= (sw * k) / depth;
					}
					idx = std::clamp(idx, 0, n - 1);
				}
				const int an = std::max(1, Lb(0, 8, 0));
				const int ai = std::clamp(int(hash12(seed * 255.0f, 0.0f) * float(an)), 0, an - 1);
				const V3 air = ramp(0, ai);
				col = see_through ? ramp(id, idx) : mix(air, ramp(id, idx), Lf(id, idx, 3));
				if (see_through && id != 0) alpha = Lf(id, idx, 3);
				if (id != 0) {
					const float glow = Lf(id, 10, 0);
					if (glow > 0.0f) {
						const float k = 1.0f + (1.15f - 1.0f) * glow;
						col = { col.r * k, col.g * k, col.b * k };
						if (Lf(id, 11, 3) > 0.5f) col = mix(col, ramp(id, 11), glow * 0.35f);
					}
					const int inc = Lb(id, 12, 0);
					if (inc > 0) {
						const float from = (inc / 255.0f) * 1550.0f - 50.0f;
						if (temp > from) {
							const float kk = clamp01((temp - from) / 1000.0f);
							const V3 hot = mix({ 0.55f, 0.05f, 0.0f }, { 1.0f, 0.8f, 0.4f }, kk);
							const float strength = std::clamp((temp - from) / 700.0f, 0.0f, 0.85f) * (1.0f - glow);
							col = mix(col, hot, strength);
							alpha += (1.0f - alpha) * strength;
						}
					}
					const int frost = Lb(id, 12, 1);
					if (frost > 0) {
						const float below = (frost / 255.0f) * 1550.0f - 50.0f;
						if (temp < below) col = mix(col, { 0.82f, 0.92f, 1.0f }, std::clamp((below - temp) / 40.0f, 0.0f, 0.6f));
					}
					const float relief = Lf(id, 13, 3);
					if (relief > 0.0f) {
						if (id_at(x - 1, y - 1) == id) {
							const float tn = world_grain ? vnoise((wx - 1) / scale, (wy - 1) / scale)
														 : C[(size_t(std::max(0, y - 1)) * W + std::max(0, x - 1)) * 4 + 2] / 255.0f;
							const float dh = float(idx) / float(n) - tn;
							const float k = 1.0f + relief * 0.35f * std::clamp(dh, -1.0f, 1.0f);
							col = { col.r * k, col.g * k, col.b * k };
						} else {
							const float k = 1.0f + relief * 0.2f;
							col = { col.r * k, col.g * k, col.b * k };
						}
					}
					if (Lf(id, 10, 3) > 0.5f) {
						V3 best = col;
						float bd = 1e9f;
						for (int i = 0; i < 8 && i < n; i++) {
							const V3 rc = see_through ? ramp(id, i) : mix(air, ramp(id, i), Lf(id, i, 3));
							const float d = (rc.r - col.r) * (rc.r - col.r) + (rc.g - col.g) * (rc.g - col.g) + (rc.b - col.b) * (rc.b - col.b);
							if (d < bd) {
								bd = d;
								best = rc;
							}
						}
						col = best;
					}
				}
			}
			uint8_t *o = O + (size_t(y) * W + x) * 4;
			o[0] = uint8_t(std::lround(clamp01(col.r * tint.r) * 255.0f));
			o[1] = uint8_t(std::lround(clamp01(col.g * tint.g) * 255.0f));
			o[2] = uint8_t(std::lround(clamp01(col.b * tint.b) * 255.0f));
			o[3] = uint8_t(std::lround(clamp01(alpha * tint.a) * 255.0f));
		}
	}
	return Image::create_from_data(W, H, false, Image::FORMAT_RGBA8, od);
}

String GifRecorder::save(const String &path) {
	if (frames_.empty()) return "nothing recorded";
	std::vector<uint8_t> bytes = alx_gif::encode(frames_, w_, h_, delay_, scale_);
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE);
	if (f.is_null()) return "could not write " + path;
	PackedByteArray arr;
	arr.resize(int64_t(bytes.size()));
	std::copy(bytes.begin(), bytes.end(), arr.ptrw());
	f->store_buffer(arr);
	f->close();
	return "";
}

void GifRecorder::_bind_methods() {
	ClassDB::bind_method(D_METHOD("start", "width", "height", "delay_cs", "scale"), &GifRecorder::start);
	ClassDB::bind_method(D_METHOD("add_frame", "image"), &GifRecorder::add_frame);
	ClassDB::bind_method(D_METHOD("colorize", "cells", "look", "origin_x", "origin_y", "world_width", "see_through", "tint"),
			&GifRecorder::colorize, DEFVAL(false), DEFVAL(Color(1, 1, 1, 1)));
	ClassDB::bind_method(D_METHOD("get_frame_count"), &GifRecorder::get_frame_count);
	ClassDB::bind_method(D_METHOD("get_width"), &GifRecorder::get_width);
	ClassDB::bind_method(D_METHOD("get_height"), &GifRecorder::get_height);
	ClassDB::bind_method(D_METHOD("save", "path"), &GifRecorder::save);
	ClassDB::bind_method(D_METHOD("clear"), &GifRecorder::clear);
}

} // namespace godot
