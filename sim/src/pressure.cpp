// Pressure in sealed vessels: measuring it, stoppers, popping and bursting,
// and blasts. See the pressure notes in alx/world.h.
#include "physics.h"

#include <unordered_set>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace alx {

namespace {

constexpr double kKelvin = 273.15;
constexpr float kNever = std::numeric_limits<float>::infinity();
constexpr float kImplodeMargin = 1.5f; // walls hold this much more pressing in than out
const int D8x[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
const int D8y[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };

inline uint32_t hash32p(uint32_t x) {
	x ^= x >> 16; x *= 0x7feb352dU;
	x ^= x >> 15; x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

// Deterministic per-tick randomness for pops and blasts.
struct Rng {
	uint32_t s;
	explicit Rng(uint32_t seed) : s(hash32p(seed) | 1u) {}
	uint32_t next() {
		s ^= s << 13; s ^= s >> 17; s ^= s << 5;
		return s;
	}
	double unit() { return double(next() >> 8) * (1.0 / 16777216.0); } // 0..1
	double signed_unit() { return unit() * 2.0 - 1.0; }                // -1..1
};

// How much of its burst rating a solid keeps at temperature t: all of it up
// to half its melting point, then less and less, down to 15% as it melts.
// Hot glass gives way long before cold glass does.
float heat_weakening(const Material &M, float t) {
	if (M.melt_above > 1e8f) return 1.0f;
	const float half = 0.5f * M.melt_above;
	if (t <= half) return 1.0f;
	const float k = (t - half) / std::max(1.0f, M.melt_above - half);
	return std::clamp(1.0f - 0.85f * k, 0.15f, 1.0f);
}

} // namespace

int World::new_bfs_mark() {
	if (bfs_seen_.size() != mat_.size()) bfs_seen_.assign(mat_.size(), 0);
	if (++bfs_stamp_ == 0x7FFFFFFF) {
		std::fill(bfs_seen_.begin(), bfs_seen_.end(), 0);
		bfs_stamp_ = 1;
	}
	return bfs_stamp_;
}

// ------------------------------------------------------------------ measuring

void World::update_pressures() {
	for (size_t k = 0; k < vessels_.size(); k++) {
		Vessel &v = vessels_[k];
		if (!v.alive) continue;
		// Bodies that came apart collide again once their time is up.
		if (v.group >= 0 && tick_ >= v.ignore_until) {
			set_group(int(k), v, -1, 0);
			v.parent = -1;
		}
		update_pressure(int(k), v);
	}
	// Then let what is over its limit give. Popping makes new bodies (and may
	// grow vessels_), so go by index and look each one up again.
	// What the walls hold against is the open air around them, not a fixed
	// one atmosphere: a blast outside can crush a sealed vial, and thin air
	// outside lets a stopper go sooner.
	const size_t n = vessels_.size();
	for (size_t k = 0; k < n; k++) {
		Vessel &v = vessels_[k];
		if (!v.alive) continue;
		v.outside = v.sealed ? 1.0f + air_over_near(v.pose.x, v.pose.y, int(v.shape.radius) / kAirCell + 2) : 1.0f;
	}
	for (size_t k = 0; k < n; k++) {
		vessels_[k].valve_flow = 0.0f;
		if (!vessels_[k].alive || !vessels_[k].sealed) continue;
		run_valve(int(k), vessels_[k]);
		const Vessel &v = vessels_[k];
		const float over = v.pressure - v.outside;
		const float stop = v.stopper_rating > 0.0f ? v.stopper_rating : kNever;
		const float wall = v.wall_rating > 0.0f ? v.wall_rating : kNever;
		if (over < 0.0f) {
			// Crushed from outside. Only the walls give (a stopper is pushed in
			// tighter); they hold a little more this way round.
			if (-over <= kImplodeMargin * wall) continue;
			if (aloft_) giving_way_ = int(k);
			else implode_vessel(int(k), vessels_[k], -over);
			continue;
		}
		if (over <= std::min(stop, wall)) continue;
		if (stop <= wall) pop_stopper(int(k), vessels_[k]);
		else if (aloft_) giving_way_ = int(k);
		else burst_vessel(int(k), vessels_[k]);
	}
}

// Finds the sealed part of the vessel's inside (cells that cannot reach the
// outside except through solids) and its pressure, and what holds it in.
void World::update_pressure(int id, Vessel &v) {
	const uint8_t me = uint8_t(id + 1);
	// A vessel at rest in a quiet area keeps its last reading. Heat keeps an
	// area busy (hot chunks), so a sealed flask on a burner is measured every tick.
	const bool venting = v.sealed && v.lid.kind == LidKind::Valve && v.lid.setting > 0.0f &&
			std::fabs(v.pressure - v.outside) > 0.005f;
	if (v.pressure_tick != 0 && v.resting && !venting && area_quiet(v.pose.x, v.pose.y, v.shape.radius + 2.0)) return;
	v.pressure_tick = tick_;
	v.sealed = false;
	v.pressure = 1.0f;
	v.stopper_rating = v.wall_rating = 0.0f;
	v.stopper_mat = kEmpty;
	v.pocket.clear();
	region_pressure_[me] = 1.0f;
	uint32_t plug_cell;
	if (v.lid.kind != LidKind::None && v.stamped && !lid_cell(v, plug_cell)) v.lid = VesselLid{}; // popped, burnt or melted away
	if (!v.stamped || v.inside_cells.empty()) return;

	auto inside = [&](size_t j) { return region_[j] == me && owner_[j] == 0; };
	auto solid = [&](MatId m) { return m != kEmpty && mats_[m].phase == Phase::Solid; };

	// 1. Flood the open part: inside cells that touch the outside through
	// anything but a solid, and everything connected to them. 8-connected,
	// because cells move diagonally too.
	const int open = new_bfs_mark();
	std::vector<uint32_t> queue;
	for (uint32_t i : v.inside_cells) {
		if (!inside(i) || solid(mat_[i])) continue;
		const int x = int(i % uint32_t(w_)), y = int(i / uint32_t(w_));
		for (int k = 0; k < 8; k++) {
			const int ny = y + D8y[k];
			if (ny < 0 || ny >= h_) continue; // the world's edge holds
			const size_t j = idx(wrap_x(x + D8x[k]), ny);
			if (inside(j) || owner_[j] == me) continue;
			if (!solid(mat_[j])) {
				bfs_seen_[i] = open;
				queue.push_back(i);
				break;
			}
		}
	}
	for (size_t head = 0; head < queue.size(); head++) {
		const uint32_t c = queue[head];
		const int x = int(c % uint32_t(w_)), y = int(c / uint32_t(w_));
		for (int k = 0; k < 8; k++) {
			const int ny = y + D8y[k];
			if (ny < 0 || ny >= h_) continue;
			const size_t j = idx(wrap_x(x + D8x[k]), ny);
			if (bfs_seen_[j] == open || !inside(j) || solid(mat_[j])) continue;
			bfs_seen_[j] = open;
			queue.push_back(uint32_t(j));
		}
	}

	// 2. What is left is sealed.
	for (uint32_t i : v.inside_cells)
		if (inside(i) && !solid(mat_[i]) && bfs_seen_[i] != open) v.pocket.push_back(i);
	if (v.pocket.empty()) {
		v.lid.vented = 0.0f;
		return;
	}

	// 3. Pressure: the gas in it over the room it has.
	const double T0 = double(ambient_temp) + kKelvin;
	double gas = 0.0;
	int room = 0;
	for (uint32_t i : v.pocket) {
		const MatId m = mat_[i];
		const double t = std::max(1.0, double(temp_[i]) + kKelvin) / T0;
		if (m == kEmpty) {
			gas += t;
			room++;
		} else if (mats_[m].phase == Phase::Gas) {
			gas += double(mats_[m].gas_expansion) * t;
			room++;
		}
	}
	gas += double(v.fizz); // shaken out of fizzy liquids (update_fizz)
	v.lid.vented = float(std::min(double(v.lid.vented), gas));
	gas -= double(v.lid.vented); // let out through a valve (run_valve)
	v.sealed = true;
	v.pressure = room > 0 ? float(std::min(gas / room, 100.0)) : 1.0f;
	region_pressure_[me] = v.pressure;

	// 4. What holds it in: the walls around it and any stopper. The weakest
	// of each gives first; solids outside the vessel never give.
	const int in_pocket = new_bfs_mark();
	for (uint32_t i : v.pocket) bfs_seen_[i] = in_pocket;
	const float damage = v.wall_pixels > 0 ? float(v.wall_lost) / float(v.wall_pixels) : 0.0f;
	const Material &W = mats_[v.wall_mat];
	float wall_r = kNever, stop_r = kNever, weakest_wall_t = -1e9f;
	// Fused solids (a cork in the neck) are owned like walls but hold like
	// stoppers.
	std::unordered_set<uint32_t> fused;
	if (!v.shape.fused.empty())
		for (size_t k = 0; k < v.wall_cells.size(); k++)
			if (v.shape.is_fused(v.wall_local[k])) fused.insert(v.wall_cells[k]);
	for (uint32_t i : v.pocket) {
		const int x = int(i % uint32_t(w_)), y = int(i / uint32_t(w_));
		for (int k = 0; k < 8; k++) {
			const int ny = y + D8y[k];
			if (ny < 0 || ny >= h_) continue;
			const size_t j = idx(wrap_x(x + D8x[k]), ny);
			if (bfs_seen_[j] == in_pocket) continue;
			const bool plug = owner_[j] == me ? fused.count(uint32_t(j)) != 0 : inside(j) && solid(mat_[j]);
			if (owner_[j] == me && !plug) {
				if (W.burst_pressure <= 0.0f) continue;
				const float r = W.burst_pressure * heat_weakening(W, temp_[j]) * (1.0f - 0.7f * damage);
				if (r < wall_r - 1e-4f || (r < wall_r + 1e-4f && temp_[j] > weakest_wall_t)) {
					wall_r = r;
					weakest_wall_t = temp_[j];
					v.weak_wall = uint32_t(j);
				}
			} else if (plug) {
				const Material &S = mats_[mat_[j]];
				if (S.burst_pressure <= 0.0f) continue;
				const float r = S.burst_pressure * heat_weakening(S, temp_[j]);
				if (r < stop_r) {
					stop_r = r;
					v.stopper_mat = mat_[j];
					v.weak_stopper = uint32_t(j);
				}
			}
		}
	}
	v.wall_rating = wall_r < kNever ? std::max(wall_r, 0.01f) : 0.0f;
	v.stopper_rating = stop_r < kNever ? std::max(stop_r, 0.01f) : 0.0f;
}

// ------------------------------------------------------------------ giving way

void World::pop_stopper(int id, Vessel &v) { open_stopper(id, v.weak_stopper, true); }

void World::open_stopper(int id, uint32_t seed, bool fly) {
	Vessel &vref = vessels_[size_t(id)];
	const uint8_t me = uint8_t(id + 1);
	const MatId sm = mat_[seed];
	const float over = vref.sealed ? vref.pressure - vref.outside : 0.0f;
	Rng rng(uint32_t(tick_) * 0x9E3779B9u ^ uint32_t(id) * 0x85EBCA6Bu);

	// The plug: the stopper material connected to the weakest cell.
	std::vector<uint32_t> plug;
	{
		const int mark = new_bfs_mark();
		plug.push_back(seed);
		bfs_seen_[seed] = mark;
		for (size_t head = 0; head < plug.size() && plug.size() < 2000; head++) {
			const uint32_t c = plug[head];
			const int x = int(c % uint32_t(w_)), y = int(c / uint32_t(w_));
			for (int k = 0; k < 8; k++) {
				const int ny = y + D8y[k];
				if (ny < 0 || ny >= h_) continue;
				const size_t j = idx(wrap_x(x + D8x[k]), ny);
				if (bfs_seen_[j] == mark || mat_[j] != sm) continue;
				if (owner_[j] == me ? !fused_cell(vref, uint32_t(j)) : (owner_[j] != 0 || region_[j] != me)) continue;
				bfs_seen_[j] = mark;
				plug.push_back(uint32_t(j));
			}
		}
		// A fused plug comes out of the mask first: it is a loose solid
		// again for the moment it takes to leave as its own body.
		bool unfused = false;
		for (uint32_t c : plug) {
			if (owner_[c] != me) continue;
			for (size_t k = 0; k < vref.wall_cells.size(); k++) {
				if (vref.wall_cells[k] != c) continue;
				unfuse_pixel(id, vref, vref.wall_local[k], c);
				unfused = true;
				break;
			}
		}
		if (unfused) {
			// Copies a fatter raster drew are gone: one cell per pixel leaves.
			plug.erase(std::remove_if(plug.begin(), plug.end(), [&](uint32_t c) { return mat_[c] != sm; }), plug.end());
			wall_shape_changed(id, vref);
		}
	}

	if (!fly) {
		if (over < 0.05f || vref.pocket.empty()) { // nothing pushing: it just comes off
			for (uint32_t i : plug) clear_cell(i);
			vref.sealed = false;
			vref.pressure_tick = 0;
			return;
		}
	}

	// Which way it goes: from the middle of the pocket through the plug.
	const double ox = vref.pose.x;
	auto centroid = [&](const std::vector<uint32_t> &cells, double &cx, double &cy) {
		cx = cy = 0.0;
		for (uint32_t i : cells) {
			cx += wrap_dx(double(i % uint32_t(w_)) + 0.5 - ox);
			cy += double(i / uint32_t(w_)) + 0.5;
		}
		cx = ox + cx / double(cells.size());
		cy /= double(cells.size());
	};
	double pcx, pcy, qx, qy;
	centroid(vref.pocket, pcx, pcy);
	centroid(plug, qx, qy);
	double dx = qx - pcx, dy = qy - pcy;
	double len = std::hypot(dx, dy);
	if (len < 1e-6) {
		dx = std::sin(vref.pose.a);
		dy = -std::cos(vref.pose.a);
		len = 1.0;
	}
	dx /= len;
	dy /= len;
	const double speed = std::min(double(vessel_feel.pop_speed) * std::sqrt(std::max(0.0f, over)), 10.0);
	const int pocket_cells = int(vref.pocket.size());

	int body = -1;
	if (fly) {
		SimEvent e;
		e.tick = tick_;
		e.type = SimEventType::VesselPop;
		e.vessel = id;
		e.x = float(std::fmod(qx + w_, double(w_)));
		e.y = float(qy);
		e.value = over;
		e.data = sm;
		events_.push(e);

		// Out it goes, as a rigid body. (vref may move: detach_body can grow vessels_.)
		body = detach_body(plug, id, dx * speed, dy * speed, rng.signed_unit() * 0.15);
	}
	if (body < 0) {
		// In the hand, or no room for another body: then it crumbles away.
		for (uint32_t i : plug) clear_cell(i);
	}
	Vessel &v = vessels_[size_t(id)];

	// The contents spray out after it, and the vessel kicks back.
	const int count = int(double(pocket_cells) * std::clamp(0.12 * over * vessel_feel.blast, 0.0, 0.6));
	eject_pocket(id, qx, qy, dx, dy, 0.3, count, 6.0 + 6.0 * std::sqrt(over) * vessel_feel.blast);
	const double plug_mass = !fly ? 0.0 : double(plug.size()) * double(mats_[sm].density) / 1000.0;
	const b2BodyId vb = b2LoadBodyId(v.body);
	const double kick = (plug_mass * speed + 0.05 * pocket_cells * over) * vessel_feel.blast * kTicksPerSecond;
	b2Body_ApplyLinearImpulseToCenter(vb, b2Vec2{ float(-dx * kick), float(-dy * kick) }, true);
	blast_impl(qx, qy, 0.5 * over * vessel_feel.blast, 3.0 + 2.0 * std::sqrt(over));
	// The rest of the gas rushes out into the room: a puff, and a jet out of the neck.
	air_puff(qx, qy, double(over) * pocket_cells / (kAirCell * kAirCell) * air_feel.vent, dx, dy,
			std::min(1.5 * std::sqrt(double(over)), 3.0) * air_feel.vent, AirPuffCause::Pop);

	v.sealed = false;
	v.pressure = 1.0f;
	v.pocket.clear();
	v.pressure_tick = 0; // measure again next tick
	region_pressure_[me] = 1.0f;
}

void World::burst_vessel(int id, Vessel &v) {
	const float over = v.pressure - v.outside;
	const uint32_t c = v.weak_wall;
	const double cx = double(c % uint32_t(w_)) + 0.5, cy = double(c / uint32_t(w_)) + 0.5;

	// Outwards: from the middle of the pocket through the weakest wall cell.
	double pcx = 0, pcy = 0;
	for (uint32_t i : v.pocket) {
		pcx += wrap_dx(double(i % uint32_t(w_)) + 0.5 - cx);
		pcy += double(i / uint32_t(w_)) + 0.5;
	}
	pcx = cx + pcx / double(v.pocket.size());
	pcy /= double(v.pocket.size());
	double dx = cx - pcx, dy = cy - pcy;
	const double len = std::hypot(dx, dy);
	if (len < 1e-6) { dx = 0; dy = -1; }
	else { dx /= len; dy /= len; }

	SimEvent e;
	e.tick = tick_;
	e.type = SimEventType::VesselBurst;
	e.vessel = id;
	e.x = float(cx);
	e.y = float(cy);
	e.value = over;
	e.data = v.wall_mat;
	events_.push(e);

	// The contents blast out where it gave, then the whole thing flies apart.
	const int pocket_cells = int(v.pocket.size());
	const int count = int(double(pocket_cells) * std::clamp(0.2 * over * vessel_feel.blast, 0.0, 0.8));
	const double reach = 8.0 + 6.0 * std::sqrt(over) * vessel_feel.blast;
	eject_pocket(id, cx, cy, dx, dy, 1.1, count, reach);
	air_puff(cx, cy, double(over) * pocket_cells / (kAirCell * kAirCell) * air_feel.vent, dx, dy,
			std::min(1.0 * std::sqrt(double(over)), 3.0) * air_feel.vent, AirPuffCause::Burst);
	shatter_vessel(id, cx, cy, 0.9 * std::sqrt(std::max(0.0f, over)) * vessel_feel.blast, WallLossCause::Burst, over);
	blast_impl(cx, cy, over * vessel_feel.blast, 5.0 + 3.0 * std::sqrt(over));
}

// The air outside is stronger than what is inside by `under` atm: the walls
// cave in. The shards are not thrown; the air rushing into the hole sucks
// them (and anything loose nearby) in, then lets go.
void World::implode_vessel(int id, Vessel &v, float under) {
	const uint32_t c = v.weak_wall;
	const double cx = double(c % uint32_t(w_)) + 0.5, cy = double(c / uint32_t(w_)) + 0.5;
	SimEvent e;
	e.tick = tick_;
	e.type = SimEventType::VesselImplode;
	e.vessel = id;
	e.x = float(cx);
	e.y = float(cy);
	e.value = under;
	e.data = v.wall_mat;
	events_.push(e);
	// The pocket's middle, where the air rushes to.
	double pcx = 0, pcy = 0;
	for (uint32_t i : v.pocket) {
		pcx += wrap_dx(double(i % uint32_t(w_)) + 0.5 - cx);
		pcy += double(i / uint32_t(w_)) + 0.5;
	}
	const double n = double(std::max<size_t>(1, v.pocket.size()));
	pcx = cx + pcx / n;
	pcy /= n;
	const int pocket_cells = int(v.pocket.size());
	shatter_vessel(id, cx, cy, 0.05, WallLossCause::Burst, -under);
	// Whatever was in the pocket is open air now, at the pocket's pressure.
	add_air_pressure(float(pcx), float(pcy), float(std::sqrt(double(pocket_cells)) * 0.6),
			-std::min(under, 0.9f) * air_feel.vent);
}

// Throws up to `count` of the pocket's loose cells (nearest the opening first)
// out through (ox, oy), along (dx, dy) give or take `spread` radians, each to
// the furthest free cell up to `reach` away.
void World::eject_pocket(int id, double ox, double oy, double dx, double dy, double spread, int count, double reach) {
	if (count <= 0) return;
	Vessel &v = vessels_[size_t(id)];
	const uint8_t me = uint8_t(id + 1);
	Rng rng(uint32_t(tick_) * 0x2545F491u ^ uint32_t(id + 7) * 0x9E3779B9u);
	struct Src {
		uint32_t i;
		double d;
	};
	std::vector<Src> src;
	for (uint32_t i : v.pocket) {
		const MatId m = mat_[i];
		if (m == kEmpty || !mats_[m].moves() || owner_[i] != 0) continue;
		const double sx = wrap_dx(double(i % uint32_t(w_)) + 0.5 - ox), sy = double(i / uint32_t(w_)) + 0.5 - oy;
		src.push_back({ i, sx * sx + sy * sy });
	}
	std::sort(src.begin(), src.end(), [](const Src &a, const Src &b) { return a.d < b.d; });
	if (int(src.size()) > count) src.resize(size_t(count));
	const double base = std::atan2(dy, dx);
	for (const Src &s : src) {
		const double ang = base + rng.signed_unit() * spread;
		const double far = reach * (0.35 + 0.65 * rng.unit());
		CellData d = read_cell(s.i);
		if (throw_cell(d, ox, oy, ang, far, me)) clear_cell(s.i);
	}
}

// Puts d in the furthest free cell along the ray from (ox, oy) at angle ang,
// up to `far` cells, passing through vessel `me`'s own cells (its mouth or a
// hole in it) but stopping at solids, powders and other vessels.
bool World::throw_cell(CellData d, double ox, double oy, double ang, double far, uint8_t me) {
	const double ux = std::cos(ang), uy = std::sin(ang);
	size_t best = SIZE_MAX;
	for (double t = 1.0; t <= far; t += 0.7) {
		const int tx = int(std::floor(ox + ux * t)), ty = int(std::floor(oy + uy * t));
		if (ty < 0 || ty >= h_) break;
		const size_t j = idx(wrap_x(tx), ty);
		if (owner_[j] != 0 || (me != 0 && region_[j] == me)) {
			if (owner_[j] != 0 && owner_[j] != me) break; // another vessel
			continue;                                     // still in the mouth or the hole
		}
		const MatId m = mat_[j];
		if (m == kEmpty) best = j;
		else if (mats_[m].phase == Phase::Solid || mats_[m].phase == Phase::Powder) break;
	}
	if (best == SIZE_MAX) return false;
	d.fx = d.fy = 0;
	write_cell(best, d);
	// It still has its turn this tick. Marked as moved it would be passed over,
	// and if nothing else stirs there the chunk would go to sleep with it in mid-air.
	stamp_[best] = uint8_t((tick_ - 1) & 0x7F);
	if (std::fabs(d.temp - ambient_temp) > 0.5f) chunk_at(int(best % size_t(w_)), int(best / size_t(w_))).hot_next = true;
	return true;
}

void World::blast(float x, float y, float strength, float radius) {
	blast_impl(x, y, strength, radius);
	// And the bang's pressure in the room, which goes on to push things.
	air_puff(x, y, double(strength) * 3.14159 * double(radius) * double(radius) / (kAirCell * kAirCell) * 0.25, 0.0,
			0.0, 0.0, AirPuffCause::Blast);
}

// Loose cells in the radius are thrown outwards (furthest first, so the ones
// behind have room to follow); rigid bodies get a kick away from the centre.
void World::blast_impl(double x, double y, double strength, double radius) {
	if (strength <= 0.0 || radius < 1.0) return;
	if (aloft_) blows_.push_back({ x, y, strength, 0.0, 0.0, radius, false, AirPuffCause::Blast });
	SimEvent e;
	e.tick = tick_;
	e.type = SimEventType::Blast;
	e.x = float(std::fmod(x + w_, double(w_)));
	e.y = float(y);
	e.value = float(strength);
	e.data = uint32_t(radius);
	events_.push(e);

	Rng rng(uint32_t(tick_) * 0x85EBCA6Bu ^ uint32_t(x * 31.0 + y * 17.0));
	const int R = int(std::ceil(radius));
	struct C {
		int x, y;
		double dx, dy, d;
	};
	std::vector<C> cells;
	for (int oy = -R; oy <= R; oy++) {
		const int cy = int(std::floor(y)) + oy;
		if (cy < 0 || cy >= h_) continue;
		for (int ox = -R; ox <= R; ox++) {
			const int cx = int(std::floor(x)) + ox;
			const double ddx = cx + 0.5 - x, ddy = cy + 0.5 - y;
			const double d = std::hypot(ddx, ddy);
			if (d > radius) continue;
			const size_t i = idx(wrap_x(cx), cy);
			const MatId m = mat_[i];
			if (m == kEmpty || owner_[i] != 0 || !mats_[m].moves()) continue;
			cells.push_back({ cx, cy, ddx, ddy, d });
		}
	}
	std::sort(cells.begin(), cells.end(), [](const C &a, const C &b) { return a.d > b.d; });
	for (const C &c : cells) {
		const double push = std::min(3.0 * strength * (1.0 - c.d / radius), double(kMaxReach));
		if (push < 1.0) continue;
		double ux, uy;
		if (c.d < 0.5) {
			const double a = rng.unit() * 6.2831853;
			ux = std::cos(a);
			uy = std::sin(a);
		} else {
			ux = c.dx / c.d;
			uy = c.dy / c.d;
		}
		const size_t from = idx(wrap_x(c.x), c.y);
		size_t best = SIZE_MAX;
		for (double t = 1.0; t <= push; t += 0.7) {
			const int tx = int(std::floor(c.x + 0.5 + ux * t)), ty = int(std::floor(c.y + 0.5 + uy * t));
			if (ty < 0 || ty >= h_) break;
			const size_t j = idx(wrap_x(tx), ty);
			if (j == from) continue;
			if (mat_[j] != kEmpty || owner_[j] != 0) break;
			best = j;
		}
		if (best == SIZE_MAX) continue;
		CellData d = read_cell(from);
		d.fx = d.fy = 0;
		clear_cell(from);
		write_cell(best, d);
		if (std::fabs(d.temp - ambient_temp) > 0.5f) chunk_at(int(best % size_t(w_)), int(best / size_t(w_))).hot_next = true;
	}

	// Bodies: a kick proportional to their size (the pressure acts on what
	// faces the blast), fading with distance.
	for (Vessel &v : vessels_) {
		if (!v.alive || !v.body) continue;
		const double bx = wrap_dx(v.pose.x - x), by = v.pose.y - y;
		const double d = std::hypot(bx, by);
		const double reach = radius + v.shape.radius;
		if (d >= reach) continue;
		const double fall = std::clamp(1.0 - std::max(0.0, d - 0.5 * v.shape.radius) / radius, 0.0, 1.0);
		if (fall <= 0.0) continue;
		const double ux = d > 1e-6 ? bx / d : 0.0, uy = d > 1e-6 ? by / d : -1.0;
		const double J = 1.5 * strength * double(v.shape.radius) * fall * kTicksPerSecond;
		b2Body_ApplyLinearImpulseToCenter(b2LoadBodyId(v.body), b2Vec2{ float(ux * J), float(uy * J) }, true);
	}
}

// ------------------------------------------------------------------ bodies from cells

int World::detach_body(const std::vector<uint32_t> &cells, int parent, double vx, double vy, double av,
		bool auto_inside) {
	if (cells.empty()) return -1;
	// The most common material is the body's main one (its look in tools,
	// how it shatters); every pixel keeps its own.
	std::vector<std::pair<MatId, int>> counts;
	for (uint32_t i : cells) {
		auto it = std::find_if(counts.begin(), counts.end(), [&](const auto &p) { return p.first == mat_[i]; });
		if (it == counts.end()) counts.push_back({ mat_[i], 1 });
		else it->second++;
	}
	const MatId mat = std::max_element(counts.begin(), counts.end(), [](const auto &a, const auto &b) {
		return a.second < b.second;
	})->first;
	if (mat == kEmpty) return -1;

	// Bounds, unwrapped around the first cell.
	const int x0 = int(cells[0] % uint32_t(w_));
	int minx = 1 << 30, maxx = -(1 << 30), miny = 1 << 30, maxy = -(1 << 30);
	std::vector<std::pair<int, int>> pos;
	pos.reserve(cells.size());
	for (uint32_t i : cells) {
		const int ux = x0 + int(std::lround(wrap_dx(double(int(i % uint32_t(w_)) - x0))));
		const int uy = int(i / uint32_t(w_));
		pos.push_back({ ux, uy });
		minx = std::min(minx, ux); maxx = std::max(maxx, ux);
		miny = std::min(miny, uy); maxy = std::max(maxy, uy);
	}
	VesselShape s;
	s.w = maxx - minx + 1;
	s.h = maxy - miny + 1;
	s.px.assign(size_t(s.w) * size_t(s.h), kVesselNone);
	std::vector<float> temps(s.px.size(), ambient_temp);
	s.mat.assign(s.px.size(), mat);
	s.seed.assign(s.px.size(), 0);
	for (size_t k = 0; k < cells.size(); k++) {
		const size_t p = size_t(pos[k].second - miny) * size_t(s.w) + size_t(pos[k].first - minx);
		s.px[p] = kVesselWall;
		temps[p] = temp_[cells[k]];
		s.mat[p] = mat_[cells[k]];
		s.seed[p] = seed_[cells[k]];
	}
	if (counts.size() == 1) s.mat.clear(); // one substance: no need for a table
	if (!s.finish(auto_inside)) return -1;

	const int id = alloc_vessel_id();
	if (id < 0) return -1;
	if (phys_->table_size != mats_.size()) physics_on_materials_changed();
	for (uint32_t i : cells) clear_cell(i);

	Vessel &v = vessels_[size_t(id)];
	v = Vessel{};
	v.alive = true;
	v.shape = std::move(s);
	v.wall_mat = mat;
	double px = double(minx) + v.shape.cx;
	px = std::fmod(px, double(w_));
	if (px < 0.0) px += double(w_);
	v.pose = Pose{ px, double(miny) + v.shape.cy, 0.0 };
	v.wall_temp = std::move(temps);
	v.qx = 0.0f;
	v.qy = vessel_feel.gravity;
	v.parent = parent;
	region_grav_[id + 1] = RegionGravity{};
	region_pressure_[id + 1] = 1.0f;
	if (parent >= 0 && size_t(parent) < vessels_.size() && vessels_[size_t(parent)].alive) {
		// It and the vessel it came out of pass through each other for a moment.
		Vessel &pv = vessels_[size_t(parent)];
		const int g = pv.group >= 0 && tick_ < pv.ignore_until ? pv.group : next_group_++;
		const uint64_t until = std::max(pv.group == g ? pv.ignore_until : 0, tick_ + 30);
		set_group(parent, pv, g, until);
		set_group(id, v, g, until);
	}
	wall_shape_changed(id, v);
	v.wall_lost = 0;
	const b2BodyId body = b2LoadBodyId(v.body);
	b2Body_SetLinearVelocity(body, b2Vec2{ float(vx * kTicksPerSecond), float(vy * kTicksPerSecond) });
	b2Body_SetAngularVelocity(body, float(av * kTicksPerSecond));
	// Stamp it right away, so its cells never go missing for a tick. Whatever
	// lies in its inside already (a shard of a beaker's bottom still holding
	// its puddle) is its contents from the start.
	v.stamped_pose = v.pose;
	{
		const uint8_t me = uint8_t(id + 1);
		std::vector<uint32_t> ins;
		raster_vessel(v, v.pose, nullptr, nullptr, &ins);
		for (uint32_t i : ins) {
			if (owner_[i] != 0 || region_[i] != 0) continue;
			region_[i] = me;
			v.inside_cells.push_back(i);
		}
	}
	restamp_vessel(id, v);
	return id;
}

// ------------------------------------------------------------------ stoppers

int World::stopper_vessel(int id, MatId m, int thickness) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive || m >= mats_.size()) return 0;
	Vessel &v = vessels_[size_t(id)];
	const VesselShape &s = v.shape;
	thickness = std::clamp(thickness, 1, 16);
	// The mouth, in the mask: inside pixels next to nothing (the outside),
	// then `thickness` pixels deep from there.
	std::vector<int> depth(s.px.size(), -1);
	std::vector<int> queue;
	for (int y = 0; y < s.h; y++)
		for (int x = 0; x < s.w; x++) {
			if (s.at(x, y) != kVesselInside) continue;
			const bool mouth = (y == 0) || s.at(x - 1, y) == kVesselNone || s.at(x + 1, y) == kVesselNone ||
					s.at(x, y - 1) == kVesselNone || s.at(x, y + 1) == kVesselNone;
			if (!mouth) continue;
			depth[size_t(y) * s.w + x] = 0;
			queue.push_back(y * s.w + x);
		}
	if (queue.empty()) return 0;
	for (size_t head = 0; head < queue.size(); head++) {
		const int p = queue[head];
		const int d = depth[size_t(p)];
		if (d + 1 >= thickness) continue;
		const int x = p % s.w, y = p / s.w;
		const int nx[4] = { x - 1, x + 1, x, x }, ny[4] = { y, y, y - 1, y + 1 };
		for (int k = 0; k < 4; k++) {
			if (s.at(nx[k], ny[k]) != kVesselInside) continue;
			const int q = ny[k] * s.w + nx[k];
			if (depth[size_t(q)] >= 0) continue;
			depth[size_t(q)] = d + 1;
			queue.push_back(q);
		}
	}
	// Fill those cells of the vessel as it is stamped now.
	const uint8_t me = uint8_t(id + 1);
	const Pose &p = v.stamped ? v.stamped_pose : v.pose;
	std::vector<uint32_t> targets;
	scan_vessel_shape(s, p.x, p.y, p.a, [&](int x, int y, uint8_t cls, int local) {
		if (cls != kVesselInside || y < 0 || y >= h_ || depth[size_t(local)] < 0) return false;
		const size_t i = idx(wrap_x(x), y);
		if (region_[i] == me && owner_[i] == 0) targets.push_back(uint32_t(i));
		return false;
	});
	std::vector<CellData> displaced;
	std::vector<uint32_t> origins;
	int placed = 0;
	for (uint32_t i : targets) {
		if (mat_[i] == m) continue;
		if (mat_[i] != kEmpty) {
			if (!mats_[mat_[i]].moves()) continue; // leave other solids alone
			displaced.push_back(read_cell(i));
			origins.push_back(i);
		}
		init_cell(i, m, m == kEmpty ? ambient_temp : mats_[m].spawn_temp);
		const int x = int(i % uint32_t(w_)), y = int(i / uint32_t(w_));
		wake(x, y);
		chunk_at(x, y).hot_next = true;
		placed++;
	}
	place_displaced(id, displaced, origins);
	fuse_solids(id, v); // the stopper turns with the vessel from now on
	// A vessel standing between two cells is drawn with fatter walls, which
	// hide a column of its mouth. The stopper covers that too, or it would
	// leak as soon as the vessel moves.
	VesselShape &f = v.shape;
	bool more = false;
	for (size_t q = 0; q < f.px.size() && !f.fused.empty(); q++) {
		if (depth[q] < 0 || f.px[q] != kVesselInside) continue;
		f.px[q] = kVesselWall;
		f.fused[q] = 1;
		f.mat[q] = m;
		f.inside_count--;
		v.wall_temp[q] = m == kEmpty ? ambient_temp : mats_[m].spawn_temp;
		more = true;
	}
	if (more) wall_shape_changed(id, v);
	v.pressure_tick = 0;
	b2Body_SetAwake(b2LoadBodyId(v.body), true);
	return placed;
}

} // namespace alx
