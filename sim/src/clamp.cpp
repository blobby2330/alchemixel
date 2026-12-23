// Clamps that hold bodies in place, and the art that shows on a body only
// while it is clamped or corked. See the clamp notes in alx/world.h.
#include "alx/world.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "box2d/box2d.h"

namespace alx {

namespace {

// A connection point further than this from any wall holds nothing.
constexpr float kMaxGrip = 12.0f;

float wall_distance(const VesselShape &s, float lx, float ly) {
	float best = std::numeric_limits<float>::max();
	const int r = int(kMaxGrip) + 1, x0 = int(std::floor(lx)), y0 = int(std::floor(ly));
	for (int y = y0 - r; y <= y0 + r; y++)
		for (int x = x0 - r; x <= x0 + r; x++)
			if (s.at(x, y) == kVesselWall && !s.is_fused(size_t(y) * size_t(s.w) + size_t(x)))
				best = std::min(best, std::hypot(x + 0.5f - lx, y + 0.5f - ly));
	return best;
}

uint8_t art_seed(int p) {
	uint32_t x = uint32_t(p) * 2654435761u;
	x ^= x >> 16; x *= 0x7feb352dU;
	x ^= x >> 15;
	return uint8_t(x);
}

// Calls put(x, y, material, seed) for the world cells (x unwrapped) art covers
// on a body of shape s at that pose. Every cell looks up the pixel under its
// centre, so turned art has no holes.
template <typename Put>
void scan_art(const BodyArt &art, const VesselShape &s, double px, double py, double a, Put put) {
	if (art.w <= 0 || art.h <= 0 || art.mat.size() != size_t(art.w) * size_t(art.h)) return;
	double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
	for (int k = 0; k < 4; k++) {
		double wx, wy;
		vessel_local_to_world(s, px, py, a, art.x + (k & 1 ? art.w : 0), art.y + (k & 2 ? art.h : 0), wx, wy);
		x0 = std::min(x0, wx); x1 = std::max(x1, wx);
		y0 = std::min(y0, wy); y1 = std::max(y1, wy);
	}
	for (int y = int(std::floor(y0)); y <= int(std::floor(y1)); y++)
		for (int x = int(std::floor(x0)); x <= int(std::floor(x1)); x++) {
			double lx, ly;
			vessel_world_to_local(s, px, py, a, x + 0.5, y + 0.5, lx, ly);
			const int ax = int(std::floor(lx)) - art.x, ay = int(std::floor(ly)) - art.y;
			if (ax < 0 || ay < 0 || ax >= art.w || ay >= art.h) continue;
			const int p = ay * art.w + ax;
			if (art.mat[size_t(p)] != kEmpty) put(x, y, art.mat[size_t(p)], art_seed(p));
		}
}

// The handle of a valve lid: a short stem out of the mouth with a bar on it,
// across when shut and in line with it when open.
BodyArt valve_art(const VesselLid &lid, MatId m) {
	constexpr int kSize = 13, kMid = 6;
	const float hx = lid.x + lid.nx * kValveStem, hy = lid.y + lid.ny * kValveStem;
	BodyArt art;
	art.x = int(std::floor(hx)) - kMid;
	art.y = int(std::floor(hy)) - kMid;
	art.w = art.h = kSize;
	art.mat.assign(size_t(kSize * kSize), kEmpty);
	auto line = [&](float x0, float y0, float dx, float dy, float from, float to) {
		for (float t = from; t <= to; t += 0.25f) {
			const int x = int(std::floor(x0 + dx * t)) - art.x, y = int(std::floor(y0 + dy * t)) - art.y;
			if (x >= 0 && y >= 0 && x < kSize && y < kSize) art.mat[size_t(y * kSize + x)] = m;
		}
	};
	line(hx, hy, -lid.nx, -lid.ny, 0.0f, kValveStem - 0.25f);
	const float a = lid.setting * 1.5707963f;
	const float bx = -lid.ny * std::cos(a) + lid.nx * std::sin(a), by = lid.nx * std::cos(a) + lid.ny * std::sin(a);
	line(hx, hy, bx, by, -3.0f, 3.0f);
	return art;
}

// What a vessel's lid is made of now.
MatId lid_material(const VesselShape &s, const VesselLid &lid) {
	for (uint32_t p : lid.px)
		if (s.is_fused(p) && !s.mat.empty()) return s.mat[p];
	return kEmpty;
}

} // namespace

// ------------------------------------------------------------------ holding

void World::set_body_extras(int id, std::shared_ptr<const BodyExtras> extras) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return;
	vessels_[size_t(id)].shape.extras = std::move(extras);
}

std::vector<std::pair<float, float>> World::points_at(const VesselShape &s, const Pose &p) const {
	std::vector<std::pair<float, float>> out;
	if (!s.extras) return out;
	for (const auto &l : s.extras->points) {
		double wx, wy;
		vessel_local_to_world(s, p.x, p.y, p.a, l.first, l.second, wx, wy);
		out.push_back({ float(wx - std::floor(wx / w_) * w_), float(wy) });
	}
	return out;
}

std::vector<std::pair<float, float>> World::clamp_points(int id) const {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return {};
	const Vessel &v = vessels_[size_t(id)];
	return points_at(v.shape, v.pose);
}

std::vector<std::pair<float, float>> World::lift_clamp_points(int lift) const {
	const auto it = lifts_.find(lift);
	if (it == lifts_.end() || it->second.loose) return {};
	return points_at(it->second.live->vessels_[size_t(it->second.id)].shape, lift_pose(it->second));
}

bool World::clamp_vessel(int id, int point) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return false;
	Vessel &v = vessels_[size_t(id)];
	if (!v.shape.extras || point < 0 || size_t(point) >= v.shape.extras->points.size()) return false;
	const auto [lx, ly] = v.shape.extras->points[size_t(point)];
	const float d = wall_distance(v.shape, lx, ly);
	if (d > kMaxGrip) return false;
	release_vessel(id);
	v.clamped = true;
	v.clamp_lx = lx;
	v.clamp_ly = ly;
	v.clamp_grip = d + 1.5f;
	// A static body: other bodies still bump into it and rest on it, and
	// nothing moves it. Its walls stay real cells, so it heats, cracks and
	// melts as ever.
	const b2BodyId body = b2LoadBodyId(v.body);
	b2Body_SetLinearVelocity(body, b2Vec2{ 0.0f, 0.0f });
	b2Body_SetAngularVelocity(body, 0.0f);
	b2Body_SetType(body, b2_staticBody);
	v.vx = v.vy = v.av = 0.0;
	return true;
}

void World::unclamp_vessel(int id) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return;
	Vessel &v = vessels_[size_t(id)];
	if (!v.clamped) return;
	v.clamped = false;
	const b2BodyId body = b2LoadBodyId(v.body);
	b2Body_SetType(body, b2_dynamicBody);
	physics_set_mass(v); // SetType worked out Box2D's own
	b2Body_SetAwake(body, true);
}

bool World::clamp_grips(const Vessel &v) const {
	return wall_distance(v.shape, v.clamp_lx, v.clamp_ly) <= v.clamp_grip;
}

// ------------------------------------------------------------------ art

void World::draw_body_art(int x0, int y0, int w, int h, uint8_t *out) const {
	for (const Vessel &v : vessels_) {
		if (!v.alive || (!v.shape.extras && v.lid.kind != LidKind::Valve)) continue;
		const Pose &p = v.stamped ? v.stamped_pose : v.pose;
		auto put = [&](int x, int y, MatId m, uint8_t seed) {
			if (y < y0 || y >= y0 + h || y < 0 || y >= h_ || m >= mats_.size() || !mats_[m].present) return;
			const size_t i = idx(wrap_x(x), y);
			// As hot as what it covers, so a band on hot glass glows with it.
			const float t = std::clamp((temp_[i] + 50.0f) * (255.0f / 1550.0f), 0.0f, 255.0f);
			for (int vx = wrap_x(x - x0); vx < w; vx += w_) {
				uint8_t *c = out + (size_t(y - y0) * size_t(w) + size_t(vx)) * 4;
				c[0] = uint8_t(m & 0xFF);
				c[1] = uint8_t(m >> 8);
				c[2] = seed;
				c[3] = uint8_t(t);
			}
		};
		if (v.lid.kind == LidKind::Valve) {
			const MatId m = lid_material(v.shape, v.lid);
			if (m != kEmpty) scan_art(valve_art(v.lid, m), v.shape, p.x, p.y, p.a, put);
		}
		if (!v.shape.extras) continue;
		if (v.sealed && v.stopper_mat != kEmpty) scan_art(v.shape.extras->corked, v.shape, p.x, p.y, p.a, put);
		if (v.clamped) scan_art(v.shape.extras->clamped, v.shape, p.x, p.y, p.a, put);
	}
}

void World::lift_art(int lift, std::vector<LiftCell> &out) const {
	out.clear();
	const auto it = lifts_.find(lift);
	if (it == lifts_.end() || it->second.loose) return;
	auto put = [&](int x, int y, MatId m, uint8_t seed) {
		if (m >= mats_.size() || !mats_[m].present) return;
		LiftCell c;
		c.x = x;
		c.y = y;
		c.mat = m;
		c.seed = seed;
		out.push_back(c);
	};
	const Lift &l = it->second;
	if (!l.live) return;
	const Pose &o = l.live->vessels_[size_t(l.id)].pose, p = lift_pose(l);
	for (int id : lift_bodies(l)) {
		const Vessel &v = l.live->vessels_[size_t(id)];
		const double x = p.x + l.live->wrap_dx(v.pose.x - o.x), y = v.pose.y + l.oy;
		if (v.lid.kind == LidKind::Valve) {
			const MatId m = lid_material(v.shape, v.lid);
			if (m != kEmpty) scan_art(valve_art(v.lid, m), v.shape, x, y, v.pose.a, put);
		}
		if (v.shape.extras && v.sealed && v.stopper_mat != kEmpty) scan_art(v.shape.extras->corked, v.shape, x, y, v.pose.a, put);
	}
}

} // namespace alx
