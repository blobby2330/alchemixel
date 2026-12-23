// The working parts of the workshop as the simulation sees them: lids with a
// valve in them, the ports of taps and drains, and what shut doors cover. See
// the notes on lids, ports and covers in alx/world.h.
#include "alx/world.h"

#include <algorithm>
#include <cmath>

namespace alx {

namespace {

constexpr float kValveCells = 4.0f;  // cells per tick through a fully open valve at 1 atm of difference
constexpr float kValveDrip = 0.6f;   // ... of liquid running out of it under its own weight
constexpr float kAirShare = 0.25f;   // of the pressure difference a fully open valve evens out in a tick, at most

} // namespace

// ------------------------------------------------------------------ lids

bool World::lid_cell(const Vessel &v, uint32_t &cell) const {
	if (v.shape.fused.empty()) return false;
	for (size_t k = 0; k < v.wall_cells.size(); k++) {
		const uint32_t p = v.wall_local[k];
		if (!v.shape.is_fused(p) || std::find(v.lid.px.begin(), v.lid.px.end(), p) == v.lid.px.end()) continue;
		cell = v.wall_cells[k];
		return true;
	}
	return false;
}

bool World::set_lid(int id, LidKind kind, MatId m) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return false;
	Vessel &v = vessels_[size_t(id)];
	if (!v.stamped) restamp_vessel(id, v);
	SimEvent e;
	e.tick = tick_;
	e.type = SimEventType::Lid;
	e.vessel = id;
	e.x = float(v.pose.x);
	e.y = float(v.pose.y);
	e.value = float(kind);
	if (kind != LidKind::None && (m == kEmpty || m >= mats_.size() || mats_[m].phase != Phase::Solid)) return false;

	// Off with the old one: the lid it was given, or any stopper in its neck.
	uint32_t cell = 0;
	bool off = false;
	if (v.lid.kind != LidKind::None && lid_cell(v, cell)) off = true;
	else if (v.sealed && v.stopper_mat != kEmpty && mat_[v.weak_stopper] == v.stopper_mat) {
		cell = v.weak_stopper;
		off = true;
	}
	if (off) {
		e.data = mat_[cell];
		open_stopper(id, cell, false);
		v.lid = VesselLid{};
	}
	if (kind == LidKind::None) {
		if (off) events_.push(e);
		return off;
	}

	// The mouth's outer edge and which way it faces.
	const VesselShape &s = v.shape;
	double mx = 0, my = 0, nx = 0, ny = 0;
	int n = 0;
	for (int y = 0; y < s.h; y++)
		for (int x = 0; x < s.w; x++) {
			if (s.at(x, y) != kVesselInside) continue;
			int ox = 0, oy = 0;
			for (const auto &d : { std::pair<int, int>{ 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } })
				if (s.at(x + d.first, y + d.second) == kVesselNone) {
					ox += d.first;
					oy += d.second;
				}
			if (ox == 0 && oy == 0) continue;
			mx += x + 0.5 + 0.5 * ox;
			my += y + 0.5 + 0.5 * oy;
			nx += ox;
			ny += oy;
			n++;
		}
	if (n == 0) return false;
	const std::vector<uint8_t> before = s.fused;
	if (stopper_vessel(id, m, 3) == 0) return false;
	VesselLid l;
	l.kind = kind;
	l.x = float(mx / n);
	l.y = float(my / n);
	const double len = std::hypot(nx, ny);
	if (len > 1e-6) {
		l.nx = float(nx / len);
		l.ny = float(ny / len);
	}
	for (size_t p = 0; p < s.fused.size(); p++)
		if (s.fused[p] && (before.empty() || !before[p])) l.px.push_back(uint32_t(p));
	v.lid = std::move(l);
	v.valve_acc = 0.0f;
	e.data = m;
	events_.push(e);
	return true;
}

void World::set_valve(int id, float setting) {
	if (id < 0 || size_t(id) >= vessels_.size() || !vessels_[size_t(id)].alive) return;
	Vessel &v = vessels_[size_t(id)];
	if (v.lid.kind != LidKind::Valve) return;
	v.lid.setting = std::clamp(setting, 0.0f, 1.0f);
	v.pressure_tick = 0; // measure it again, even at rest
}

void World::plug_cells(int id, const Vessel &v, std::vector<uint32_t> &liquid, std::vector<uint32_t> &gas,
		std::vector<uint32_t> &powder, std::vector<uint32_t> &air) {
	const uint8_t me = uint8_t(id + 1);
	const VesselLid &l = v.lid;
	const int mark = new_bfs_mark();
	for (size_t k = 0; k < v.wall_cells.size(); k++) {
		if (!v.shape.is_fused(v.wall_local[k]) ||
				std::find(l.px.begin(), l.px.end(), v.wall_local[k]) == l.px.end()) continue;
		const int x = int(v.wall_cells[k] % uint32_t(w_)), y = int(v.wall_cells[k] / uint32_t(w_));
		for (int j = -1; j <= 1; j++)
			for (int i = -1; i <= 1; i++) {
				if (y + j < 0 || y + j >= h_) continue;
				const size_t c = idx(wrap_x(x + i), y + j);
				if (bfs_seen_[c] == mark || region_[c] != me || owner_[c] != 0) continue;
				bfs_seen_[c] = mark;
				if (mat_[c] == kEmpty) air.push_back(uint32_t(c));
				else if (mats_[mat_[c]].phase == Phase::Gas) gas.push_back(uint32_t(c));
				else if (mats_[mat_[c]].phase == Phase::Liquid) liquid.push_back(uint32_t(c));
				else if (mats_[mat_[c]].phase == Phase::Powder) powder.push_back(uint32_t(c));
			}
	}
}

// One tick of an open valve. Gas and liquid touching the plug inside go out
// through it as cells; the air in there is not made of cells, so what goes
// out is kept as `vented`, and comes back in when the pressure falls.
void World::run_valve(int id, Vessel &v) {
	if (v.lid.kind != LidKind::Valve || v.lid.setting <= 0.0f || v.pocket.empty()) return;
	if (line_on(LineEndKind::Valve, id)) return; // it goes into the line (lines.cpp)
	const uint8_t me = uint8_t(id + 1);
	const VesselLid &l = v.lid;
	double ox, oy;
	vessel_local_to_world(v.shape, v.stamped_pose.x, v.stamped_pose.y, v.stamped_pose.a, l.x, l.y, ox, oy);
	const double ca = std::cos(v.stamped_pose.a), sa = std::sin(v.stamped_pose.a);
	const double dx = ca * l.nx - sa * l.ny, dy = sa * l.nx + ca * l.ny;

	std::vector<uint32_t> liquid, gas, powder, air_cells;
	plug_cells(id, v, liquid, gas, powder, air_cells);
	const bool air = !air_cells.empty();
	// Whether the outside end is free.
	const int ex = int(std::floor(ox + dx * 0.6)), ey = int(std::floor(oy + dy * 0.6));
	if (ey < 0 || ey >= h_) return;
	const MatId out = mat_[idx(wrap_x(ex), ey)];
	const bool clear = out == kEmpty || mats_[out].phase == Phase::Gas;

	const float over = v.pressure - v.outside;
	const double g = std::hypot(double(v.qx), double(v.qy));
	const double down = g > 1e-9 ? (dx * v.qx + dy * v.qy) / g : 0.0;
	const float drive = kValveCells * l.setting * std::sqrt(std::max(0.0f, over));
	float want = drive;
	if (!liquid.empty() && down > 0.1) want += kValveDrip * l.setting * float(down);
	v.valve_acc = std::min(v.valve_acc + want, 8.0f);
	uint32_t seed = uint32_t(tick_) * 0x9E3779B9u ^ uint32_t(id) * 0x85EBCA6Bu;
	const double base = std::atan2(dy, dx);
	const double reach = 3.0 + 8.0 * std::sqrt(std::max(0.0f, over));
	auto send = [&](std::vector<uint32_t> &from) {
		while (v.valve_acc >= 1.0f && !from.empty()) {
			seed = seed * 1664525u + 1013904223u;
			const size_t pick = size_t(seed >> 8) % from.size();
			const uint32_t c = from[pick];
			const double spread = (double((seed >> 12) & 0xFFFu) / 4095.0 - 0.5) * 0.5;
			if (!throw_cell(read_cell(c), ox, oy, base + spread, reach, me)) return;
			clear_cell(c);
			from[pick] = from.back();
			from.pop_back();
			v.valve_acc -= 1.0f;
			v.valve_flow += 1.0f;
		}
	};
	if (over > 0.005f) send(gas);
	if (over > 0.05f || down > 0.1) send(liquid);
	if (liquid.empty() && gas.empty() && !air) v.valve_acc = 0.0f;

	// Air, either way. Never past even, or it would ring.
	if (air && clear && std::fabs(over) > 0.0005f) {
		const float room = float(v.pocket.size());
		const float even = over * room * kAirShare * l.setting;
		float q = std::clamp(even, -drive - 4.0f * l.setting, drive + 0.05f);
		if (q > 0.0f) {
			const float f = std::min(q, v.fizz); // the fizz in it goes first
			v.fizz -= f;
			v.lid.vented += q - f;
		} else {
			v.lid.vented += q;
		}
		v.valve_flow += q;
	}
	if (v.valve_flow > 0.0f) {
		v.pressure_tick = 0;
		if (over > 0.05f && clear) { // the jet stirs the room
			const float speed = std::min(2.0f * std::sqrt(over), 3.0f) * l.setting;
			push_air(float(ox + dx * 5.0), float(oy + dy * 5.0), 4.0f, float(dx * speed), float(dy * speed), 0.4f);
		}
	}
}

// ------------------------------------------------------------------ ports

int World::add_port(const Port &p) {
	const int h = next_port_++;
	PortState s;
	s.info.port = p;
	s.info.port.x = wrap_x(p.x);
	s.info.port.w = std::clamp(p.w, 1, w_);
	s.info.port.h = std::max(1, p.h);
	s.info.port.rate = std::max(0.0f, p.rate);
	ports_[h] = s;
	return h;
}

void World::set_port_rate(int port, float rate) {
	const auto it = ports_.find(port);
	if (it != ports_.end()) it->second.info.port.rate = std::max(0.0f, rate);
}

bool World::port_info(int port, PortInfo &out) const {
	const auto it = ports_.find(port);
	if (it == ports_.end()) return false;
	out = it->second.info;
	return true;
}

void World::update_ports() {
	for (auto &e : ports_) {
		PortState &s = e.second;
		const Port &p = s.info.port;
		if (line_on(LineEndKind::Tap, e.first)) continue; // it runs into the line (lines.cpp)
		s.info.moved = 0;
		if (p.rate <= 0.0f) {
			s.acc = 0.0f;
			continue;
		}
		// What cannot get in or out now does not wait for later.
		s.acc = std::min(s.acc + p.rate, std::max(1.0f, p.rate) + 1.0f);
		const bool known = p.mat != kEmpty && p.mat < mats_.size() && mats_[p.mat].present;
		if (!p.drain && !known) continue;
		// A drain takes from the bottom up, a tap fills from the top down.
		// The side they start on changes, or a slow one would favor it.
		for (int k = 0; k < p.h && s.acc >= 1.0f; k++) {
			const int y = p.drain ? p.y + p.h - 1 - k : p.y + k;
			if (y < 0 || y >= h_) continue;
			const int first = int(tick_ % uint64_t(p.w));
			for (int j = 0; j < p.w && s.acc >= 1.0f; j++) {
				const int x = wrap_x(p.x + (first + j) % p.w);
				const size_t i = idx(x, y);
				if (owner_[i] != 0) continue;
				if (p.drain) {
					const Phase ph = mats_[mat_[i]].phase;
					if (mat_[i] == kEmpty || (ph != Phase::Liquid && ph != Phase::Powder)) continue;
					clear_cell(i);
				} else {
					if (mat_[i] != kEmpty) continue;
					const float t = mats_[p.mat].spawn_temp;
					init_cell(i, p.mat, t);
					wake(x, y);
					if (std::fabs(t - ambient_temp) > 0.5f) chunk_at(x, y).hot_next = true;
				}
				s.acc -= 1.0f;
				s.info.moved++;
				s.info.total++;
			}
		}
	}
}

// ------------------------------------------------------------------ covers

bool World::covered(int x, int y) const {
	for (const Cover &c : covers_)
		if (y >= c.y && y < c.y + c.h && wrap_x(x - c.x) < c.w) return true;
	return false;
}

} // namespace alx
