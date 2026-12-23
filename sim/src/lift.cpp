// Lifting: things the hand has taken out of the grid, in front of the world.
// See the lifting notes in alx/world.h.
#include "alx/world.h"

#include <algorithm>
#include <cmath>

namespace alx {

namespace {

constexpr double kPi = 3.14159265358979323846;
// How many cells a dropped handful looks through for room before it gives up.
constexpr size_t kPowderSearch = 20000;

inline uint32_t hash32l(uint32_t x) { // the wall look seeds of restamp_vessel
	x ^= x >> 16; x *= 0x7feb352dU;
	x ^= x >> 15; x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

} // namespace

// ------------------------------------------------------------------ taking

int World::lift_vessel(int id, float wx, float wy) {
	VesselInfo info;
	if (!vessel_info(id, info)) return 0;
	const Vessel &v = vessels_[size_t(id)];
	Lift l;
	l.pose = v.pose;
	const double x = v.pose.x + wrap_dx(wx - v.pose.x);
	double lx, ly;
	vessel_world_to_local(v.shape, l.pose.x, l.pose.y, l.pose.a, x, wy, lx, ly);
	l.grab_lx = float(lx);
	l.grab_ly = float(ly);
	l.tx = x;
	l.ty = wy;
	l.ta = v.held ? v.ta : v.pose.a;
	if (v.held) {
		l.vx = v.vx;
		l.vy = v.vy;
	}
	if (!stow_vessel(id, l.body)) return 0;
	const int h = next_lift_++;
	lifts_[h] = std::move(l);
	return h;
}

int World::lift_stowed(const StowedBody &b, float x, float y) {
	if (b.shape.px.empty() || b.wall_mat >= mats_.size()) return 0;
	Lift l;
	l.body = b;
	l.pose = Pose{ x, y, 0.0 };
	l.grab_lx = b.shape.cx;
	l.grab_ly = b.shape.cy;
	l.tx = x;
	l.ty = y;
	const int h = next_lift_++;
	lifts_[h] = std::move(l);
	return h;
}

std::vector<std::pair<int, int>> World::powder_in_reach(float x, float y, float diameter) const {
	std::vector<std::pair<int, int>> out;
	const int hx = int(std::floor(x)), hy = int(std::floor(y));
	if (hy < 0 || hy >= h_) return out;
	const uint8_t side = region_[idx(wrap_x(hx), hy)];
	if (side != 0 && vessels_[size_t(side - 1)].sealed) return out;
	const double r = diameter * 0.5;
	const int n = int(std::ceil(r)) + 1;
	for (int cy = std::max(0, hy - n); cy <= std::min(h_ - 1, hy + n); cy++)
		for (int cx = hx - n; cx <= hx + n; cx++) {
			const double dx = cx + 0.5 - x, dy = cy + 0.5 - y;
			if (dx * dx + dy * dy > r * r) continue;
			const size_t i = idx(wrap_x(cx), cy);
			if (mat_[i] == kEmpty || owner_[i] != 0 || region_[i] != side) continue;
			if (mats_[mat_[i]].phase == Phase::Powder) out.push_back({ cx, cy });
		}
	return out;
}

int World::lift_powder(float x, float y, float diameter) {
	const auto cells = powder_in_reach(x, y, diameter);
	if (cells.empty()) return 0;
	Lift l;
	l.loose = true;
	l.pose = Pose{ x, y, 0.0 };
	l.tx = x;
	l.ty = y;
	for (const auto &c : cells) {
		const size_t i = idx(wrap_x(c.first), c.second);
		StowedCell s;
		s.lx = float(c.first + 0.5 - x);
		s.ly = float(c.second + 0.5 - y);
		s.mat = mat_[i];
		s.temp = temp_[i];
		s.life = life_[i];
		s.seed = seed_[i];
		s.ess = ess_[i];
		l.body.mass += float(mats_[s.mat].density / 1000.0);
		l.body.contents.push_back(s);
		clear_cell(i);
	}
	const int h = next_lift_++;
	lifts_[h] = std::move(l);
	return h;
}

// ------------------------------------------------------------------ carrying

void World::set_lift_target(int lift, float wx, float wy, float angle, float pace) {
	auto it = lifts_.find(lift);
	if (it == lifts_.end()) return;
	Lift &l = it->second;
	l.tx = wx;
	l.ty = wy;
	l.ta = l.loose ? 0.0 : angle;
	l.pace = std::clamp(double(pace), 0.01, 1.0);
}

// The same hand as drive_held_vessel, with nothing in its way and no swing.
void World::update_lifts() {
	const VesselFeel &f = vessel_feel;
	for (auto &e : lifts_) {
		Lift &l = e.second;
		const VesselShape &s = l.body.shape;
		double gx, gy;
		vessel_local_to_world(s, l.pose.x, l.pose.y, l.pose.a, l.grab_lx, l.grab_ly, gx, gy);
		const double strength = hand_strength(l.body.mass);
		double ax, ay;
		steer_hand(strength, l.pace, wrap_dx(l.tx - gx), l.ty - gy, l.vx, l.vy, ax, ay);
		const double turn = double(f.tilt_speed) * kPi / 180.0 * strength * l.pace;
		l.pose.a += std::clamp((l.ta - l.pose.a) * std::min(1.0, f.tilt_follow * strength), -turn, turn);
		// Turn about the grab point: put the centroid where that leaves it.
		double ox, oy;
		vessel_local_to_world(s, 0.0, 0.0, l.pose.a, l.grab_lx, l.grab_ly, ox, oy);
		l.pose.x = gx + l.vx - ox;
		l.pose.y = gy + l.vy - oy;
		l.pose.x -= std::floor(l.pose.x / w_) * w_;
	}
}

bool World::lift_info(int lift, LiftInfo &out) const {
	const auto it = lifts_.find(lift);
	if (it == lifts_.end()) return false;
	const Lift &l = it->second;
	out = LiftInfo{};
	out.loose = l.loose;
	out.x = float(l.pose.x);
	out.y = float(l.pose.y);
	out.angle = float(l.pose.a);
	double gx, gy;
	vessel_local_to_world(l.body.shape, l.pose.x, l.pose.y, l.pose.a, l.grab_lx, l.grab_ly, gx, gy);
	out.grab_x = float(gx);
	out.grab_y = float(gy);
	out.w = l.body.shape.w;
	out.h = l.body.shape.h;
	out.radius = l.body.shape.radius;
	if (l.loose)
		for (const StowedCell &c : l.body.contents) out.radius = std::max(out.radius, std::hypot(c.lx, c.ly));
	out.contents = int(l.body.contents.size());
	out.mass = l.body.mass;
	return true;
}

std::vector<int> World::lift_ids() const {
	std::vector<int> out;
	for (const auto &e : lifts_) out.push_back(e.first);
	return out;
}

bool World::lift_raster(int lift, std::vector<LiftCell> &out) const {
	out.clear();
	const auto it = lifts_.find(lift);
	if (it == lifts_.end()) return false;
	const Lift &l = it->second;
	const VesselShape &s = l.body.shape;
	const Pose &p = l.pose;
	auto known = [&](uint16_t m) { return m < mats_.size() && mats_[m].present ? MatId(m) : kEmpty; };
	auto fill = [&](LiftCell &c, const StowedCell &g) {
		c.mat = known(g.mat);
		c.seed = g.seed;
		c.temp = g.temp;
		c.ess = g.ess;
	};
	if (l.loose) {
		for (const StowedCell &g : l.body.contents) {
			LiftCell c;
			c.x = int(std::floor(p.x + g.lx));
			c.y = int(std::floor(p.y + g.ly));
			fill(c, g);
			c.blocked = !powder_can_go(c.x, c.y);
			out.push_back(c);
		}
		return true;
	}
	// The contents by mask pixel, so that a turned vessel shows no holes in
	// its liquid: every inside cell looks up the pixel it came from.
	std::vector<int> at(s.px.size(), -1);
	for (size_t k = 0; k < l.body.contents.size(); k++) {
		const int x = int(std::floor(l.body.contents[k].lx)), y = int(std::floor(l.body.contents[k].ly));
		if (x >= 0 && y >= 0 && x < s.w && y < s.h) at[size_t(y) * size_t(s.w) + size_t(x)] = int(k);
	}
	// Contents picked up at a tilt land two to a pixel here and there and
	// leave pinholes: show those like the cell beside them.
	std::vector<std::pair<size_t, int>> holes;
	for (int y = 0; y < s.h; y++)
		for (int x = 0; x < s.w; x++) {
			const size_t q = size_t(y) * size_t(s.w) + size_t(x);
			if (s.px[q] != kVesselInside || at[q] >= 0) continue;
			int closed = 0, beside = -1;
			for (const auto &o : { std::pair<int, int>{ 0, -1 }, { -1, 0 }, { 1, 0 }, { 0, 1 } }) {
				const uint8_t cls = s.at(x + o.first, y + o.second);
				const int k = cls == kVesselInside ? at[size_t(y + o.second) * size_t(s.w) + size_t(x + o.first)] : -1;
				closed += cls == kVesselWall || k >= 0;
				if (k >= 0) beside = k;
			}
			if (closed >= 3 && beside >= 0) holes.push_back({ q, beside });
		}
	for (const auto &h : holes) at[h.first] = h.second;
	scan_vessel_shape(s, p.x, p.y, p.a, [&](int x, int y, uint8_t cls, int local) {
		LiftCell c;
		c.x = x;
		c.y = y;
		c.wall = cls == kVesselWall;
		const size_t q = size_t(local);
		if (c.wall) {
			c.mat = known(s.mat.empty() ? l.body.wall_mat : s.mat[q]);
			c.seed = s.seed.empty() ? uint8_t(hash32l(uint32_t(local) * 2654435761u)) : s.seed[q];
			if (q < l.body.wall_temp.size()) c.temp = l.body.wall_temp[q];
			c.ess = mats_[c.mat].essences;
		} else if (at[q] >= 0) {
			fill(c, l.body.contents[size_t(at[q])]);
		}
		c.blocked = lift_cell_blocked(x, y, c.wall);
		out.push_back(c);
		return false;
	});
	return true;
}

// ------------------------------------------------------------------ putting down

bool World::lift_cell_blocked(int x, int y, bool wall) const {
	if (y < 0 || y >= h_) return wall;
	if (covered(x, y)) return true; // behind a shut door
	const size_t i = idx(wrap_x(x), y);
	if (owner_[i] != 0) return true;
	if (region_[i] != 0 && vessels_[size_t(region_[i] - 1)].sealed) return true;
	return mat_[i] != kEmpty && mats_[mat_[i]].phase == Phase::Solid;
}

bool World::powder_can_go(int x, int y) const {
	return y >= 0 && y < h_ && !lift_cell_blocked(x, y, false);
}

LiftFit World::lift_fit(int lift, float reach) const {
	LiftFit fit;
	std::vector<LiftCell> cells;
	if (!lift_raster(lift, cells)) return fit;
	if (lifts_.at(lift).loose) {
		fit.fits = std::any_of(cells.begin(), cells.end(), [](const LiftCell &c) { return !c.blocked; });
		return fit;
	}
	const int n = int(std::floor(reach));
	std::vector<std::pair<int, int>> shifts;
	for (int dy = -n; dy <= n; dy++)
		for (int dx = -n; dx <= n; dx++)
			if (dx * dx + dy * dy <= reach * reach) shifts.push_back({ dx, dy });
	std::stable_sort(shifts.begin(), shifts.end(), [](auto a, auto b) {
		return a.first * a.first + a.second * a.second < b.first * b.first + b.second * b.second;
	});
	for (const auto &s : shifts) {
		const bool hit = std::any_of(cells.begin(), cells.end(),
				[&](const LiftCell &c) { return lift_cell_blocked(c.x + s.first, c.y + s.second, c.wall); });
		if (hit) continue;
		fit.fits = true;
		fit.dx = s.first;
		fit.dy = s.second;
		break;
	}
	return fit;
}

bool World::lower_lift(int lift, float reach, int &vessel) {
	vessel = -1;
	const LiftFit fit = lift_fit(lift, reach);
	if (!fit.fits) return false;
	const Lift &l = lifts_.at(lift);
	if (l.loose) {
		if (!drop_powder(l)) return false;
	} else {
		vessel = unstow_at(l.body, Pose{ l.pose.x + fit.dx, l.pose.y + fit.dy, l.pose.a }, true);
		if (vessel < 0) return false;
	}
	lifts_.erase(lift);
	return true;
}

// Every grain goes where it is if that cell is empty. The rest look for the
// nearest empty cells, upwards first, through anything loose but not through
// walls: let go under water, a handful starts at the surface. All of it goes
// or none.
bool World::drop_powder(const Lift &l) {
	const size_t n = l.body.contents.size();
	std::vector<uint32_t> to(n, kNoCell), queue;
	const int mark = new_bfs_mark();
	for (size_t k = 0; k < n; k++) {
		const StowedCell &g = l.body.contents[k];
		const int x = int(std::floor(l.pose.x + g.lx)), y = int(std::floor(l.pose.y + g.ly));
		if (!powder_can_go(x, y)) continue;
		const size_t i = idx(wrap_x(x), y);
		if (bfs_seen_[i] == mark) continue;
		bfs_seen_[i] = mark;
		queue.push_back(uint32_t(i));
		if (mat_[i] == kEmpty) to[k] = uint32_t(i);
	}
	size_t next = 0, head = 0;
	auto waiting = [&] {
		while (next < n && to[next] != kNoCell) next++;
		return next < n;
	};
	while (waiting() && head < queue.size() && queue.size() < kPowderSearch) {
		const uint32_t c = queue[head++];
		const int x = int(c % uint32_t(w_)), y = int(c / uint32_t(w_));
		const int nx[4] = { x, x - 1, x + 1, x }, ny[4] = { y - 1, y, y, y + 1 };
		for (int k = 0; k < 4 && waiting(); k++) {
			if (!powder_can_go(nx[k], ny[k])) continue;
			const size_t j = idx(wrap_x(nx[k]), ny[k]);
			if (bfs_seen_[j] == mark) continue;
			bfs_seen_[j] = mark;
			queue.push_back(uint32_t(j));
			if (mat_[j] == kEmpty) to[next] = uint32_t(j);
		}
	}
	if (waiting()) return false;
	for (size_t k = 0; k < n; k++) {
		const StowedCell &g = l.body.contents[k];
		if (g.mat >= mats_.size() || !mats_[g.mat].present) continue; // its substance was deleted meanwhile
		write_cell(to[k], CellData{ MatId(g.mat), g.temp, g.life, g.seed, g.ess, 0, 0 });
	}
	return true;
}

bool World::stow_lift(int lift, StowedBody &out) {
	auto it = lifts_.find(lift);
	if (it == lifts_.end() || it->second.loose) return false;
	out = std::move(it->second.body);
	lifts_.erase(it);
	return true;
}

} // namespace alx
