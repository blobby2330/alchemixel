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
// How far past the top and bottom of the world a lifted body can go.
constexpr int kAloftMargin = 2 * kChunkSize;
// Cells above a lifted vessel's inside that still count as in it.
constexpr int kBrim = 4;
// How far a vessel that bursts in the hand looks for room in the world.
constexpr float kBurstReach = 24.0f;

inline uint32_t hash32l(uint32_t x) { // the wall look seeds of restamp_vessel
	x ^= x >> 16; x *= 0x7feb352dU;
	x ^= x >> 15; x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

// Its liquid goes on sloshing as it was, from one World to the other.
template <typename V>
void keep_motion(const V &from, V &to) {
	to.qx = from.qx;
	to.qy = from.qy;
	to.qvx = from.qvx;
	to.qvy = from.qvy;
	to.swing_a = from.swing_a;
	to.swing_w = from.swing_w;
	to.agitation = from.agitation;
}

} // namespace

// ------------------------------------------------------------------ taking

// The small World is wide enough that the body never meets itself around its
// ring, and reaches past the top and bottom of this one, where a hand can go.
int World::start_lift(const StowedBody &b, const Pose &p, double gx, double gy) {
	const int span = 2 * kChunkSize;
	const int w = std::max(2, int(std::ceil((4.0 * b.reach() + 64.0) / span))) * span;
	Lift l;
	l.live.reset(new World(w, h_ + 2 * kAloftMargin, pool_));
	World &m = *l.live;
	m.aloft_ = true;
	m.tick_ = tick_;
	m.mats_ = mats_;
	m.fire_id_ = fire_id_;
	m.ambient_temp = ambient_temp;
	m.vessel_feel = vessel_feel;
	m.air_feel = air_feel;
	std::fill(m.temp_.begin(), m.temp_.end(), ambient_temp);
	std::fill(m.temp_next_.begin(), m.temp_next_.end(), ambient_temp);
	l.ox = int(std::floor(p.x / w)) * w;
	l.oy = -kAloftMargin;
	for (int y = 0; y < m.h_; y++) // what forms in it looks as it would here
		for (int x = 0; x < w; x++) m.seed_[m.idx(x, y)] = seed_[idx(wrap_x(x + l.ox), std::clamp(y + l.oy, 0, h_ - 1))];
	l.id = m.unstow_at(b, Pose{ p.x - l.ox, p.y - l.oy, p.a }, true);
	if (l.id < 0) return 0;
	l.x = m.vessels_[size_t(l.id)].pose.x;
	m.grab_vessel(l.id, float(gx - l.ox), float(gy - l.oy));
	l.tx = gx;
	l.ty = gy;
	l.ta = p.a;
	const int h = next_lift_++;
	lifts_[h] = std::move(l);
	return h;
}

int World::lift_vessel(int id, float wx, float wy) {
	VesselInfo info;
	if (!vessel_info(id, info)) return 0;
	const Vessel &v = vessels_[size_t(id)];
	const Pose p = v.pose;
	const Vessel was = v;
	StowedBody b;
	if (!stow_vessel(id, b)) return 0;
	const int h = start_lift(b, p, p.x + wrap_dx(wx - p.x), wy);
	if (h == 0) {
		unstow_at(b, p, true);
		return 0;
	}
	Lift &l = lifts_[h];
	Vessel &n = l.live->vessels_[size_t(l.id)];
	keep_motion(was, n);
	if (was.held) {
		l.ta = was.ta;
		l.live->set_body_pose(n, n.pose, was.vx, was.vy, was.av);
	}
	return h;
}

int World::lift_stowed(const StowedBody &b, float x, float y) {
	if (b.shape.px.empty() || b.wall_mat >= mats_.size()) return 0;
	return start_lift(b, Pose{ x, y, 0.0 }, x, y);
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

void World::update_lifts() {
	std::vector<int> over;
	for (auto &e : lifts_) {
		Lift &l = e.second;
		if (!l.loose) {
			if (!step_lift(l)) over.push_back(e.first);
			continue;
		}
		// The same hand as drive_held_vessel.
		double ax, ay;
		steer_hand(hand_strength(l.body.mass), l.pace, wrap_dx(l.tx - l.pose.x), l.ty - l.pose.y, l.vx, l.vy, ax, ay);
		l.pose.x += l.vx;
		l.pose.y += l.vy;
		l.pose.x -= std::floor(l.pose.x / w_) * w_;
	}
	for (int h : over) end_lift(h);
}

World::Pose World::lift_pose(const Lift &l) const {
	if (l.loose) return l.pose;
	Pose p = l.live->vessels_[size_t(l.id)].pose;
	p.x += l.ox;
	p.y += l.oy;
	return p;
}

// A column of the small World, as one of this one's (unwrapped, near the body).
int World::lift_x(const Lift &l, int x) const {
	return int(std::floor(l.x + l.live->wrap_dx(x + 0.5 - l.x))) + l.ox;
}

// Whether the body lifted is still there (its id may have gone to a shard).
bool World::in_hand(const Lift &l) const {
	const Vessel &v = l.live->vessels_[size_t(l.id)];
	return v.alive && v.held;
}

std::vector<int> World::lift_bodies(const Lift &l) const {
	std::vector<int> ids = l.live->vessel_riders(l.id);
	ids.insert(ids.begin(), l.id);
	return ids;
}

bool World::lift_info(int lift, LiftInfo &out) const {
	const auto it = lifts_.find(lift);
	if (it == lifts_.end()) return false;
	const Lift &l = it->second;
	const Pose p = lift_pose(l);
	out = LiftInfo{};
	out.loose = l.loose;
	out.x = float(p.x - std::floor(p.x / w_) * w_);
	out.y = float(p.y);
	out.angle = float(p.a);
	if (l.loose) {
		out.grab_x = out.x;
		out.grab_y = out.y;
		for (const StowedCell &c : l.body.contents) out.radius = std::max(out.radius, std::hypot(c.lx, c.ly));
		out.contents = int(l.body.contents.size());
		out.mass = l.body.mass;
		return true;
	}
	const World &m = *l.live;
	const Vessel &v = m.vessels_[size_t(l.id)];
	double gx, gy;
	vessel_local_to_world(v.shape, p.x, p.y, p.a, v.grab_lx, v.grab_ly, gx, gy);
	out.grab_x = float(gx - std::floor(gx / w_) * w_);
	out.grab_y = float(gy);
	out.w = v.shape.w;
	out.h = v.shape.h;
	out.lid = v.lid.kind;
	out.valve = v.lid.setting;
	out.valve_flow = v.valve_flow;
	float least = 1e9f;
	for (int id : lift_bodies(l)) {
		const Vessel &r = m.vessels_[size_t(id)];
		out.radius = std::max(out.radius,
				float(std::hypot(m.wrap_dx(r.pose.x - v.pose.x), r.pose.y - v.pose.y)) + r.shape.radius);
		out.riders += id != l.id;
		for (uint32_t i : r.inside_cells) out.contents += m.region_[i] == id + 1 && m.owner_[i] == 0 && m.mat_[i] != kEmpty;
		out.mass += float(r.mass);
		if (!r.sealed || (r.stopper_rating <= 0.0f && r.wall_rating <= 0.0f)) continue; // or nothing gives
		float limit = 1e8f;
		if (r.stopper_rating > 0.0f) limit = r.stopper_rating;
		if (r.wall_rating > 0.0f) limit = std::min(limit, r.wall_rating);
		const float room = limit - (r.pressure - r.outside);
		if (room >= least) continue;
		least = room;
		out.sealed = true;
		out.pressure = r.pressure;
		out.outside_pressure = r.outside;
		out.stopper_rating = r.stopper_rating;
		out.wall_rating = r.wall_rating;
		out.stopper_material = r.stopper_mat;
	}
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
	const Pose &p = l.pose;
	if (l.loose) {
		for (const StowedCell &g : l.body.contents) {
			LiftCell c;
			c.x = int(std::floor(p.x + g.lx));
			c.y = int(std::floor(p.y + g.ly));
			c.mat = g.mat < mats_.size() && mats_[g.mat].present ? MatId(g.mat) : kEmpty;
			c.seed = g.seed;
			c.temp = g.temp;
			c.ess = g.ess;
			c.blocked = !powder_can_go(c.x, c.y);
			out.push_back(c);
		}
		return true;
	}
	raster_live(l, lift_bodies(l), out);
	// What has come out of it but not into this World yet: at the brim, or
	// falling past something solid.
	const World &m = *l.live;
	for (int y = 0; y < m.h_; y++)
		for (int x = 0; x < m.w_; x++) {
			const size_t i = m.idx(x, y);
			if (m.mat_[i] == kEmpty || m.owner_[i] != 0 || m.region_[i] != 0) continue;
			LiftCell c;
			c.x = lift_x(l, x);
			c.y = y + l.oy;
			c.mat = m.mat_[i];
			c.seed = m.seed_[i];
			c.temp = m.temp_[i];
			c.ess = m.ess_[i];
			c.stray = true;
			out.push_back(c);
		}
	return true;
}

void World::raster_live(const Lift &l, const std::vector<int> &ids, std::vector<LiftCell> &out) const {
	const World &m = *l.live;
	std::vector<VesselRasterCell> cells;
	for (int id : ids) {
		if (!m.vessel_raster(id, cells)) continue;
		for (const VesselRasterCell &r : cells) {
			LiftCell c;
			c.x = lift_x(l, r.x);
			c.y = r.y + l.oy;
			c.wall = r.cls == kVesselWall;
			if (r.y >= 0 && r.y < m.h_) {
				const size_t i = m.idx(m.wrap_x(r.x), r.y);
				c.mat = m.mat_[i];
				c.seed = m.seed_[i];
				c.temp = m.temp_[i];
				c.ess = m.ess_[i];
			}
			c.blocked = lift_cell_blocked(c.x, c.y, c.wall);
			out.push_back(c);
		}
	}
}

// ------------------------------------------------------------------ alive in the hand

bool World::step_lift(Lift &l) {
	World &m = *l.live;
	m.vessel_feel = vessel_feel;
	m.air_feel = air_feel;
	m.ambient_temp = ambient_temp;
	m.stats_ = StepStats{};
	{
		// The hand's way to its target, as this World's ring has it, cut short
		// to fit the small one's. A hand far from its target goes at full
		// speed either way.
		const Vessel &v = m.vessels_[size_t(l.id)];
		const Pose p = lift_pose(l);
		double gx, gy;
		vessel_local_to_world(v.shape, p.x, p.y, p.a, v.grab_lx, v.grab_ly, gx, gy);
		double dx = wrap_dx(l.tx - gx), dy = l.ty - gy;
		const double d = std::hypot(dx, dy), most = m.w_ * 0.25;
		if (d > most) {
			dx *= most / d;
			dy *= most / d;
		}
		m.set_vessel_target(l.id, float(gx + dx - l.ox), float(gy + dy - l.oy), float(l.ta), float(l.pace));
		m.aloft_outside_ = air_over_near(p.x, p.y, int(v.shape.radius) / kAirCell + 2);
	}
	m.giving_way_ = -1;
	m.step();
	if (in_hand(l)) {
		// Around the small ring's seam is just further along in this one.
		const double x = m.vessels_[size_t(l.id)].pose.x, jump = x - l.x;
		if (jump > m.w_ * 0.5) l.ox -= m.w_;
		if (jump < -m.w_ * 0.5) l.ox += m.w_;
		l.ox -= int(std::floor((x + l.ox) / w_)) * w_;
		l.x = x;
	}
	replay_blows(l);
	if (m.giving_way_ >= 0) give_way(l, m.giving_way_);
	if (!in_hand(l)) return false;
	take_strays(l, false);
	return true;
}

// Sounds, puffs and blasts from the small World.
void World::replay_blows(Lift &l) {
	World &m = *l.live;
	std::vector<SimEvent> events;
	m.events_.read(m.aloft_cursor_, events);
	for (SimEvent e : events) {
		if (e.type == SimEventType::AirPuff || e.type == SimEventType::Blast) continue; // happen here below
		e.tick = tick_;
		e.vessel = -1;
		e.x = float(wrap_x(lift_x(l, int(std::floor(e.x))))) + (e.x - std::floor(e.x));
		e.y += float(l.oy);
		events_.push(e);
	}
	const std::vector<Blow> blows = std::move(m.blows_);
	m.blows_.clear();
	for (const Blow &b : blows) {
		const double bx = l.x + m.wrap_dx(b.x - l.x) + l.ox, x = bx - std::floor(bx / w_) * w_, y = b.y + l.oy;
		if (b.puff) air_puff(x, y, b.amount, b.dx, b.dy, b.reach, b.cause);
		else blast_impl(x, y, b.amount, b.reach);
	}
	for (const Gust &g : m.gusts_)
		push_air(float(l.x + m.wrap_dx(g.x - l.x) + l.ox), g.y + float(l.oy), g.radius, g.vx, g.vy, g.amount);
	m.gusts_.clear();
}

// A wall of body `id` of the small World cannot hold the pressure any longer.
// It bursts in this World, next to what it will hit, if there is any room for
// it nearby; if not, right in the hand.
void World::give_way(Lift &l, int id) {
	World &m = *l.live;
	std::vector<int> ids = m.vessel_riders(id);
	ids.insert(ids.begin(), id);
	std::vector<LiftCell> cells;
	raster_live(l, ids, cells);
	const LiftFit fit = fit_near(cells, kBurstReach);
	const bool inward = m.vessels_[size_t(id)].pressure < m.vessels_[size_t(id)].outside;
	auto burst = [inward](World &w, int k) {
		Vessel &v = w.vessels_[size_t(k)];
		if (!v.sealed) return;
		if (inward) w.implode_vessel(k, v, v.outside - v.pressure);
		else w.burst_vessel(k, v);
	};
	if (!fit.fits) {
		burst(m, id);
		replay_blows(l);
		return;
	}
	Pose p = m.vessels_[size_t(id)].pose;
	p.x = l.x + m.wrap_dx(p.x - l.x) + l.ox + fit.dx;
	p.y += l.oy + fit.dy;
	StowedBody b;
	const float outside = m.vessels_[size_t(id)].outside;
	if (!m.stow_vessel(id, b)) return;
	const int n = unstow_at(b, p, true);
	if (n < 0) return;
	update_pressure(n, vessels_[size_t(n)]);
	vessels_[size_t(n)].outside = outside;
	burst(*this, n);
}

// What has left the lifted body belongs in this World. Bodies go as soon as
// they fit and loose cells as soon as nothing solid is behind them; until
// then they fall on in front. With `all`, everything goes now.
void World::take_strays(Lift &l, bool all) {
	World &m = *l.live;
	std::vector<uint8_t> stays(m.vessels_.size(), 0);
	const Vessel &v = m.vessels_[size_t(l.id)];
	size_t bodies = 0;
	for (const Vessel &o : m.vessels_) bodies += o.alive;
	const bool held = in_hand(l);
	if (held) {
		stays[size_t(l.id)] = 1;
		if (bodies > 1)
			for (int r : m.vessel_riders(l.id)) stays[size_t(r)] = 1;
	}
	for (size_t k = 0; k < stays.size(); k++)
		if (m.vessels_[k].alive && !stays[k]) take_body(l, int(k), all);

	// Cells within a few of the vessel's mouth may still slosh back in.
	auto at_brim = [&](int x, int y) {
		if (!held) return false;
		double lx, ly;
		vessel_world_to_local(v.shape, v.pose.x, v.pose.y, v.pose.a, v.pose.x + m.wrap_dx(x + 0.5 - v.pose.x), y + 0.5, lx,
				ly);
		const int ix = int(std::floor(lx)), iy = int(std::floor(ly));
		for (int d = 0; d <= kBrim; d++)
			if (v.shape.at(ix, iy + d) == kVesselInside) return true;
		return false;
	};
	for (int cy = m.ch_ - 1; cy >= 0; cy--)
		for (int cx = 0; cx < m.cw_; cx++) {
			// Whatever left did so by moving. In a chunk asleep nothing has.
			if (!all && m.chunk_activity_tick_[size_t(cy) * size_t(m.cw_) + size_t(cx)] + 2 < m.tick_) continue;
			for (int y = (cy + 1) * kChunkSize - 1; y >= cy * kChunkSize; y--)
				for (int x = cx * kChunkSize; x < (cx + 1) * kChunkSize; x++) {
					const size_t i = m.idx(x, y);
					if (m.mat_[i] == kEmpty || m.owner_[i] != 0 || m.region_[i] != 0) continue;
					const int hx = lift_x(l, x), hy = y + l.oy;
					if (!all) {
						if (at_brim(x, y)) continue;
						const bool falls = m.mats_[m.mat_[i]].moves() && hy >= 0 && hy < h_ - 1;
						if (falls && !powder_can_go(hx, hy)) continue;
					}
					take_cell(m.read_cell(i), hx, hy);
					m.clear_cell(i);
					m.wake(x, y);
				}
		}
}

bool World::take_body(Lift &l, int id, bool all) {
	World &m = *l.live;
	std::vector<int> ids = m.vessel_riders(id);
	ids.insert(ids.begin(), id);
	std::vector<LiftCell> cells;
	raster_live(l, ids, cells);
	const Vessel &v = m.vessels_[size_t(id)];
	const Pose p{ l.x + m.wrap_dx(v.pose.x - l.x) + l.ox, v.pose.y + l.oy, v.pose.a };
	const bool fits = fit_near(cells, 0.0f).fits;
	// Past the bottom there is nowhere left to fall to.
	all = all || p.y + v.shape.radius > h_ + kAloftMargin / 2 || v.resting;
	if (!fits && !all) return false;
	const double vx = v.vx, vy = v.vy, av = v.av;
	StowedBody b;
	if (!m.stow_vessel(id, b)) return false;
	Pose q = p;
	if (!fits) q.y = std::clamp(q.y, double(v.shape.radius), double(h_ - 1));
	const int n = unstow_at(b, q, fits);
	if (n >= 0) set_body_pose(vessels_[size_t(n)], vessels_[size_t(n)].pose, vx, vy, av);
	return n >= 0;
}

// To (x, y), or up from there out of anything solid, and then the nearest
// empty cell.
void World::take_cell(const CellData &d, int x, int y) {
	y = std::clamp(y, 0, h_ - 1);
	int up = y;
	while (up >= 0 && !powder_can_go(x, up)) up--;
	if (up < 0) {
		up = y;
		while (up < h_ && !powder_can_go(x, up)) up++;
	}
	if (up >= h_) {
		vessel_lost_++;
		return;
	}
	const size_t at = idx(wrap_x(x), up);
	if (mat_[at] == kEmpty) {
		write_cell(at, d);
		return;
	}
	const int mark = new_bfs_mark();
	std::vector<uint32_t> queue{ uint32_t(at) };
	bfs_seen_[at] = mark;
	for (size_t head = 0; head < queue.size() && queue.size() < kPowderSearch; head++) {
		const int cx = int(queue[head] % uint32_t(w_)), cy = int(queue[head] / uint32_t(w_));
		const int nx[4] = { cx, cx - 1, cx + 1, cx }, ny[4] = { cy - 1, cy, cy, cy + 1 };
		for (int k = 0; k < 4; k++) {
			if (!powder_can_go(nx[k], ny[k])) continue;
			const size_t j = idx(wrap_x(nx[k]), ny[k]);
			if (bfs_seen_[j] == mark) continue;
			if (mat_[j] == kEmpty) {
				write_cell(j, d);
				return;
			}
			bfs_seen_[j] = mark;
			queue.push_back(uint32_t(j));
		}
	}
	vessel_lost_++;
}

void World::end_lift(int lift) {
	auto it = lifts_.find(lift);
	if (it == lifts_.end()) return;
	if (it->second.live) take_strays(it->second, true);
	lifts_.erase(it);
}

void World::forget_lift(int lift) { lifts_.erase(lift); }

// ------------------------------------------------------------------ riders

void World::set_vessel_name(int id, const std::string &name) {
	if (id >= 0 && size_t(id) < vessels_.size() && vessels_[size_t(id)].alive) vessels_[size_t(id)].name = name;
}

std::string World::vessel_name(int id) const {
	return id >= 0 && size_t(id) < vessels_.size() && vessels_[size_t(id)].alive ? vessels_[size_t(id)].name : std::string();
}

std::vector<int> World::vessel_riders(int id) const {
	std::vector<int> out;
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return out;
	std::vector<uint8_t> taken(vessels_.size(), 0);
	taken[size_t(id)] = 1;
	auto sits_in = [&](const Vessel &r, const Vessel &o) {
		const double cx = o.pose.x + wrap_dx(r.pose.x - o.pose.x);
		if (std::hypot(cx - o.pose.x, r.pose.y - o.pose.y) > double(r.shape.radius) + o.shape.radius) return false;
		auto inside = [&](double x, double y) {
			double lx, ly;
			vessel_world_to_local(o.shape, o.pose.x, o.pose.y, o.pose.a, x, y, lx, ly);
			return o.shape.at(int(std::floor(lx)), int(std::floor(ly))) == kVesselInside;
		};
		if (inside(cx, r.pose.y)) return true;
		int walls = 0, in = 0;
		for (int y = 0; y < r.shape.h; y++)
			for (int x = 0; x < r.shape.w; x++) {
				if (r.shape.at(x, y) != kVesselWall) continue;
				double wx, wy;
				vessel_local_to_world(r.shape, cx, r.pose.y, r.pose.a, x + 0.5, y + 0.5, wx, wy);
				walls++;
				in += inside(wx, wy);
			}
		return in * 4 >= walls && in > 0;
	};
	std::vector<int> outer{ id };
	for (size_t head = 0; head < outer.size(); head++) {
		const Vessel &o = vessels_[size_t(outer[head])];
		if (o.shape.inside_count == 0) continue;
		for (size_t k = 0; k < vessels_.size(); k++) {
			const Vessel &r = vessels_[k];
			if (taken[k] || !r.alive || r.held || r.clamped || !sits_in(r, o)) continue;
			taken[k] = 1;
			outer.push_back(int(k));
			out.push_back(int(k));
		}
	}
	return out;
}

World::Pose World::rider_pose(const StowedBody &outer, const Pose &p, const StowedRider &r) {
	Pose q;
	vessel_local_to_world(outer.shape, p.x, p.y, p.a, r.lx, r.ly, q.x, q.y);
	q.a = p.a + r.a;
	return q;
}

bool World::stow_vessel(int id, StowedBody &out) {
	const std::vector<int> riders = vessel_riders(id);
	Pose outer;
	if (!riders.empty()) outer = vessels_[size_t(id)].pose;
	// What is in a rider is its own, even where the outer body, stamped
	// later, has counted those cells as its inside.
	std::vector<uint8_t> ours(256, 0);
	if (!riders.empty()) ours[size_t(id) + 1] = 1;
	for (int r : riders) {
		const uint8_t me = uint8_t(r + 1);
		for (uint32_t i : vessels_[size_t(r)].inside_cells)
			if (owner_[i] == 0 && ours[region_[i]]) region_[i] = me;
		ours[me] = 1;
	}
	std::vector<StowedRider> stowed;
	for (int r : riders) {
		StowedRider s;
		const Pose p = vessels_[size_t(r)].pose;
		double lx, ly;
		vessel_world_to_local(vessels_[size_t(id)].shape, outer.x, outer.y, outer.a, outer.x + wrap_dx(p.x - outer.x), p.y,
				lx, ly);
		s.lx = float(lx);
		s.ly = float(ly);
		s.a = float(p.a - outer.a);
		if (stow_one(r, s.body)) stowed.push_back(std::move(s));
	}
	if (!stow_one(id, out)) return false;
	out.riders = std::move(stowed);
	return true;
}

int World::unstow_at(const StowedBody &b, Pose p, bool exact) {
	if (b.riders.empty()) return unstow_one(b, p, exact);
	if (!exact) { // up to where all of it fits
		std::vector<LiftCell> cells;
		raster_stowed(b, p, cells);
		int up = 0;
		auto hit = [&](const LiftCell &c) { return lift_cell_blocked(c.x, c.y - up, c.wall); };
		while (up < 400 && std::any_of(cells.begin(), cells.end(), hit)) up++;
		p.y -= up;
	}
	const int id = unstow_one(b, p, exact);
	if (id < 0) return -1;
	for (const StowedRider &r : b.riders) unstow_one(r.body, rider_pose(b, p, r), true);
	return id;
}

void World::raster_stowed(const StowedBody &b, const Pose &p, std::vector<LiftCell> &out) const {
	raster_one(b, p, out);
	for (const StowedRider &r : b.riders) raster_one(r.body, rider_pose(b, p, r), out);
}

void World::raster_one(const StowedBody &b, const Pose &p, std::vector<LiftCell> &out) const {
	const VesselShape &s = b.shape;
	auto known = [&](uint16_t m) { return m < mats_.size() && mats_[m].present ? MatId(m) : kEmpty; };
	auto fill = [&](LiftCell &c, const StowedCell &g) {
		c.mat = known(g.mat);
		c.seed = g.seed;
		c.temp = g.temp;
		c.ess = g.ess;
	};
	// The contents by mask pixel, so that a turned vessel shows no holes in
	// its liquid: every inside cell looks up the pixel it came from.
	std::vector<int> at(s.px.size(), -1);
	for (size_t k = 0; k < b.contents.size(); k++) {
		const int x = int(std::floor(b.contents[k].lx)), y = int(std::floor(b.contents[k].ly));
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
			c.mat = known(s.mat.empty() ? b.wall_mat : s.mat[q]);
			c.seed = s.seed.empty() ? uint8_t(hash32l(uint32_t(local) * 2654435761u)) : s.seed[q];
			if (q < b.wall_temp.size()) c.temp = b.wall_temp[q];
			c.ess = mats_[c.mat].essences;
		} else if (at[q] >= 0) {
			fill(c, b.contents[size_t(at[q])]);
		}
		c.blocked = lift_cell_blocked(x, y, c.wall);
		out.push_back(c);
		return false;
	});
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
	const auto it = lifts_.find(lift);
	if (it == lifts_.end()) return fit;
	std::vector<LiftCell> cells;
	if (!it->second.loose) {
		raster_live(it->second, lift_bodies(it->second), cells);
		return fit_near(cells, reach);
	}
	lift_raster(lift, cells);
	fit.fits = std::any_of(cells.begin(), cells.end(), [](const LiftCell &c) { return !c.blocked; });
	return fit;
}

// The smallest shift, up to `reach` cells, that gets all of these clear.
LiftFit World::fit_near(const std::vector<LiftCell> &cells, float reach) const {
	LiftFit fit;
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
	Lift &l = lifts_.at(lift);
	if (l.loose) {
		if (!drop_powder(l)) return false;
	} else {
		Pose p = lift_pose(l);
		p.x += fit.dx;
		p.y += fit.dy;
		const Vessel was = l.live->vessels_[size_t(l.id)];
		StowedBody b;
		if (!l.live->stow_vessel(l.id, b)) return false;
		vessel = unstow_at(b, p, true);
		if (vessel >= 0) keep_motion(was, vessels_[size_t(vessel)]);
	}
	end_lift(lift);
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
	if (!it->second.live->stow_vessel(it->second.id, out)) return false;
	end_lift(lift);
	return true;
}

} // namespace alx
