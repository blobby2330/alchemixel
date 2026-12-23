// Fluid and gas lines. See the notes on lines in alx/world.h.
//
// A line is a rope (nodes kNodeGap cells apart, Verlet) and a queue of slots
// along it, one per cell of length, of kLineBore cells each. Clogs, shut ends
// and frozen contents cut the queue into runs. A run open at both ends moves as
// one; a run shut at one end packs up towards that end while something pushes,
// and drains out of the other when its weight pulls it back.
#include "alx/world.h"

#include <algorithm>
#include <cmath>

namespace alx {

namespace {

constexpr double kNodeGap = 4.0;
constexpr int kMinSlots = 16;
constexpr float kDeadBand = 0.012f;  // atm: less than this moves nothing (or two levels would never come to rest)
constexpr int kJamSlots = 3;           // this many slots in a row full of grains stick fast
constexpr int kCollar = 7;             // slots an end's brass covers, and a little more
constexpr int kLooseTicks = 300;     // grains shaken loose do not jam again for this long
constexpr int kWorkReach = 6;        // slots either side of the hand that squeezing loosens
constexpr float kRattle = 0.6f;      // share of what an end holds from which it strains
constexpr double kPullOff = 1.15;    // a line stretched this far comes off
constexpr int kRunOff = 24;           // how far liquid let out under a surface runs along it to a lower place
constexpr int kMaxDepth = 128;       // cells of liquid over an end that count
constexpr double kValveSide = 5.0, kValveUp = 1.5; // where a tube meets a valve, from the mouth's middle

uint32_t next(uint32_t &s) {
	s ^= s << 13;
	s ^= s >> 17;
	s ^= s << 5;
	return s;
}
float unit(uint32_t &s) { return float(next(s) >> 8) * (1.0f / 16777216.0f); }

} // namespace

void World::line_event(SimEventType t, double x, double y, float value, uint32_t data) {
	SimEvent e;
	e.tick = tick_;
	e.type = t;
	e.x = float(x - std::floor(x / w_) * w_);
	e.y = float(y);
	e.value = value;
	e.data = data;
	events_.push(e);
}

// ------------------------------------------------------------------ ends

bool World::line_on(LineEndKind kind, int id) const {
	for (const auto &e : lines_)
		for (const LineEndState &s : e.second.end)
			if (s.kind == kind && s.id == id) return true;
	return false;
}

// Where the end is now, and which way it points.
bool World::place_line_end(Line &l, int e) {
	LineEndState &s = l.end[e];
	const double near = s.x;
	double x = s.x, y = s.y;
	auto body = [&]() -> const Vessel * {
		if (s.id < 0 || size_t(s.id) >= vessels_.size()) return nullptr;
		const Vessel &v = vessels_[size_t(s.id)];
		return v.alive && v.body == s.body ? &v : nullptr;
	};
	switch (s.kind) {
		case LineEndKind::Valve: {
			const Vessel *v = body();
			if (!v || v->lid.kind != LidKind::Valve) return false;
			const VesselLid &d = v->lid;
			const double ca = std::cos(v->pose.a), sa = std::sin(v->pose.a);
			const double ux = ca * d.nx - sa * d.ny, uy = sa * d.nx + ca * d.ny;
			vessel_local_to_world(v->shape, v->pose.x, v->pose.y, v->pose.a, d.x, d.y, x, y);
			s.dx = uy * s.side; // into the valve: away from the tube
			s.dy = -ux * s.side;
			x += ux * kValveUp - s.dx * kValveSide;
			y += uy * kValveUp - s.dy * kValveSide;
			break;
		}
		case LineEndKind::Tap: {
			const auto p = ports_.find(s.id);
			if (p == ports_.end()) return false;
			const Port &q = p->second.info.port;
			x = q.x + q.w * 0.5;
			y = q.y + q.h * 0.5;
			s.dx = 0;
			s.dy = -1;
			break;
		}
		case LineEndKind::Open:
			if (s.id >= 0) {
				const Vessel *v = body();
				if (!v) return false;
				vessel_local_to_world(v->shape, v->pose.x, v->pose.y, v->pose.a, s.lx, s.ly, x, y);
			}
			break;
		default: break;
	}
	s.x = near + wrap_dx(x - near);
	s.y = y;
	return true;
}

// An end comes off what it is on and hangs.
void World::loosen_line_end(int id, Line &l, int e, SimEventType why) {
	(void)id;
	LineEndState &s = l.end[e];
	line_event(why, s.x, s.y, s.over, 0);
	if (why == SimEventType::LinePop) { // thrown off by what is in it
		const size_t n = e == 0 ? 0 : l.x.size() - 1;
		l.px[n] = l.x[n] + s.dx * 4.0;
		l.py[n] = l.y[n] + 3.0;
		air_puff(s.x, s.y, std::max(0.0f, s.over), s.dx, s.dy, 1.0, AirPuffCause::Pop);
	}
	s.kind = LineEndKind::Loose;
	s.id = -1;
	s.body = 0;
	s.strain = s.leak = 0;
	s.seat = 1;
	l.still = 0;
}

int World::add_line(const LineEnd &a, const LineEnd &b) {
	const int h = next_line_;
	Line l;
	l.end[0].x = wrap_x(int(std::floor(a.x))) + (a.x - std::floor(a.x));
	l.end[0].y = a.y;
	l.end[1].x = l.end[0].x + wrap_dx(double(b.x) - l.end[0].x);
	l.end[1].y = b.y;
	lines_[h] = std::move(l);
	next_line_++;
	if (set_line_end(h, 0, a) && set_line_end(h, 1, b)) return h;
	lines_.erase(h);
	return 0;
}

bool World::set_line_end(int line, int e, const LineEnd &to) {
	const auto it = lines_.find(line);
	if (it == lines_.end() || e < 0 || e > 1) return false;
	Line &l = it->second;
	const LineEndState old = l.end[e];
	LineEndState s;
	s.kind = to.kind;
	s.id = -1;
	const double near = l.end[1 - e].x; // the short way round the ring
	s.x = near + wrap_dx(double(to.x) - near);
	s.y = std::clamp(double(to.y), 0.0, double(h_) - 0.01);
	if (to.kind == LineEndKind::Valve || to.kind == LineEndKind::Tap) {
		const bool same = old.kind == to.kind && old.id == to.id;
		if (!same && line_on(to.kind, to.id)) return false;
		s.id = to.id;
		s.x = near; // place_line_end finds it from there
	}
	if (to.kind == LineEndKind::Valve) {
		if (to.id < 0 || size_t(to.id) >= vessels_.size() || !vessels_[size_t(to.id)].alive) return false;
		const Vessel &v = vessels_[size_t(to.id)];
		if (v.lid.kind != LidKind::Valve) return false;
		s.body = v.body;
	} else if (to.kind == LineEndKind::Open) {
		// In an open vessel it goes along with the vessel.
		const int x = wrap_x(int(std::floor(s.x))), y = int(std::floor(s.y));
		const uint8_t r = region_[idx(x, y)];
		if (r != 0 && !vessels_[size_t(r - 1)].sealed) {
			const Vessel &v = vessels_[size_t(r - 1)];
			s.id = r - 1;
			s.body = v.body;
			double lx, ly;
			vessel_world_to_local(v.shape, v.pose.x, v.pose.y, v.pose.a, v.pose.x + wrap_dx(s.x - v.pose.x), s.y, lx, ly);
			s.lx = float(lx);
			s.ly = float(ly);
		}
	}
	l.end[e] = s;
	if (!place_line_end(l, e)) {
		l.end[e] = old;
		return false;
	}
	// The tube leaves a valve on the side the rest of it is on.
	for (int k = 0; k < 2; k++) {
		LineEndState &q = l.end[k];
		if (q.kind != LineEndKind::Valve) continue;
		const Vessel &v = vessels_[size_t(q.id)];
		const LineEndState &o = l.end[1 - k];
		const double ca = std::cos(v.pose.a), sa = std::sin(v.pose.a);
		const double ux = ca * v.lid.nx - sa * v.lid.ny, uy = sa * v.lid.nx + ca * v.lid.ny;
		q.side = wrap_dx(o.x - v.pose.x) * -uy + (o.y - v.pose.y) * ux >= 0.0 ? 1.0f : -1.0f;
		place_line_end(l, k);
	}
	l.still = 0;
	fit_line_length(l, e);
	if ((to.kind == LineEndKind::Valve || to.kind == LineEndKind::Tap) && (old.kind != to.kind || old.id != to.id))
		line_event(SimEventType::LineOn, l.end[e].x, l.end[e].y, 1.0f, 0);
	return true;
}

// Adds or takes away tube at end e so that it reaches, with some slack. Tube
// with something in it is not taken away.
void World::fit_line_length(Line &l, int e) {
	const LineFeel &f = vessel_feel.lines;
	const double way = std::hypot(l.end[1].x - l.end[0].x, l.end[1].y - l.end[0].y);
	const int want = std::clamp(int(way * (l.slack > 0.0f ? l.slack : f.slack) + 2.0), kMinSlots, int(f.max_length));
	int n = l.slots();
	if (n == want) return;
	CellData air{};
	air.temp = ambient_temp;
	while (n < want) {
		const int at = e == 0 ? 0 : n;
		l.cells.insert(l.cells.begin() + at * kLineBore, size_t(kLineBore), air);
		l.jam.insert(l.jam.begin() + at, 0);
		l.loose.insert(l.loose.begin() + at, 0);
		l.over.insert(l.over.begin() + at, 0.0f);
		n++;
	}
	while (n > want) {
		const int at = e == 0 ? 0 : n - 1;
		bool empty = true;
		for (int k = 0; k < kLineBore; k++) empty = empty && l.cells[size_t(at * kLineBore + k)].mat == kEmpty;
		if (!empty) break;
		l.cells.erase(l.cells.begin() + at * kLineBore, l.cells.begin() + (at + 1) * kLineBore);
		l.jam.erase(l.jam.begin() + at);
		l.loose.erase(l.loose.begin() + at);
		l.over.erase(l.over.begin() + at);
		n--;
	}
	// The rope keeps its shape, with more or fewer nodes along it.
	const size_t nodes = size_t(std::max(4, int(std::lround(n / kNodeGap)) + 1));
	if (l.x.size() == nodes) return;
	std::vector<double> x(nodes), y(nodes);
	for (size_t i = 0; i < nodes; i++) {
		const double t = double(i) / double(nodes - 1);
		if (l.x.empty()) {
			x[i] = l.end[0].x + (l.end[1].x - l.end[0].x) * t;
			y[i] = l.end[0].y + (l.end[1].y - l.end[0].y) * t;
			continue;
		}
		const double p = t * double(l.x.size() - 1);
		const size_t a = std::min(size_t(p), l.x.size() - 2);
		x[i] = l.x[a] + (l.x[a + 1] - l.x[a]) * (p - double(a));
		y[i] = l.y[a] + (l.y[a + 1] - l.y[a]) * (p - double(a));
	}
	l.x = l.px = std::move(x);
	l.y = l.py = std::move(y);
	line_slots(l);
}

void World::remove_line(int line) {
	const auto it = lines_.find(line);
	if (it == lines_.end()) return;
	const Line l = std::move(it->second);
	lines_.erase(it);
	for (int i = 0; i < l.slots(); i++)
		for (int k = 0; k < kLineBore; k++) {
			const CellData &d = l.cells[size_t(i * kLineBore + k)];
			if (d.mat == kEmpty) continue;
			const int x = int(std::floor(l.sx[size_t(i)])), y = std::clamp(int(std::floor(l.sy[size_t(i)])), 0, h_ - 1);
			// Behind something solid it comes out over it.
			for (int up = 0; up < 40 && y - up >= 0; up++)
				if (emit_at(x + k, y - up, d)) break;
		}
}

void World::seat_line_end(int line, int e) {
	const auto it = lines_.find(line);
	if (it == lines_.end() || e < 0 || e > 1) return;
	LineEndState &s = it->second.end[e];
	if (s.kind != LineEndKind::Valve && s.kind != LineEndKind::Tap) return;
	if (s.seat < 1.0f || s.strain > 0.0f) line_event(SimEventType::LineOn, s.x, s.y, 1.0f, 0);
	s.seat = 1.0f;
	s.strain = 0.0f;
}

void World::set_line_one_way(int line, int dir) {
	const auto it = lines_.find(line);
	if (it != lines_.end()) it->second.one_way = dir > 0 ? 1 : dir < 0 ? -1 : 0;
}

void World::set_line_slack(int line, float slack) {
	const auto it = lines_.find(line);
	if (it == lines_.end()) return;
	Line &l = it->second;
	l.slack = std::clamp(slack, 1.0f, 2.0f);
	l.still = 0;
	// Tube is taken off or added where there is nothing in it.
	fit_line_length(l, 1);
	fit_line_length(l, 0);
}

bool World::line_port_near(float x, float y, float reach, LineEnd &out) const {
	double best = reach;
	bool found = false;
	auto look = [&](LineEndKind kind, int id, double px, double py) {
		const double d = std::hypot(wrap_dx(px - x), py - y);
		if (d >= best || line_on(kind, id) || covered(wrap_x(int(std::floor(px))), int(std::floor(py)))) return;
		best = d;
		out.kind = kind;
		out.id = id;
		out.x = float(px - std::floor(px / w_) * w_);
		out.y = float(py);
		found = true;
	};
	for (size_t k = 0; k < vessels_.size(); k++) {
		const Vessel &v = vessels_[k];
		if (!v.alive || v.lid.kind != LidKind::Valve) continue;
		double px, py;
		vessel_local_to_world(v.shape, v.pose.x, v.pose.y, v.pose.a, v.lid.x + v.lid.nx * kValveUp,
				v.lid.y + v.lid.ny * kValveUp, px, py);
		look(LineEndKind::Valve, int(k), px, py);
	}
	for (const auto &p : ports_) {
		const Port &q = p.second.info.port;
		if (!q.drain) look(LineEndKind::Tap, p.first, q.x + q.w * 0.5, q.y + q.h * 0.5);
	}
	return found;
}

void World::move_line_port(int from, int to) {
	for (auto &e : lines_)
		for (LineEndState &s : e.second.end)
			if (s.kind == LineEndKind::Tap && s.id == from) {
				s.id = to;
				e.second.still = 0;
			}
}

// ------------------------------------------------------------------ rope

void World::move_rope(Line &l) {
	const size_t n = l.x.size();
	auto fixed = [&](int e) { return l.end[e].kind != LineEndKind::Loose; };
	const double gap = double(l.slots()) / double(n - 1);
	double most = 0.0;
	// Fixed ends that moved pull the rope along.
	for (int e = 0; e < 2; e++) {
		const size_t i = e == 0 ? 0 : n - 1;
		if (!fixed(e)) continue;
		most = std::max(most, std::hypot(l.x[i] - l.end[e].x, l.y[i] - l.end[e].y));
		l.x[i] = l.px[i] = l.end[e].x;
		l.y[i] = l.py[i] = l.end[e].y;
	}
	if (most < 0.01 && l.still > 60) return;
	const bool falling = !fixed(0) && !fixed(1); // nothing holds it: it lands on things
	auto solid = [&](double x, double y) {
		if (y >= h_) return true;
		if (y < 0) return false;
		const MatId m = mat_[idx(wrap_x(int(std::floor(x))), int(std::floor(y)))];
		return m != kEmpty && mats_[m].phase == Phase::Solid;
	};
	for (size_t i = 0; i < n; i++) {
		const int e = i == 0 ? 0 : i == n - 1 ? 1 : -1;
		if (e >= 0 && fixed(e)) continue;
		double vx = (l.x[i] - l.px[i]) * 0.95, vy = (l.y[i] - l.py[i]) * 0.95 + 0.12;
		if (e >= 0) { // a loose end is thrown back by what comes out of it
			const LineEndState &s = l.end[e];
			const double out = (e == 0 ? -l.flow : l.flow) + std::max(0.0f, s.over) * 0.3;
			if (out > 0.1) {
				const double swing = std::sin(double(tick_) * 0.35) * 0.8 * out;
				vx += -s.dx * 0.5 * out - s.dy * swing;
				vy += -s.dy * 0.5 * out + s.dx * swing;
			}
		}
		const double sp = std::hypot(vx, vy);
		if (sp > 4.0) {
			vx *= 4.0 / sp;
			vy *= 4.0 / sp;
		}
		l.px[i] = l.x[i];
		l.py[i] = l.y[i];
		if (falling || e >= 0) {
			if (!solid(l.x[i], l.y[i]) && solid(l.x[i] + vx, l.y[i] + vy)) {
				vx *= 0.3;
				vy = 0.0;
				if (solid(l.x[i] + vx, l.y[i])) vx = 0.0;
			}
		}
		l.x[i] += vx;
		l.y[i] = std::min(l.y[i] + vy, double(h_) - 1.0);
	}
	for (int round = 0; round < 24; round++)
		for (size_t k = 0; k + 1 < n; k++) {
			const size_t i = round % 2 ? n - 2 - k : k;
			const double dx = l.x[i + 1] - l.x[i], dy = l.y[i + 1] - l.y[i];
			const double d = std::hypot(dx, dy);
			if (d < 1e-6 || d < gap * 0.98) continue; // a tube folds up, but it does not stretch
			const double wa = i == 0 && fixed(0) ? 0.0 : 1.0, wb = i + 1 == n - 1 && fixed(1) ? 0.0 : 1.0;
			if (wa + wb == 0.0) continue;
			const double c = (d - gap) / d / (wa + wb);
			l.x[i] += dx * c * wa;
			l.y[i] += dy * c * wa;
			l.x[i + 1] -= dx * c * wb;
			l.y[i + 1] -= dy * c * wb;
		}
	// It leaves a valve or tap straight.
	for (int e = 0; e < 2; e++) {
		const LineEndState &s = l.end[e];
		if (s.kind != LineEndKind::Valve && s.kind != LineEndKind::Tap) continue;
		const size_t i = e == 0 ? 1 : n - 2;
		l.x[i] += (s.x - s.dx * gap - l.x[i]) * 0.5;
		l.y[i] += (s.y - s.dy * gap - l.y[i]) * 0.5;
	}
	most = 0.0;
	for (size_t i = 0; i < n; i++) most = std::max(most, std::hypot(l.x[i] - l.px[i], l.y[i] - l.py[i]));
	l.still = most < 0.02 ? l.still + 1 : 0;
	line_slots(l);
}

// Where each slot is, and the way the free ends point.
void World::line_slots(Line &l) const {
	const int n = l.slots();
	const size_t nodes = l.x.size();
	l.sx.resize(size_t(n));
	l.sy.resize(size_t(n));
	l.bend.assign(size_t(n), 0.0f);
	for (int i = 0; i < n; i++) {
		const double p = (i + 0.5) / n * double(nodes - 1);
		const size_t a = std::min(size_t(p), nodes - 2);
		l.sx[size_t(i)] = float(l.x[a] + (l.x[a + 1] - l.x[a]) * (p - double(a)));
		l.sy[size_t(i)] = float(l.y[a] + (l.y[a + 1] - l.y[a]) * (p - double(a)));
	}
	for (size_t k = 1; k + 1 < nodes; k++) {
		const double ax = l.x[k] - l.x[k - 1], ay = l.y[k] - l.y[k - 1];
		const double bx = l.x[k + 1] - l.x[k], by = l.y[k + 1] - l.y[k];
		const double turn = std::fabs(std::atan2(ax * by - ay * bx, ax * bx + ay * by));
		const int at = std::clamp(int(double(k) / double(nodes - 1) * n), 0, n - 1);
		for (int i = std::max(0, at - 1); i <= std::min(n - 1, at + 1); i++)
			l.bend[size_t(i)] = std::max(l.bend[size_t(i)], float(std::min(1.0, turn / 1.2)));
	}
	for (int e = 0; e < 2; e++) {
		LineEndState &s = l.end[e];
		const size_t i = e == 0 ? 0 : nodes - 1, j = e == 0 ? 1 : nodes - 2;
		if (s.kind == LineEndKind::Loose) {
			s.x = l.x[i];
			s.y = l.y[i];
		}
		if (s.kind == LineEndKind::Valve || s.kind == LineEndKind::Tap) continue;
		const double dx = l.x[i] - l.x[j], dy = l.y[i] - l.y[j], d = std::hypot(dx, dy);
		if (d > 1e-6) {
			s.dx = dx / d;
			s.dy = dy / d;
		}
	}
}

// ------------------------------------------------------------------ contents

bool World::line_blocked(const Line &l, int i) const {
	if (l.jam[size_t(i)]) return true;
	for (int k = 0; k < kLineBore; k++)
		if (mats_[l.cells[size_t(i * kLineBore + k)].mat].phase == Phase::Solid) return true;
	return false;
}

// Heat, changes of state, decay, reactions and corrosion, as in the grid
// (World::update_cell) but along the tube.
void World::line_chemistry(Line &l, uint32_t &rng) {
	const int n = l.slots(), cells = n * kLineBore;
	const LineFeel &f = vessel_feel.lines;
	auto become = [&](CellData &d, MatId into) {
		const Material &M = mats_[into];
		d.mat = into;
		d.ess = M.essences;
		d.life = uint8_t(std::min(255, M.lifetime));
		if (into == kEmpty) d.temp = ambient_temp;
		else if (M.fixed_temp) d.temp = M.spawn_temp;
	};
	for (int i = 0; i < n; i++) {
		const int gx = wrap_x(int(std::floor(l.sx[size_t(i)]))), gy = int(std::floor(l.sy[size_t(i)]));
		const float around = gy >= 0 && gy < h_ ? temp_[idx(gx, gy)] : ambient_temp;
		const float shift = vessel_feel.boil_shift * l.over[size_t(i)];
		for (int k = 0; k < kLineBore; k++) {
			const int c = i * kLineBore + k;
			CellData &d = l.cells[size_t(c)];
			if (d.mat == kEmpty) continue;
			if (d.mat >= mats_.size() || !mats_[d.mat].present) { // deleted in the designer
				become(d, kEmpty);
				continue;
			}
			const Material &M = mats_[d.mat];
			d.temp += (around - d.temp) * f.cooling;
			if (M.lifetime > 0) {
				if (d.life <= 1) {
					become(d, M.decay_into == kNoMat ? kEmpty : M.decay_into);
					continue;
				}
				d.life--;
			}
			MatId into = kNoMat;
			if (M.phase == Phase::Solid || M.phase == Phase::Powder) {
				if (d.temp > M.melt_above) into = M.melt_into;
			} else if (M.phase == Phase::Liquid) {
				if (d.temp > M.boil_above + shift) into = M.boil_into;
				else if (d.temp < M.freeze_below) into = M.freeze_into;
			} else if (d.temp < M.condense_below + shift && unit(rng) < M.condense_chance) {
				into = M.condense_into;
			}
			if (into != kNoMat) {
				become(d, into);
				continue;
			}
			// One neighbour a tick: beside it, or ahead or behind.
			const uint32_t r = next(rng) & 3u;
			const int o = r < 2 ? (i * kLineBore + (k + 1) % kLineBore) : r == 2 ? c + kLineBore : c - kLineBore;
			if (o < 0 || o >= cells || o == c) continue;
			CellData &q = l.cells[size_t(o)];
			if (q.mat == kEmpty || q.mat >= mats_.size()) continue;
			bool done = false;
			for (uint16_t ri : mats_.reactions_for(d.mat)) {
				const Reaction &x = mats_.reactions()[ri];
				if (x.b != q.mat || x.catalyst != kNoMat || d.temp < x.min_temp || d.temp > x.max_temp) continue;
				if (x.essence >= 0 && d.ess[size_t(x.essence)] < x.essence_min) continue;
				if (unit(rng) >= x.chance) continue;
				if (x.b_into != kNoMat) become(q, x.b_into);
				if (x.a_into != kNoMat) become(d, x.a_into);
				if (q.mat != kEmpty) q.temp += x.heat;
				if (d.mat != kEmpty) d.temp += x.heat;
				done = true;
				break;
			}
			if (done || M.corrosion <= 0.0f || q.mat == d.mat) continue;
			const Material &Q = mats_[q.mat];
			if (Q.phase != Phase::Solid && Q.phase != Phase::Powder) continue;
			if (unit(rng) >= M.corrosion * (1.0f - Q.corrosion_resistance) * kCorrosionRate) continue;
			become(q, Q.corroded_into == kNoMat ? kEmpty : Q.corroded_into);
			if (unit(rng) < M.corrosion_cost) become(d, M.spent_into == kNoMat ? kEmpty : M.spent_into);
		}
	}
}

// Heavy cells run down the tube and light ones up, and to its lower and upper side.
void World::line_settle(Line &l, uint32_t &rng) {
	const int n = l.slots();
	auto weight = [&](const CellData &d) { return d.mat == kEmpty ? 1.0f : mats_[d.mat].density; };
	for (int i = int(tick_ & 1); i + 1 < n; i += 2) {
		const float dy = l.sy[size_t(i + 1)] - l.sy[size_t(i)];
		const float steep = std::min(1.0f, std::fabs(dy));
		if (steep < 0.1f || line_blocked(l, i) || line_blocked(l, i + 1)) continue;
		const int up = dy > 0 ? i : i + 1, down = dy > 0 ? i + 1 : i;
		CellData &a = l.cells[size_t(up * kLineBore + int(next(rng) % kLineBore))];
		CellData &b = l.cells[size_t(down * kLineBore + int(next(rng) % kLineBore))];
		if (weight(a) <= weight(b) * 1.05f + 0.5f) continue;
		const Material &A = mats_[a.mat], &B = mats_[b.mat];
		const bool light = b.mat == kEmpty || B.phase == Phase::Gas;
		float chance = steep * (light ? 0.8f : 0.15f) * (1.0f - 0.9f * A.viscosity);
		if (unit(rng) < chance) std::swap(a, b);
	}
	for (int i = 0; i < n; i++) {
		if (line_blocked(l, i)) continue;
		const float dx = l.sx[size_t(std::min(i + 1, n - 1))] - l.sx[size_t(std::max(i - 1, 0))];
		// Lane 0 is on the left of the way to end 1, seen on screen: above when that is to the right.
		CellData &a = l.cells[size_t(i * kLineBore)], &b = l.cells[size_t(i * kLineBore + 1)];
		if (dx > 0.3f ? weight(a) > weight(b) * 1.05f + 0.5f : dx < -0.3f && weight(b) > weight(a) * 1.05f + 0.5f)
			std::swap(a, b);
	}
}

// Where grains fill the tube they jam, and what fills up next to them jams on.
void World::line_jams(int id, Line &l) {
	(void)id;
	const int n = l.slots();
	auto full = [&](int i) {
		// Not under the brass of an end, where nobody would see it.
		if (i < kCollar || i >= n - kCollar || l.loose[size_t(i)] > 0) return false;
		for (int k = 0; k < kLineBore; k++) {
			const Phase p = mats_[l.cells[size_t(i * kLineBore + k)].mat].phase;
			if (p != Phase::Powder && p != Phase::Solid) return false;
		}
		return true;
	};
	int first = -1;
	MatId with = kEmpty;
	std::vector<uint8_t> jam(static_cast<size_t>(n), 0);
	for (int i = 0; i < n; i++) {
		if (l.loose[size_t(i)] > 0) l.loose[size_t(i)]--;
	}
	for (int i = 0; i < n;) {
		int j = i;
		while (full(j)) j++;
		if (j - i >= kJamSlots) std::fill(jam.begin() + i, jam.begin() + j, uint8_t(1));
		i = std::max(j, i + 1);
	}
	l.jam = std::move(jam);
	for (int i = 0; i < n && first < 0; i++)
		if (line_blocked(l, i)) {
			first = i;
			with = l.cells[size_t(i * kLineBore)].mat;
			if (with == kEmpty || !(mats_[with].phase == Phase::Solid || mats_[with].phase == Phase::Powder))
				with = l.cells[size_t(i * kLineBore + 1)].mat;
		}
	const bool clogged = first >= 0;
	if (clogged != l.clogged) {
		const int at = clogged ? first : n / 2;
		line_event(clogged ? SimEventType::LineClog : SimEventType::LineClear, l.sx[size_t(at)], l.sy[size_t(at)],
				l.over[size_t(at)], with);
		l.clogged = clogged;
	}
}

bool World::work_line(int line, float x, float y, float amount) {
	const auto it = lines_.find(line);
	if (it == lines_.end()) return false;
	Line &l = it->second;
	const int n = l.slots();
	int at = 0;
	double best = 1e18;
	for (int i = 0; i < n; i++) {
		const double d = std::hypot(wrap_dx(l.sx[size_t(i)] - x), l.sy[size_t(i)] - y);
		if (d < best) {
			best = d;
			at = i;
		}
	}
	const int a = std::max(0, at - kWorkReach), b = std::min(n - 1, at + kWorkReach);
	bool any = false;
	for (int i = a; i <= b; i++) any = any || l.jam[size_t(i)];
	if (!any) {
		l.work = 0.0f;
		return false;
	}
	l.work += std::max(0.0f, amount);
	// The tube shakes under the hand.
	const double side = (tick_ / 2) % 2 == 0 ? 1.0 : -1.0;
	for (size_t i = 1; i + 1 < l.x.size(); i++) {
		const double far = std::hypot(wrap_dx(l.x[i] - x), l.y[i] - y);
		if (far < 14.0) l.px[i] += side * 0.5 * (1.0 - far / 14.0);
	}
	l.still = 0;
	if (l.work >= 1.0f) {
		l.work = 0.0f;
		for (int i = a; i <= b; i++) l.loose[size_t(i)] = uint16_t(kLooseTicks);
	}
	return true;
}

// ------------------------------------------------------------------ in and out

// A cell into the grid at (x, y), or in the first free place straight above it
// through whatever is loose there (which moves up by one: gas let out under
// water starts as a bubble at the tip).
bool World::emit_at(int x, int y, const CellData &d) {
	if (y < 0 || y >= h_) return false;
	const int c = wrap_x(x);
	const uint8_t r = region_[idx(c, y)];
	int top = y;
	for (; top >= 0 && y - top < kMaxDepth; top--) {
		const size_t i = idx(c, top);
		if (owner_[i] != 0 || region_[i] != r) return false;
		if (mat_[i] == kEmpty) break;
		if (mats_[mat_[i]].phase == Phase::Solid) return false;
	}
	if (top < 0 || y - top >= kMaxDepth) return false;
	// Liquid at the top runs off to where the surface beside it is lower, or a
	// strong stream would stand up out of it as a column.
	if (top < y && mats_[mat_[idx(c, top + 1)]].phase == Phase::Liquid) {
		bool open[2] = { true, true };
		for (int side = 1; side <= kRunOff && (open[0] || open[1]); side++)
			for (int k = 0; k < 2; k++) {
				const int dir = (k == 0) == ((tick_ & 1) == 0) ? 1 : -1;
				bool &way = open[dir > 0 ? 1 : 0];
				if (!way) continue;
				const int sx = wrap_x(c + dir * side);
				int sy = top + 1;
				auto loose = [&](int yy) {
					const size_t i = idx(sx, yy);
					return owner_[i] == 0 && region_[i] == r && mats_[mat_[i]].phase != Phase::Solid;
				};
				way = loose(sy);
				if (!way || mat_[idx(sx, sy)] != kEmpty) continue;
				while (sy + 1 < h_ && loose(sy + 1) && mat_[idx(sx, sy + 1)] == kEmpty) sy++;
				write_cell(idx(sx, sy), read_cell(idx(c, top + 1)));
				top++;
				open[0] = open[1] = false;
				break;
			}
	}
	for (int k = top; k < y; k++) write_cell(idx(c, k), read_cell(idx(c, k + 1)));
	CellData o = d;
	o.fx = o.fy = 0;
	write_cell(idx(c, y), o);
	stamp_[idx(c, y)] = uint8_t((tick_ - 1) & 0x7F); // it has its turn this tick (see throw_cell)
	if (std::fabs(d.temp - ambient_temp) > 0.5f) chunk_at(c, y).hot_next = true;
	return true;
}

// Takes a cell in at end e. only_matter: air will not do.
bool World::line_take(Line &l, int e, bool only_matter, CellData &out, uint32_t &rng) {
	LineEndState &s = l.end[e];
	if (s.shut) return false;
	CellData air{};
	air.temp = ambient_temp;
	std::vector<uint32_t> matter;
	bool some_air = false;
	Vessel *v = nullptr;
	if (s.kind == LineEndKind::Tap) {
		PortState &p = ports_.at(s.id);
		if (p.acc < 1.0f) return false;
		p.acc -= 1.0f;
		p.info.moved++;
		p.info.total++;
		const Material &M = mats_[p.info.port.mat];
		out = air;
		out.mat = p.info.port.mat;
		out.temp = M.spawn_temp;
		out.ess = M.essences;
		out.life = uint8_t(std::min(255, M.lifetime));
		out.seed = uint8_t(96 + (l.travel * 5 + int(next(rng) % 9)) % 64);
		return true;
	}
	if (s.kind == LineEndKind::Valve) {
		v = &vessels_[size_t(s.id)];
		std::vector<uint32_t> gas, powder, empty;
		plug_cells(s.id, *v, matter, gas, powder, empty);
		matter.insert(matter.end(), gas.begin(), gas.end());
		matter.insert(matter.end(), powder.begin(), powder.end());
		some_air = !empty.empty();
		// Liquid at the plug goes first; what gas there is comes as it is mixed with air.
		if (some_air && !only_matter && next(rng) % uint32_t(matter.size() + empty.size()) >= matter.size()) matter.clear();
	} else {
		const int x = int(std::floor(s.x)), y = int(std::floor(s.y));
		const uint8_t r = region_[idx(wrap_x(x), y)];
		for (int j = -1; j <= 1; j++)
			for (int i = -1; i <= 1; i++) {
				if (y + j < 0 || y + j >= h_) continue;
				const size_t c = idx(wrap_x(x + i), y + j);
				if (owner_[c] != 0 || region_[c] != r) continue;
				if (mat_[c] == kEmpty) some_air = true;
				else if (mats_[mat_[c]].moves()) matter.push_back(uint32_t(c));
			}
	}
	if (!matter.empty()) {
		const uint32_t c = matter[next(rng) % matter.size()];
		const bool gas = mats_[mat_[c]].phase == Phase::Gas;
		out = read_cell(c);
		clear_cell(c);
		if (v) {
			// The room it took fills up again: with what air was pressed in here first.
			if (!gas && v->lid.vented < 0.0f) v->lid.vented = std::min(0.0f, v->lid.vented + 1.0f);
			v->pressure_tick = 0;
			v->valve_flow += 1.0f;
		}
		return true;
	}
	if (only_matter || !some_air) return false;
	out = air;
	if (v && v->sealed) {
		const float fizz = std::min(1.0f, v->fizz);
		v->fizz -= fizz;
		v->lid.vented += 1.0f - fizz;
		v->pressure_tick = 0;
		v->valve_flow += 1.0f;
	}
	return true;
}

// Lets a cell out at end e. False if there is no room for it.
bool World::line_give(Line &l, int e, const CellData &d, float speed, uint32_t &rng) {
	LineEndState &s = l.end[e];
	if (s.shut || s.kind == LineEndKind::Tap) return false;
	if (s.kind == LineEndKind::Valve) {
		Vessel &v = vessels_[size_t(s.id)];
		if (d.mat != kEmpty) {
			std::vector<uint32_t> liquid, gas, powder, air;
			plug_cells(s.id, v, liquid, gas, powder, air);
			uint32_t to = kNoCell;
			if (!air.empty()) to = air[next(rng) % air.size()];
			else { // the nearest place in there
				double best = 1e18;
				for (uint32_t c : v.pocket) {
					if (mat_[c] != kEmpty || owner_[c] != 0) continue;
					const double q = std::hypot(wrap_dx(double(c % uint32_t(w_)) - s.x), double(c / uint32_t(w_)) - s.y);
					if (q >= best) continue;
					best = q;
					to = c;
				}
			}
			if (to == kNoCell) return false;
			CellData o = d;
			o.fx = o.fy = 0;
			write_cell(to, o);
			if (std::fabs(d.temp - ambient_temp) > 0.5f)
				chunk_at(int(to % uint32_t(w_)), int(to / uint32_t(w_))).hot_next = true;
		}
		if (v.sealed) v.lid.vented -= 1.0f; // the air in there is pressed together
		v.pressure_tick = 0;
		v.valve_flow -= 1.0f;
		return true;
	}
	const int x = int(std::floor(s.x)), y = int(std::floor(s.y));
	const size_t i = idx(wrap_x(x), y);
	const bool in_room = region_[i] == 0;
	if (in_room && speed > 0.3f) push_air(float(s.x + s.dx * 4.0), float(s.y + s.dy * 4.0), 3.0f, float(s.dx) * speed, float(s.dy) * speed, 0.2f);
	if (d.mat == kEmpty) return true;
	const MatId here = mat_[i];
	const bool open = here == kEmpty || mats_[here].phase == Phase::Gas;
	if (in_room && open) {
		const double spread = (unit(rng) - 0.5) * (s.kind == LineEndKind::Loose ? 0.9 : 0.3);
		const double far = 2.5 + 8.0 * speed + 5.0 * std::max(0.0f, s.over);
		if (throw_cell(d, s.x, s.y, std::atan2(s.dy, s.dx) + spread, std::min(far, 20.0), 0)) return true;
	}
	if (emit_at(x, y, d)) return true;
	return emit_at(x + (next(rng) & 1u ? 1 : -1), y, d);
}

// ------------------------------------------------------------------ flow

// The weight of what lies on a cell, in atm (grains let the water's weight through).
float World::head_over(int x, int y) const {
	const uint8_t r = region_[idx(x, y)];
	float p = 0.0f;
	for (int k = y; k >= 0 && y - k < kMaxDepth; k--) {
		const size_t j = idx(x, k);
		const Material &M = mats_[mat_[j]];
		if (owner_[j] != 0 || region_[j] != r || (M.phase != Phase::Liquid && M.phase != Phase::Powder)) break;
		p += vessel_feel.lines.head * (M.phase == Phase::Powder ? 1000.0f : M.density) / 1000.0f;
	}
	return p;
}

void World::line_flow(int id, Line &l, uint32_t &rng) {
	(void)id;
	const LineFeel &f = vessel_feel.lines;
	const int n = l.slots(), W = kLineBore;
	CellData air{};
	air.temp = ambient_temp;
	auto cell = [&](int i, int k) -> CellData & { return l.cells[size_t(i * W + k)]; };

	// What the ends push with, and how far they are open.
	float limit = 1.0f, most = f.max_speed;
	for (int e = 0; e < 2; e++) {
		LineEndState &s = l.end[e];
		s.shut = false;
		if (s.kind == LineEndKind::Valve) {
			Vessel &v = vessels_[size_t(s.id)];
			s.shut = v.lid.setting <= 0.0f;
			s.over = v.sealed ? v.pressure - 1.0f : 0.0f;
			if (!s.shut) limit = std::min(limit, v.lid.setting);
			std::vector<uint32_t> liquid, gas, powder, empty;
			plug_cells(s.id, v, liquid, gas, powder, empty);
			if (empty.empty() && gas.empty() && !(liquid.empty() && powder.empty())) {
				// What is in it weighs on the valve.
				const uint32_t c = liquid.empty() ? powder[powder.size() / 2] : liquid[liquid.size() / 2];
				s.over += head_over(int(c % uint32_t(w_)), int(c / uint32_t(w_)));
			}
			// On its head it lets air in, or the first few cells out would hold
			// back the rest. Upright, a cooling flask sucks from the line.
			const double down = std::sin(v.pose.a) * v.lid.nx + std::cos(v.pose.a) * v.lid.ny;
			if (!s.shut && v.sealed && down > 0.3 && v.pressure < v.outside) {
				v.lid.vented -= std::min((v.outside - v.pressure) * float(v.pocket.size()), 2.0f * v.lid.setting);
				v.pressure_tick = 0;
			}
		} else if (s.kind == LineEndKind::Tap) {
			PortState &p = ports_.at(s.id);
			const Port &q = p.info.port;
			p.info.moved = 0;
			s.shut = q.rate <= 0.0f || q.mat == kEmpty || q.mat >= mats_.size() || !mats_[q.mat].present;
			s.over = s.shut ? 0.0f : f.tap_pressure;
			p.acc = s.shut ? 0.0f : std::min(p.acc + q.rate, std::max(1.0f, q.rate) + 1.0f);
			if (!s.shut) most = std::min(most, q.rate / float(W));
		} else {
			const int x = wrap_x(int(std::floor(s.x))), y = std::clamp(int(std::floor(s.y)), 0, h_ - 1);
			const size_t i = idx(x, y);
			const uint8_t r = region_[i];
			s.shut = owner_[i] != 0 || (mat_[i] != kEmpty && !mats_[mat_[i]].moves());
			s.over = air_over_near(s.x, s.y, 0) + region_pressure_[r] - 1.0f;
			float wx, wy;
			if (air_wind(x, y, wx, wy)) s.over -= 0.4f * float(wx * s.dx + wy * s.dy); // blown into, as with the bellows
			s.over += head_over(x, y);
		}
	}

	// The weight of slots [a, b), pulling towards end 1, and how thick it is.
	auto weight = [&](int a, int b) {
		double p = 0.0;
		for (int i = a; i < b; i++) {
			const float y0 = i > 0 ? l.sy[size_t(i - 1)] : float(l.end[0].y), y1 = i + 1 < n ? l.sy[size_t(i + 1)] : float(l.end[1].y);
			const float dy = (y1 - y0) * 0.5f;
			for (int k = 0; k < W; k++) {
				const CellData &d = cell(i, k);
				if (d.mat != kEmpty) p += double(mats_[d.mat].density) / 1000.0 * dy / W;
			}
		}
		return float(p) * f.head;
	};
	auto speed_of = [&](float d, int a, int b) {
		if (std::fabs(d) < kDeadBand) return 0.0f;
		float thick = 0.0f;
		for (int i = a; i < b; i++)
			for (int k = 0; k < W; k++) thick += mats_[cell(i, k).mat].viscosity;
		thick /= float(std::max(1, (b - a) * W));
		const float u = f.speed * d / (std::sqrt(std::fabs(d)) + 0.15f) * limit / (1.0f + 8.0f * thick);
		return std::clamp(u, -most, most);
	};
	auto one_way = [&](float u) { return l.one_way != 0 && u * float(l.one_way) < 0.0f ? 0.0f : u; };

	int a = 0, b = n; // the runs at either end: [0, a) and [b, n)
	while (a < n && !line_blocked(l, a)) a++;
	while (b > a && !line_blocked(l, b - 1)) b--;
	float now = 0.0f;
	if (a == n && !l.end[0].shut && !l.end[1].shut) {
		// Nothing in the way: all of it moves.
		const float u = one_way(speed_of(l.end[0].over - l.end[1].over + weight(0, n), 0, n));
		if (u == 0.0f || u * l.acc[0] < 0.0f) l.acc[0] = 0.0f;
		l.acc[0] += u;
		if (std::fabs(l.acc[0]) >= 1.0f) {
			const int dir = u > 0.0f ? 1 : -1;
			const int from = dir > 0 ? 0 : 1, to = 1 - from, out = dir > 0 ? n - 1 : 0, in = dir > 0 ? 0 : n - 1;
			CellData fresh[kLineBore];
			bool room = true;
			// First out, then along, then in.
			for (int k = 0; k < W; k++) {
				CellData &d = cell(out, k);
				if (!line_give(l, to, d, std::fabs(u), rng)) room = false;
				else d = air;
			}
			int got = 0;
			if (room)
				for (int k = 0; k < W; k++) {
					fresh[k] = air;
					got += line_take(l, from, false, fresh[k], rng);
				}
			if (room && got > 0) {
				for (int i = out; i != in; i -= dir) {
					for (int k = 0; k < W; k++) cell(i, k) = cell(i - dir, k);
					l.loose[size_t(i)] = l.loose[size_t(i - dir)];
				}
				// What comes in where the tube was just shaken does not jam there again.
				for (int k = 0; k < W; k++) cell(in, k) = fresh[k];
				// Grains fall behind.
				for (int i = out; i != in; i -= dir) {
					if (l.loose[size_t(i)] > 0) continue;
					const float up = std::max(0.0f, l.sy[size_t(i - dir)] - l.sy[size_t(i)]);
					const float slip = f.slip * (1.0f + 6.0f * l.bend[size_t(i)] + 3.0f * std::min(1.0f, up));
					for (int k = 0; k < W; k++) {
						CellData &d = cell(i, k), &behind = cell(i - dir, k);
						if (mats_[d.mat].phase == Phase::Powder && mats_[behind.mat].phase != Phase::Powder && unit(rng) < slip)
							std::swap(d, behind);
					}
				}
				l.travel += dir;
				now = float(dir);
				l.acc[0] -= float(dir);
			} else {
				l.acc[0] = 0.0f; // it waits
			}
		}
	} else {
		// Shut at the far side: each lane packs up against it, or drains back.
		auto dead_end = [&](int e, int s0, int s1) { // slots [s0, s1); end e is open or shut
			const int len = s1 - s0;
			if (len <= 0 || l.end[e].shut) {
				l.acc[e] = 0.0f;
				return;
			}
			const int in = e == 0 ? s0 : s1 - 1, dir = e == 0 ? 1 : -1; // from the end inwards
			const float w = weight(s0, s1) * float(dir);
			float u = speed_of(l.end[e].over + w, s0, s1);
			if (l.one_way != 0 && u * float(dir * l.one_way) < 0.0f) u = 0.0f;
			if (u == 0.0f || u * l.acc[e] < 0.0f) l.acc[e] = 0.0f;
			l.acc[e] += u;
			if (std::fabs(l.acc[e]) < 1.0f) return;
			l.acc[e] -= u > 0.0f ? 1.0f : -1.0f;
			for (int k = 0; k < W; k++) {
				if (u > 0.0f) {
					int j = len - 1; // the air nearest the clog gives way (it seeps through)
					while (j >= 0 && cell(in + dir * j, k).mat != kEmpty) j--;
					if (j < 0) continue;
					CellData d = air;
					if (!line_take(l, e, true, d, rng)) {
						bool any = false;
						for (int i = 0; i < j; i++) any = any || cell(in + dir * i, k).mat != kEmpty;
						if (!any) continue;
					}
					for (int i = j; i > 0; i--) cell(in + dir * i, k) = cell(in + dir * (i - 1), k);
					cell(in, k) = d;
				} else {
					bool any = false;
					for (int i = 0; i < len; i++) any = any || cell(in + dir * i, k).mat != kEmpty;
					if (!any || !line_give(l, e, cell(in, k), std::fabs(u), rng)) continue;
					for (int i = 0; i + 1 < len; i++) cell(in + dir * i, k) = cell(in + dir * (i + 1), k);
					cell(in + dir * (len - 1), k) = air;
				}
			}
			// Grains in it are pressed on towards the clog.
			for (int i = len - 1; u > 0.0f && i > 0; i--)
				for (int k = 0; k < W; k++) {
					CellData &d = cell(in + dir * i, k), &behind = cell(in + dir * (i - 1), k);
					if (mats_[behind.mat].phase == Phase::Powder && mats_[d.mat].phase != Phase::Powder && unit(rng) < 0.3f)
						std::swap(d, behind);
				}
		};
		dead_end(0, 0, a);
		dead_end(1, a == n ? 0 : b, n);
	}
	l.flow += (now - l.flow) * 0.05f;
	if (std::fabs(l.flow) < 1e-4f) l.flow = 0.0f;

	// The pressure along it.
	const float p0 = l.end[0].over, p1 = l.end[1].over;
	const bool o0 = !l.end[0].shut, o1 = !l.end[1].shut;
	for (int i = 0; i < n; i++) {
		float to = l.over[size_t(i)] * 0.998f; // shut in
		if (a == n) {
			if (o0 && o1) to = p0 + (p1 - p0) * (i + 0.5f) / float(n);
			else if (o0) to = p0;
			else if (o1) to = p1;
		} else if (i < a) {
			if (o0) to = p0;
		} else if (i >= b) {
			if (o1) to = p1;
		}
		l.over[size_t(i)] += (to - l.over[size_t(i)]) * 0.15f;
	}
	// Enough pressure pushes a clog of grains on.
	const float across = a < n ? std::fabs((a > 0 ? l.over[size_t(a - 1)] : p0) - (b < n ? l.over[size_t(b)] : p1)) : 0.0f;
	l.blow = across > f.blow ? l.blow + (across - f.blow) * 0.05f : 0.0f;
	if (l.blow > 1.0f) {
		l.blow = 0.0f;
		for (int i = a; i < b; i++) l.loose[size_t(i)] = uint16_t(kLooseTicks);
	}
}

// ------------------------------------------------------------------ strain and leaks

void World::line_strain(int id, Line &l, uint32_t &rng) {
	const LineFeel &f = vessel_feel.lines;
	const int n = l.slots();
	// Pulled too far.
	const double way = std::hypot(l.end[1].x - l.end[0].x, l.end[1].y - l.end[0].y) / n;
	auto on = [&](int e) { return l.end[e].kind == LineEndKind::Valve || l.end[e].kind == LineEndKind::Tap; };
	if (way > 1.02) {
		int give = -1; // an end that just lies there goes along
		for (int e = 0; e < 2; e++)
			if (l.end[e].kind == LineEndKind::Open && l.end[e].id < 0) give = e;
		if (give >= 0) {
			LineEndState &s = l.end[give];
			const LineEndState &o = l.end[1 - give];
			s.x = o.x + (s.x - o.x) * 1.02 / way;
			s.y = o.y + (s.y - o.y) * 1.02 / way;
		} else {
			for (int e = 0; e < 2; e++)
				if (on(e)) l.end[e].seat = std::max(0.0f, l.end[e].seat - 0.02f * float(way - 1.0));
			if (way > kPullOff) {
				int e = l.end[0].seat <= l.end[1].seat ? 0 : 1;
				if (l.end[e].kind == LineEndKind::Hand) e = 1 - e;
				loosen_line_end(id, l, e, SimEventType::LineOff);
			}
		}
	}
	const int weaker = l.end[1].seat < l.end[0].seat || (l.end[1].seat == l.end[0].seat && (id & 1)) ? 1 : 0;
	for (const int e : { weaker, 1 - weaker }) {
		if (!on(e)) continue;
		LineEndState &s = l.end[e];
		const int at = e == 0 ? 0 : n - 1;
		const float over = l.over[size_t(at)];
		const float share = over / (f.hold * (0.5f + 0.5f * s.seat));
		if (share > kRattle) {
			s.strain += (share - kRattle) * 0.015f + std::max(0.0f, share - 1.0f) * 0.08f;
			s.seat = std::max(0.0f, s.seat - 0.0015f * share);
			if (tick_ % 30 == 0) line_event(SimEventType::LineRattle, s.x, s.y, s.strain, 0);
			if (s.strain >= 1.0f) {
				s.over = over;
				loosen_line_end(id, l, e, SimEventType::LinePop);
				l.end[1 - e].strain *= 0.3f; // it lets the pressure off the other one
				return;
			}
		} else {
			s.strain = std::max(0.0f, s.strain - 0.01f);
		}
		// A loose end lets some of it out.
		if (s.seat >= kLineLeak || over < 0.01f) {
			s.leak = 0.0f;
			continue;
		}
		s.leak += (kLineLeak - s.seat) * (0.15f + 0.6f * std::min(1.0f, over));
		if (s.leak < 1.0f) continue;
		s.leak -= 1.0f;
		CellData *d = nullptr;
		for (int k = 0; k < kLineBore; k++) {
			CellData &c = l.cells[size_t(at * kLineBore + k)];
			if (c.mat != kEmpty && mats_[c.mat].moves()) d = &c;
		}
		line_event(SimEventType::LineLeak, s.x, s.y, over, d ? d->mat : kEmpty);
		if (!d) {
			air_puff(s.x, s.y, 0.2, 0.0, 0.0, 0.0, AirPuffCause::Tool);
			continue;
		}
		const double ang = -1.5707963 + (unit(rng) - 0.5) * 3.0;
		if (throw_cell(*d, s.x, s.y, ang, 3.0 + 4.0 * over, 0)) {
			*d = CellData{};
			d->temp = ambient_temp;
		}
	}
}

void World::update_line(int id, Line &l) {
	uint32_t rng = (uint32_t(tick_) * 0x9E3779B9u ^ uint32_t(id) * 0x85EBCA6Bu) | 1u;
	next(rng);
	for (int e = 0; e < 2; e++)
		if (l.end[e].kind != LineEndKind::Loose && !place_line_end(l, e)) loosen_line_end(id, l, e, SimEventType::LineOff);
	move_rope(l);
	line_chemistry(l, rng);
	line_settle(l, rng);
	line_jams(id, l);
	line_flow(id, l, rng);
	line_strain(id, l, rng);
}

void World::update_lines() {
	for (auto &e : lines_) update_line(e.first, e.second);
}

// ------------------------------------------------------------------ looking

std::vector<int> World::line_ids() const {
	std::vector<int> out;
	for (const auto &e : lines_) out.push_back(e.first);
	return out;
}

MatId World::line_cell(int line, int slot, int lane) const {
	const auto it = lines_.find(line);
	if (it == lines_.end() || slot < 0 || slot >= it->second.slots() || lane < 0 || lane >= kLineBore) return kEmpty;
	return it->second.cells[size_t(slot * kLineBore + lane)].mat;
}

int World::line_contents(int line, MatId m) const {
	const auto it = lines_.find(line);
	if (it == lines_.end()) return 0;
	return int(std::count_if(it->second.cells.begin(), it->second.cells.end(),
			[&](const CellData &d) { return m == kNoMat ? d.mat != kEmpty : d.mat == m; }));
}

bool World::line_info(int line, LineInfo &out) const {
	const auto it = lines_.find(line);
	if (it == lines_.end()) return false;
	const Line &l = it->second;
	const int n = l.slots();
	out = LineInfo{};
	for (int e = 0; e < 2; e++) {
		const LineEndState &s = l.end[e];
		LineEndInfo &o = out.end[e];
		o.at.kind = s.kind;
		o.at.id = s.id;
		o.at.x = float(s.x - std::floor(s.x / w_) * w_);
		o.at.y = float(s.y);
		o.dx = float(s.dx);
		o.dy = float(s.dy);
		o.over = l.over[size_t(e == 0 ? 0 : n - 1)];
		o.seat = s.seat;
		o.strain = s.strain;
		o.shut = s.shut;
		o.leaking = (s.kind == LineEndKind::Valve || s.kind == LineEndKind::Tap) && s.seat < kLineLeak && o.over >= 0.01f;
	}
	out.length = n;
	out.flow = l.flow * kLineBore;
	out.one_way = l.one_way;
	out.slack = l.slack > 0.0f ? l.slack : vessel_feel.lines.slack;
	out.filled = line_contents(line);
	int a = 0;
	while (a < n && !line_blocked(l, a)) a++;
	if (a == n) return true;
	int b = a;
	while (b < n && line_blocked(l, b)) {
		for (int k = 0; k < kLineBore; k++) {
			const MatId m = l.cells[size_t(b * kLineBore + k)].mat;
			const Phase p = mats_[m].phase;
			if (p == Phase::Solid) out.clog_frozen = true;
			if (out.clog_mat == kEmpty && (p == Phase::Solid || p == Phase::Powder)) out.clog_mat = m;
		}
		b++;
	}
	out.clog = (a + b) / 2;
	out.clog_length = b - a;
	out.clog_x = l.sx[size_t(out.clog)] - std::floor(l.sx[size_t(out.clog)] / float(w_)) * float(w_);
	out.clog_y = l.sy[size_t(out.clog)];
	out.clog_over = std::max(a > 0 ? l.over[size_t(a - 1)] : l.end[0].over, b < n ? l.over[size_t(b)] : l.end[1].over);
	return true;
}

int World::line_at(float x, float y, float reach, int &slot) const {
	int best = 0;
	double near = reach;
	for (const auto &e : lines_)
		for (int i = 0; i < e.second.slots(); i++) {
			const double d = std::hypot(wrap_dx(e.second.sx[size_t(i)] - x), e.second.sy[size_t(i)] - y);
			if (d >= near) continue;
			near = d;
			best = e.first;
			slot = i;
		}
	return best;
}

bool World::write_line_data(int x0, int y0, int w, int h, uint8_t *cells, uint8_t *essences, uint8_t *tubes, int only) const {
	if (w <= 0 || h <= 0) return false;
	struct Hit {
		float d = 1e9f, side = 0;
		int slot = 0;
	};
	std::vector<Hit> hit;
	std::vector<int> touched;
	bool drawn = false;
	for (const auto &entry : lines_) {
		const Line &l = entry.second;
		if (only > 0 && entry.first != only) continue;
		const int n = l.slots();
		// How far it swells: with the pressure in it, most just behind a clog.
		std::vector<float> wide(static_cast<size_t>(n));
		for (int i = 0; i < n; i++)
			wide[size_t(i)] = std::clamp(l.over[size_t(i)] / vessel_feel.lines.hold, 0.0f, 1.0f) * 1.1f;
		for (int i = 0; i < n; i++) {
			if (!line_blocked(l, i)) continue;
			for (int j = std::max(0, i - 2); j <= std::min(n - 1, i + 2); j++) // a lump, whatever the pressure
				wide[size_t(j)] = std::max(wide[size_t(j)], 1.0f - 0.35f * float(std::abs(j - i)));
			for (const int dir : { -1, 1 })
				for (int k = 0, j = i; k < 9 && j >= 0 && j < n; k++, j += dir) {
					if (k > 0 && line_blocked(l, j)) break;
					const int side = std::clamp(j + dir, 0, n - 1);
					if (l.over[size_t(side)] > 0.08f && (k > 0 || !line_blocked(l, side)))
						wide[size_t(j)] = std::max(wide[size_t(j)], 1.4f * (1.0f - float(k) / 9.0f));
				}
		}
		auto put = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
			if (y < y0 || y >= y0 + h) return;
			for (int vx = wrap_x(x - x0); vx < w; vx += w_) {
				uint8_t *t = tubes + (size_t(y - y0) * size_t(w) + size_t(vx)) * 4;
				t[0] = r;
				t[1] = g;
				t[2] = b;
				t[3] = a;
				drawn = true;
			}
		};
		// The nearest point of the tube for every cell around it.
		touched.clear();
		if (hit.empty()) hit.resize(size_t(w) * size_t(h));
		const size_t nodes = l.x.size();
		for (size_t k = 0; k + 1 < nodes; k++) {
			const double ax = l.x[k], ay = l.y[k], dx = l.x[k + 1] - ax, dy = l.y[k + 1] - ay;
			const double q = std::max(1e-9, dx * dx + dy * dy), len = std::sqrt(q);
			const int xa = int(std::floor(std::min(ax, ax + dx) - 5)), xb = int(std::ceil(std::max(ax, ax + dx) + 5));
			const int ya = std::max(y0, int(std::floor(std::min(ay, ay + dy) - 5)));
			const int yb = std::min(y0 + h - 1, int(std::ceil(std::max(ay, ay + dy) + 5)));
			for (int y = ya; y <= yb; y++)
				for (int x = xa; x <= xb; x++) {
					const int vx = wrap_x(x - x0);
					if (vx >= w) continue;
					const double px = x + 0.5 - ax, py = y + 0.5 - ay;
					double t = (px * dx + py * dy) / q;
					if ((k == 0 && t < 0.0) || (k + 2 == nodes && t > 1.0)) continue; // square ends
					t = std::clamp(t, 0.0, 1.0);
					const float d = float(std::hypot(px - t * dx, py - t * dy));
					if (d > 4.0f) continue;
					const int at = (y - y0) * w + vx;
					Hit &c = hit[size_t(at)];
					if (c.d > 1e8f) touched.push_back(at);
					if (d >= c.d) continue;
					c.d = d;
					c.side = float((dx * py - dy * px) / len);
					c.slot = std::clamp(int((double(k) + t) / double(nodes - 1) * n), 0, n - 1);
				}
		}
		for (const int at : touched) {
			const Hit c = hit[size_t(at)];
			hit[size_t(at)] = Hit{};
			const size_t i = size_t(c.slot);
			const CellData &d = l.cells[i * kLineBore + (c.side >= 0.0f ? 1 : 0)];
			const float r = 1.0f + wide[i];
			if (c.d > r + 1.0f) continue;
			drawn = true;
			uint8_t *t = tubes + size_t(at) * 4;
			const float hot = std::clamp(l.over[i] / vessel_feel.lines.hold, 0.0f, 1.0f);
			if (c.d > r) { // the wall: pale glass, red the more it has to hold
				const bool lit = c.side < 0.0f;
				t[0] = uint8_t((lit ? 190 : 140) + hot * 60);
				t[1] = uint8_t((lit ? 215 : 170) * (1.0f - 0.65f * hot));
				t[2] = uint8_t((lit ? 225 : 185) * (1.0f - 0.75f * hot));
				t[3] = 215;
				if (hot < 0.5f && line_blocked(l, int(i))) { // strained over a clog: rust, or frosted
					const bool frost = d.temp < 5.0f && !l.jam[i];
					t[0] = uint8_t(frost ? 225 : lit ? 225 : 165);
					t[1] = uint8_t(frost ? 240 : lit ? 105 : 60);
					t[2] = uint8_t(frost ? 255 : lit ? 40 : 25);
					t[3] = 255;
				}
				std::fill_n(cells + size_t(at) * 4, 4, uint8_t(0));
				std::fill_n(essences + size_t(at) * 4, 4, uint8_t(0));
				continue;
			}
			uint8_t *o = cells + size_t(at) * 4;
			o[0] = uint8_t(d.mat & 0xFF);
			o[1] = uint8_t(d.mat >> 8);
			o[2] = d.seed;
			o[3] = uint8_t(std::clamp((d.temp + 50.0f) * (255.0f / 1550.0f), 0.0f, 255.0f));
			std::copy(d.ess.begin(), d.ess.end(), essences + size_t(at) * 4);
			// Bands drift along with whatever moves, so that clear gas shows too.
			const bool thin = d.mat == kEmpty || mats_[d.mat].phase == Phase::Gas;
			const bool band = std::fabs(l.flow) > 0.02f && ((int64_t(c.slot) - l.travel) % 12 + 12) % 12 < 3;
			if (band) {
				t[0] = 225;
				t[1] = 240;
				t[2] = 255;
				t[3] = thin ? 105 : 50;
			} else {
				t[0] = 14;
				t[1] = 18;
				t[2] = 24;
				t[3] = d.mat == kEmpty ? 120 : thin ? 40 : 0;
			}
		}
		// Brass at both ends (askew and off its seat when loose, shaking under strain)...
		for (int e = 0; e < 2; e++) {
			const LineEndState &s = l.end[e];
			const bool on = s.kind == LineEndKind::Valve || s.kind == LineEndKind::Tap;
			double x = s.x, y = s.y, dx = s.dx, dy = s.dy;
			if (on) {
				const double off = (1.0 - s.seat) * 3.0;
				x -= dx * off;
				y -= dy * off;
				if (s.strain > 0.05f) {
					const uint32_t j = uint32_t(tick_ / 3) * 2654435761u >> 28;
					x += (j & 1u ? 1.0 : -1.0) * (s.strain > 0.5f ? 1.0 : 0.6);
					y += (j & 2u ? 1.0 : -1.0) * (s.strain > 0.5f ? 1.0 : 0.6);
				}
				if (s.seat < kLineLeak) {
					const double c = std::cos(0.45), q = std::sin(0.45), k = dx;
					dx = c * dx - q * dy;
					dy = q * k + c * dy;
				}
			}
			const double from = -3.0, to = s.kind == LineEndKind::Valve ? kValveSide - 1.0 : 0.5;
			const double r0 = 2.6, r1 = 1.2; // a collar, and a spigot into the valve
			for (int j = -7; j <= 7; j++)
				for (int i = -7; i <= 7; i++) {
					const double px = std::floor(x) + i + 0.5 - x, py = std::floor(y) + j + 0.5 - y;
					const double t = px * dx + py * dy, side = dx * py - dy * px;
					if (t < from || t > to || std::fabs(side) > (t < 0.5 ? r0 : r1)) continue;
					const bool lit = side < -0.6 * (t < 0.5 ? r0 : r1);
					put(int(std::floor(x)) + i, int(std::floor(y)) + j, lit ? 236 : 184, lit ? 200 : 134, lit ? 120 : 58, 255);
				}
		}
		// ... and an arrow for a one-way valve in the middle.
		if (l.one_way != 0) {
			const int m = n / 2;
			double dx = l.sx[size_t(std::min(m + 3, n - 1))] - l.sx[size_t(std::max(0, m - 3))];
			double dy = l.sy[size_t(std::min(m + 3, n - 1))] - l.sy[size_t(std::max(0, m - 3))];
			const double d = std::max(1e-6, std::hypot(dx, dy)) * l.one_way;
			dx /= d;
			dy /= d;
			const double x = l.sx[size_t(m)], y = l.sy[size_t(m)];
			for (int j = -7; j <= 7; j++)
				for (int i = -7; i <= 7; i++) {
					const double px = std::floor(x) + i + 0.5 - x, py = std::floor(y) + j + 0.5 - y;
					const double t = px * dx + py * dy, side = std::fabs(dx * py - dy * px);
					if (t < -4.0 || t > 4.0 || side > 4.0) continue;
					const bool arrow = side <= (4.0 - t) * 0.42 && t > -3.0;
					put(int(std::floor(x)) + i, int(std::floor(y)) + j, arrow ? 255 : 120, arrow ? 226 : 82, arrow ? 140 : 34, 255);
				}
		}
	}
	return drawn;
}

} // namespace alx
