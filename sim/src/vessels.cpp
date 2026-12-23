// Vessels: rigid pixel-mask containers stamped into the world grid, moved by
// Box2D bodies. See alx/vessel.h for the model and physics.cpp for the bodies.
#include "physics.h"

#define TOML_EXCEPTIONS 0
#define TOML_HEADER_ONLY 1
#include "toml.hpp"

#include <algorithm>
#include <chrono>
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

// A vessel is only re-stamped into the grid when its pose has moved this much
// (cells, or cells at its rim when turning). Box2D nudges resting bodies by
// tiny amounts before they fall asleep; restamping for those would keep the
// chunks around them awake for nothing.
constexpr double kRestampDistance = 0.05;

// How many wall cells a body may share with other bodies before the grid
// refuses its pose (or 1/16 of its wall cells, if more). See vessel_blocked.
constexpr int kMaxSharedCells = 6;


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
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const uint8_t *p = rgba + (size_t(y) * size_t(w) + size_t(x)) * 4;
			if (p[3] < 128) continue;
			if (p[0] >= 128 && p[1] >= 128 && p[2] >= 128) {
				px[size_t(y) * w + x] = kVesselWall;
				walls++;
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
	return finish(!explicit_inside);
}

bool VesselShape::finish(bool auto_inside) {
	if (w <= 0 || h <= 0 || px.size() != size_t(w) * size_t(h)) return false;
	if (auto_inside) {
		for (uint8_t &p : px)
			if (p == kVesselInside) p = kVesselNone;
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
	int walls = 0;
	double sx = 0, sy = 0;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			if (px[size_t(y) * w + x] == kVesselWall) {
				walls++;
				sx += x + 0.5;
				sy += y + 0.5;
			}
	if (walls == 0) return false;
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
		std::string &error, AirFeel *air) {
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
		get("hand_mass", f.hand_mass);
		get("swing", f.swing);
		get("swing_spring", f.swing_spring);
		get("swing_damping", f.swing_damping);
		get("max_swing", f.max_swing);
		get("shake_threshold", f.shake_threshold);
		get("fizz_rate", f.fizz_rate);
		get("friction", f.friction);
		get("restitution", f.restitution);
		get("rolling_resistance", f.rolling_resistance);
		get("angular_damping", f.angular_damping);
		get("buoyancy", f.buoyancy);
		get("fluid_drag", f.fluid_drag);
	}
	if (const toml::table *t = root["hand"].as_table()) {
		auto get = [&](const char *key, float &out) {
			if (auto v = (*t)[key].value<double>()) out = float(*v);
		};
		get("careful", f.careful);
		get("handful", f.handful);
		get("pinch", f.pinch);
		get("lift_snap", f.lift_snap);
		get("clamp_reach", f.clamp_reach);
	}
	if (const toml::table *t = root["tools"].as_table()) {
		auto get = [&](const char *key, float &out) {
			if (auto v = (*t)[key].value<double>()) out = float(*v);
		};
		get("grind_rate", f.grind_rate);
		get("squeeze_rate", f.squeeze_rate);
		get("crush_press", f.crush_press);
		get("push_reach", f.push_reach);
	}
	if (const toml::table *t = root["pressure"].as_table()) {
		auto get = [&](const char *key, float &out) {
			if (auto v = (*t)[key].value<double>()) out = float(*v);
		};
		get("boil_shift", f.boil_shift);
		get("pop_speed", f.pop_speed);
		get("blast", f.blast);
	}
	if (const toml::table *t = root["lines"].as_table()) {
		LineFeel &l = f.lines;
		auto get = [&](const char *key, float &out, float lo, float hi) {
			if (auto v = (*t)[key].value<double>()) out = std::clamp(float(*v), lo, hi);
		};
		get("head", l.head, 0.0f, 1.0f);
		get("speed", l.speed, 0.0f, 100.0f);
		get("max_speed", l.max_speed, 0.01f, 0.99f);
		get("tap_pressure", l.tap_pressure, 0.0f, 100.0f);
		get("hold", l.hold, 0.05f, 100.0f);
		get("blow", l.blow, 0.05f, 100.0f);
		get("slip", l.slip, 0.0f, 1.0f);
		get("cooling", l.cooling, 0.0f, 1.0f);
		get("slack", l.slack, 1.0f, 3.0f);
		get("max_length", l.max_length, 32.0f, 2000.0f);
	}
	f.gravity = std::max(0.001f, f.gravity);
	f.follow = std::clamp(f.follow, 0.01f, 1.0f);
	f.max_speed = std::clamp(f.max_speed, 0.1f, float(kMaxReach) * 0.5f);
	f.max_accel = std::max(0.01f, f.max_accel);
	f.tilt_follow = std::clamp(f.tilt_follow, 0.01f, 1.0f);
	f.slosh_damping = std::clamp(f.slosh_damping, 0.0f, 1.0f);
	f.hand_mass = std::max(1.0f, f.hand_mass);
	f.swing = std::clamp(f.swing, 0.0f, 2.0f);
	f.swing_spring = std::clamp(f.swing_spring, 0.001f, 0.5f);
	f.swing_damping = std::clamp(f.swing_damping, 0.0f, 2.0f);
	f.max_swing = std::clamp(f.max_swing, 0.0f, 90.0f);
	f.shake_threshold = std::clamp(f.shake_threshold, 0.0f, 10.0f);
	f.fizz_rate = std::clamp(f.fizz_rate, 0.0f, 1.0f);
	f.grind_rate = std::clamp(f.grind_rate, 0.0f, 1.0f);
	f.squeeze_rate = std::clamp(f.squeeze_rate, 0.0f, 1.0f);
	f.crush_press = std::clamp(f.crush_press, 0.0f, 10.0f);
	f.push_reach = std::clamp(f.push_reach, 1.0f, 100.0f);
	f.careful = std::clamp(f.careful, 0.02f, 1.0f);
	f.handful = std::clamp(f.handful, 1.0f, 64.0f);
	f.pinch = std::clamp(f.pinch, 1.0f, 64.0f);
	f.lift_snap = std::clamp(f.lift_snap, 0.0f, 8.0f);
	f.clamp_reach = std::clamp(f.clamp_reach, 0.0f, 64.0f);
	f.slosh_freq = std::clamp(f.slosh_freq, 0.05f, 5.0f);
	f.friction = std::clamp(f.friction, 0.0f, 2.0f);
	f.restitution = std::clamp(f.restitution, 0.0f, 1.0f);
	f.rolling_resistance = std::clamp(f.rolling_resistance, 0.0f, 1.0f);
	f.angular_damping = std::clamp(f.angular_damping, 0.0f, 50.0f);
	f.buoyancy = std::clamp(f.buoyancy, 0.0f, 10.0f);
	f.fluid_drag = std::clamp(f.fluid_drag, 0.0f, 50.0f);
	f.boil_shift = std::clamp(f.boil_shift, 0.0f, 500.0f);
	f.pop_speed = std::clamp(f.pop_speed, 0.0f, 12.0f);
	f.blast = std::clamp(f.blast, 0.0f, 10.0f);

	AirFeel a;
	if (const toml::table *t = root["air"].as_table()) {
		auto get = [&](const char *key, float &out) {
			if (auto v = (*t)[key].value<double>()) out = float(*v);
		};
		if (auto v = (*t)["enabled"].value<bool>()) a.enabled = *v;
		get("wave_speed", a.wave_speed);
		get("pressure_loss", a.pressure_loss);
		get("wind_loss", a.wind_loss);
		get("advect", a.advect);
		get("buoyancy", a.buoyancy);
		get("heat_carry", a.heat_carry);
		get("gas_drift", a.gas_drift);
		get("powder_drift", a.powder_drift);
		get("liquid_drift", a.liquid_drift);
		get("powder_wind", a.powder_wind);
		get("liquid_wind", a.liquid_wind);
		get("body_push", a.body_push);
		get("vent", a.vent);
	}
	a.wave_speed = std::clamp(a.wave_speed, 0.01f, 0.65f);
	a.pressure_loss = std::clamp(a.pressure_loss, 0.0f, 1.0f);
	a.wind_loss = std::clamp(a.wind_loss, 0.0f, 1.0f);
	a.advect = std::clamp(a.advect, 0.0f, 1.0f);
	a.buoyancy = std::clamp(a.buoyancy, 0.0f, 0.1f);
	a.heat_carry = std::clamp(a.heat_carry, 0.0f, 1.0f);
	a.gas_drift = std::clamp(a.gas_drift, 0.0f, 10.0f);
	a.powder_drift = std::clamp(a.powder_drift, 0.0f, 10.0f);
	a.liquid_drift = std::clamp(a.liquid_drift, 0.0f, 10.0f);
	a.powder_wind = std::clamp(a.powder_wind, 0.0f, 10.0f);
	a.liquid_wind = std::clamp(a.liquid_wind, 0.0f, 10.0f);
	a.body_push = std::clamp(a.body_push, 0.0f, 10.0f);
	a.vent = std::clamp(a.vent, 0.0f, 10.0f);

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
	if (air) *air = a;
	types = std::move(out);
	return true;
}

// ------------------------------------------------------------------ names, raster

const char *wall_loss_cause_name(WallLossCause c) {
	switch (c) {
		case WallLossCause::Melt: return "melt";
		case WallLossCause::Burn: return "burn";
		case WallLossCause::React: return "react";
		case WallLossCause::Decay: return "decay";
		case WallLossCause::Erase: return "erase";
		case WallLossCause::Burst: return "burst";
		case WallLossCause::Impact: return "impact";
		case WallLossCause::Grind: return "grind";
		default: return "other";
	}
}

const char *sim_event_type_name(SimEventType t) {
	switch (t) {
		case SimEventType::VesselImpact: return "vessel_impact";
		case SimEventType::VesselWallLost: return "vessel_wall_lost";
		case SimEventType::VesselDestroyed: return "vessel_destroyed";
		case SimEventType::VesselSplash: return "vessel_splash";
		case SimEventType::VesselPop: return "vessel_pop";
		case SimEventType::VesselBurst: return "vessel_burst";
		case SimEventType::Blast: return "blast";
		case SimEventType::VesselShatter: return "vessel_shatter";
		case SimEventType::AirPuff: return "air_puff";
		case SimEventType::VesselImplode: return "vessel_implode";
		case SimEventType::Grind: return "grind";
		case SimEventType::Squeeze: return "squeeze";
		case SimEventType::Lid: return "lid";
		case SimEventType::LineClog: return "line_clog";
		case SimEventType::LineClear: return "line_clear";
		case SimEventType::LineRattle: return "line_rattle";
		case SimEventType::LinePop: return "line_pop";
		case SimEventType::LineLeak: return "line_leak";
		case SimEventType::LineOn: return "line_on";
		case SimEventType::LineOff: return "line_off";
		default: return "none";
	}
}

void raster_vessel_shape(const VesselShape &s, double px, double py, double a, std::vector<VesselRasterCell> &out) {
	scan_vessel_shape(s, px, py, a, [&](int x, int y, uint8_t cls, int local) {
		out.push_back(VesselRasterCell{ x, y, cls, local });
		return false;
	});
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
	scan_vessel_shape(v.shape, p.x, p.y, p.a, [&](int x, int y, uint8_t cls, int local) {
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

// Would the vessel's walls at pose p overlap something solid? This is the
// grid's veto over Box2D: it uses the same raster the walls are stamped with.
//
// Against the world's own solids and powders it is strict. Against other
// bodies it is lenient: Box2D already keeps bodies apart, and in a pile the
// solver lets them sink into each other by a hair, which the conservative
// raster turns into a shared cell or two. Vetoing those stopped every body
// in a pile in fits and starts. Only a deep overlap (a fast body tunnelling
// through a thin wall) is refused; shared cells go to whoever stamped first
// (see restamp_vessel).
bool World::vessel_blocked(int id, const Vessel &v, const Pose &p) const {
	const uint8_t me = uint8_t(id + 1);
	int shared = 0, walls = 0;
	const bool hit = scan_vessel_shape(v.shape, p.x, p.y, p.a, [&](int x, int y, uint8_t cls, int) {
		if (cls != kVesselWall) return false;
		walls++;
		if (y < 0 || y >= h_) return true;
		size_t i = idx(wrap_x(x), y);
		MatId m = mat_[i];
		if (m == kEmpty || owner_[i] == me || region_[i] == me) return false;
		if (owner_[i] != 0) {
			// Between a held body and what sits in it Box2D is enough: a tube
			// resting on its rack shares a row of cells with it at a slight
			// tilt, and would be left behind.
			const int other = int(owner_[i]) - 1, with = vessels_[size_t(other)].carrier;
			if (with == id || v.carrier == other || (with >= 0 && with == v.carrier)) return false;
			if (!ignoring(v, owner_[i])) shared++;
			return false;
		}
		Phase ph = mats_[m].phase;
		if (ph == Phase::Solid) return true;
		// A hand can push a vessel into sand (scooping); a dropped one rests on it.
		return ph == Phase::Powder && !v.held && v.carrier < 0;
	});
	return hit || shared > std::max(kMaxSharedCells, walls / 16);
}

// ------------------------------------------------------------------ API

namespace {

// Mass properties of the wall pixels, relative to the wall centroid. Each
// pixel's own inertia (m/6 for a unit square) is added later, with the
// contents'.
void wall_mass_props(const VesselShape &s, const MaterialTable &mats, MatId wall_mat, double &m, double &mx,
		double &my, double &mrr, int &count) {
	m = mx = my = mrr = 0.0;
	count = 0;
	for (int y = 0; y < s.h; y++) {
		for (int x = 0; x < s.w; x++) {
			if (s.at(x, y) != kVesselWall) continue;
			const MatId pm = s.mat.empty() ? wall_mat : s.mat[size_t(y) * s.w + x];
			const double density = double(mats[pm].density) / 1000.0;
			const double dx = x + 0.5 - s.cx, dy = y + 0.5 - s.cy;
			m += density;
			mx += density * dx;
			my += density * dy;
			mrr += density * (dx * dx + dy * dy);
			if (!s.is_fused(size_t(y) * s.w + x)) count++; // fused solids are contents, not wall
		}
	}
}

} // namespace

int World::add_vessel(const VesselShape &shape, MatId wall_material, float x, float y) {
	return add_vessel_at(shape, wall_material, Pose{ x, y, 0.0 }, false);
}

int World::add_vessel_at(const VesselShape &shape, MatId wall_material, Pose p, bool exact) {
	if (shape.w <= 0 || shape.h <= 0 || shape.px.empty() || wall_material >= mats_.size()) return -1;
	const int id = alloc_vessel_id();
	if (id < 0) return -1;
	if (phys_->table_size != mats_.size()) physics_on_materials_changed();
	Vessel &v = vessels_[size_t(id)];
	v = Vessel{};
	v.alive = true;
	v.shape = shape;
	v.wall_mat = wall_material;
	v.pose = Pose{ double(wrap_x(int(std::floor(p.x)))) + (p.x - std::floor(p.x)), p.y, p.a };
	for (int k = 0; k < 400 && !exact && vessel_blocked(id, v, v.pose); k++) v.pose.y -= 1.0;
	v.wall_temp.assign(size_t(shape.w) * size_t(shape.h), ambient_temp);
	v.qx = 0.0f;
	v.qy = vessel_feel.gravity;
	region_grav_[id + 1] = RegionGravity{};
	region_pressure_[id + 1] = 1.0f;
	wall_shape_changed(id, v);
	v.wall_lost = 0;
	return id;
}

int World::alloc_vessel_id() {
	for (size_t k = 0; k < vessels_.size(); k++)
		if (!vessels_[k].alive) return int(k);
	if (vessels_.size() >= 255) return -1;
	vessels_.emplace_back();
	return int(vessels_.size()) - 1;
}

bool World::ignoring(const Vessel &v, uint8_t owner) const {
	if (v.group < 0 || tick_ >= v.ignore_until || owner == 0 || size_t(owner - 1) >= vessels_.size()) return false;
	const Vessel &o = vessels_[size_t(owner - 1)];
	return o.alive && o.group == v.group;
}

void World::set_group(int id, Vessel &v, int group, uint64_t until) {
	v.group = group;
	v.ignore_until = until;
	phys_->group[size_t(id)] = group;
}

void World::unstamp_vessel(int id, Vessel &v) {
	const uint8_t me = uint8_t(id + 1);
	for (size_t k = 0; k < v.wall_cells.size(); k++) {
		uint32_t i = v.wall_cells[k];
		if (owner_[i] != me) continue;
		// Fused solids are contents: they stay where they are, like the rest.
		if (mat_[i] == wall_mat_at(v, v.wall_local[k]) && !v.shape.is_fused(v.wall_local[k])) clear_cell(i);
		owner_[i] = 0;
		wake(int(i % size_t(w_)), int(i / size_t(w_)));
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
	physics_destroy_body(v);
	physics_wake_near(v.pose.x - v.shape.radius - 2, v.pose.y - v.shape.radius - 2, v.pose.x + v.shape.radius + 2,
			v.pose.y + v.shape.radius + 2);
	v = Vessel{};
	region_grav_[id + 1] = RegionGravity{};
	region_pressure_[id + 1] = 1.0f;
	phys_->group[size_t(id)] = -1;
	for (Vessel &o : vessels_)
		if (o.parent == id) o.parent = -1;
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
	unclamp_vessel(id);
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
	v.pace = 1.0;
	v.swing_a = v.swing_w = 0.0;
	physics_set_held(v, true);
	const b2BodyId body = b2LoadBodyId(v.body);
	b2Body_SetLinearVelocity(body, b2Vec2{ 0.0f, 0.0f });
	b2Body_SetAngularVelocity(body, 0.0f);
}

void World::set_vessel_target(int id, float wx, float wy, float angle, float pace) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return;
	Vessel &v = vessels_[size_t(id)];
	v.tx = wx;
	v.ty = wy;
	v.ta = angle;
	v.pace = std::clamp(double(pace), 0.01, 1.0);
}

void World::release_vessel(int id) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return;
	Vessel &v = vessels_[size_t(id)];
	if (!v.held) return;
	v.held = false;
	v.resting = false;
	physics_set_held(v, false);
	const b2BodyId body = b2LoadBodyId(v.body);
	const float k = vessel_feel.throw_scale;
	const b2Vec2 lv = b2Body_GetLinearVelocity(body);
	b2Body_SetLinearVelocity(body, b2Vec2{ lv.x * k, lv.y * k });
	b2Body_SetAngularVelocity(body, b2Body_GetAngularVelocity(body) * k);
}

bool World::stow_one(int id, StowedBody &out) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return false;
	Vessel &v = vessels_[size_t(id)];
	const uint8_t me = uint8_t(id + 1);
	out = StowedBody{};
	out.name = v.name;
	// Contents, in upright mask coordinates.
	if (v.stamped) {
		const Pose &o = v.stamped_pose;
		const double ca = std::cos(-o.a), sa = std::sin(-o.a);
		double air = 0.0;
		for (uint32_t i : v.inside_cells) {
			if (region_[i] != me || owner_[i] != 0) continue;
			if (mat_[i] == kEmpty) {
				air += temp_[i];
				out.air++;
				temp_[i] = temp_next_[i] = ambient_temp;
				continue;
			}
			const int x = int(i % size_t(w_)), y = int(i / size_t(w_));
			const double dx = wrap_dx(x + 0.5 - o.x), dy = y + 0.5 - o.y;
			StowedCell c;
			c.lx = float(v.shape.cx + ca * dx - sa * dy);
			c.ly = float(v.shape.cy + sa * dx + ca * dy);
			c.mat = mat_[i];
			c.temp = temp_[i];
			c.life = life_[i];
			c.seed = seed_[i];
			c.ess = ess_[i];
			out.contents.push_back(c);
			clear_cell(i);
		}
		if (out.air > 0) out.air_temp = float(air / out.air);
		// The walls' temperatures; fused solids go along with the shape.
		for (size_t k = 0; k < v.wall_cells.size(); k++) {
			const uint32_t i = v.wall_cells[k];
			if (owner_[i] != me) continue;
			v.wall_temp[v.wall_local[k]] = temp_[i];
			if (v.shape.is_fused(v.wall_local[k])) clear_cell(i);
		}
	}
	out.shape = v.shape;
	out.wall_mat = v.wall_mat;
	out.wall_temp = v.wall_temp;
	out.wall_pixels = v.wall_pixels;
	out.wall_lost = v.wall_lost;
	out.mass = float(v.mass);
	out.max_impact = v.max_impact;
	out.fizz = v.fizz;
	out.corked = v.sealed && v.stopper_mat != kEmpty;
	out.lid = v.lid;
	remove_vessel(id);
	return true;
}

int World::unstow_vessel(const StowedBody &b, float x, float y) {
	return unstow_at(b, Pose{ x, y, 0.0 }, false);
}

int World::unstow_one(const StowedBody &b, Pose p, bool exact) {
	if (b.wall_mat >= mats_.size()) return -1;
	const int id = add_vessel_at(b.shape, b.wall_mat, p, exact);
	if (id < 0) return -1;
	Vessel &v = vessels_[size_t(id)];
	const uint8_t me = uint8_t(id + 1);
	v.name = b.name;
	if (b.wall_temp.size() == v.wall_temp.size()) v.wall_temp = b.wall_temp;
	v.wall_pixels = std::max(v.wall_pixels, b.wall_pixels);
	v.wall_lost = b.wall_lost;
	v.max_impact = b.max_impact;
	restamp_vessel(id, v);
	// Contents where they were in the upright vessel; any that land on a
	// taken cell (a rounding clash) go to the lowest free cells inside.
	std::vector<CellData> left;
	std::vector<uint32_t> left_at;
	auto data = [&](const StowedCell &c) {
		MatId m = c.mat < mats_.size() && mats_[c.mat].present ? MatId(c.mat) : kEmpty;
		return CellData{ m, c.temp, c.life, c.seed, c.ess, 0, 0 };
	};
	for (const StowedCell &c : b.contents) {
		const CellData d = data(c);
		if (d.mat == kEmpty) continue;
		double wx, wy;
		vessel_local_to_world(v.shape, v.pose.x, v.pose.y, v.pose.a, c.lx, c.ly, wx, wy);
		const int cx = int(std::floor(wx)), cy = int(std::floor(wy));
		const size_t i = idx(wrap_x(cx), std::clamp(cy, 0, h_ - 1));
		if (cy >= 0 && cy < h_ && region_[i] == me && owner_[i] == 0 && mat_[i] == kEmpty) {
			write_cell(i, d);
		} else {
			left.push_back(d);
			left_at.push_back(uint32_t(i));
		}
	}
	if (!left.empty()) {
		std::vector<uint32_t> free;
		for (uint32_t i : v.inside_cells)
			if (region_[i] == me && owner_[i] == 0 && mat_[i] == kEmpty) free.push_back(i);
		std::sort(free.begin(), free.end(), [](uint32_t a, uint32_t c) { return a > c; }); // lowest rows first
		size_t k = 0;
		std::vector<CellData> spill;
		std::vector<uint32_t> spill_at;
		for (size_t n = 0; n < left.size(); n++) {
			if (k < free.size()) write_cell(free[k++], left[n]);
			else {
				spill.push_back(left[n]);
				spill_at.push_back(left_at[n]);
			}
		}
		place_displaced(id, spill, spill_at);
	}
	int n = 0;
	for (uint32_t i : v.inside_cells) {
		n += mat_[i] != kEmpty;
		if (b.air == 0 || mat_[i] != kEmpty || region_[i] != me || owner_[i] != 0) continue;
		temp_[i] = temp_next_[i] = b.air_temp;
		if (std::fabs(b.air_temp - ambient_temp) <= 0.5f) continue;
		wake(int(i % uint32_t(w_)), int(i / uint32_t(w_)));
		chunk_at(int(i % uint32_t(w_)), int(i / uint32_t(w_))).hot_next = true;
	}
	v.contents = n;
	compute_vessel_loads(id, v);
	physics_set_mass(v);
	v.lid = b.lid;
	if (b.fizz > 0.0f || b.lid.vented != 0.0f) { // still under pressure if it was shaken: measure it before the fizz settles
		v.fizz = b.fizz;
		update_pressure(id, v);
	}
	return id;
}

bool World::vessel_info(int id, VesselInfo &out) const {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return false;
	const Vessel &v = vessels_[size_t(id)];
	out.x = float(v.pose.x);
	out.y = float(v.pose.y);
	out.angle = float(v.pose.a);
	double gx, gy;
	vessel_local_to_world(v.shape, v.pose.x, v.pose.y, v.pose.a, v.grab_lx, v.grab_ly, gx, gy);
	out.grab_x = float(gx);
	out.grab_y = float(gy);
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
	out.vx = float(v.vx);
	out.vy = float(v.vy);
	out.angular_velocity = float(v.av);
	out.mass = float(v.mass);
	double cx, cy;
	vessel_local_to_world(v.shape, v.pose.x, v.pose.y, v.pose.a, v.shape.cx + v.com_lx, v.shape.cy + v.com_ly, cx, cy);
	out.com_x = float(cx);
	out.com_y = float(cy);
	out.submerged = float(v.submerged);
	out.wall_pixels = v.wall_pixels;
	out.wall_lost = v.wall_lost;
	out.damage = v.wall_pixels > 0 ? float(v.wall_lost) / float(v.wall_pixels) : 0.0f;
	out.last_impact = v.last_impact;
	out.max_impact = v.max_impact;
	out.sealed = v.sealed;
	out.pressure = v.pressure;
	out.outside_pressure = v.outside;
	out.clamped = v.clamped;
	if (v.clamped) {
		vessel_local_to_world(v.shape, v.pose.x, v.pose.y, v.pose.a, v.clamp_lx, v.clamp_ly, gx, gy);
		out.clamp_x = float(gx);
		out.clamp_y = float(gy);
	}
	out.lid = v.lid.kind;
	if (v.lid.kind == LidKind::Valve) {
		out.valve = v.lid.setting;
		out.valve_flow = v.valve_flow;
		const VesselLid &l = v.lid;
		vessel_local_to_world(v.shape, v.pose.x, v.pose.y, v.pose.a, l.x, l.y, gx, gy);
		out.outlet_x = float(gx);
		out.outlet_y = float(gy);
		const double ca = std::cos(v.pose.a), sa = std::sin(v.pose.a);
		out.outlet_dx = float(ca * l.nx - sa * l.ny);
		out.outlet_dy = float(sa * l.nx + ca * l.ny);
		out.valve_x = out.outlet_x + kValveStem * out.outlet_dx;
		out.valve_y = out.outlet_y + kValveStem * out.outlet_dy;
	}
	out.pocket = int(v.pocket.size());
	out.stopper_rating = v.stopper_rating;
	out.wall_rating = v.wall_rating;
	out.stopper_material = v.stopper_mat;
	out.parent = v.parent;
	out.agitation = v.agitation;
	out.swing = float(v.swing_a);
	out.fizz = v.fizz;
	out.push = v.push;
	out.grinding = v.grinding;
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

bool World::vessel_raster(int id, std::vector<VesselRasterCell> &out) const {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return false;
	const Vessel &v = vessels_[size_t(id)];
	const Pose &p = v.stamped ? v.stamped_pose : v.pose;
	raster_vessel_shape(v.shape, p.x, p.y, p.a, out);
	return true;
}

// ------------------------------------------------------------------ damage

// The wall mask changed (made, or pixels lost): new mass and colliders.
void World::wall_shape_changed(int id, Vessel &v) {
	int count = 0;
	wall_mass_props(v.shape, mats_, v.wall_mat, v.wall_mass, v.wall_mx, v.wall_my, v.wall_mrr, count);
	if (v.wall_pixels == 0) v.wall_pixels = count;
	v.wall_lost = v.wall_pixels - count;
	if (v.wall_mass <= 0.0) {
		v.wall_mass = 0.05; // walls of weightless stuff: keep the body valid
	}
	if (!v.body) {
		v.mass = v.wall_mass;
		v.com_lx = v.wall_mx / v.wall_mass;
		v.com_ly = v.wall_my / v.wall_mass;
		v.inertia = v.wall_mrr - v.mass * (v.com_lx * v.com_lx + v.com_ly * v.com_ly) + v.mass / 6.0;
		physics_create_body(id, v);
	} else {
		physics_build_shapes(id, v);
	}
}

// Wall cells that the sim changed into something else since the last tick:
// the mask pixel is gone for good, the vessel's colliders and mass follow, and
// the loss is reported.
void World::process_wall_losses() {
	std::vector<PendingLoss> losses;
	{
		std::lock_guard<std::mutex> lock(loss_mu_);
		if (pending_losses_.empty()) return;
		losses.swap(pending_losses_);
	}
	std::vector<uint8_t> changed(vessels_.size(), 0);
	std::vector<WallLoss> reports;
	for (const PendingLoss &pl : losses) {
		const int id = int(pl.owner) - 1;
		if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) continue;
		Vessel &v = vessels_[size_t(id)];
		size_t k = 0;
		while (k < v.wall_cells.size() && v.wall_cells[k] != pl.cell) k++;
		if (k == v.wall_cells.size()) continue;
		const uint32_t local = v.wall_local[k];
		if (v.shape.px[local] != kVesselWall) continue;
		if (v.shape.is_fused(local)) {
			// A fused solid melted, burnt or was eaten: what it became is
			// contents again (molten wax pools, a burnt cork leaves ash).
			// The vessel lost no wall.
			unfuse_pixel(id, v, local, pl.cell);
			changed[size_t(id)] = 1;
			continue;
		}
		v.shape.px[local] = kVesselNone;
		changed[size_t(id)] = 1;
		// Other cells the same mask pixel was rasterized into go with it.
		const uint8_t me = pl.owner;
		size_t keep = 0;
		for (size_t j = 0; j < v.wall_cells.size(); j++) {
			const uint32_t c = v.wall_cells[j];
			if (v.wall_local[j] == local) {
				if (c != pl.cell && owner_[c] == me) {
					if (mat_[c] == wall_mat_at(v, local)) clear_cell(c);
					owner_[c] = 0;
				}
				continue;
			}
			v.wall_cells[keep] = c;
			v.wall_local[keep] = v.wall_local[j];
			keep++;
		}
		v.wall_cells.resize(keep);
		v.wall_local.resize(keep);
		WallLoss wl;
		wl.vessel = id;
		wl.x = int(pl.cell % uint32_t(w_));
		wl.y = int(pl.cell / uint32_t(w_));
		wl.mask_x = int(local % uint32_t(v.shape.w));
		wl.mask_y = int(local / uint32_t(v.shape.w));
		wl.cause = pl.cause;
		wl.became = mat_[pl.cell];
		v.wall_lost++;
		reports.push_back(wl);
	}
	for (size_t id = 0; id < changed.size(); id++) {
		if (!changed[id]) continue;
		Vessel &v = vessels_[id];
		const bool any_wall = std::find(v.shape.px.begin(), v.shape.px.end(), uint8_t(kVesselWall)) != v.shape.px.end();
		if (!any_wall) {
			for (auto it = reports.rbegin(); it != reports.rend(); ++it) {
				if (it->vessel == int(id)) {
					it->destroyed = true;
					break;
				}
			}
		} else {
			wall_shape_changed(int(id), v);
			if (v.clamped && !clamp_grips(v)) unclamp_vessel(int(id));
		}
	}
	for (const WallLoss &wl : reports) {
		const Vessel &v = vessels_[size_t(wl.vessel)];
		SimEvent e;
		e.tick = tick_;
		e.type = SimEventType::VesselWallLost;
		e.cause = uint8_t(wl.cause);
		e.vessel = wl.vessel;
		e.x = float(wl.x) + 0.5f;
		e.y = float(wl.y) + 0.5f;
		e.value = v.wall_pixels > 0 ? float(v.wall_lost) / float(v.wall_pixels) : 1.0f;
		e.data = wl.became;
		events_.push(e);
		if (wl.destroyed) {
			e.type = SimEventType::VesselDestroyed;
			e.value = 1.0f;
			events_.push(e);
		}
		if (on_wall_loss) on_wall_loss(wl);
	}
	for (const WallLoss &wl : reports)
		if (wl.destroyed) remove_vessel(wl.vessel);
	// Walls that fell into separate pieces come apart.
	for (size_t id = 0; id < changed.size(); id++)
		if (changed[id] && vessels_[id].alive) split_if_disconnected(int(id));
}

// ------------------------------------------------------------------ motion

void World::update_vessels() {
	process_wall_losses();
	physics_apply_feel();
	if (phys_->table_size != mats_.size()) physics_on_materials_changed();
	const double g = double(vessel_feel.gravity) * kTicksPerSecond * kTicksPerSecond;
	// Pressure differences and wind in the open air push bodies (and may wake them).
	apply_air_to_bodies();

	// 1. Before the step: hands, colliders around moving vessels, loads.
	for (Vessel &v : vessels_) v.carrier = -1;
	for (size_t k = 0; k < vessels_.size(); k++)
		if (vessels_[k].alive && vessels_[k].held)
			for (int r : vessel_riders(int(k))) vessels_[size_t(r)].carrier = int(k);
	for (Vessel &v : vessels_)
		if (v.alive && (v.held || v.carrier >= 0) != v.through_powder) physics_set_through_powder(v, !v.through_powder);
	for (size_t k = 0; k < vessels_.size(); k++) {
		Vessel &v = vessels_[k];
		if (!v.alive) continue;
		const int id = int(k);
		const b2BodyId body = b2LoadBodyId(v.body);
		v.burden = 0.0;
		if (v.held) {
			std::vector<int> riders;
			for (size_t r = 0; r < vessels_.size(); r++) {
				if (!vessels_[r].alive || vessels_[r].carrier != id) continue;
				riders.push_back(int(r));
				v.burden += vessels_[r].mass;
			}
			// Bodies wrap around the ring one by one, but Box2D knows no ring:
			// what sits in this one has to be on the same side of the seam.
			const b2Pos at = b2Body_GetPosition(body);
			for (int r : riders) {
				const b2BodyId rb = b2LoadBodyId(vessels_[size_t(r)].body);
				const b2Pos p = b2Body_GetPosition(rb);
				const double x = at.x + wrap_dx(p.x - at.x);
				if (std::fabs(x - p.x) > 1.0) b2Body_SetTransform(rb, b2Pos{ float(x), p.y }, b2Body_GetRotation(rb));
			}
			drive_held_vessel(v, riders);
		}
		const double r = v.shape.radius + 2.0;
		if (!b2Body_IsAwake(body)) {
			// Asleep. Every few ticks, if anything changed around it, see
			// whether that should wake it: its support, its contents, the
			// liquid around it.
			if (((tick_ + uint64_t(k)) & 3) != 0 || area_quiet(v.pose.x, v.pose.y, r)) continue;
			physics_refresh_terrain(v.pose.x - r, v.pose.y - r, v.pose.x + r, v.pose.y + r);
			const double m0 = v.mass, cx0 = v.com_lx, cy0 = v.com_ly, b0 = v.buoy;
			compute_vessel_loads(id, v);
			const bool changed = std::fabs(v.mass - m0) > 0.03 * m0 + 0.5 ||
					std::hypot(v.com_lx - cx0, v.com_ly - cy0) > 0.3 ||
					std::fabs(v.buoy - b0) > 0.05 * v.mass * g + 1e-6;
			if (changed) b2Body_SetAwake(body, true);
			if (!b2Body_IsAwake(body)) continue;
		}
		const b2Vec2 vel = b2Body_GetLinearVelocity(body);
		const double reach = r + 2.0 + std::hypot(vel.x, vel.y) / kTicksPerSecond;
		physics_refresh_terrain(v.pose.x - reach, v.pose.y - reach, v.pose.x + reach, v.pose.y + reach);
		compute_vessel_loads(id, v);
		physics_set_mass(v);
		apply_vessel_loads(v);
	}

	// 2. Box2D.
	const auto t0 = std::chrono::steady_clock::now();
	physics_step();
	stats_.physics_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	physics_collect_events();

	// 3. After: check each new pose against the grid and stamp it. A held
	// body and what sits in it leave the grid together first: stamped one by
	// one, a rack would plough through where its tubes still are.
	auto moved = [&](const Vessel &v) {
		const Pose p = body_pose(v), &o = v.stamped_pose;
		return v.stamped && std::max({ std::fabs(wrap_dx(p.x - o.x)), std::fabs(p.y - o.y),
				std::fabs(p.a - o.a) * double(v.shape.radius) }) > kRestampDistance;
	};
	for (size_t k = 0; k < vessels_.size(); k++) {
		if (!vessels_[k].alive || !vessels_[k].held) continue;
		std::vector<size_t> set{ k };
		for (size_t r = 0; r < vessels_.size(); r++)
			if (vessels_[r].alive && vessels_[r].carrier == int(k)) set.push_back(r);
		if (set.size() < 2 || std::none_of(set.begin(), set.end(), [&](size_t j) { return moved(vessels_[j]); })) continue;
		for (size_t j : set) pick_up_vessel(int(j), vessels_[j]);
	}
	for (size_t k = 0; k < vessels_.size(); k++) {
		if (vessels_[k].alive) settle_vessel_pose(int(k), vessels_[k]);
	}
	// A body that found some of its cells taken by a neighbour, which has
	// since moved on, claims them now, before liquid can slip through.
	for (size_t k = 0; k < vessels_.size(); k++) {
		Vessel &v = vessels_[k];
		if (v.alive && v.stamped && gap_freed(v)) restamp_vessel(int(k), v);
	}

	// 4. Pressure in sealed vessels; stoppers pop and walls burst. Then hard
	// hits shatter and hot walls sag.
	if (!aloft_) update_tools(); // a lifted body touches nothing
	update_pressures();
	update_breakage();
}

// 1 up to hand_mass, then falling with the square root of the weight.
double World::hand_strength(double mass) const {
	return std::clamp(std::sqrt(double(vessel_feel.hand_mass) / std::max(1.0, mass)), 0.25, 1.0);
}

// The velocity the hand asks for, then limited acceleration towards it. A
// careful hand (pace < 1) is slower but brakes as hard as ever, so it never
// overshoots while it slows down.
void World::steer_hand(double strength, double pace, double dx, double dy, double &vx, double &vy, double &ax,
		double &ay) const {
	const VesselFeel &f = vessel_feel;
	const double max_speed = f.max_speed * (0.5 + 0.5 * strength) * pace;
	const double max_accel = f.max_accel * strength;
	double dvx = dx * f.follow, dvy = dy * f.follow;
	const double sp = std::hypot(dvx, dvy);
	if (sp > max_speed) { dvx *= max_speed / sp; dvy *= max_speed / sp; }
	ax = dvx - vx;
	ay = dvy - vy;
	const double am = std::hypot(ax, ay);
	if (am > max_accel) { ax *= max_accel / am; ay *= max_accel / am; }
	vx += ax;
	vy += ay;
}

// The hand: steer the body so the grab point follows the target with limited
// speed and acceleration, and turn it towards the target angle. Heavy bodies
// get a weaker hand (slower to start, stop and turn), and the hand's jerks
// swing a body held off its centre of mass about the grab point, with the
// wrist as a damped spring pulling it back to the target angle.
void World::drive_held_vessel(Vessel &v, const std::vector<int> &riders) {
	const VesselFeel &f = vessel_feel;
	const b2BodyId body = b2LoadBodyId(v.body);
	const Pose p = body_pose(v);
	double gwx, gwy;
	vessel_local_to_world(v.shape, p.x, p.y, p.a, v.grab_lx, v.grab_ly, gwx, gwy);
	const b2Vec2 gv = b2Body_GetWorldPointVelocity(body, b2Pos{ float(gwx), float(gwy) });
	double vgx = gv.x / kTicksPerSecond, vgy = gv.y / kTicksPerSecond;
	const double heavy = hand_strength(v.mass + v.burden);
	double ax, ay;
	steer_hand(heavy, v.pace, wrap_dx(v.tx - gwx), v.ty - gwy, vgx, vgy, ax, ay);
	// Swing: in the hand's frame the body feels -a at its centre of mass,
	// which turns it about the grab point (clockwise positive, y down).
	const b2Pos c = b2Body_GetWorldCenter(body);
	const double rx = c.x - gwx, ry = c.y - gwy;
	const double r2 = rx * rx + ry * ry;
	if (f.swing > 0.0f && v.mass > 0.0) {
		const double k = f.swing_spring;
		const double alpha = f.swing * (ry * ax - rx * ay) / (v.inertia / v.mass + r2 + 1.0);
		v.swing_w += alpha - k * v.swing_a - 2.0 * f.swing_damping * std::sqrt(k) * v.swing_w;
		v.swing_a += v.swing_w;
		const double lim = double(f.max_swing) * kPi / 180.0;
		if (std::fabs(v.swing_a) > lim) {
			v.swing_a = std::clamp(v.swing_a, -lim, lim);
			v.swing_w = 0.0;
		}
	} else {
		v.swing_a = v.swing_w = 0.0;
	}
	const double max_turn = double(f.tilt_speed) * kPi / 180.0 * heavy * v.pace + std::fabs(v.swing_w);
	const double target = v.ta + v.swing_a;
	const double da = std::clamp((target - p.a) * std::min(1.0, f.tilt_follow * heavy + (v.swing_a != 0.0 ? 0.3 : 0.0)),
			-max_turn, max_turn);
	// What sits in it goes along with every change of its motion, as its
	// contents do. Left to contacts alone, tubes would leap out of their rack
	// whenever the hand slows down faster than they fall.
	const b2Vec2 old_v = b2Body_GetLinearVelocity(body);
	const float old_w = b2Body_GetAngularVelocity(body);
	// Box2D wants the centre of mass's velocity: v_com = v_grab + w x (com - grab).
	const double vcx = vgx - da * ry, vcy = vgy + da * rx;
	b2Body_SetLinearVelocity(body, b2Vec2{ float(vcx * kTicksPerSecond), float(vcy * kTicksPerSecond) });
	b2Body_SetAngularVelocity(body, float(da * kTicksPerSecond));
	const float dw = float(da * kTicksPerSecond) - old_w;
	for (int k : riders) {
		const b2BodyId rb = b2LoadBodyId(vessels_[size_t(k)].body);
		const b2Pos rc = b2Body_GetWorldCenter(rb);
		const float ox = float(wrap_dx(rc.x - c.x)), oy = float(rc.y - c.y);
		const b2Vec2 rv = b2Body_GetLinearVelocity(rb);
		b2Body_SetLinearVelocity(rb, b2Vec2{ rv.x + float(vcx * kTicksPerSecond) - old_v.x - dw * oy,
				rv.y + float(vcy * kTicksPerSecond) - old_v.y + dw * ox });
		b2Body_SetAngularVelocity(rb, b2Body_GetAngularVelocity(rb) + dw);
		b2Body_SetAwake(rb, true);
	}
	b2Body_SetAwake(body, true);
}

// Mass, centre of mass and inertia from the walls plus whatever is inside
// now, and the lift from liquids beside the hull.
void World::compute_vessel_loads(int id, Vessel &v) {
	const Physics &P = *phys_;
	const uint8_t me = uint8_t(id + 1);
	const Pose &sp = v.stamped ? v.stamped_pose : v.pose;
	const double ca = std::cos(sp.a), sa = std::sin(sp.a);

	double M = v.wall_mass, Sx = v.wall_mx, Sy = v.wall_my, Srr = v.wall_mrr;
	for (uint32_t i : v.inside_cells) {
		if (region_[i] != me || owner_[i] != 0) continue;
		const MatId m = mat_[i];
		if (m == kEmpty || m >= P.density.size()) continue;
		const double dm = P.density[m];
		if (dm <= 0.0) continue;
		const int x = int(i % size_t(w_)), y = int(i / size_t(w_));
		const double wx = wrap_dx(x + 0.5 - sp.x), wy = y + 0.5 - sp.y;
		const double lx = ca * wx + sa * wy, ly = -sa * wx + ca * wy;
		M += dm;
		Sx += dm * lx;
		Sy += dm * ly;
		Srr += dm * (lx * lx + ly * ly);
	}
	v.mass = M;
	v.com_lx = Sx / M;
	v.com_ly = Sy / M;
	v.inertia = std::max(Srr - M * (v.com_lx * v.com_lx + v.com_ly * v.com_ly), 0.0) + M / 6.0;

	// Buoyancy (Archimedes, a row at a time): every row of the hull (walls
	// and inside) with liquid just beside it is under the surface, and is
	// pushed up by the weight of the liquid it displaces. An open beaker
	// floats until liquid comes in over the rim; then its contents weigh it
	// down and it sinks.
	v.drag_visc = 0.0;
	if (!v.stamped || (v.wall_cells.empty() && v.inside_cells.empty())) {
		v.buoy = 0.0;
		v.submerged = 0.0;
		return;
	}
	int ymin = h_, ymax = -1;
	for (uint32_t i : v.wall_cells) { const int y = int(i / size_t(w_)); ymin = std::min(ymin, y); ymax = std::max(ymax, y); }
	for (uint32_t i : v.inside_cells) { const int y = int(i / size_t(w_)); ymin = std::min(ymin, y); ymax = std::max(ymax, y); }
	if (ymax < ymin) {
		v.buoy = 0.0;
		v.submerged = 0.0;
		return;
	}
	const int rows = ymax - ymin + 1;
	const int base = int(std::floor(sp.x));
	struct Row { int lo = 1 << 30, hi = -(1 << 30), n = 0; long sum = 0; };
	std::vector<Row> R(static_cast<size_t>(rows));
	auto add = [&](uint32_t i) {
		int ox = int(i % size_t(w_)) - base;
		if (ox > w_ / 2) ox -= w_;
		else if (ox < -w_ / 2) ox += w_;
		Row &r = R[size_t(int(i / size_t(w_)) - ymin)];
		r.lo = std::min(r.lo, ox);
		r.hi = std::max(r.hi, ox);
		r.n++;
		r.sum += ox;
	};
	for (uint32_t i : v.wall_cells) add(i);
	for (uint32_t i : v.inside_cells) add(i);
	const double g = double(vessel_feel.gravity) * kTicksPerSecond * kTicksPerSecond * vessel_feel.buoyancy;
	double F = 0.0, Fx = 0.0, Fy = 0.0;
	int hull_rows = 0, wet_rows = 0;
	for (int r = 0; r < rows; r++) {
		const Row &row = R[size_t(r)];
		if (row.n == 0) continue;
		hull_rows++;
		const int y = ymin + r;
		double dens = 0.0, visc = 0.0;
		for (int side = 0; side < 2; side++) {
			const size_t j = idx(wrap_x(base + (side == 0 ? row.lo - 1 : row.hi + 1)), y);
			const MatId m = mat_[j];
			if (m == kEmpty || m >= P.phase.size() || owner_[j] != 0 || region_[j] == me) continue;
			if (P.phase[m] != uint8_t(Phase::Liquid)) continue;
			if (P.density[m] > dens) {
				dens = P.density[m];
				visc = P.viscosity[m];
				v.splash_mat = m;
			}
		}
		if (dens <= 0.0) continue;
		wet_rows++;
		const double f = row.n * dens * g;
		F += f;
		Fx += f * (base + double(row.sum) / row.n + 0.5);
		Fy += f * (y + 0.5);
		v.drag_visc = std::max(v.drag_visc, visc);
	}
	// No smoothing over time here: a lagging lift pumps energy into the
	// bobbing. The liquid drag (apply_vessel_loads) settles it instead.
	v.buoy = F;
	if (F > 0.0) {
		v.buoy_x = Fx / F;
		v.buoy_y = Fy / F;
	}
	v.submerged = hull_rows > 0 ? double(wet_rows) / hull_rows : 0.0;
}

void World::apply_vessel_loads(Vessel &v) {
	const VesselFeel &f = vessel_feel;
	const b2BodyId body = b2LoadBodyId(v.body);
	if (!v.held && v.buoy > 0.0) {
		const b2Pos bp = b2Body_GetPosition(body);
		const double bx = bp.x + wrap_dx(v.buoy_x - bp.x);
		b2Body_ApplyForce(body, b2Vec2{ 0.0f, float(-v.buoy) }, b2Pos{ float(bx), float(v.buoy_y) }, false);
	}
	const double drag = v.submerged * f.fluid_drag * (1.0 + 4.0 * v.drag_visc);
	b2Body_SetLinearDamping(body, float(drag));
	b2Body_SetAngularDamping(body, float(f.angular_damping + drag));
	const bool wet = v.submerged > 0.0;
	if (wet && !v.was_submerged) {
		const b2Vec2 lv = b2Body_GetLinearVelocity(body);
		const double speed = std::hypot(lv.x, lv.y) / kTicksPerSecond;
		if (speed > 0.3) {
			SimEvent e;
			e.tick = tick_;
			e.type = SimEventType::VesselSplash;
			e.vessel = int(&v - vessels_.data());
			e.x = float(v.pose.x);
			e.y = float(v.buoy_y);
			e.value = float(speed);
			e.data = v.splash_mat;
			events_.push(e);
		}
	}
	v.was_submerged = wet;
}

// Takes the pose Box2D proposes, checks it against the grid and stamps it.
// The grid has the last word: Box2D only knows the colliders it was given,
// and those are rebuilt from cells that keep moving. If the walls would land
// on anything solid, the vessel moves along the way only as far as it is
// clear (in steps no longer than half a cell), and Box2D is told where it
// ended up.
void World::settle_vessel_pose(int id, Vessel &v) {
	const b2BodyId body = b2LoadBodyId(v.body);
	const bool regap = v.picked_up || gap_freed(v);
	if (b2Body_IsAwake(body) || !v.stamped || regap) {
		Pose p = body_pose(v);
		if (v.carrier < 0 && (p.x < 0.0 || p.x >= double(w_))) {
			p.x = std::fmod(p.x, double(w_));
			if (p.x < 0.0) p.x += double(w_);
			b2Body_SetTransform(body, b2Pos{ float(p.x), float(p.y) }, b2Body_GetRotation(body));
		}
		const b2Vec2 lv = b2Body_GetLinearVelocity(body);
		v.vx = lv.x / kTicksPerSecond;
		v.vy = lv.y / kTicksPerSecond;
		v.av = b2Body_GetAngularVelocity(body) / kTicksPerSecond;
		const Pose sp = v.stamped_pose;
		const double dx = wrap_dx(p.x - sp.x), dy = p.y - sp.y, da = p.a - sp.a;
		const double move = std::max({ std::fabs(dx), std::fabs(dy), std::fabs(da) * double(v.shape.radius) });
		if (!v.stamped || move > kRestampDistance || regap) {
			if (v.stamped && move > 0.0 && vessel_blocked(id, v, p)) {
				// Go along the way as far as it is clear, in steps of at most
				// half a cell; then slide: try what is left of the move one
				// axis at a time (across, down, turning), so a vessel dragged
				// along the bench or pushed into a pile glides along it
				// instead of stopping dead. Velocity is kept along the axes
				// that went through.
				const int n = std::clamp(int(std::ceil(move / 0.5)), 1, 64);
				Pose best = sp;
				int k = 1;
				for (; k <= n; k++) {
					const double t = double(k) / n;
					const Pose cand{ sp.x + dx * t, sp.y + dy * t, sp.a + da * t };
					if (vessel_blocked(id, v, cand)) break;
					best = cand;
				}
				const double kept = double(k - 1) / n, rest = 1.0 - kept;
				double kx = kept, ky = kept, ka = kept;
				const double rem[3] = { dx * rest, dy * rest, da * rest };
				// Small moves (a body settling, rocking on its support) just
				// stop, as before, so that it can fall asleep.
				const bool slide = v.held || move > 0.25;
				for (int axis = 0; axis < 3 && slide && rest > 0.0; axis++) {
					const double r = rem[axis];
					const double len = axis == 2 ? std::fabs(r) * double(v.shape.radius) : std::fabs(r);
					if (len < 1e-6) continue;
					const int m = std::clamp(int(std::ceil(len / 0.5)), 1, 64);
					int got = 0;
					for (int j = 1; j <= m; j++) {
						Pose cand = best;
						const double t = double(j) / m;
						(axis == 0 ? cand.x : axis == 1 ? cand.y : cand.a) += r * t;
						if (vessel_blocked(id, v, cand)) break;
						got = j;
					}
					if (got == 0) continue;
					(axis == 0 ? best.x : axis == 1 ? best.y : best.a) += r * double(got) / m;
					(axis == 0 ? kx : axis == 1 ? ky : ka) += rest * double(got) / m;
				}
				best.x = std::fmod(best.x, double(w_));
				if (best.x < 0.0) best.x += double(w_);
				set_body_pose(v, best, v.vx * kx, v.vy * ky, v.av * ka);
				v.vx *= kx;
				v.vy *= ky;
				v.av *= ka;
				p = best;
			}
			const double moved = std::max({ std::fabs(wrap_dx(p.x - sp.x)), std::fabs(p.y - sp.y),
					std::fabs(p.a - sp.a) * double(v.shape.radius) });
			v.pose = p;
			if (!v.stamped || moved > 1e-9 || regap) restamp_vessel(id, v);
		} else {
			v.pose = p;
		}
	}
	v.resting = !v.held && !b2Body_IsAwake(body);
	update_slosh(id, v);
}

// Slosh: the contents feel gravity minus the vessel's acceleration, through a
// damped spring so they lag, overshoot and ring.
void World::update_slosh(int id, Vessel &v) {
	const VesselFeel &f = vessel_feel;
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
	// Shaking: the body's acceleration, smoothed, in units of gravity. A
	// brisk back-and-forth with the mouse keeps it around 1 to 3.
	v.agitation = float(0.92 * v.agitation + 0.08 * std::min(am / f.gravity, 6.0));
	if (v.agitation < 0.01f) v.agitation = 0.0f;
	update_fizz(id, v);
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
	rg.loosen = float(std::clamp((v.agitation - f.shake_threshold) / 1.5, 0.0, 1.0));
	rg.active = v.sloshing;
	rg.gx = v.qx;
	rg.gy = v.qy;
	if (v.sloshing) wake_box(v.pose.x, v.pose.y, v.shape.radius);
}

// Fizz: shaking a sealed vessel shakes gas out of fizzy liquids in it, which
// adds to its pressure (update_pressure) until it is opened, or slowly goes
// back in once the shaking stops.
void World::update_fizz(int id, Vessel &v) {
	(void)id;
	if (!v.sealed || v.pocket.empty()) {
		v.fizz = 0.0f;
		return;
	}
	const VesselFeel &f = vessel_feel;
	const float over = v.agitation - f.shake_threshold;
	if (over > 0.0f && f.fizz_rate > 0.0f) {
		double sum = 0.0;
		for (uint32_t i : v.pocket) {
			const MatId m = mat_[i];
			if (m != kEmpty && mats_[m].fizz > 0.0f && mats_[m].phase == Phase::Liquid) sum += mats_[m].fizz;
		}
		v.fizz += float(sum * f.fizz_rate * over);
	}
	v.fizz = std::min(v.fizz * 0.998f, 60.0f * float(v.pocket.size()));
}

// ------------------------------------------------------------------ fusing

bool World::fuse_solids(int id, Vessel &v) {
	if (!v.stamped) return false;
	const uint8_t me = uint8_t(id + 1);
	VesselShape &s = v.shape;
	const Pose &p = v.stamped_pose;
	const double ca = std::cos(p.a), sa = std::sin(p.a);
	bool any = false;
	size_t keep = 0;
	for (size_t k = 0; k < v.inside_cells.size(); k++) {
		const uint32_t i = v.inside_cells[k];
		const MatId m = mat_[i];
		const bool solid = region_[i] == me && owner_[i] == 0 && m != kEmpty && mats_[m].phase == Phase::Solid;
		int slot = -1;
		if (solid) {
			// The mask pixel under the cell, or failing that (the raster is a
			// little generous at the walls) a free inside pixel touching it.
			const int x = int(i % size_t(w_)), y = int(i / size_t(w_));
			const double wx = wrap_dx(x + 0.5 + fx_[i] / 256.0 - p.x), wy = y + 0.5 + fy_[i] / 256.0 - p.y;
			const double lx = s.cx + ca * wx + sa * wy, ly = s.cy - sa * wx + ca * wy;
			const int ix = int(std::floor(lx)), iy = int(std::floor(ly));
			double best = 1e30;
			for (int dy = -1; dy <= 1; dy++)
				for (int dx = -1; dx <= 1; dx++) {
					const int qx = ix + dx, qy = iy + dy;
					if (s.at(qx, qy) != kVesselInside) continue;
					const double ex = qx + 0.5 - lx, ey = qy + 0.5 - ly;
					const double d = ex * ex + ey * ey;
					if (d < best) { best = d; slot = qy * s.w + qx; }
				}
		}
		if (slot < 0) {
			v.inside_cells[keep++] = i;
			continue;
		}
		if (s.mat.empty()) s.mat.assign(s.px.size(), v.wall_mat);
		if (s.seed.empty()) {
			s.seed.resize(s.px.size());
			for (size_t q = 0; q < s.px.size(); q++) s.seed[q] = uint8_t(hash32v(uint32_t(q) * 2654435761u));
		}
		if (s.fused.empty()) s.fused.assign(s.px.size(), 0);
		s.px[size_t(slot)] = kVesselWall;
		s.fused[size_t(slot)] = 1;
		s.mat[size_t(slot)] = m;
		s.seed[size_t(slot)] = seed_[i];
		s.inside_count--;
		v.wall_temp[size_t(slot)] = temp_[i];
		region_[i] = 0;
		owner_[i] = me;
		fx_[i] = fy_[i] = 0;
		v.wall_cells.push_back(i);
		v.wall_local.push_back(uint32_t(slot));
		any = true;
	}
	v.inside_cells.resize(keep);
	if (any) wall_shape_changed(id, v);
	return any;
}

bool World::gap_freed(const Vessel &v) const {
	for (uint32_t i : v.gap_cells)
		if (owner_[i] == 0) return true;
	for (uint32_t i : v.nested_cells)
		if (region_[i] == 0 && owner_[i] == 0) return true;
	return false;
}

bool World::fused_cell(const Vessel &v, uint32_t cell) const {
	if (v.shape.fused.empty()) return false;
	for (size_t k = 0; k < v.wall_cells.size(); k++)
		if (v.wall_cells[k] == cell) return v.shape.is_fused(v.wall_local[k]);
	return false;
}

void World::unfuse_pixel(int id, Vessel &v, uint32_t local, uint32_t keep) {
	const uint8_t me = uint8_t(id + 1);
	VesselShape &s = v.shape;
	if (!s.is_fused(local)) return;
	s.px[local] = kVesselInside;
	s.fused[local] = 0;
	s.inside_count++;
	// The pixel's matter stays in one cell, `keep` (the one that changed, or
	// any if none did); a fatter raster may have drawn it into more, and
	// those copies go.
	bool kept = false;
	size_t n = 0;
	for (size_t j = 0; j < v.wall_cells.size(); j++) {
		const uint32_t c = v.wall_cells[j];
		if (v.wall_local[j] != local) {
			v.wall_cells[n] = c;
			v.wall_local[n] = v.wall_local[j];
			n++;
			continue;
		}
		const bool mine = owner_[c] == me;
		if (!mine && c != keep && owner_[c] != 0) continue; // another body's cell by now
		if (mine) owner_[c] = 0;
		if (c == keep || (keep == kNoCell && !kept)) {
			kept = true;
		} else {
			clear_cell(c);
		}
		region_[c] = me;
		v.inside_cells.push_back(c);
		wake(int(c % uint32_t(w_)), int(c / uint32_t(w_)));
	}
	v.wall_cells.resize(n);
	v.wall_local.resize(n);
}

// Lifts the walls and contents from the old pose and puts them down at the
// new one. Anything the walls land on is pushed out of the way, through any
// liquid, powder or gas it touches, to the nearest free cell outside.
// The first half of a restamp: takes the walls and the contents out of the
// grid (the contents into v.carried).
void World::pick_up_vessel(int id, Vessel &v) {
	const uint8_t me = uint8_t(id + 1);

	// 0. Solids inside become part of the body before it moves.
	fuse_solids(id, v);

	// 1. Lift the walls, remembering their temperature.
	for (size_t k = 0; k < v.wall_cells.size(); k++) {
		const uint32_t i = v.wall_cells[k];
		if (owner_[i] != me) continue;
		if (mat_[i] == wall_mat_at(v, v.wall_local[k])) {
			v.wall_temp[v.wall_local[k]] = temp_[i];
			clear_cell(i);
		}
		owner_[i] = 0;
	}

	// 2. Lift the contents, in coordinates relative to the old centroid.
	v.carried.clear();
	v.carried.reserve(v.inside_cells.size());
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
			v.carried.push_back({ read_cell(i), ca * dx - sa * dy, sa * dx + ca * dy });
			clear_cell(i);
		}
	}

	v.picked_up = true;
}

void World::restamp_vessel(int id, Vessel &v) {
	const uint8_t me = uint8_t(id + 1);

	// 0 to 2. Out of the grid, if it is not already.
	if (!v.picked_up) pick_up_vessel(id, v);
	v.picked_up = false;
	const std::vector<Carried> carried = std::move(v.carried);
	v.carried.clear();

	// 3. Rasterize the new pose and claim its cells.
	std::vector<uint32_t> nw, nwl, ni;
	raster_vessel(v, v.pose, &nw, &nwl, &ni);
	// Never take over another vessel's wall cell (a stopper on its way out of
	// a neck passes through it for a moment; see ignoring()).
	{
		size_t keep = 0;
		v.gap_cells.clear();
		for (size_t k = 0; k < nw.size(); k++) {
			if (owner_[nw[k]] != 0 && owner_[nw[k]] != me) {
				// Another body holds this cell (bodies in a pile can share a
				// cell or two; see vessel_blocked). The wall is solid there
				// anyway; claim it as soon as it is free.
				v.gap_cells.push_back(nw[k]);
				continue;
			}
			nw[keep] = nw[k];
			nwl[keep] = nwl[k];
			keep++;
		}
		nw.resize(keep);
		nwl.resize(keep);
	}
	// Solids of the world that the inside now covers (a rock the mouth came
	// down over) are not ours: everything of ours that was solid is fused,
	// and everything else was lifted in step 2. They stay put and stay out
	// of the inside, so they are never carried off, and Box2D sees them as
	// ground.
	{
		size_t keep = 0;
		for (uint32_t i : ni) {
			const MatId m = mat_[i];
			if (owner_[i] == 0 && m != kEmpty && mats_[m].phase == Phase::Solid) continue;
			ni[keep++] = i;
		}
		ni.resize(keep);
	}
	// Where bodies sit in each other (tubes in a rack) the inside belongs to
	// the smaller one, whoever was stamped last: what is in a tube goes with
	// the tube. The outer one gets the cells back once they are free.
	{
		size_t keep = 0;
		v.nested_cells.clear();
		for (uint32_t i : ni) {
			const uint8_t o = region_[i];
			if (o != 0 && o != me && vessels_[size_t(o - 1)].shape.inside_count < v.shape.inside_count) {
				v.nested_cells.push_back(i);
				continue;
			}
			ni[keep++] = i;
		}
		ni.resize(keep);
	}
	for (uint32_t i : ni) region_[i] = me;
	for (uint32_t i : nw) {
		owner_[i] = me;
		region_[i] = region_[i] == me ? 0 : region_[i];
	}

	// 4. Stamp the walls; whatever was there gets displaced.
	std::vector<CellData> displaced;
	std::vector<uint32_t> origins;
	for (size_t k = 0; k < nw.size(); k++) {
		const uint32_t i = nw[k];
		if (mat_[i] != kEmpty) {
			displaced.push_back(read_cell(i));
			origins.push_back(i);
		}
		const MatId wm = wall_mat_at(v, nwl[k]);
		const uint8_t seed = v.shape.seed.empty() ? uint8_t(hash32v(nwl[k] * 2654435761u)) : v.shape.seed[nwl[k]];
		CellData wall{ wm, v.wall_temp[nwl[k]], 0, seed, mats_[wm].essences, 0, 0 };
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
				// Through the vessel's own walls and fused solids too: a cell
				// that rounded onto the wall, or into ice at the bottom, still
				// finds the room above.
				if (owner_[j] == me) {
					queue.push_back(uint32_t(j));
					continue;
				}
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
				// The search may pass through this vessel (its inside and its
				// walls), so cells displaced from inside a submerged or sealed
				// vessel still find the nearest room, but it never fills cells
				// there, nor passes through other vessels' walls.
				const bool mine = owner_[j] == me || region_[j] == me;
				if (owner_[j] != 0 && !mine) continue;
				const MatId m = mat_[j];
				if (mine) {
					queue.push_back(uint32_t(j));
					continue;
				}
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
		// Still nothing (the area is packed solid): widen the search to the
		// whole world, ring by ring.
		const int maxr = std::max(w_ / 2, h_);
		for (int r = 17; r <= maxr && !done; r++) {
			for (int k = -r; k <= r && !done; k++) {
				const int cand[4][2] = { { x + k, y - r }, { x + k, y + r }, { x - r, y + k }, { x + r, y + k } };
				for (const auto &c : cand) {
					if (c[1] < 0 || c[1] >= h_) continue;
					const size_t j = idx(wrap_x(c[0]), c[1]);
					if (owner_[j] == 0 && region_[j] != me && mat_[j] == kEmpty) {
						CellData d = cells[next];
						d.fx = d.fy = 0;
						write_cell(j, d);
						done = true;
						break;
					}
				}
			}
		}
		if (!done) vessel_lost_++;
	}
}

} // namespace alx
