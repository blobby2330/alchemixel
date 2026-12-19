// Vessels: rigid pixel-mask containers stamped into the world grid.
// See alx/vessel.h for the model.
#include "alx/world.h"

#define TOML_EXCEPTIONS 0
#define TOML_HEADER_ONLY 1
#include "toml.hpp"

#include <algorithm>
#include <cmath>

namespace alx {

namespace {

constexpr double kPi = 3.14159265358979323846;

inline uint32_t hash32v(uint32_t x) {
	x ^= x >> 16; x *= 0x7feb352dU;
	x ^= x >> 15; x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

// Wall pixels are sampled at the cell centre and four inner corners, so a
// rotated wall comes out at least as thick as it is in the mask and never
// opens diagonal gaps that liquid could slip through.
const double kWallSamples[4][2] = { { -0.3, -0.3 }, { 0.3, -0.3 }, { -0.3, 0.3 }, { 0.3, 0.3 } };

// Visits every world cell the vessel covers at pose (px, py, a). fn(x, y, cls,
// local) gets x unwrapped, y possibly outside the world, cls kVesselWall or
// kVesselInside and the mask pixel index. Returning true stops the scan.
template <typename F>
bool scan_vessel(const VesselShape &s, double px, double py, double a, F &&fn) {
	const double r = s.radius + 1.5;
	const int x0 = int(std::floor(px - r)), x1 = int(std::ceil(px + r));
	const int y0 = int(std::floor(py - r)), y1 = int(std::ceil(py + r));
	const double ca = std::cos(a), sa = std::sin(a);
	for (int y = y0; y <= y1; y++) {
		const double wy = y + 0.5 - py;
		for (int x = x0; x <= x1; x++) {
			const double wx = x + 0.5 - px;
			const double lx = s.cx + ca * wx + sa * wy;
			const double ly = s.cy - sa * wx + ca * wy;
			const int ix = int(std::floor(lx)), iy = int(std::floor(ly));
			const uint8_t c = s.at(ix, iy);
			int wall = -1;
			if (c == kVesselWall) {
				wall = iy * s.w + ix;
			} else {
				for (const auto &o : kWallSamples) {
					const double sx = wx + o[0], sy = wy + o[1];
					const int jx = int(std::floor(s.cx + ca * sx + sa * sy));
					const int jy = int(std::floor(s.cy - sa * sx + ca * sy));
					if (s.at(jx, jy) == kVesselWall) {
						wall = jy * s.w + jx;
						break;
					}
				}
			}
			if (wall >= 0) {
				if (fn(x, y, kVesselWall, wall)) return true;
			} else if (c == kVesselInside) {
				if (fn(x, y, kVesselInside, iy * s.w + ix)) return true;
			}
		}
	}
	return false;
}

// Cell offsets sorted by distance, for "nearest free cell" searches.
const std::vector<std::pair<int, int>> &spiral() {
	static const std::vector<std::pair<int, int>> offs = [] {
		std::vector<std::pair<int, int>> v;
		const int R = 16;
		for (int dy = -R; dy <= R; dy++)
			for (int dx = -R; dx <= R; dx++)
				if (dx * dx + dy * dy <= R * R) v.push_back({ dx, dy });
		std::stable_sort(v.begin(), v.end(), [](auto a, auto b) {
			return a.first * a.first + a.second * a.second < b.first * b.first + b.second * b.second;
		});
		return v;
	}();
	return offs;
}

inline int8_t to_frac(double f) { // f in [-0.5, 0.5) cells -> 1/256 units
	return int8_t(std::clamp(int(std::lround(f * 256.0)), -128, 127));
}

} // namespace

// ------------------------------------------------------------------ shape

bool VesselShape::from_rgba(const uint8_t *rgba, int width, int height, std::string &error) {
	w = width;
	h = height;
	px.assign(size_t(w) * size_t(h), kVesselNone);
	bool explicit_inside = false;
	int walls = 0;
	double sx = 0, sy = 0;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const uint8_t *p = rgba + (size_t(y) * size_t(w) + size_t(x)) * 4;
			if (p[3] < 128) continue;
			if (p[0] >= 128 && p[1] >= 128 && p[2] >= 128) {
				px[size_t(y) * w + x] = kVesselWall;
				walls++;
				sx += x + 0.5;
				sy += y + 0.5;
			} else if (p[2] >= 128 && p[0] < 128) {
				px[size_t(y) * w + x] = kVesselInside;
				explicit_inside = true;
			}
		}
	}
	if (walls == 0) {
		error = "the mask has no wall pixels (opaque white)";
		return false;
	}
	if (!explicit_inside) {
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				if (px[size_t(y) * w + x] != kVesselNone) continue;
				bool left = false, right = false, below = false;
				for (int k = x - 1; k >= 0 && !left; k--) left = px[size_t(y) * w + k] == kVesselWall;
				for (int k = x + 1; k < w && !right; k++) right = px[size_t(y) * w + k] == kVesselWall;
				for (int k = y + 1; k < h && !below; k++) below = px[size_t(k) * w + x] == kVesselWall;
				if (left && right && below) px[size_t(y) * w + x] = kVesselInside;
			}
		}
	}
	inside_count = int(std::count(px.begin(), px.end(), kVesselInside));
	cx = float(sx / walls);
	cy = float(sy / walls);
	radius = 0.0f;
	for (float ex : { 0.0f, float(w) })
		for (float ey : { 0.0f, float(h) })
			radius = std::max(radius, std::hypot(ex - cx, ey - cy));
	return true;
}

// ------------------------------------------------------------------ config

bool parse_vessel_config(std::string_view toml_text, VesselFeel &feel, std::vector<VesselTypeDef> &types,
		std::string &error) {
	toml::parse_result parsed = toml::parse(toml_text);
	if (!parsed) {
		const auto &e = parsed.error();
		error = std::string(e.description()) + " (line " + std::to_string(e.source().begin.line) + ")";
		return false;
	}
	const toml::table &root = parsed.table();
	VesselFeel f;
	if (const toml::table *t = root["feel"].as_table()) {
		auto get = [&](const char *key, float &out) {
			if (auto v = (*t)[key].value<double>()) out = float(*v);
		};
		get("gravity", f.gravity);
		get("follow", f.follow);
		get("max_speed", f.max_speed);
		get("max_accel", f.max_accel);
		get("tilt_follow", f.tilt_follow);
		get("tilt_speed", f.tilt_speed);
		get("slosh_gain", f.slosh_gain);
		get("slosh_freq", f.slosh_freq);
		get("slosh_damping", f.slosh_damping);
		get("throw_scale", f.throw_scale);
		get("ground_friction", f.ground_friction);
		get("topple_accel", f.topple_accel);
	}
	f.gravity = std::max(0.001f, f.gravity);
	f.follow = std::clamp(f.follow, 0.01f, 1.0f);
	f.max_speed = std::clamp(f.max_speed, 0.1f, float(kMaxReach) * 0.5f);
	f.max_accel = std::max(0.01f, f.max_accel);
	f.tilt_follow = std::clamp(f.tilt_follow, 0.01f, 1.0f);
	f.slosh_damping = std::clamp(f.slosh_damping, 0.0f, 1.0f);
	f.slosh_freq = std::clamp(f.slosh_freq, 0.05f, 5.0f);

	std::vector<VesselTypeDef> out;
	if (const toml::array *arr = root["vessel"].as_array()) {
		for (const auto &node : *arr) {
			const toml::table *t = node.as_table();
			if (!t) continue;
			VesselTypeDef d;
			d.name = (*t)["name"].value_or(std::string());
			d.mask = (*t)["mask"].value_or(std::string());
			d.material = (*t)["material"].value_or(std::string("glass"));
			if (d.name.empty() || d.mask.empty()) {
				error = "every [[vessel]] needs a name and a mask";
				return false;
			}
			out.push_back(std::move(d));
		}
	}
	feel = f;
	types = std::move(out);
	return true;
}

// ------------------------------------------------------------------ helpers

double World::wrap_dx(double dx) const {
	const double w = double(w_);
	dx = std::fmod(dx, w);
	if (dx >= w * 0.5) dx -= w;
	else if (dx < -w * 0.5) dx += w;
	return dx;
}

void World::wake_box(double x, double y, double r) {
	const int cx = wrap_x(int(std::floor(x))), cy = int(std::floor(y));
	const int ri = int(std::ceil(r)) + 2;
	const int ylo = std::max(0, cy - ri), yhi = std::min(h_ - 1, cy + ri);
	if (ylo > yhi) return;
	wake_area(cx, cy, ri);
	// Chunks under a moving vessel may hold warm walls or contents.
	for (int ccy = ylo / kChunkSize; ccy <= yhi / kChunkSize; ccy++) {
		for (int xx = cx - ri;; xx += kChunkSize) {
			const int xc = std::min(xx, cx + ri);
			chunks_[size_t(ccy) * cw_ + size_t(wrap_x(xc) / kChunkSize)].hot_next = true;
			if (xc == cx + ri) break;
		}
	}
}

bool World::area_quiet(double x, double y, double r) const {
	const int cx = wrap_x(int(std::floor(x))), cy = int(std::floor(y));
	const int ri = int(std::ceil(r)) + 1;
	const int ylo = std::max(0, cy - ri), yhi = std::min(h_ - 1, cy + ri);
	for (int ccy = ylo / kChunkSize; ccy <= yhi / kChunkSize; ccy++) {
		for (int xx = cx - ri;; xx += kChunkSize) {
			const int xc = std::min(xx, cx + ri);
			const Chunk &c = chunks_[size_t(ccy) * cw_ + size_t(wrap_x(xc) / kChunkSize)];
			if (c.x0 <= c.x1 || c.nx0.load(std::memory_order_relaxed) <= c.nx1.load(std::memory_order_relaxed)) return false;
			if (xc == cx + ri) break;
		}
	}
	return true;
}

World::CellData World::read_cell(size_t i) const {
	return CellData{ mat_[i], temp_[i], life_[i], seed_[i], ess_[i], fx_[i], fy_[i] };
}

void World::write_cell(size_t i, const CellData &d) {
	mat_[i] = d.mat;
	temp_[i] = d.temp;
	temp_next_[i] = d.temp;
	life_[i] = d.life;
	seed_[i] = d.seed;
	ess_[i] = d.ess;
	fx_[i] = d.fx;
	fy_[i] = d.fy;
	wake(int(i % size_t(w_)), int(i / size_t(w_)));
}

void World::clear_cell(size_t i) {
	mat_[i] = kEmpty;
	temp_[i] = ambient_temp;
	temp_next_[i] = ambient_temp;
	life_[i] = 0;
	ess_[i] = Essences{};
	fx_[i] = 0;
	fy_[i] = 0;
	wake(int(i % size_t(w_)), int(i / size_t(w_)));
}

void World::raster_vessel(const Vessel &v, const Pose &p, std::vector<uint32_t> *walls,
		std::vector<uint32_t> *wall_local, std::vector<uint32_t> *inside) const {
	scan_vessel(v.shape, p.x, p.y, p.a, [&](int x, int y, uint8_t cls, int local) {
		if (y < 0 || y >= h_) return false;
		uint32_t i = uint32_t(idx(wrap_x(x), y));
		if (cls == kVesselWall) {
			if (walls) walls->push_back(i);
			if (wall_local) wall_local->push_back(uint32_t(local));
		} else if (inside) {
			inside->push_back(i);
		}
		return false;
	});
}

// Would the vessel's walls at pose p overlap something solid?
bool World::vessel_blocked(int id, const Vessel &v, const Pose &p) const {
	const uint8_t me = uint8_t(id + 1);
	return scan_vessel(v.shape, p.x, p.y, p.a, [&](int x, int y, uint8_t cls, int) {
		if (cls != kVesselWall) return false;
		if (y < 0 || y >= h_) return true;
		size_t i = idx(wrap_x(x), y);
		MatId m = mat_[i];
		if (m == kEmpty || owner_[i] == me || region_[i] == me) return false;
		Phase ph = mats_[m].phase;
		if (ph == Phase::Solid) return true;
		// A hand can push a vessel into sand (scooping); a dropped one rests on it.
		return ph == Phase::Powder && !v.held;
	});
}

// Is anything solid right under the walls at pose p? Reports the x span and
// height of the contacts.
bool World::vessel_supported(int id, const Vessel &v, const Pose &p, double *min_x, double *max_x,
		double *cy) const {
	const uint8_t me = uint8_t(id + 1);
	double lo = 1e30, hi = -1e30, yy = -1e30;
	bool any = false;
	scan_vessel(v.shape, p.x, p.y + 1.0, p.a, [&](int x, int y, uint8_t cls, int) {
		if (cls != kVesselWall) return false;
		bool solid = false;
		if (y >= h_) {
			solid = true;
		} else if (y >= 0) {
			size_t i = idx(wrap_x(x), y);
			MatId m = mat_[i];
			if (m != kEmpty && owner_[i] != me && region_[i] != me) {
				Phase ph = mats_[m].phase;
				solid = ph == Phase::Solid || ph == Phase::Powder;
			}
		}
		if (solid) {
			any = true;
			lo = std::min(lo, double(x));
			hi = std::max(hi, double(x) + 1.0);
			yy = std::max(yy, double(y));
		}
		return false;
	});
	if (min_x) *min_x = lo;
	if (max_x) *max_x = hi;
	if (cy) *cy = yy;
	return any;
}

// ------------------------------------------------------------------ API

int World::add_vessel(const VesselShape &shape, MatId wall_material, float x, float y) {
	if (shape.w <= 0 || shape.h <= 0 || shape.px.empty() || wall_material >= mats_.size()) return -1;
	int id = -1;
	for (size_t k = 0; k < vessels_.size(); k++) {
		if (!vessels_[k].alive) { id = int(k); break; }
	}
	if (id < 0) {
		if (vessels_.size() >= 255) return -1;
		vessels_.emplace_back();
		id = int(vessels_.size()) - 1;
	}
	Vessel &v = vessels_[size_t(id)];
	v = Vessel{};
	v.alive = true;
	v.shape = shape;
	v.wall_mat = wall_material;
	v.pose = Pose{ double(wrap_x(int(std::floor(x)))) + (x - std::floor(x)), double(y), 0.0 };
	for (int k = 0; k < 400 && vessel_blocked(id, v, v.pose); k++) v.pose.y -= 1.0;
	v.wall_temp.assign(size_t(shape.w) * size_t(shape.h), ambient_temp);
	v.qx = 0.0f;
	v.qy = vessel_feel.gravity;
	region_grav_[id + 1] = RegionGravity{};
	return id;
}

void World::unstamp_vessel(int id, Vessel &v) {
	const uint8_t me = uint8_t(id + 1);
	for (size_t k = 0; k < v.wall_cells.size(); k++) {
		uint32_t i = v.wall_cells[k];
		if (owner_[i] != me) continue;
		if (mat_[i] == v.wall_mat) clear_cell(i);
		owner_[i] = 0;
	}
	for (uint32_t i : v.inside_cells) {
		if (region_[i] == me) region_[i] = 0;
		wake(int(i % size_t(w_)), int(i / size_t(w_)));
	}
	v.wall_cells.clear();
	v.wall_local.clear();
	v.inside_cells.clear();
	v.stamped = false;
}

void World::remove_vessel(int id) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return;
	Vessel &v = vessels_[size_t(id)];
	unstamp_vessel(id, v);
	v = Vessel{};
	region_grav_[id + 1] = RegionGravity{};
}

void World::clear_vessels() {
	for (size_t k = 0; k < vessels_.size(); k++) remove_vessel(int(k));
	vessels_.clear();
}

int World::vessel_at(int x, int y) const {
	for (int id = int(vessels_.size()) - 1; id >= 0; id--) {
		const Vessel &v = vessels_[size_t(id)];
		if (!v.alive) continue;
		const VesselShape &s = v.shape;
		const double wx = wrap_dx(x + 0.5 - v.pose.x), wy = y + 0.5 - v.pose.y;
		if (wx * wx + wy * wy > double(s.radius + 2) * double(s.radius + 2)) continue;
		const double ca = std::cos(v.pose.a), sa = std::sin(v.pose.a);
		const int ix = int(std::floor(s.cx + ca * wx + sa * wy));
		const int iy = int(std::floor(s.cy - sa * wx + ca * wy));
		// A one-pixel margin makes thin vials easier to grab.
		for (int dy = -1; dy <= 1; dy++)
			for (int dx = -1; dx <= 1; dx++)
				if (s.at(ix + dx, iy + dy) != kVesselNone) return id;
	}
	return -1;
}

void World::grab_vessel(int id, float wx, float wy) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return;
	Vessel &v = vessels_[size_t(id)];
	const double dx = wrap_dx(wx - v.pose.x), dy = wy - v.pose.y;
	const double ca = std::cos(v.pose.a), sa = std::sin(v.pose.a);
	v.grab_lx = float(v.shape.cx + ca * dx + sa * dy);
	v.grab_ly = float(v.shape.cy - sa * dx + ca * dy);
	v.held = true;
	v.resting = false;
	v.tx = v.pose.x + dx;
	v.ty = wy;
	v.ta = v.pose.a;
	v.vx = v.vy = v.av = 0.0;
}

void World::set_vessel_target(int id, float wx, float wy, float angle) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return;
	Vessel &v = vessels_[size_t(id)];
	v.tx = wx;
	v.ty = wy;
	v.ta = angle;
}

void World::release_vessel(int id) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return;
	Vessel &v = vessels_[size_t(id)];
	if (!v.held) return;
	v.held = false;
	v.resting = false;
	v.vx *= vessel_feel.throw_scale;
	v.vy *= vessel_feel.throw_scale;
	v.av = 0.0;
}

bool World::vessel_info(int id, VesselInfo &out) const {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return false;
	const Vessel &v = vessels_[size_t(id)];
	out.x = float(v.pose.x);
	out.y = float(v.pose.y);
	out.angle = float(v.pose.a);
	const double ca = std::cos(v.pose.a), sa = std::sin(v.pose.a);
	const double gx = v.grab_lx - v.shape.cx, gy = v.grab_ly - v.shape.cy;
	out.grab_x = float(v.pose.x + ca * gx - sa * gy);
	out.grab_y = float(v.pose.y + sa * gx + ca * gy);
	out.held = v.held;
	out.resting = v.resting;
	out.sloshing = v.sloshing;
	out.gravity_x = v.qx;
	out.gravity_y = v.qy;
	out.w = v.shape.w;
	out.h = v.shape.h;
	out.cx = v.shape.cx;
	out.cy = v.shape.cy;
	out.contents = v.contents;
	return true;
}

int World::vessel_contents(int id, MatId m) const {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return 0;
	const uint8_t me = uint8_t(id + 1);
	int n = 0;
	for (uint32_t i : vessels_[size_t(id)].inside_cells) {
		if (region_[i] != me || mat_[i] == kEmpty) continue;
		n += m == kNoMat || mat_[i] == m;
	}
	return n;
}

std::vector<int> World::vessel_ids() const {
	std::vector<int> ids;
	for (size_t k = 0; k < vessels_.size(); k++)
		if (vessels_[k].alive) ids.push_back(int(k));
	return ids;
}

// ------------------------------------------------------------------ motion

void World::update_vessels() {
	for (size_t k = 0; k < vessels_.size(); k++) {
		if (vessels_[k].alive) update_vessel(int(k), vessels_[k]);
	}
}

// Moves the vessel by (dx, dy) and turns it by da, in small substeps that stop
// at solid cells. Each blocked axis is reported. The turn pivots on the grab
// point (pivot_grab), on (pivot_x, pivot_y) or, if pivot_x is NaN, the centroid.
void World::advance_vessel(int id, Vessel &v, double dx, double dy, double da, bool pivot_grab,
		double pivot_x, double pivot_y, bool &hit_x, bool &hit_y, bool &hit_a) {
	hit_x = hit_y = hit_a = false;
	const double len = std::max({ std::fabs(dx), std::fabs(dy), std::fabs(da) * double(v.shape.radius) });
	if (len < 1e-9) return;
	const int n = std::clamp(int(std::ceil(len / 0.7)), 1, 32);
	double sx = dx / n, sy = dy / n, sa = da / n;
	Pose cur = v.pose;
	double fixed_px = pivot_x, fixed_py = pivot_y;

	auto turned = [&](Pose p, double ang) {
		double px, py;
		if (pivot_grab) {
			const double ca = std::cos(p.a), s = std::sin(p.a);
			const double gx = v.grab_lx - v.shape.cx, gy = v.grab_ly - v.shape.cy;
			px = p.x + ca * gx - s * gy;
			py = p.y + s * gx + ca * gy;
		} else if (std::isnan(fixed_px)) {
			px = p.x;
			py = p.y;
		} else {
			px = fixed_px;
			py = fixed_py;
		}
		const double c = std::cos(ang), s = std::sin(ang);
		const double ox = p.x - px, oy = p.y - py;
		p.x = px + c * ox - s * oy;
		p.y = py + s * ox + c * oy;
		p.a += ang;
		return p;
	};

	for (int step = 0; step < n; step++) {
		Pose cand = cur;
		cand.x += sx;
		cand.y += sy;
		if (sa != 0.0) cand = turned(cand, sa);
		if (!vessel_blocked(id, v, cand)) {
			cur = cand;
			if (!std::isnan(fixed_px) && !pivot_grab) { fixed_px += sx; fixed_py += sy; }
			continue;
		}
		if (sx != 0.0) {
			Pose c = cur;
			c.x += sx;
			if (!vessel_blocked(id, v, c)) cur = c;
			else { hit_x = true; sx = 0.0; }
		}
		if (sy != 0.0) {
			Pose c = cur;
			c.y += sy;
			if (!vessel_blocked(id, v, c)) cur = c;
			else { hit_y = true; sy = 0.0; }
		}
		if (sa != 0.0) {
			Pose c = turned(cur, sa);
			if (!vessel_blocked(id, v, c)) cur = c;
			else { hit_a = true; sa = 0.0; }
		}
		if (sx == 0.0 && sy == 0.0 && sa == 0.0) break;
	}
	v.pose = cur;
}

void World::update_vessel(int id, Vessel &v) {
	const VesselFeel &f = vessel_feel;
	const double nan = std::nan("");
	bool hx = false, hy = false, ha = false;

	if (v.held) {
		const double ca = std::cos(v.pose.a), sa = std::sin(v.pose.a);
		const double gx = v.grab_lx - v.shape.cx, gy = v.grab_ly - v.shape.cy;
		const double gwx = v.pose.x + ca * gx - sa * gy, gwy = v.pose.y + sa * gx + ca * gy;
		// Velocity the hand asks for, then limited acceleration towards it.
		double dvx = wrap_dx(v.tx - gwx) * f.follow, dvy = (v.ty - gwy) * f.follow;
		const double sp = std::hypot(dvx, dvy);
		if (sp > f.max_speed) { dvx *= f.max_speed / sp; dvy *= f.max_speed / sp; }
		double ax = dvx - v.vx, ay = dvy - v.vy;
		const double am = std::hypot(ax, ay);
		if (am > f.max_accel) { ax *= f.max_accel / am; ay *= f.max_accel / am; }
		v.vx += ax;
		v.vy += ay;
		const double max_turn = double(f.tilt_speed) * kPi / 180.0;
		const double da = std::clamp((v.ta - v.pose.a) * f.tilt_follow, -max_turn, max_turn);
		const Pose before = v.pose;
		advance_vessel(id, v, v.vx, v.vy, da, true, nan, nan, hx, hy, ha);
		// Velocity is what actually happened, so a vessel pressed against the
		// bench does not build up speed.
		const double ca2 = std::cos(v.pose.a), sa2 = std::sin(v.pose.a);
		v.vx = wrap_dx((v.pose.x + ca2 * gx - sa2 * gy) - gwx);
		v.vy = (v.pose.y + sa2 * gx + ca2 * gy) - gwy;
		v.av = v.pose.a - before.a;
		v.resting = false;
	} else {
		// A resting vessel only needs its support re-checked when something
		// around it changed: if every chunk it overlaps is asleep, skip.
		if (v.resting && ++v.rest_check >= 4) {
			v.rest_check = 0;
			if (!area_quiet(v.pose.x, v.pose.y, v.shape.radius + 2.0) &&
					!vessel_supported(id, v, v.pose, nullptr, nullptr, nullptr))
				v.resting = false;
		}
		if (!v.resting) {
			v.vy += f.gravity;
			v.vx *= 0.995;
			v.vx = std::clamp(v.vx, -12.0, 12.0);
			v.vy = std::clamp(v.vy, -12.0, 12.0);
			double lo, hi, cy;
			const bool sup = vessel_supported(id, v, v.pose, &lo, &hi, &cy);
			double pivot_x = nan, pivot_y = nan;
			if (sup) {
				// Tip over the edge of the support when the centre of mass overhangs it.
				const double com = v.pose.x;
				if (com < lo || com > hi) {
					pivot_x = com < lo ? lo : hi;
					pivot_y = cy;
					const double ox = v.pose.x - pivot_x, oy = v.pose.y - pivot_y, e = 0.01;
					const double ny = pivot_y + std::sin(e) * ox + std::cos(e) * oy;
					v.av += (ny > v.pose.y ? 1.0 : -1.0) * f.topple_accel;
				} else {
					v.av *= 0.5;
					if (std::fabs(v.av) < 1e-4) v.av = 0.0;
				}
			}
			advance_vessel(id, v, v.vx, v.vy, v.av, false, pivot_x, pivot_y, hx, hy, ha);
			if (hy) {
				if (v.vy > 0.0) v.vx *= f.ground_friction;
				v.vy = 0.0;
			}
			if (hx) v.vx *= -0.2;
			if (ha) v.av = 0.0;
			// Wedged so it cannot move at all: count it as resting too.
			const bool still = std::fabs(wrap_dx(v.pose.x - v.stamped_pose.x)) < 1e-6 &&
					std::fabs(v.pose.y - v.stamped_pose.y) < 1e-6 && std::fabs(v.pose.a - v.stamped_pose.a) < 1e-7;
			v.still_ticks = still ? v.still_ticks + 1 : 0;
			if (v.stamped && v.still_ticks >= 8) {
				v.resting = true;
				v.vx = v.vy = v.av = 0.0;
			} else if (hy && std::fabs(v.vx) < 0.02 && std::fabs(v.av) < 1e-4 &&
					vessel_supported(id, v, v.pose, &lo, &hi, &cy) && v.pose.x >= lo && v.pose.x <= hi) {
				v.resting = true;
				v.vx = v.vy = v.av = 0.0;
			}
		}
	}
	v.pose.x = std::fmod(v.pose.x, double(w_));
	if (v.pose.x < 0) v.pose.x += double(w_);

	const bool moved = !v.stamped || std::fabs(wrap_dx(v.pose.x - v.stamped_pose.x)) > 1e-6 ||
			std::fabs(v.pose.y - v.stamped_pose.y) > 1e-6 || std::fabs(v.pose.a - v.stamped_pose.a) > 1e-7;
	if (moved) restamp_vessel(id, v);

	// Slosh: the contents feel gravity minus the vessel's acceleration, through
	// a damped spring so they lag, overshoot and ring.
	double ax = 0.0, ay = 0.0;
	if (v.hist_n >= 2) {
		ax = wrap_dx(v.pose.x - v.hist_x[0]) - wrap_dx(v.hist_x[0] - v.hist_x[1]);
		ay = (v.pose.y - v.hist_y[0]) - (v.hist_y[0] - v.hist_y[1]);
	}
	v.hist_x[1] = v.hist_x[0];
	v.hist_y[1] = v.hist_y[0];
	v.hist_x[0] = v.pose.x;
	v.hist_y[0] = v.pose.y;
	v.hist_n = std::min(v.hist_n + 1, 2);
	const double amax = 4.0 * f.gravity;
	const double am = std::hypot(ax, ay);
	if (am > amax) { ax *= amax / am; ay *= amax / am; }
	const double G = f.gravity;
	const double tx = -f.slosh_gain * ax, ty = G - f.slosh_gain * ay;
	const double omega = f.slosh_freq * std::sqrt(G * kPi / std::max(4, v.shape.w));
	const double zeta = f.slosh_damping;
	v.qvx += float(omega * omega * (tx - v.qx) - 2.0 * zeta * omega * v.qvx);
	v.qvy += float(omega * omega * (ty - v.qy) - 2.0 * zeta * omega * v.qvy);
	v.qx += v.qvx;
	v.qy += v.qvy;
	const double dev = std::hypot(v.qx, v.qy - G);
	if (am < 1e-9 && dev < 0.02 * G && std::hypot(v.qvx, v.qvy) < 0.005 * G) {
		v.qx = 0.0f;
		v.qy = float(G);
		v.qvx = v.qvy = 0.0f;
		v.sloshing = false;
	} else {
		v.sloshing = true;
	}
	RegionGravity &rg = region_grav_[id + 1];
	rg.active = v.sloshing;
	rg.gx = v.qx;
	rg.gy = v.qy;
	if (v.sloshing) wake_box(v.pose.x, v.pose.y, v.shape.radius);
}

// Lifts the walls and contents from the old pose and puts them down at the
// new one. Anything the walls land on is pushed out of the way, through any
// liquid, powder or gas it touches, to the nearest free cell outside.
void World::restamp_vessel(int id, Vessel &v) {
	const uint8_t me = uint8_t(id + 1);

	// 1. Lift the walls, remembering their temperature.
	for (size_t k = 0; k < v.wall_cells.size(); k++) {
		const uint32_t i = v.wall_cells[k];
		if (owner_[i] != me) continue;
		if (mat_[i] == v.wall_mat) {
			v.wall_temp[v.wall_local[k]] = temp_[i];
			clear_cell(i);
		}
		owner_[i] = 0;
	}

	// 2. Lift the contents, in coordinates relative to the old centroid.
	struct Carried {
		CellData d;
		double lx, ly;
	};
	std::vector<Carried> carried;
	carried.reserve(v.inside_cells.size());
	{
		const Pose &o = v.stamped_pose;
		const double ca = std::cos(-o.a), sa = std::sin(-o.a);
		for (uint32_t i : v.inside_cells) {
			if (region_[i] != me) continue;
			region_[i] = 0;
			if (mat_[i] == kEmpty || owner_[i] != 0) continue;
			const int x = int(i % size_t(w_)), y = int(i / size_t(w_));
			const double dx = wrap_dx(x + 0.5 + fx_[i] / 256.0 - o.x);
			const double dy = y + 0.5 + fy_[i] / 256.0 - o.y;
			carried.push_back({ read_cell(i), ca * dx - sa * dy, sa * dx + ca * dy });
			clear_cell(i);
		}
	}

	// 3. Rasterize the new pose and claim its cells.
	std::vector<uint32_t> nw, nwl, ni;
	raster_vessel(v, v.pose, &nw, &nwl, &ni);
	for (uint32_t i : ni) region_[i] = me;
	for (uint32_t i : nw) {
		owner_[i] = me;
		region_[i] = region_[i] == me ? 0 : region_[i];
	}

	// 4. Stamp the walls; whatever was there gets displaced.
	std::vector<CellData> displaced;
	std::vector<uint32_t> origins;
	const Material &W = mats_[v.wall_mat];
	for (size_t k = 0; k < nw.size(); k++) {
		const uint32_t i = nw[k];
		if (mat_[i] != kEmpty) {
			displaced.push_back(read_cell(i));
			origins.push_back(i);
		}
		CellData wall{ v.wall_mat, v.wall_temp[nwl[k]], 0, uint8_t(hash32v(nwl[k] * 2654435761u)), W.essences, 0, 0 };
		write_cell(i, wall);
	}

	// 4b. Anything from outside now inside the new pose (the vessel moved down
	// or sideways onto it) is pushed out too. It never came in over the rim:
	// everything that was inside was lifted in step 2.
	for (uint32_t i : ni) {
		if (mat_[i] != kEmpty && owner_[i] == 0 && mats_[mat_[i]].moves()) {
			displaced.push_back(read_cell(i));
			origins.push_back(i);
			clear_cell(i);
		}
	}

	// 5. Put the contents down at the new pose, keeping sub-cell offsets so
	// slow turns and drags move them smoothly.
	if (bfs_seen_.size() != mat_.size()) bfs_seen_.assign(mat_.size(), 0);
	if (++bfs_stamp_ == 0x7FFFFFFF) {
		std::fill(bfs_seen_.begin(), bfs_seen_.end(), 0);
		bfs_stamp_ = 1;
	}
	const int placed_mark = bfs_stamp_;
	std::vector<CellData> overflow;
	std::vector<uint32_t> overflow_at;
	{
		const Pose &p = v.pose;
		const double ca = std::cos(p.a), sa = std::sin(p.a);
		for (const Carried &c : carried) {
			const double wx = p.x + ca * c.lx - sa * c.ly;
			const double wy = p.y + sa * c.lx + ca * c.ly;
			const int cx = int(std::floor(wx)), cy = int(std::floor(wy));
			CellData d = c.d;
			d.fx = to_frac(wx - cx - 0.5);
			d.fy = to_frac(wy - cy - 0.5);
			const int ccy = std::clamp(cy, 0, h_ - 1);
			const size_t i = idx(wrap_x(cx), ccy);
			if (cy == ccy && region_[i] == me && owner_[i] == 0) {
				if (mat_[i] == kEmpty) {
					write_cell(i, d);
					bfs_seen_[i] = placed_mark;
					continue;
				}
				if (bfs_seen_[i] != placed_mark && mats_[mat_[i]].moves()) {
					// Something from outside drifted in (over the rim): the
					// carried cell takes its place and it gets displaced.
					displaced.push_back(read_cell(i));
					origins.push_back(uint32_t(i));
					write_cell(i, d);
					bfs_seen_[i] = placed_mark;
					continue;
				}
			}
			// Rounding collision (or the wall rasterized a little thicker this
			// tick): find room inside below.
			d.fx = d.fy = 0;
			overflow.push_back(d);
			overflow_at.push_back(uint32_t(i));
		}
	}

	// 5b. Overflow: search through the inside, nearest first and upwards
	// first, for empty cells. Only what truly does not fit spills outside.
	if (!overflow.empty()) {
		if (++bfs_stamp_ == 0x7FFFFFFF) {
			std::fill(bfs_seen_.begin(), bfs_seen_.end(), 0);
			bfs_stamp_ = 1;
		}
		const int mark = bfs_stamp_;
		std::vector<uint32_t> queue(overflow_at.begin(), overflow_at.end());
		for (uint32_t i : queue) bfs_seen_[i] = mark;
		size_t head = 0, next = 0;
		while (head < queue.size() && next < overflow.size()) {
			const uint32_t c = queue[head++];
			const int x = int(c % size_t(w_)), y = int(c / size_t(w_));
			const int nx[4] = { x, wrap_x(x - 1), wrap_x(x + 1), x };
			const int ny[4] = { y - 1, y, y, y + 1 };
			for (int k = 0; k < 4 && next < overflow.size(); k++) {
				if (ny[k] < 0 || ny[k] >= h_) continue;
				const size_t j = idx(nx[k], ny[k]);
				if (bfs_seen_[j] == mark) continue;
				bfs_seen_[j] = mark;
				if (region_[j] != me || owner_[j] != 0) continue;
				if (mat_[j] == kEmpty) write_cell(j, overflow[next++]);
				else queue.push_back(uint32_t(j));
			}
		}
		for (; next < overflow.size(); next++) {
			displaced.push_back(overflow[next]);
			origins.push_back(overflow_at[next]);
		}
	}

	// 6. Find room for everything displaced.
	place_displaced(id, displaced, origins);

	// 7. Remember what is stamped and wake everything around.
	const Pose old = v.stamped_pose;
	const bool was_stamped = v.stamped;
	v.wall_cells = std::move(nw);
	v.wall_local = std::move(nwl);
	v.inside_cells = std::move(ni);
	v.stamped_pose = v.pose;
	v.stamped = true;
	int n = 0;
	for (uint32_t i : v.inside_cells) n += mat_[i] != kEmpty;
	v.contents = n;
	if (was_stamped) wake_box(old.x, old.y, v.shape.radius);
	wake_box(v.pose.x, v.pose.y, v.shape.radius);
}

// Breadth-first search outwards from the displaced cells' positions, through
// liquids, powders and gases (not walls or this vessel's inside), filling the
// nearest empty cells. Pushing a beaker into a full basin raises its level.
void World::place_displaced(int id, std::vector<CellData> &cells, std::vector<uint32_t> &origins) {
	if (cells.empty()) return;
	const uint8_t me = uint8_t(id + 1);
	// Each round fills one layer of the free surface the displaced cells can
	// reach, nearest first, so the level rises evenly instead of piling up
	// against the vessel's wall (and spilling over its rim).
	size_t next = 0;
	for (int round = 0; round < 64 && next < cells.size(); round++) {
		if (++bfs_stamp_ == 0x7FFFFFFF) {
			std::fill(bfs_seen_.begin(), bfs_seen_.end(), 0);
			bfs_stamp_ = 1;
		}
		const int mark = bfs_stamp_;
		std::vector<uint32_t> queue(origins.begin(), origins.end());
		for (uint32_t i : origins) bfs_seen_[i] = mark;
		size_t head = 0;
		const size_t filled_before = next;
		const size_t cap = 200000;
		while (head < queue.size() && next < cells.size() && queue.size() < cap) {
			const uint32_t c = queue[head++];
			const int x = int(c % size_t(w_)), y = int(c / size_t(w_));
			const int nx[4] = { x, wrap_x(x - 1), wrap_x(x + 1), x };
			const int ny[4] = { y - 1, y, y, y + 1 };
			for (int k = 0; k < 4 && next < cells.size(); k++) {
				if (ny[k] < 0 || ny[k] >= h_) continue;
				const size_t j = idx(nx[k], ny[k]);
				if (bfs_seen_[j] == mark) continue;
				bfs_seen_[j] = mark;
				if (owner_[j] != 0 || region_[j] == me) continue;
				const MatId m = mat_[j];
				if (m == kEmpty) {
					// Never on the rim or over the mouth: it would fall in.
					if (ny[k] + 1 < h_) {
						const size_t below = idx(nx[k], ny[k] + 1);
						if (owner_[below] == me || region_[below] == me) continue;
					}
					CellData d = cells[next++];
					d.fx = d.fy = 0;
					write_cell(j, d);
					continue;
				}
				if (mats_[m].moves()) queue.push_back(uint32_t(j));
			}
		}
		if (next == filled_before) break; // nothing reachable
	}
	// Leftovers (boxed in): nearest empty cell anywhere that is not a wall.
	const auto &offs = spiral();
	for (; next < cells.size(); next++) {
		const uint32_t o = origins[std::min(next, origins.size() - 1)];
		const int x = int(o % size_t(w_)), y = int(o / size_t(w_));
		bool done = false;
		for (const auto &off : offs) {
			const int ty = y + off.second;
			if (ty < 0 || ty >= h_) continue;
			const size_t j = idx(wrap_x(x + off.first), ty);
			if (owner_[j] == 0 && region_[j] != me && mat_[j] == kEmpty) {
				CellData d = cells[next];
				d.fx = d.fy = 0;
				write_cell(j, d);
				done = true;
				break;
			}
		}
		if (!done) vessel_lost_++;
	}
}

} // namespace alx
