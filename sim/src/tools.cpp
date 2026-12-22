// Tools: a held body grinds, crumbles, squeezes and crushes what it works
// against. See World's tool notes in world.h.
#include "alx/world.h"
#include "physics.h"

#include <algorithm>
#include <cmath>

namespace alx {

namespace {

inline uint32_t hash32t(uint32_t x) {
	x ^= x >> 16;
	x *= 0x7FEB352Du;
	x ^= x >> 15;
	x *= 0x846CA68Bu;
	x ^= x >> 16;
	return x;
}

// Contact offsets: the 8 neighbours, then straight out up to three cells
// and diagonally two. Box2D keeps bodies' rounded colliders apart, so the
// walls of two touching bodies are often one or two empty cells apart in the
// grid; the cells in between must be empty for a farther one to count.
constexpr int kReach[20][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 },
	{ 2, 0 }, { -2, 0 }, { 0, 2 }, { 0, -2 }, { 2, 2 }, { -2, 2 }, { 2, -2 }, { -2, -2 },
	{ 3, 0 }, { -3, 0 }, { 0, 3 }, { 0, -3 } };

} // namespace

void World::update_tools() {
	std::vector<std::pair<int, std::pair<float, float>>> crush; // bodies to crack, and where
	for (size_t k = 0; k < vessels_.size(); k++) {
		Vessel &v = vessels_[k];
		if (!v.alive) continue;
		if (!v.held || !v.stamped) {
			v.push = 0.0f;
			v.grinding = 0.0f;
			continue;
		}
		work_with_tool(int(k), v, crush);
	}
	for (const auto &c : crush) {
		const Vessel &t = vessels_[size_t(c.first)];
		if (!t.alive) continue;
		shatter_vessel(c.first, c.second.first, c.second.second, 0.3, WallLossCause::Grind, 0.0f);
	}
}

void World::work_with_tool(int id, Vessel &v, std::vector<std::pair<int, std::pair<float, float>>> &crush) {
	const VesselFeel &f = vessel_feel;
	const uint8_t me = uint8_t(id + 1);
	// The push: the hand is ahead of the grab point when something holds
	// the body back.
	double gx, gy;
	vessel_local_to_world(v.shape, v.pose.x, v.pose.y, v.pose.a, v.grab_lx, v.grab_ly, gx, gy);
	const double stretch = std::hypot(wrap_dx(v.tx - gx), v.ty - gy);
	const float push = float(std::clamp((stretch - 0.75) / double(f.push_reach), 0.0, 1.5));
	v.push = push;
	v.grinding = 0.0f;
	if (f.grind_rate <= 0.0f && f.squeeze_rate <= 0.0f && f.crush_press <= 0.0f) return;

	const b2BodyId body = b2LoadBodyId(v.body);
	const int mark = new_bfs_mark();
	uint32_t rng = hash32t(uint32_t(tick_) * 0x9E3779B9u ^ uint32_t(id + 1) * 0x85EBCA6Bu);
	auto rand01 = [&]() {
		rng = hash32t(rng + 0x6D2B79F5u);
		return float(rng >> 8) * (1.0f / 16777216.0f);
	};
	int ground = 0, squeezed = 0;
	MatId ground_mat = kEmpty, juice_mat = kEmpty;
	float ground_x = 0, ground_y = 0;
	std::vector<uint32_t> walls = v.wall_cells; // changing cells may not touch our own list, but be safe

	for (size_t k = 0; k < walls.size(); k++) {
		const uint32_t i = walls[k];
		if (owner_[i] != me) continue;
		const MatId tm = mat_[i];
		if (tm == kEmpty) continue;
		const float ht = mats_[tm].hardness;
		const int x = int(i % size_t(w_)), y = int(i / size_t(w_));
		for (const auto &o : kReach) {
			const int ny = y + o[1];
			if (ny < 0 || ny >= h_) continue;
			const int nx = wrap_x(x + o[0]);
			const size_t j = idx(nx, ny);
			if (bfs_seen_[j] == mark) continue;
			const MatId m = mat_[j];
			if (m == kEmpty || owner_[j] == me || region_[j] == me) continue;
			// Farther ones count only across empty cells (not through a wall).
			const int steps = std::max(std::abs(o[0]), std::abs(o[1]));
			bool clear = true;
			for (int q = 1; q < steps && clear; q++) {
				const int qy = y + o[1] * q / steps;
				clear = mat_[idx(wrap_x(x + o[0] * q / steps), qy)] == kEmpty;
			}
			if (!clear) continue;
			const Material &M = mats_[m];
			const uint8_t other = owner_[j];
			// Loose cells: only powders with grind_into, and anything that
			// squeezes. Unowned solids are the room itself (the bench, the
			// floor): left alone.
			if (other == 0 && M.phase != Phase::Powder) continue;
			if (M.phase != Phase::Solid && M.phase != Phase::Powder) continue;
			Vessel *ov = other != 0 && size_t(other - 1) < vessels_.size() ? &vessels_[size_t(other - 1)] : nullptr;
			if (ov && !ov->alive) ov = nullptr;
			// Containers (bodies with an inside: the mortar, a beaker) do not
			// wear down; they only crack. Lumps, logs and loose powders do.
			const bool lump = ov == nullptr || ov->shape.inside_count == 0;
			const bool grinds = lump && (M.grind_into != kNoMat || (other != 0 && M.phase == Phase::Powder));
			const bool squeezes = lump && M.squeeze_into != kNoMat;
			bool crushes = ov && M.shatter_speed > 0.0f && f.crush_press > 0.0f && ov->wall_mat == m &&
					push >= f.crush_press * 0.5f;
			if (crushes && !ov->shape.fused.empty()) {
				// Not a cork or a lump fused into it: the vessel's own wall.
				for (size_t q = 0; q < ov->wall_cells.size(); q++)
					if (ov->wall_cells[q] == j) {
						crushes = !ov->shape.is_fused(ov->wall_local[q]);
						break;
					}
			}
			if (!grinds && !squeezes && !crushes) continue;
			bfs_seen_[j] = mark;
			if (ht < M.hardness) continue; // softer than what it works on: it slides off
			const float hard = std::min(1.5f, (ht + 0.5f) / (M.hardness + 0.5f));
			const float soft = 1.0f / (0.5f + 0.25f * M.hardness);
			// How fast the tool rubs past it.
			const b2Pos at{ float(x + 0.5), float(y + 0.5) };
			b2Vec2 rv = b2Body_GetWorldPointVelocity(body, at);
			if (ov) {
				const b2Vec2 ovv = b2Body_GetWorldPointVelocity(b2LoadBodyId(ov->body), at);
				rv.x -= ovv.x;
				rv.y -= ovv.y;
			}
			const float rub = std::min(3.0f, std::hypot(rv.x, rv.y) / kTicksPerSecond);

			if (crushes && push * hard >= f.crush_press) {
				crush.push_back({ int(other - 1), { float(nx) + 0.5f, float(ny) + 0.5f } });
				continue;
			}
			if (squeezes && push > 0.15f && rand01() < f.squeeze_rate * push * (1.0f + 0.3f * rub) * soft) {
				// The juice needs somewhere to go: the nearest empty cell
				// within two (not inside our own body).
				size_t room = SIZE_MAX;
				for (int r = 1; r <= 2 && room == SIZE_MAX; r++)
					for (int dy = r; dy >= -r && room == SIZE_MAX; dy--)
						for (int dx = -r; dx <= r; dx++) {
							const int qy = ny + dy;
							if (qy < 0 || qy >= h_) continue;
							const size_t q = idx(wrap_x(nx + dx), qy);
							if (mat_[q] == kEmpty && owner_[q] == 0 && region_[q] != me) {
								room = q;
								break;
							}
						}
				if (room != SIZE_MAX) {
					const float t = temp_[j];
					init_cell(room, M.squeeze_into, t);
					wake(int(room % size_t(w_)), int(room / size_t(w_)));
					change_material(nx, ny, M.squeeze_left != kNoMat ? M.squeeze_left : M.squeeze_into, WallLossCause::Grind);
					squeezed++;
					juice_mat = M.squeeze_into;
					ground_x = float(nx) + 0.5f;
					ground_y = float(ny) + 0.5f;
					continue;
				}
			}
			// Pressing squeezes what squeezes; only rubbing grinds it.
			const float work = rub + (squeezes ? 0.0f : 2.0f * push);
			if (grinds && rand01() < f.grind_rate * work * hard * hard * soft) {
				// A solid crumbles into its grind_into; a powder pixel of a
				// body just comes loose; a loose powder is ground finer.
				const MatId into = M.grind_into != kNoMat ? M.grind_into : m;
				change_material(nx, ny, into, WallLossCause::Grind);
				ground++;
				ground_mat = m;
				ground_x = float(nx) + 0.5f;
				ground_y = float(ny) + 0.5f;
			}
		}
	}
	v.grinding = float(ground + squeezed);
	if (ground > 0) {
		SimEvent e;
		e.tick = tick_;
		e.type = SimEventType::Grind;
		e.vessel = id;
		e.x = ground_x;
		e.y = ground_y;
		e.value = float(ground);
		e.data = ground_mat;
		events_.push(e);
	}
	if (squeezed > 0) {
		SimEvent e;
		e.tick = tick_;
		e.type = SimEventType::Squeeze;
		e.vessel = id;
		e.x = ground_x;
		e.y = ground_y;
		e.value = float(squeezed);
		e.data = juice_mat;
		events_.push(e);
	}
}

} // namespace alx
