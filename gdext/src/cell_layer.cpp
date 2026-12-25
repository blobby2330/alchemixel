#include "cell_layer.h"

#include <godot_cpp/core/class_db.hpp>

#include <algorithm>
#include <cmath>

using namespace godot;

namespace {

// Smooth noise in 0..255 for the looks' grain, like the seeds the sim gives
// its cells (seed_noise in world.cpp): blotches and strata a few cells wide.
uint32_t hash2(int x, int y) {
	uint32_t h = uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u;
	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	h *= 0x846ca68bu;
	return h ^ (h >> 16);
}

float value_noise(int x, int y, int cell, int width) {
	const int period = std::max(1, width / cell);
	const int lx = x / cell, ly = y / cell;
	float fx = float(x % cell) / float(cell), fy = float(y % cell) / float(cell);
	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);
	auto at = [&](int gx, int gy) { return float(hash2(gx % period, gy) & 0xFFFF) / 65535.0f; };
	const float top = at(lx, ly) + (at(lx + 1, ly) - at(lx, ly)) * fx;
	const float bottom = at(lx, ly + 1) + (at(lx + 1, ly + 1) - at(lx, ly + 1)) * fx;
	return top + (bottom - top) * fy;
}

uint8_t seed_at(int x, int y, int width) {
	float v = 0.6f * value_noise(x, y, 8, width) + 0.3f * value_noise(x + 1000, y, 4, width) +
			0.1f * value_noise(x, y + 1000, 2, width);
	v = std::clamp((v - 0.5f) * 1.8f + 0.5f, 0.0f, 1.0f);
	return uint8_t(v * 255.0f + 0.5f);
}

// One grid of seeds for all the layers of a size, made once.
std::shared_ptr<const std::vector<uint8_t>> seeds_for(int w, int h) {
	static std::weak_ptr<const std::vector<uint8_t>> last;
	static int last_w = 0, last_h = 0;
	std::shared_ptr<const std::vector<uint8_t>> have = last.lock();
	if (have && last_w == w && last_h == h) return have;
	auto made = std::make_shared<std::vector<uint8_t>>(size_t(w) * size_t(h));
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) (*made)[size_t(y) * size_t(w) + size_t(x)] = seed_at(x, y, w);
	last = made;
	last_w = w;
	last_h = h;
	return made;
}

constexpr uint8_t kRoomTemperature = uint8_t((20.0f + 50.0f) * 255.0f / 1550.0f);

} // namespace

void CellLayer::create(int width, int height) {
	w_ = std::max(1, width);
	h_ = std::max(1, height);
	mat_.assign(size_t(w_) * size_t(h_), 0);
	seeds_ = seeds_for(w_, h_);
}

void CellLayer::clear() {
	std::fill(mat_.begin(), mat_.end(), uint16_t(0));
}

bool CellLayer::is_empty() const {
	return std::all_of(mat_.begin(), mat_.end(), [](uint16_t m) { return m == 0; });
}

void CellLayer::fill_rect(int x, int y, int w, int h, int material) {
	if (mat_.empty() || material < 0) return;
	w = std::min(w, w_);
	for (int yy = std::max(0, y); yy < std::min(h_, y + h); yy++)
		for (int xx = 0; xx < w; xx++) mat_[idx(wrap(x + xx), yy)] = uint16_t(material);
}

void CellLayer::stamp(int x, int y, int w, int h, const PackedInt32Array &mats) {
	if (mat_.empty() || w <= 0 || h <= 0 || mats.size() != int64_t(w) * h) return;
	const int32_t *m = mats.ptr();
	for (int yy = 0; yy < h; yy++) {
		if (y + yy < 0 || y + yy >= h_) continue;
		for (int xx = 0; xx < w; xx++) {
			const int32_t v = m[size_t(yy) * size_t(w) + size_t(xx)];
			if (v > 0) mat_[idx(wrap(x + xx), y + yy)] = uint16_t(v);
		}
	}
}

int CellLayer::overlap(int x, int y, int w, int h, const PackedInt32Array &mats) const {
	if (mat_.empty() || w <= 0 || h <= 0 || mats.size() != int64_t(w) * h) return 0;
	const int32_t *m = mats.ptr();
	int n = 0;
	for (int yy = 0; yy < h; yy++) {
		if (y + yy < 0 || y + yy >= h_) continue;
		for (int xx = 0; xx < w; xx++)
			if (m[size_t(yy) * size_t(w) + size_t(xx)] > 0 && mat_[idx(wrap(x + xx), y + yy)] != 0) n++;
	}
	return n;
}

int CellLayer::material_at(int x, int y) const {
	return mat_.empty() || y < 0 || y >= h_ ? 0 : int(mat_[idx(wrap(x), y)]);
}

Ref<CellLayer> CellLayer::copy() const {
	Ref<CellLayer> c;
	c.instantiate();
	c->w_ = w_;
	c->h_ = h_;
	c->mat_ = mat_;
	c->seeds_ = seeds_;
	return c;
}

PackedInt32Array CellLayer::changes_since(const Ref<CellLayer> &old) const {
	PackedInt32Array out;
	const bool same = old.is_valid() && old->w_ == w_ && old->h_ == h_;
	for (int y = 0; y < h_; y++) {
		for (int x = 0; x < w_; x++) {
			const int now = mat_[idx(x, y)], was = same ? old->mat_[idx(x, y)] : 0;
			if (now == was) continue;
			out.push_back(x);
			out.push_back(y);
			out.push_back(was);
			out.push_back(now);
		}
	}
	return out;
}

Ref<Image> CellLayer::get_view_image(int x0, int y0, int w, int h) const {
	if (mat_.empty() || w <= 0 || h <= 0) return Ref<Image>();
	PackedByteArray data;
	data.resize(int64_t(w) * h * 4);
	uint8_t *p = data.ptrw();
	for (int vy = 0; vy < h; vy++) {
		const int y = y0 + vy;
		for (int vx = 0; vx < w; vx++, p += 4) {
			const int x = wrap(x0 + vx);
			const uint16_t m = y < 0 || y >= h_ ? 0 : mat_[idx(x, y)];
			p[0] = uint8_t(m & 0xFF);
			p[1] = uint8_t(m >> 8);
			p[2] = m == 0 ? 0 : (*seeds_)[idx(x, y)];
			p[3] = kRoomTemperature;
		}
	}
	return Image::create_from_data(w, h, false, Image::FORMAT_RGBA8, data);
}

void CellLayer::_bind_methods() {
	ClassDB::bind_method(D_METHOD("create", "width", "height"), &CellLayer::create);
	ClassDB::bind_method(D_METHOD("clear"), &CellLayer::clear);
	ClassDB::bind_method(D_METHOD("get_width"), &CellLayer::get_width);
	ClassDB::bind_method(D_METHOD("get_height"), &CellLayer::get_height);
	ClassDB::bind_method(D_METHOD("is_empty"), &CellLayer::is_empty);
	ClassDB::bind_method(D_METHOD("fill_rect", "x", "y", "w", "h", "material"), &CellLayer::fill_rect);
	ClassDB::bind_method(D_METHOD("stamp", "x", "y", "w", "h", "mats"), &CellLayer::stamp);
	ClassDB::bind_method(D_METHOD("overlap", "x", "y", "w", "h", "mats"), &CellLayer::overlap);
	ClassDB::bind_method(D_METHOD("material_at", "x", "y"), &CellLayer::material_at);
	ClassDB::bind_method(D_METHOD("copy"), &CellLayer::copy);
	ClassDB::bind_method(D_METHOD("changes_since", "old"), &CellLayer::changes_since);
	ClassDB::bind_method(D_METHOD("get_view_image", "x0", "y0", "w", "h"), &CellLayer::get_view_image);
}
