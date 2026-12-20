// Breaking: vessels shatter into rigid shards (hard hits, bursts), and hot
// walls sag before they melt. Shards are ordinary vessels made by
// detach_body, so they carry what they hold, float, burn and break again.
#include "physics.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace alx {

namespace {

const int D8x[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
const int D8y[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };

// Smaller bits of a shattered wall become its shatter_into (glass shards).
constexpr size_t kMinShard = 6;
// A body with fewer wall pixels than this does not shatter again (no
// cascades of shards breaking into shards on landing).
constexpr int kMinShatterPixels = 40;
// How long shards of one break pass through each other, in ticks.
constexpr uint64_t kSeparateTicks = 45;
// Hot walls are let sag every this many ticks.
constexpr uint64_t kSagEvery = 6;

inline uint32_t hash32g(uint32_t x) {
	x ^= x >> 16; x *= 0x7feb352dU;
	x ^= x >> 15; x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

struct Rng {
	uint32_t s;
	explicit Rng(uint32_t seed) : s(hash32g(seed) | 1u) {}
	uint32_t next() {
		s ^= s << 13; s ^= s >> 17; s ^= s << 5;
		return s;
	}
	double unit() { return double(next() >> 8) * (1.0 / 16777216.0); }
	double signed_unit() { return unit() * 2.0 - 1.0; }
};

} // namespace

void World::update_breakage() {
	const size_t n = vessels_.size(); // shattering adds bodies; those wait for the next tick
	for (size_t k = 0; k < n; k++) {
		Vessel &v = vessels_[k];
		if (!v.alive) continue;
		const Material &W = mats_[v.wall_mat];
		const int walls_now = v.wall_pixels - v.wall_lost;
		if (W.shatter_speed > 0.0f && v.last_impact >= W.shatter_speed && walls_now >= kMinShatterPixels) {
			const double kick = 0.25 * (v.last_impact - W.shatter_speed) + 0.4;
			shatter_vessel(int(k), v.hit_x, v.hit_y, kick, WallLossCause::Impact, v.last_impact);
			continue;
		}
		if (W.sag > 0.0f && W.melt_above < 1e8f && tick_ - v.sag_tick >= kSagEvery) sag_vessel(int(k), v);
	}
}

// ------------------------------------------------------------------ shatter

void World::shatter_vessel(int id, double x, double y, double kick, WallLossCause cause, float value) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return;
	Rng rng(uint32_t(tick_) * 0x9E3779B9u ^ uint32_t(id) * 0x7FEB352Du);
	const Vessel &v = vessels_[size_t(id)];
	const VesselShape &shape = v.shape;
	const Pose pose = v.stamped ? v.stamped_pose : v.pose;

	// Voronoi cells in the mask: half the seeds near the hit, so it breaks
	// into small bits there and big pieces further away.
	const int npix = int(std::count(shape.px.begin(), shape.px.end(), uint8_t(kVesselWall)));
	const int nseeds = std::clamp(npix / 35, 3, 14);
	double hx, hy;
	vessel_world_to_local(shape, pose.x, pose.y, pose.a, pose.x + wrap_dx(x - pose.x), y, hx, hy);
	std::vector<std::pair<double, double>> seeds;
	for (int k = 0; k < nseeds; k++) {
		if (k % 2 == 0) {
			const double r = double(shape.radius) * 0.35 * rng.unit();
			const double a = rng.unit() * 6.2831853;
			seeds.push_back({ hx + r * std::cos(a), hy + r * std::sin(a) });
		} else {
			seeds.push_back({ rng.unit() * shape.w, rng.unit() * shape.h });
		}
	}
	std::vector<int> piece(shape.px.size(), 0);
	for (int py = 0; py < shape.h; py++)
		for (int px = 0; px < shape.w; px++) {
			int best = 0;
			double bd = 1e30;
			for (int k = 0; k < nseeds; k++) {
				const double dx = px + 0.5 - seeds[size_t(k)].first, dy = py + 0.5 - seeds[size_t(k)].second;
				const double d = dx * dx + dy * dy;
				if (d < bd) { bd = d; best = k; }
			}
			piece[size_t(py) * shape.w + px] = best;
		}
	const int shards = break_apart(id, piece, x, y, kick, kMinShard);

	SimEvent e;
	e.tick = tick_;
	e.type = SimEventType::VesselShatter;
	e.cause = uint8_t(cause);
	e.vessel = id;
	e.x = float(std::fmod(x + w_, double(w_)));
	e.y = float(y);
	e.value = value;
	e.data = uint32_t(shards);
	events_.push(e);
	e.type = SimEventType::VesselDestroyed;
	e.value = 1.0f;
	e.data = 0;
	events_.push(e);
}

// A body whose walls fell into separate pieces (burnt or eaten through the
// middle) becomes one body per piece.
bool World::split_if_disconnected(int id) {
	Vessel &v = vessels_[size_t(id)];
	const VesselShape &s = v.shape;
	std::vector<int> comp(s.px.size(), -1);
	int n = 0;
	std::vector<int> stack;
	// Fused solids (a cork, ice) do not hold a vessel together, and a lump
	// fused in the middle of one is no reason to split it.
	auto wall = [&](int x, int y) { return s.at(x, y) == kVesselWall && !s.is_fused(size_t(y) * s.w + x); };
	for (int start = 0; start < int(s.px.size()); start++) {
		if (!wall(start % s.w, start / s.w) || comp[size_t(start)] >= 0) continue;
		comp[size_t(start)] = n;
		stack.push_back(start);
		while (!stack.empty()) {
			const int p = stack.back();
			stack.pop_back();
			const int x = p % s.w, y = p / s.w;
			for (int k = 0; k < 8; k++) {
				const int nx = x + D8x[k], ny = y + D8y[k];
				if (!wall(nx, ny)) continue;
				const int q = ny * s.w + nx;
				if (comp[size_t(q)] >= 0) continue;
				comp[size_t(q)] = n;
				stack.push_back(q);
			}
		}
		n++;
	}
	if (n <= 1) return false;
	const Pose &p = v.stamped ? v.stamped_pose : v.pose;
	break_apart(id, comp, p.x, p.y, 0.0, 3);
	return true;
}

// Lets the vessel go (its cells stay where they are) and makes a body of
// every connected run of its wall cells that share a piece number (by mask
// pixel). Pieces smaller than min_size crumble into their shatter_into if
// they have one. Returns the bodies made.
int World::break_apart(int id, const std::vector<int> &piece_of, double x, double y, double kick, size_t min_size) {
	const uint8_t me = uint8_t(id + 1);
	Rng rng(uint32_t(tick_) * 0x27D4EB2Fu ^ uint32_t(id) * 0x165667B1u);
	Vessel &v = vessels_[size_t(id)];
	const VesselShape shape = v.shape;
	const Pose pose = v.stamped ? v.stamped_pose : v.pose;
	const b2BodyId body = b2LoadBodyId(v.body);
	const b2Vec2 lv = b2Body_GetLinearVelocity(body);
	const double vx = lv.x / kTicksPerSecond, vy = lv.y / kTicksPerSecond;
	const double av = b2Body_GetAngularVelocity(body) / kTicksPerSecond;
	const b2Pos com = b2Body_GetWorldCenter(body);
	std::unordered_map<uint32_t, int> piece_at; // world cell -> piece
	std::vector<uint32_t> walls;
	std::vector<uint32_t> plugs; // stoppers and other solids inside fall out as bodies too
	for (size_t k = 0; k < v.wall_cells.size(); k++) {
		const uint32_t c = v.wall_cells[k];
		if (owner_[c] != me || mat_[c] != wall_mat_at(v, v.wall_local[k])) continue;
		if (shape.is_fused(v.wall_local[k])) {
			plugs.push_back(c);
			continue;
		}
		walls.push_back(c);
		piece_at[c] = piece_of[v.wall_local[k]];
	}
	for (uint32_t i : v.inside_cells)
		if (region_[i] == me && owner_[i] == 0 && mat_[i] != kEmpty && mats_[mat_[i]].phase == Phase::Solid) plugs.push_back(i);

	// The vessel goes.
	for (uint32_t c : v.wall_cells)
		if (owner_[c] == me) owner_[c] = 0;
	for (uint32_t i : v.inside_cells)
		if (region_[i] == me) region_[i] = 0;
	physics_destroy_body(v);
	v = Vessel{};
	region_grav_[id + 1] = RegionGravity{};
	region_pressure_[id + 1] = 1.0f;
	phys_->group[size_t(id)] = -1;
	for (Vessel &o : vessels_)
		if (o.parent == id) o.parent = -1;

	const int group = next_group_++;
	int made = 0;
	auto launch = [&](std::vector<uint32_t> &cells, bool hold) {
		double cx = 0, cy = 0;
		for (uint32_t i : cells) {
			cx += wrap_dx(double(i % uint32_t(w_)) + 0.5 - x);
			cy += double(i / uint32_t(w_)) + 0.5 - y;
		}
		cx /= double(cells.size());
		cy /= double(cells.size());
		const double d = std::hypot(cx, cy);
		const double ux = d > 1e-6 ? cx / d : rng.signed_unit(), uy = d > 1e-6 ? cy / d : -1.0;
		// The vessel's own motion at the piece (v + w x r), plus a kick outwards.
		const double rx = wrap_dx(x + cx - com.x), ry = y + cy - com.y;
		const double k = kick * (0.5 + 0.5 * rng.unit());
		const double svx = vx - av * ry + ux * k, svy = vy + av * rx + uy * k;
		const int b = detach_body(cells, -1, svx, svy, av + rng.signed_unit() * 0.08 * kick, hold);
		if (b < 0) return false;
		set_group(b, vessels_[size_t(b)], group, tick_ + kSeparateTicks);
		made++;
		return true;
	};
	auto flood = [&](uint32_t s0, int mark, auto &&same) {
		std::vector<uint32_t> cells{ s0 };
		bfs_seen_[s0] = mark;
		for (size_t head = 0; head < cells.size(); head++) {
			const int cx = int(cells[head] % uint32_t(w_)), cy = int(cells[head] / uint32_t(w_));
			for (int k = 0; k < 8; k++) {
				const int ny = cy + D8y[k];
				if (ny < 0 || ny >= h_) continue;
				const size_t j = idx(wrap_x(cx + D8x[k]), ny);
				if (bfs_seen_[j] != -mark - 1 || !same(uint32_t(j))) continue;
				bfs_seen_[j] = mark;
				cells.push_back(uint32_t(j));
			}
		}
		return cells;
	};
	const int mark = new_bfs_mark();
	for (uint32_t c : walls) bfs_seen_[c] = -mark - 1; // a wall cell not yet in a piece
	for (uint32_t s0 : walls) {
		if (bfs_seen_[s0] != -mark - 1) continue;
		const int r = piece_at[s0];
		std::vector<uint32_t> cells = flood(s0, mark, [&](uint32_t j) { return piece_at[j] == r; });
		bool crumbs = cells.size() < min_size;
		for (uint32_t i : cells) crumbs = crumbs && mats_[mat_[i]].shatter_into != kEmpty && mats_[mat_[i]].shatter_into != kNoMat;
		if (!crumbs && launch(cells, true)) continue;
		// Too small (or no room for more bodies): it crumbles.
		for (uint32_t i : cells) {
			const MatId into = mats_[mat_[i]].shatter_into;
			if (into == kEmpty || into == kNoMat) clear_cell(i);
			else init_cell(i, into, temp_[i]);
			wake(int(i % uint32_t(w_)), int(i / uint32_t(w_)));
		}
	}
	if (!plugs.empty()) {
		const int pm = new_bfs_mark();
		for (uint32_t i : plugs) bfs_seen_[i] = -pm - 1;
		for (uint32_t s0 : plugs) {
			if (bfs_seen_[s0] != -pm - 1) continue;
			const MatId m = mat_[s0];
			std::vector<uint32_t> cells = flood(s0, pm, [&](uint32_t j) { return mat_[j] == m; });
			launch(cells, false);
		}
	}
	wake_box(pose.x, pose.y, shape.radius + 2.0);
	physics_wake_near(pose.x - shape.radius - 4, pose.y - shape.radius - 4, pose.x + shape.radius + 4,
			pose.y + shape.radius + 4);
	return made;
}

// ------------------------------------------------------------------ sag

// Above 70% of its melting point a wall softens: its top pixels (nothing of
// the wall above them) slump down, or down and to the side, like a very
// slow powder in the vessel's own frame. Rims droop and walls thicken at the
// bottom before the glass melts.
void World::sag_vessel(int id, Vessel &v) {
	v.sag_tick = tick_ + uint64_t(id % int(kSagEvery)); // stagger vessels over the ticks
	if (!v.stamped || v.held) return;
	if (v.resting && area_quiet(v.pose.x, v.pose.y, v.shape.radius + 2.0)) return;
	const Material &W = mats_[v.wall_mat];
	const float soft = 0.7f * W.melt_above;
	const uint8_t me = uint8_t(id + 1);
	float hottest = -1e9f;
	for (size_t k = 0; k < v.wall_cells.size(); k++) {
		const uint32_t c = v.wall_cells[k];
		if (owner_[c] != me || mat_[c] != wall_mat_at(v, v.wall_local[k])) continue;
		v.wall_temp[v.wall_local[k]] = temp_[c];
		hottest = std::max(hottest, temp_[c]);
	}
	if (hottest < soft) return;

	VesselShape &s = v.shape;
	const Pose p = v.stamped_pose;
	// World down in the mask's frame, as one of the four directions.
	const double ca = std::cos(p.a), sa = std::sin(p.a);
	int ddx, ddy;
	if (std::fabs(sa) > std::fabs(ca)) { ddx = sa > 0 ? 1 : -1; ddy = 0; }
	else { ddx = 0; ddy = ca > 0 ? 1 : -1; }
	const int sdx = -ddy, sdy = ddx; // sideways

	Rng rng(uint32_t(tick_) * 0x85EBCA6Bu ^ uint32_t(id) * 0xC2B2AE35u);
	const std::vector<uint8_t> src = s.px;
	std::vector<uint8_t> &dst = s.px;
	auto at = [&](const std::vector<uint8_t> &px, int x, int y) -> int {
		if (x < 0 || y < 0 || x >= s.w || y >= s.h) return -1;
		return px[size_t(y) * s.w + x];
	};
	// Is the world cell under mask pixel (x, y) something else that is solid
	// (the bench)? Then the pixel rests on it and cannot move there.
	auto foreign_solid = [&](int x, int y) {
		double wx, wy;
		vessel_local_to_world(s, p.x, p.y, p.a, x + 0.5, y + 0.5, wx, wy);
		const int cy = int(std::floor(wy));
		if (cy < 0 || cy >= h_) return true;
		const size_t j = idx(wrap_x(int(std::floor(wx))), cy);
		const MatId m = mat_[j];
		if (m == kEmpty || owner_[j] == me || region_[j] == me) return false;
		const Phase ph = mats_[m].phase;
		return ph == Phase::Solid || ph == Phase::Powder;
	};
	bool moved = false;
	for (int y = 0; y < s.h; y++) {
		for (int x = 0; x < s.w; x++) {
			const size_t pi = size_t(y) * s.w + x;
			if (src[pi] != kVesselWall || dst[pi] != kVesselWall || s.is_fused(pi)) continue;
			const float t = v.wall_temp[pi];
			if (t <= soft) continue;
			if (at(src, x - ddx, y - ddy) == kVesselWall) continue; // only the top of the wall
			const float softness = std::clamp((t - soft) / std::max(1.0f, W.melt_above - soft), 0.0f, 1.0f);
			if (rng.unit() >= double(W.sag) * double(softness)) continue;
			const int dirs[3][2] = { { ddx, ddy }, { ddx + sdx, ddy + sdy }, { ddx - sdx, ddy - sdy } };
			const int first = (rng.next() & 1) ? 1 : 2;
			const int order[3] = { 0, first, 3 - first };
			for (int o : order) {
				const int tx = x + dirs[o][0], ty = y + dirs[o][1];
				const int c = at(dst, tx, ty);
				if (c < 0 || c == kVesselWall) continue;
				if (o != 0 && at(dst, x + dirs[o][0] - ddx, y + dirs[o][1] - ddy) == kVesselWall) continue; // blocked beside
				if (foreign_solid(tx, ty)) continue;
				dst[size_t(ty) * s.w + tx] = kVesselWall;
				dst[pi] = kVesselNone;
				if (!s.mat.empty()) s.mat[size_t(ty) * s.w + tx] = s.mat[pi];
				if (!s.seed.empty()) s.seed[size_t(ty) * s.w + tx] = s.seed[pi];
				v.wall_temp[size_t(ty) * s.w + tx] = t;
				moved = true;
				break;
			}
		}
	}
	if (!moved) return;

	// The centroid moved: keep the vessel where it is in the world.
	const float ocx = s.cx, ocy = s.cy;
	VesselShape old = s;
	old.px = src;
	if (!s.finish(false)) {
		s.px = src;
		s.cx = ocx;
		s.cy = ocy;
		return;
	}
	double nx, ny;
	vessel_local_to_world(old, p.x, p.y, p.a, s.cx, s.cy, nx, ny);
	const double sdx_w = nx - p.x, sdy_w = ny - p.y;
	Pose np{ v.pose.x + sdx_w, v.pose.y + sdy_w, v.pose.a };
	np.x = std::fmod(np.x, double(w_));
	if (np.x < 0.0) np.x += double(w_);
	// Carried contents are placed relative to the stamped centroid: shift it too.
	v.stamped_pose.x += sdx_w;
	v.stamped_pose.y += sdy_w;
	v.pose = np;
	const b2BodyId body = b2LoadBodyId(v.body);
	b2Body_SetTransform(body, b2Pos{ float(np.x), float(np.y) }, b2Body_GetRotation(body));
	wall_shape_changed(id, v);
	restamp_vessel(id, v);
}

// ------------------------------------------------------------------ chunks

int World::add_chunk(const std::vector<ChunkCell> &cells, float vx, float vy) {
	std::vector<uint32_t> placed;
	placed.reserve(cells.size());
	for (const ChunkCell &c : cells) {
		if (c.y < 0 || c.y >= h_ || c.mat == kEmpty || c.mat >= mats_.size() || !mats_[c.mat].present) continue;
		const size_t i = idx(wrap_x(c.x), c.y);
		if (mat_[i] != kEmpty || owner_[i] != 0) continue;
		init_cell(i, c.mat, mats_[c.mat].spawn_temp);
		placed.push_back(uint32_t(i));
	}
	if (placed.empty()) return -1;
	// Only one piece per call: keep the biggest connected run, drop the rest.
	const int mark = new_bfs_mark();
	for (uint32_t i : placed) bfs_seen_[i] = -mark - 1;
	std::vector<uint32_t> best;
	for (uint32_t s0 : placed) {
		if (bfs_seen_[s0] != -mark - 1) continue;
		std::vector<uint32_t> run{ s0 };
		bfs_seen_[s0] = mark;
		for (size_t head = 0; head < run.size(); head++) {
			const int cx = int(run[head] % uint32_t(w_)), cy = int(run[head] / uint32_t(w_));
			for (int k = 0; k < 8; k++) {
				const int ny = cy + D8y[k];
				if (ny < 0 || ny >= h_) continue;
				const size_t j = idx(wrap_x(cx + D8x[k]), ny);
				if (bfs_seen_[j] != -mark - 1) continue;
				bfs_seen_[j] = mark;
				run.push_back(uint32_t(j));
			}
		}
		if (run.size() > best.size()) best.swap(run);
	}
	const int mark2 = new_bfs_mark();
	for (uint32_t i : best) bfs_seen_[i] = mark2;
	for (uint32_t i : placed)
		if (bfs_seen_[i] != mark2) clear_cell(i);
	const int id = detach_body(best, -1, vx, vy, 0.0, true);
	if (id < 0)
		for (uint32_t i : best) clear_cell(i);
	return id;
}

int World::loosen(int x, int y, int max_cells) {
	if (y < 0 || y >= h_) return -1;
	const size_t s0 = idx(wrap_x(x), y);
	const MatId m = mat_[s0];
	if (m == kEmpty || owner_[s0] != 0 || mats_[m].phase != Phase::Solid) return -1;
	const int mark = new_bfs_mark();
	std::vector<uint32_t> cells{ uint32_t(s0) };
	bfs_seen_[s0] = mark;
	for (size_t head = 0; head < cells.size(); head++) {
		if (int(cells.size()) > max_cells) return -1;
		const int cx = int(cells[head] % uint32_t(w_)), cy = int(cells[head] / uint32_t(w_));
		for (int k = 0; k < 8; k++) {
			const int ny = cy + D8y[k];
			if (ny < 0 || ny >= h_) continue;
			const size_t j = idx(wrap_x(cx + D8x[k]), ny);
			if (bfs_seen_[j] == mark || mat_[j] != m || owner_[j] != 0) continue;
			bfs_seen_[j] = mark;
			cells.push_back(uint32_t(j));
		}
	}
	return detach_body(cells, -1, 0.0, 0.0, 0.0, true);
}

} // namespace alx
