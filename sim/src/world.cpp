#include "alx/world.h"
#include "physics.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace alx {

namespace {

inline uint32_t hash32(uint32_t x) {
	x ^= x >> 16; x *= 0x7feb352dU;
	x ^= x >> 15; x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

inline uint32_t next_rand(uint32_t &s) { // xorshift32
	s ^= s << 13; s ^= s >> 17; s ^= s << 5;
	return s;
}

inline float rand01(uint32_t &s) { return float(next_rand(s) >> 8) * (1.0f / 16777216.0f); }

inline void atomic_min(std::atomic<int> &a, int v) {
	int cur = a.load(std::memory_order_relaxed);
	while (v < cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}
inline void atomic_max(std::atomic<int> &a, int v) {
	int cur = a.load(std::memory_order_relaxed);
	while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}

// Chance per tick that a heavier fluid cell swaps down through a lighter one.
// The relative difference (0..1) is scaled so that oil on water (15%) still
// separates in a second or two, and very different fluids swap every tick.
inline float buoyancy_chance(float heavy, float light) {
	float rel = (heavy - light) / std::max(heavy, 1e-3f);
	return std::clamp(0.05f + 1.6f * rel, 0.05f, 1.0f);
}

// Smooth value noise in 0..255, wrapping in x with period w (a multiple of 8).
inline float lattice(int lx, int ly, int period) {
	lx %= period;
	if (lx < 0) lx += period;
	return float(hash32(uint32_t(lx) * 73856093u ^ uint32_t(ly) * 19349663u) & 0xFFFF) / 65535.0f;
}
inline float value_noise(int x, int y, int cell, int w) {
	int lx = x / cell, ly = y / cell;
	float fx = float(x % cell) / float(cell), fy = float(y % cell) / float(cell);
	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);
	int period = w / cell;
	float a = lattice(lx, ly, period), b = lattice(lx + 1, ly, period);
	float c = lattice(lx, ly + 1, period), d = lattice(lx + 1, ly + 1, period);
	return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
}
inline uint8_t seed_noise(int x, int y, int w) {
	float v = 0.6f * value_noise(x, y, 8, w) + 0.3f * value_noise(x + 1000, y, 4, w) + 0.1f * value_noise(x, y + 1000, 2, w);
	// Stretch the contrast: averaged noise bunches up around the middle.
	v = std::clamp((v - 0.5f) * 1.8f + 0.5f, 0.0f, 1.0f);
	return uint8_t(v * 255.0f + 0.5f);
}

// Extra cells a gas bubble may climb through liquid in one tick.
constexpr int kBubbleSteps = 2;

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) {
	return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

} // namespace

World::World(int width, int height, unsigned threads) :
		World(width, height, std::make_shared<ThreadPool>(threads)) {
	// Seeds are smooth noise over the grid, not white noise: cells carry
	// their seed when they move, so a painted block shows coherent blotches,
	// veins or strata that travel with it. White-noise looks (speckle) hash
	// the seed in the shader.
	for (int y = 0; y < h_; y++)
		for (int x = 0; x < w_; x++) seed_[idx(x, y)] = seed_noise(x, y, w_);
}

World::World(int width, int height, std::shared_ptr<ThreadPool> pool) :
		w_(width), h_(height), pool_(std::move(pool)) {
	if (w_ <= 0 || h_ <= 0 || w_ % (2 * kChunkSize) != 0 || h_ % kChunkSize != 0) {
		throw std::invalid_argument("world width must be a multiple of 128 and height a multiple of 64");
	}
	cw_ = w_ / kChunkSize;
	ch_ = h_ / kChunkSize;
	chunks_ = std::make_unique<Chunk[]>(size_t(cw_) * size_t(ch_));
	size_t n = size_t(w_) * size_t(h_);
	mat_.assign(n, kEmpty);
	temp_.assign(n, ambient_temp);
	temp_next_.assign(n, ambient_temp);
	life_.assign(n, 0);
	seed_.resize(n);
	stamp_.assign(n, 0);
	ess_.assign(n, Essences{});
	fx_.assign(n, 0);
	fy_.assign(n, 0);
	owner_.assign(n, 0);
	region_.assign(n, 0);
	std::fill(std::begin(region_pressure_), std::end(region_pressure_), 1.0f);
	init_air();
	init_physics();
}

World::~World() {
	vessels_.clear();
	phys_.reset();
}

bool World::load_materials(std::string_view toml_text, std::string &error) {
	if (!mats_.load_from_toml(toml_text, error)) return false;
	on_materials_changed();
	return true;
}

bool World::load_library(const std::vector<std::string_view> &substances, std::string_view reactions,
		std::string &error) {
	if (!mats_.load_library(substances, reactions, error)) return false;
	on_materials_changed();
	return true;
}

void World::on_materials_changed() {
	fire_id_ = mats_.find("fire");
	physics_on_materials_changed();
	MatId limit = MatId(mats_.size());
	for (size_t i = 0; i < mat_.size(); i++) {
		MatId &m = mat_[i];
		if (m >= limit || !mats_[m].present) {
			m = kEmpty;
			life_[i] = 0;
		}
	}
	for (auto &e : lifts_) {
		if (!e.second.live) continue;
		e.second.live->mats_ = mats_;
		e.second.live->on_materials_changed();
	}
	// Wake everything once so new rules apply.
	for (int cy = 0; cy < ch_; cy++) {
		for (int cx = 0; cx < cw_; cx++) {
			Chunk &c = chunks_[size_t(cy) * cw_ + cx];
			c.nx0 = 0; c.ny0 = 0; c.nx1 = kChunkSize - 1; c.ny1 = kChunkSize - 1;
			c.hot_next = true;
		}
	}
}

// ---------------------------------------------------------------- waking

void World::wake(int x, int y) { wake_area(x, y, 1); }

void World::wake_area(int x, int y, int r) {
	int ylo = std::max(0, y - r), yhi = std::min(h_ - 1, y + r);
	if (ylo > yhi) return;
	int xlo = x - r, xhi = x + r; // may cross the ring seam; handled per chunk
	for (int cyc = ylo / kChunkSize; cyc <= yhi / kChunkSize; cyc++) {
		// Walk the (at most two) chunk columns the x range touches.
		int xa = xlo;
		while (xa <= xhi) {
			int wx = wrap_x(xa);
			int ccx = wx / kChunkSize;
			int chunk_end = (ccx + 1) * kChunkSize - 1; // in wrapped coords
			int span = std::min(xhi - xa, chunk_end - wx);
			Chunk &c = chunks_[size_t(cyc) * cw_ + ccx];
			int lx0 = wx - ccx * kChunkSize, lx1 = lx0 + span;
			int ly0 = std::max(ylo, cyc * kChunkSize) - cyc * kChunkSize;
			int ly1 = std::min(yhi, cyc * kChunkSize + kChunkSize - 1) - cyc * kChunkSize;
			atomic_min(c.nx0, lx0); atomic_max(c.nx1, lx1);
			atomic_min(c.ny0, ly0); atomic_max(c.ny1, ly1);
			xa += span + 1;
		}
	}
}

// ---------------------------------------------------------------- editing

void World::init_cell(size_t i, MatId m, float temperature) {
	const Material &M = mats_[m];
	mat_[i] = m;
	temp_[i] = temperature;
	temp_next_[i] = temperature;
	ess_[i] = M.essences;
	fx_[i] = 0;
	fy_[i] = 0;
	uint32_t h = hash32(uint32_t(i) ^ uint32_t(tick_ * 2654435761u));
	life_[i] = M.lifetime > 0 ? uint8_t(std::max(1, M.lifetime - int(h % unsigned(M.lifetime / 3 + 1)))) : 0;
}

void World::set_cell(int x, int y, MatId m) {
	if (m >= mats_.size()) return;
	set_cell(x, y, m, m == kEmpty ? ambient_temp : mats_[m].spawn_temp);
}

void World::set_cell(int x, int y, MatId m, float temperature) {
	if (y < 0 || y >= h_ || m >= mats_.size()) return;
	x = wrap_x(x);
	if (owner_[idx(x, y)] != 0) note_wall_loss(idx(x, y), WallLossCause::Erase);
	init_cell(idx(x, y), m, temperature);
	wake(x, y);
	if (std::fabs(temperature - ambient_temp) > 0.5f) chunk_at(x, y).hot_next = true;
}

void World::paint_circle(int cx, int cy, int radius, MatId m, bool only_empty) {
	if (m >= mats_.size()) return;
	for (int dy = -radius; dy <= radius; dy++) {
		for (int dx = -radius; dx <= radius; dx++) {
			if (dx * dx + dy * dy > radius * radius) continue;
			int x = wrap_x(cx + dx), y = cy + dy;
			if (y < 0 || y >= h_) continue;
			if (only_empty && mat_[idx(x, y)] != kEmpty) continue;
			if (m != kEmpty && owner_[idx(x, y)] != 0) continue; // only the eraser breaks walls
			set_cell(x, y, m);
		}
	}
}

void World::heat_circle(int cx, int cy, int radius, float delta) {
	for (int dy = -radius; dy <= radius; dy++) {
		for (int dx = -radius; dx <= radius; dx++) {
			if (dx * dx + dy * dy > radius * radius) continue;
			int x = wrap_x(cx + dx), y = cy + dy;
			if (y < 0 || y >= h_) continue;
			size_t i = idx(x, y);
			temp_[i] = std::clamp(temp_[i] + delta, -273.0f, 5000.0f);
			wake(x, y);
			chunk_at(x, y).hot_next = true;
		}
	}
}

void World::clear() {
	for (Vessel &v : vessels_) physics_destroy_body(v);
	vessels_.clear();
	lifts_.clear();
	ports_.clear();
	lines_.clear();
	covers_.clear();
	physics_clear_terrain();
	{
		std::lock_guard<std::mutex> lock(loss_mu_);
		pending_losses_.clear();
	}
	for (auto &g : region_grav_) g = RegionGravity{};
	std::fill(std::begin(region_pressure_), std::end(region_pressure_), 1.0f);
	clear_air();
	phys_->group.fill(-1);
	std::fill(owner_.begin(), owner_.end(), 0);
	std::fill(region_.begin(), region_.end(), 0);
	std::fill(fx_.begin(), fx_.end(), 0);
	std::fill(fy_.begin(), fy_.end(), 0);
	std::fill(mat_.begin(), mat_.end(), kEmpty);
	std::fill(temp_.begin(), temp_.end(), ambient_temp);
	std::fill(temp_next_.begin(), temp_next_.end(), ambient_temp);
	std::fill(life_.begin(), life_.end(), 0);
	std::fill(ess_.begin(), ess_.end(), Essences{});
	on_materials_changed();
}

MatId World::material_at(int x, int y) const {
	if (y < 0 || y >= h_) return kNoMat;
	return mat_[idx(wrap_x(x), y)];
}

float World::temperature_at(int x, int y) const {
	if (y < 0 || y >= h_) return ambient_temp;
	return temp_[idx(wrap_x(x), y)];
}

CellInfo World::cell_info(int x, int y) const {
	CellInfo info;
	if (y < 0 || y >= h_) return info;
	x = wrap_x(x);
	size_t i = idx(x, y);
	info.material = mat_[i];
	info.temperature = temp_[i];
	info.life = life_[i];
	info.seed = seed_[i];
	info.essences = ess_[i];
	const Chunk &c = chunks_[size_t(y / kChunkSize) * cw_ + size_t(x / kChunkSize)];
	info.chunk_awake = c.x0 <= c.x1;
	return info;
}

int World::count(MatId m) const {
	return int(std::count(mat_.begin(), mat_.end(), m));
}

// ---------------------------------------------------------------- step

void World::step() {
	tick_++;
	const int n_chunks = cw_ * ch_;
	stats_ = StepStats{};

	// Vessels move first (single-threaded): their walls and carried contents
	// are in place before cells update, and the cells they touch wake up.
	auto tv = Clock::now();
	update_vessels();
	update_lifts();
	update_lines();
	update_ports();
	stats_.vessel_ms = ms_since(tv);

	// The open air (single pass over its awake chunks): explosions from the
	// last tick, then pressure and wind. Cells read the wind as they move.
	update_air();

	// Promote next-tick dirty rects to this tick.
	for (int i = 0; i < n_chunks; i++) {
		Chunk &c = chunks_[i];
		c.x0 = c.nx0.exchange(kChunkSize); c.x1 = c.nx1.exchange(-1);
		c.y0 = c.ny0.exchange(kChunkSize); c.y1 = c.ny1.exchange(-1);
		c.hot = c.hot_next.exchange(false);
		if (c.hot) { // temperatures change everywhere in it: re-check every cell
			c.x0 = 0; c.y0 = 0; c.x1 = kChunkSize - 1; c.y1 = kChunkSize - 1;
		}
		if (c.x0 <= c.x1) {
			stats_.awake_chunks++;
			chunk_activity_tick_[size_t(i)] = tick_;
		}
		if (c.hot) stats_.hot_chunks++;
	}

	// Heat: compute into temp_next_, then commit. Reads cross chunk borders,
	// writes stay inside each chunk, so no ordering is needed.
	auto t0 = Clock::now();
	std::vector<int> hot;
	for (int i = 0; i < n_chunks; i++) {
		if (chunks_[i].hot) hot.push_back(i);
	}
	pool_->parallel_for(int(hot.size()), [&](int k) { heat_chunk(hot[k] % cw_, hot[k] / cw_); });
	pool_->parallel_for(int(hot.size()), [&](int k) {
		int cx = hot[k] % cw_, cy = hot[k] / cw_;
		for (int y = cy * kChunkSize; y < (cy + 1) * kChunkSize; y++) {
			size_t row = idx(cx * kChunkSize, y);
			std::copy(temp_next_.begin() + row, temp_next_.begin() + row + kChunkSize, temp_.begin() + row);
		}
	});
	stats_.heat_ms = ms_since(t0);

	// Movement and state changes: chunk rows from the bottom up, each row in
	// two passes (even chunk columns, then odd) so no two neighbors run at
	// once. Bottom-up matters: whatever falls into the row below finds it
	// already moved, so a falling stream keeps its speed across chunk
	// borders. (With a checkerboard order, streams lost half their speed
	// above every other border and seemed to speed up below it.)
	t0 = Clock::now();
	std::vector<int> batch;
	for (int cy = ch_ - 1; cy >= 0; cy--) {
		for (int px = 0; px < 2; px++) {
			batch.clear();
			for (int cx = px; cx < cw_; cx += 2) {
				const Chunk &c = chunks_[size_t(cy) * cw_ + cx];
				if (c.x0 <= c.x1) batch.push_back(cy * cw_ + cx);
			}
			if (batch.empty()) continue;
			pool_->parallel_for(int(batch.size()), [&](int k) {
				int ci = batch[k];
				uint32_t seed = hash32(uint32_t(tick_) * 0x9E3779B9u ^ uint32_t(ci) * 0x85EBCA6Bu) | 1u;
				update_chunk(ci % cw_, ci / cw_, seed);
			});
		}
	}

	// Retry the cells that waited on the row above (rising gas, or contents
	// of a vessel tipped upside down): that row has moved by now. Top row
	// first, so chains of waiters across several rows resolve in one tick.
	for (int cy = 0; cy < ch_; cy++) {
		for (int px = 0; px < 2; px++) {
			batch.clear();
			for (int cx = px; cx < cw_; cx += 2) {
				Chunk &c = chunks_[size_t(cy) * cw_ + cx];
				if (c.waiters.exchange(false)) batch.push_back(cy * cw_ + cx);
			}
			if (batch.empty()) continue;
			pool_->parallel_for(int(batch.size()), [&](int k) {
				int ci = batch[k];
				uint32_t seed = hash32(uint32_t(tick_) * 0x2545F491u ^ uint32_t(ci) * 0x9E3779B9u) | 1u;
				retry_waiters(ci % cw_, ci / cw_, seed);
			});
		}
	}
	stats_.move_ms = ms_since(t0);
}

void World::retry_waiters(int cx, int cy, uint32_t rng) {
	const Chunk &c = chunks_[size_t(cy) * cw_ + cx];
	const int bx = cx * kChunkSize, by = cy * kChunkSize;
	const uint8_t wait_stamp = uint8_t(tick_ & 0x7F);
	for (int ly = c.y1; ly >= c.y0; ly--) {
		for (int lx = c.x0; lx <= c.x1; lx++) {
			const size_t i = idx(bx + lx, by + ly);
			if (stamp_[i] != wait_stamp || mat_[i] == kEmpty) continue;
			stamp_[i] = uint8_t((tick_ - 1) & 0x7F); // not waiting any more (may wait again below)
			move_cell(bx + lx, by + ly, rng, true);
		}
	}
}

void World::heat_chunk(int cx, int cy) {
	const float air_relax = 0.004f;
	const float carry = air_calm_ ? 0.0f : air_feel.heat_carry;
	float max_delta = 0.0f;
	const int bx = cx * kChunkSize, by = cy * kChunkSize;
	for (int y = by; y < by + kChunkSize; y++) {
		for (int x = bx; x < bx + kChunkSize; x++) {
			size_t i = idx(x, y);
			const Material &M = mats_[mat_[i]];
			float T = temp_[i];
			float sum = 0.0f;
			const int nxs[4] = { wrap_x(x - 1), wrap_x(x + 1), x, x };
			const int nys[4] = { y, y, y - 1, y + 1 };
			for (int k = 0; k < 4; k++) {
				if (nys[k] < 0 || nys[k] >= h_) continue;
				size_t j = idx(nxs[k], nys[k]);
				float c = std::min(M.conductivity, mats_[mat_[j]].conductivity) * 0.24f;
				sum += c * (temp_[j] - T);
			}
			float tn = T + sum / M.heat_capacity;
			if (mat_[i] == kEmpty) {
				// The wind carries the air's heat (upwind, from air or gas only):
				// hot air above a flame rises and drafts carry warmth.
				if (carry > 0.0f) {
					const size_t c = size_t(y / kAirCell) * size_t(aw_) + size_t(x / kAirCell);
					float wx = awx_[c] * carry, wy = awy_[c] * carry;
					const float s = std::fabs(wx) + std::fabs(wy);
					if (s > 0.6f) {
						wx *= 0.6f / s;
						wy *= 0.6f / s;
					}
					auto airlike = [&](size_t j) {
						return mat_[j] == kEmpty || mats_[mat_[j]].phase == Phase::Gas;
					};
					if (wx != 0.0f) {
						const size_t j = idx(wrap_x(x + (wx > 0.0f ? -1 : 1)), y);
						if (airlike(j)) tn += std::fabs(wx) * (temp_[j] - T);
					}
					if (wy != 0.0f) {
						const int jy = y + (wy > 0.0f ? -1 : 1);
						if (jy >= 0 && jy < h_ && airlike(idx(x, jy))) tn += std::fabs(wy) * (temp_[idx(x, jy)] - T);
					}
				}
				tn += (ambient_temp - tn) * air_relax;
			}
			if (M.fixed_temp) tn = M.spawn_temp;
			temp_next_[i] = tn;
			max_delta = std::max(max_delta, std::fabs(tn - T));
		}
	}
	if (max_delta > 0.02f) {
		chunks_[size_t(cy) * cw_ + cx].hot_next = true;
		chunks_[size_t(cy) * cw_ + (cx + 1) % cw_].hot_next = true;
		chunks_[size_t(cy) * cw_ + (cx + cw_ - 1) % cw_].hot_next = true;
		if (cy > 0) chunks_[size_t(cy - 1) * cw_ + cx].hot_next = true;
		if (cy + 1 < ch_) chunks_[size_t(cy + 1) * cw_ + cx].hot_next = true;
	}
}

void World::update_chunk(int cx, int cy, uint32_t rng) {
	const Chunk &c = chunks_[size_t(cy) * cw_ + cx];
	const int bx = cx * kChunkSize, by = cy * kChunkSize;
	// Bottom row first so falling cells land on settled ground.
	for (int ly = c.y1; ly >= c.y0; ly--) {
		const bool left_to_right = ((tick_ + uint64_t(ly)) & 1) == 0;
		for (int k = c.x0; k <= c.x1; k++) {
			int lx = left_to_right ? k : (c.x1 - (k - c.x0));
			update_cell(bx + lx, by + ly, rng);
		}
	}
}

void World::swap_cells(size_t a, size_t b) {
	std::swap(mat_[a], mat_[b]);
	std::swap(temp_[a], temp_[b]);
	std::swap(life_[a], life_[b]);
	std::swap(seed_[a], seed_[b]);
	std::swap(ess_[a], ess_[b]);
	std::swap(fx_[a], fx_[b]);
	std::swap(fy_[a], fy_[b]);
}

// Moves the cell at (x, y) to (nx, ny) by swapping. nx must already be wrapped.
bool World::try_move(int x, int y, int nx, int ny, bool stamp_displaced) {
	size_t a = idx(x, y), b = idx(nx, ny);
	swap_cells(a, b);
	uint8_t stamp = uint8_t((tick_ & 0x7F) | 0x80);
	if (stamp_displaced) stamp_[a] = stamp;
	stamp_[b] = stamp;
	wake(x, y);
	wake(nx, ny);
	if (std::fabs(temp_[b] - ambient_temp) > 0.5f) chunk_at(nx, ny).hot_next = true;
	return true;
}

void World::note_wall_loss(size_t i, WallLossCause cause) {
	const uint8_t o = owner_[i];
	if (o == 0) return;
	owner_[i] = 0;
	std::lock_guard<std::mutex> lock(loss_mu_);
	pending_losses_.push_back(PendingLoss{ uint32_t(i), o, cause });
}

void World::change_material(int x, int y, MatId into, WallLossCause cause) {
	size_t i = idx(x, y);
	if (into == kNoMat) return;
	// Explosive substances bang as they burn away or react.
	if (mats_[mat_[i]].explosive > 0.0f && into != mat_[i] && cause != WallLossCause::Erase)
		note_explosion(x, y, mats_[mat_[i]].explosive / float(kAirCell * kAirCell));
	if (owner_[i] != 0) note_wall_loss(i, cause);
	float t = temp_[i];
	const Material &M = mats_[into];
	init_cell(i, into, M.fixed_temp ? M.spawn_temp : t);
	stamp_[i] = uint8_t((tick_ & 0x7F) | 0x80);
	wake(x, y);
	chunk_at(x, y).hot_next = true;
}

bool World::touches(int x, int y, MatId m) const {
	static const int dxs[4] = { -1, 1, 0, 0 }, dys[4] = { 0, 0, -1, 1 };
	for (int k = 0; k < 4; k++) {
		int qy = y + dys[k];
		if (qy < 0 || qy >= h_) continue;
		if (mat_[idx(wrap_x(x + dxs[k]), qy)] == m) return true;
	}
	return false;
}

bool World::touches_phase(int x, int y, Phase p) const {
	static const int dxs[4] = { -1, 1, 0, 0 }, dys[4] = { 0, 0, -1, 1 };
	for (int k = 0; k < 4; k++) {
		int qy = y + dys[k];
		if (qy < 0 || qy >= h_) continue;
		MatId q = mat_[idx(wrap_x(x + dxs[k]), qy)];
		if (q != kEmpty && mats_[q].phase == p) return true;
	}
	return false;
}

// Did the cell at j move (or wait to move) this tick or last tick? Moving
// cells carry momentum: clumping only holds cells at rest, so a falling
// stream of a clumpy powder still falls.
bool World::in_motion(size_t j) const {
	// Moved cells carry the tick with the high bit set (see try_move). Cells
	// waiting on a falling column below count as moving too.
	const uint8_t s = stamp_[j];
	const uint8_t now = uint8_t(tick_ & 0x7F), before = uint8_t((tick_ - 1) & 0x7F);
	if (s & 0x80) return (s & 0x7F) == now || (s & 0x7F) == before;
	return s != 0 && (s == now || s == before);
}

// Is (x, y) held up by its own kind at rest? Yes if a cell of its kind
// diagonally below it holds it (an arch), or if a side neighbor of its kind
// rests on something.
bool World::clump_supported(int x, int y, MatId m, int fdx, int fdy) const {
	auto rests = [&](int qx, int qy, bool need_kind) -> bool {
		if (qy < 0 || qy >= h_) return !need_kind; // the world's edge holds
		size_t j = idx(wrap_x(qx), qy);
		if (need_kind ? mat_[j] != m : mat_[j] == kEmpty) return false;
		return !in_motion(j);
	};
	// Sideways is gravity turned 90 degrees.
	const int sx = -fdy, sy = fdx;
	for (int side = -1; side <= 1; side += 2) {
		const int nx = x + sx * side, ny = y + sy * side;
		if (rests(nx, ny, true) && rests(nx + fdx, ny + fdy, false)) return true;
		if (rests(x + fdx + sx * side, y + fdy + sy * side, true)) return true;
	}
	return false;
}

// How well a resting sticky cell at (x, y) is anchored to a solid: walk up
// through cells of its own kind until a solid (its grip, 1 - slick) or air
// (none). With side_only, the cell must touch the solid itself: a neighbor
// beside a hanging cell holds it only if it clings to a wall directly.
float World::sticky_anchor(int x, int y, MatId m, bool side_only) const {
	auto solid_grip = [&](int qx, int qy) -> float {
		if (qy < 0) return 1.0f; // the world's ceiling
		if (qy >= h_) return 0.0f;
		MatId q = mat_[idx(wrap_x(qx), qy)];
		if (q == kEmpty || mats_[q].phase != Phase::Solid) return -1.0f;
		return 1.0f - mats_[q].slick;
	};
	if (side_only) {
		float g = 0.0f;
		g = std::max(g, solid_grip(x - 1, y));
		g = std::max(g, solid_grip(x + 1, y));
		g = std::max(g, solid_grip(x, y - 1));
		return g;
	}
	for (int k = 0; k < 24; k++, y--) {
		float g = std::max(solid_grip(x - 1, y), solid_grip(x + 1, y));
		if (g > 0.0f) return g; // clings to a wall on the way up
		float up = solid_grip(x, y - 1);
		if (up >= 0.0f) return up;
		if (y - 1 < 0 || mat_[idx(x, y - 1)] != m) return 0.0f;
	}
	return 1.0f; // a long column of it: count it as held
}

// One bite of corrosion: picks a neighboring solid or powder that this cell
// can eat, eats it with the right chance, and maybe uses this cell up.
// Returns true if this cell changed material.
bool World::corrode(int x, int y, const Material &M, uint32_t &rng) {
	static const int dxs[4] = { -1, 1, 0, 0 }, dys[4] = { 0, 0, -1, 1 };
	const MatId self = mat_[idx(x, y)];
	int start = int(next_rand(rng) & 3);
	for (int k = 0; k < 4; k++) {
		int d = (start + k) & 3;
		int qx = wrap_x(x + dxs[d]), qy = y + dys[d];
		if (qy < 0 || qy >= h_) continue;
		MatId t = mat_[idx(qx, qy)];
		if (t == kEmpty || t == self) continue;
		const Material &Tm = mats_[t];
		if (Tm.phase != Phase::Solid && Tm.phase != Phase::Powder) continue;
		if (Tm.corrosion > 0.0f) continue; // corrosives do not eat each other
		float p = M.corrosion * (1.0f - Tm.corrosion_resistance) * kCorrosionRate;
		if (p <= 0.0f) continue;
		wake(x, y); // there is something to eat: keep at it
		if (rand01(rng) >= p) return false;
		change_material(qx, qy, Tm.corroded_into, WallLossCause::React);
		if (M.corrosion_cost > 0.0f && rand01(rng) < M.corrosion_cost) {
			change_material(x, y, M.spent_into, WallLossCause::React);
			return true;
		}
		return false;
	}
	return false;
}

bool World::empty_neighbor(int x, int y, uint32_t &rng, int &ox, int &oy) const {
	static const int dxs[4] = { -1, 1, 0, 0 }, dys[4] = { 0, 0, -1, 1 };
	int start = int(next_rand(rng) & 3);
	for (int k = 0; k < 4; k++) {
		int d = (start + k) & 3;
		int qx = wrap_x(x + dxs[d]), qy = y + dys[d];
		if (qy < 0 || qy >= h_) continue;
		if (mat_[idx(qx, qy)] == kEmpty) {
			ox = qx;
			oy = qy;
			return true;
		}
	}
	return false;
}

void World::update_cell(int x, int y, uint32_t &rng) {
	const size_t i = idx(x, y);
	const MatId m = mat_[i];
	if (m == kEmpty) return;
	const uint8_t stamp = uint8_t((tick_ & 0x7F) | 0x80);
	if (stamp_[i] == stamp) return;
	const Material &M = mats_[m];
	const float T = temp_[i];

	// Lifetime (fire, smoke).
	if (M.lifetime > 0) {
		if (life_[i] <= 1) {
			change_material(x, y, M.decay_into, WallLossCause::Decay);
			return;
		}
		life_[i]--;
		wake(x, y);
	}
	if (M.fixed_temp) {
		temp_[i] = M.spawn_temp;
		chunk_at(x, y).hot_next = true;
	}

	// Burning: needs heat above the ignition point and air next to it.
	// Explosives carry their own air (gunpowder burns inside a pile, so the
	// whole pile goes up at once).
	if (M.flammable() && T > M.ignite_above) {
		static const int dxs[4] = { -1, 1, 0, 0 }, dys[4] = { 0, 0, -1, 1 };
		int d = int(next_rand(rng) & 3);
		int fx = wrap_x(x + dxs[d]), fy = y + dys[d];
		bool air = fy >= 0 && fy < h_ && mat_[idx(fx, fy)] == kEmpty;
		if (M.explosive > 0.0f) {
			// It goes off at once and sets off everything within a few cells:
			// a detonation runs through a pile in a few ticks instead of
			// fizzling along like a fuse.
			for (int oy = -3; oy <= 3; oy++) {
				const int qy = y + oy;
				if (qy < 0 || qy >= h_) continue;
				for (int ox = -3; ox <= 3; ox++) {
					if (ox * ox + oy * oy > 10 || (ox == 0 && oy == 0)) continue;
					const int qx = wrap_x(x + ox);
					const size_t j = idx(qx, qy);
					temp_[j] = std::max(temp_[j], M.burn_temp);
					chunk_at(qx, qy).hot_next = true;
					wake(qx, qy);
				}
			}
			if (air && fire_id_ != kNoMat) {
				init_cell(idx(fx, fy), fire_id_, mats_[fire_id_].spawn_temp);
				stamp_[idx(fx, fy)] = stamp;
				wake(fx, fy);
			}
			temp_[i] = std::max(T, M.burn_temp);
			change_material(x, y, M.burn_into, WallLossCause::Burn);
			return;
		}
		if (air) {
			temp_[i] = std::max(T, M.burn_temp);
			chunk_at(x, y).hot_next = true;
			const MatId fire = fire_id_;
			if (fire != kNoMat && rand01(rng) < 0.35f) {
				init_cell(idx(fx, fy), fire, mats_[fire].spawn_temp);
				stamp_[idx(fx, fy)] = stamp;
				wake(fx, fy);
				chunk_at(fx, fy).hot_next = true;
			}
			if (++life_[i] >= M.burn_duration) {
				change_material(x, y, M.burn_into, WallLossCause::Burn);
				return;
			}
		}
		wake(x, y); // keep checking; it may get air later
	}

	// Temperature state changes.
	MatId into = kNoMat;
	switch (M.phase) {
		case Phase::Solid:
		case Phase::Powder:
			if (T > M.melt_above) into = M.melt_into;
			break;
		case Phase::Liquid: {
			// Under pressure (a sealed vessel) liquids boil later.
			const float shift = region_[i] ? vessel_feel.boil_shift * (region_pressure_[region_[i]] - 1.0f) : 0.0f;
			if (T > M.boil_above + shift) into = M.boil_into;
			else if (T < M.freeze_below) into = M.freeze_into;
			break;
		}
		case Phase::Gas:
			if (T < M.condense_below + (region_[i] ? vessel_feel.boil_shift * (region_pressure_[region_[i]] - 1.0f) : 0.0f)) {
				if (M.condense_chance >= 1.0f || rand01(rng) < M.condense_chance) into = M.condense_into;
				else wake(x, y); // try again next tick
			}
			break;
		default: break;
	}
	if (into != kNoMat) {
		change_material(x, y, into, WallLossCause::Melt);
		return;
	}

	// Reactions with one random neighbor per tick.
	const auto &rx = mats_.reactions_for(m);
	if (!rx.empty()) {
		static const int dxs[4] = { -1, 1, 0, 0 }, dys[4] = { 0, 0, -1, 1 };
		int d = int(next_rand(rng) & 3);
		int ox = wrap_x(x + dxs[d]), oy = y + dys[d];
		if (oy >= 0 && oy < h_) {
			size_t j = idx(ox, oy);
			bool candidate = false;
			for (uint16_t ri : rx) {
				const Reaction &r = mats_.reactions()[ri];
				if (r.b != mat_[j] || T < r.min_temp || T > r.max_temp) continue;
				if (r.essence >= 0 && ess_[i][size_t(r.essence)] < r.essence_min) continue;
				if (r.catalyst != kNoMat && !touches(x, y, r.catalyst) && !touches(ox, oy, r.catalyst)) continue;
				candidate = true;
				if (rand01(rng) >= r.chance) continue;
				float tj = temp_[j];
				if (r.byproduct != kNoMat) {
					// In the first empty cell next to a, else next to b.
					int bx, by;
					if (empty_neighbor(x, y, rng, bx, by) || empty_neighbor(ox, oy, rng, bx, by)) {
						const Material &B = mats_[r.byproduct];
						init_cell(idx(bx, by), r.byproduct, B.spawn_temp);
						stamp_[idx(bx, by)] = stamp;
						wake(bx, by);
						chunk_at(bx, by).hot_next = true;
					}
				}
				if (r.b_into != kNoMat) change_material(ox, oy, r.b_into, WallLossCause::React);
				temp_[j] = tj + r.heat;
				if (r.a_into != kNoMat) {
					change_material(x, y, r.a_into, WallLossCause::React);
					temp_[i] = T + r.heat;
					return;
				}
				temp_[i] = T + r.heat;
				if (r.heat != 0.0f) chunk_at(x, y).hot_next = true;
				break;
			}
			// Is any reaction partner touching? Then keep this area awake.
			if (!candidate) {
				for (int k = 0; k < 4 && !candidate; k++) {
					int qx = wrap_x(x + dxs[k]), qy = y + dys[k];
					if (qy < 0 || qy >= h_) continue;
					MatId q = mat_[idx(qx, qy)];
					for (uint16_t ri : rx) {
						if (mats_.reactions()[ri].b == q) { candidate = true; break; }
					}
				}
			}
			if (candidate) wake(x, y);
		}
	}

	// Corrosion: eat one neighboring solid or powder.
	if (M.corrosion > 0.0f && corrode(x, y, M, rng)) return;

	move_cell(x, y, rng, false);
}

// Movement half of update_cell. The retry pass after the four checkerboard
// passes calls it again for cells that waited on a falling column below.
void World::move_cell(int x, int y, uint32_t &rng, bool retry) {
	const size_t i = idx(x, y);
	const MatId m = mat_[i];
	if (m == kEmpty) return;
	const uint8_t stamp = uint8_t((tick_ & 0x7F) | 0x80);
	const Material &M = mats_[m];
	if (!M.moves()) return;
	// Pixels of a rigid body (a lump of salt in a chunk) move with the body.
	if (owner_[i] != 0) return;

	// Sticking: hold still against a solid surface, or hang from cells of its
	// own kind above that are at rest (so a sticky blob drapes and drips
	// instead of dropping as one).
	if (M.stickiness > 0.0f && M.phase != Phase::Gas) {
		static const int D8x[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
		static const int D8y[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
		// Room to fall, slide or flow (below or beside)?
		bool open_below = false;
		for (int k = 0; k <= 4; k++) {
			int qy = y + D8y[k];
			if (qy < h_ && mat_[idx(wrap_x(x + D8x[k]), qy)] == kEmpty) open_below = true;
		}
		float grip = 0.0f;
		for (int k = 0; k < 8; k++) {
			int qy = y + D8y[k];
			if (qy < 0 || qy >= h_) continue;
			const size_t j = idx(wrap_x(x + D8x[k]), qy);
			MatId q = mat_[j];
			if (q == kEmpty) continue;
			if (mats_[q].phase == Phase::Solid) grip = std::max(grip, 1.0f - mats_[q].slick);
			else if (q == m && open_below && D8y[k] <= 0 && !in_motion(j))
				grip = std::max(grip, sticky_anchor(wrap_x(x + D8x[k]), qy, m, D8y[k] == 0));
		}
		float hold = M.stickiness * grip;
		// Shaking the vessel it is in shakes it loose.
		if (region_[i] != 0) hold *= 1.0f - region_grav_[region_[i]].loosen;
		// A cell with something right under it carries no weight: it lets go
		// ten times less often, so blobs drip from the bottom instead of
		// crumbling from the sides.
		if (hold > 0.0f && y + 1 < h_ && mat_[idx(x, y + 1)] != kEmpty) hold = 1.0f - (1.0f - hold) * 0.1f;
		if (hold > 0.0f && rand01(rng) < hold) {
			// Keep trying while there is somewhere to slide to; a cell at rest
			// sleeps as usual.
			if (open_below && hold < 1.0f) wake(x, y);
			return;
		}
	}

	// The wind: gases go with it, powders and liquids when it blows hard.
	if (!air_calm_ && air_drift(x, y, M, rng)) return;

	// Movement. Cells fall along gravity: straight down in the open world, or
	// along the apparent gravity of a sloshing vessel they are inside. Light
	// gases "fall" upwards.
	const float air_density = mats_[kEmpty].density;
	const bool light_gas = M.phase == Phase::Gas && M.density < air_density;

	auto displaceable = [&](int tx, int ty, bool along) -> bool {
		if (ty < 0 || ty >= h_) return false;
		MatId t = mat_[idx(tx, ty)];
		if (t == kEmpty) return true;
		if (t == m || owner_[idx(tx, ty)] != 0) return false;
		const Material &Tm = mats_[t];
		if (Tm.phase == Phase::Solid || Tm.phase == Phase::Powder) return false;
		if (stamp_[idx(tx, ty)] == stamp) return false;
		if (along) {
			// Buoyancy: the bigger the density difference, the more often the
			// two swap. Anything moving into a gas goes at once; liquids
			// settling through liquids (oil on water) and gas bubbles rising
			// through liquid go at a rate set by how different they are.
			if (!light_gas) {
				if (M.density <= Tm.density) return false;
				if (Tm.phase == Phase::Gas) return true;
				return rand01(rng) < buoyancy_chance(M.density, Tm.density);
			}
			if (M.density >= Tm.density) return false;
			if (Tm.phase == Phase::Gas) return rand01(rng) < 0.35f + 0.65f * (1.0f - M.density / Tm.density);
			return rand01(rng) < buoyancy_chance(Tm.density, M.density);
		}
		return M.phase == Phase::Liquid && Tm.phase == Phase::Gas;
	};

	const int dir = (next_rand(rng) & 1) ? 1 : -1;
	// Fall direction, the two diagonals and the two sideways directions.
	int fdx, fdy, d1x, d1y, d2x, d2y, s1x, s1y, s2x, s2y;
	const uint8_t reg = region_[i];
	if (reg != 0 && region_grav_[reg].active) {
		static const int D8x[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
		static const int D8y[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
		const RegionGravity &g = region_grav_[reg];
		wake(x, y); // sloshing contents keep moving
		// Weaker apparent gravity (a falling vessel) moves contents less often.
		float strength = std::sqrt(g.gx * g.gx + g.gy * g.gy) / std::max(1e-6f, vessel_feel.gravity);
		if (strength < 1.0f && rand01(rng) >= strength) return;
		float ang = std::atan2(g.gy, g.gx);
		if (light_gas) ang += 3.14159265f;
		// Dither between the two nearest of the 8 directions so the average
		// motion follows the exact angle.
		float oct = ang * (4.0f / 3.14159265f);
		float lo = std::floor(oct);
		int k = (int(lo) + (rand01(rng) < oct - lo ? 1 : 0)) & 7;
		fdx = D8x[k]; fdy = D8y[k];
		d1x = D8x[(k + dir) & 7]; d1y = D8y[(k + dir) & 7];
		d2x = D8x[(k - dir) & 7]; d2y = D8y[(k - dir) & 7];
		s1x = D8x[(k + 2 * dir) & 7]; s1y = D8y[(k + 2 * dir) & 7];
		s2x = D8x[(k - 2 * dir) & 7]; s2y = D8y[(k - 2 * dir) & 7];
	} else {
		const int fall = light_gas ? -1 : 1;
		fdx = 0; fdy = fall;
		d1x = dir; d1y = fall;
		d2x = -dir; d2y = fall;
		s1x = dir; s1y = 0;
		s2x = -dir; s2y = 0;
	}

	// Clumping: a powder cell next to a supported cell of its own kind holds,
	// so lumps hang together, overhangs stand and piles get steep. Each time
	// something nearby moves it is asked again, so lumps crumble over time.
	if (M.phase == Phase::Powder && (M.clumping > 0.0f || M.wet_clumping > 0.0f)) {
		float c = M.clumping;
		if (M.wet_clumping > c && touches_phase(x, y, Phase::Liquid)) c = M.wet_clumping;
		if (reg != 0) c *= 1.0f - region_grav_[reg].loosen;
		if (c > 0.0f && !in_motion(i) && clump_supported(x, y, m, fdx, fdy) && rand01(rng) < c) return;
	}

	// Along gravity.
	{
		int tx = wrap_x(x + fdx), ty = y + fdy;
		if (displaceable(tx, ty, true)) {
			const bool bubble = light_gas && mat_[idx(tx, ty)] != kEmpty && mats_[mat_[idx(tx, ty)]].phase == Phase::Liquid;
			try_move(x, y, tx, ty);
			// A gas bubble in liquid keeps climbing a few cells per tick, so
			// boiling looks like boiling instead of a slow seep.
			if (bubble) {
				for (int k = 0; k < kBubbleSteps; k++) {
					int ux = wrap_x(tx + fdx), uy = ty + fdy;
					if (uy < 0 || uy >= h_) break;
					MatId u = mat_[idx(ux, uy)];
					if (u == kEmpty || mats_[u].phase != Phase::Liquid) break;
					if (!displaceable(ux, uy, true)) break;
					try_move(tx, ty, ux, uy);
					tx = ux; ty = uy;
				}
			}
			return;
		}
		// Chunk rows update bottom-up, so cells moving up (rising gas) can
		// meet cells in the row above that have not had their turn yet. If
		// they are a moving column, wait for them instead of sliding off
		// diagonally (a rising plume would scatter into a zigzag there).
		// A cell that waits is marked, and cells stacked on it wait too.
		const uint8_t wait_stamp = uint8_t(tick_ & 0x7F);
		// On the retry pass the chunk below has had its turn: what has not
		// moved will not move this tick, so nothing waits any more.
		// (No wake: the retry pass runs this same tick, and a cell that still
		// cannot move there may sleep.)
		if (!retry && ty >= 0 && ty < h_ && stamp_[idx(tx, ty)] == wait_stamp && mat_[idx(tx, ty)] != kEmpty) {
			stamp_[i] = wait_stamp;
			chunk_at(x, y).waiters = true;
			return;
		}
		if (!retry && ty >= 0 && ty < h_ && ty / kChunkSize < y / kChunkSize) {
			// Moving up into the chunk row above (rising gas, or the contents
			// of an upturned vessel): that row updates after this one. If the
			// cells ahead are a moving column (things that move, none moved
			// yet, with room beyond them or longer than we look), wait: the
			// retry pass gives this cell its turn back once that row has
			// moved, and only then does it slide aside if still blocked. A
			// resting layer ahead does not make it wait.
			int cx2 = tx, cy2 = ty;
			bool falling = true;
			for (int k = 0; k < kFallLookahead; k++) {
				const size_t j = idx(cx2, cy2);
				const MatId b = mat_[j];
				if (b == kEmpty) break;
				if (stamp_[j] == stamp || !mats_[b].moves()) { falling = false; break; }
				cx2 = wrap_x(cx2 + fdx);
				cy2 += fdy;
				if (cy2 < 0 || cy2 >= h_) { falling = false; break; }
			}
			if (falling) {
				stamp_[i] = wait_stamp;
				chunk_at(x, y).waiters = true;
				return;
			}
		}
	}
	// Diagonals.
	{
		int ax = wrap_x(x + d1x), ay = y + d1y;
		if (displaceable(ax, ay, true)) { try_move(x, y, ax, ay); return; }
		int bx2 = wrap_x(x + d2x), by2 = y + d2y;
		if (displaceable(bx2, by2, true)) { try_move(x, y, bx2, by2); return; }
	}
	if (M.phase == Phase::Powder) return;

	// Sideways flow for liquids and gases.
	if (M.viscosity > 0.0f && rand01(rng) < M.viscosity) {
		wake(x, y); // try again next tick
		return;
	}
	const int reach = std::min(M.dispersion, kMaxReach);
	for (int side = 0; side < 2; side++) {
		const int sx = side == 0 ? s1x : s2x, sy = side == 0 ? s1y : s2y;
		int best = 0;
		for (int s = 1; s <= reach; s++) {
			int tx = wrap_x(x + sx * s), ty = y + sy * s;
			if (ty < 0 || ty >= h_) break;
			MatId t = mat_[idx(tx, ty)];
			if (t != kEmpty && !(M.phase == Phase::Liquid && mats_[t].phase == Phase::Gas)) break;
			best = s;
			// Stop early above a hole so liquid pours instead of skating over it.
			if (displaceable(wrap_x(tx + fdx), ty + fdy, true)) break;
		}
		if (best > 0) {
			const int tx = wrap_x(x + sx * best), ty = y + sy * best;
			// A liquid spreading sideways into a gas pushes the gas aside but
			// leaves it its own turn. Otherwise water on both sides of a steam
			// bubble bats it back and forth every tick and it never rises.
			const bool into_gas = mat_[idx(tx, ty)] != kEmpty;
			try_move(x, y, tx, ty, !into_gas);
			return;
		}
	}
	// Gases wander a little even when boxed in sideways.
	if (M.phase == Phase::Gas) wake(x, y);
}

// ---------------------------------------------------------------- output

void World::write_render_data(int x0, int y0, int w, int h, uint8_t *out) const {
	for (int vy = 0; vy < h; vy++) {
		int y = y0 + vy;
		uint8_t *row = out + size_t(vy) * size_t(w) * 4;
		if (y < 0 || y >= h_) {
			for (int vx = 0; vx < w; vx++) {
				row[vx * 4 + 0] = 0xFF; row[vx * 4 + 1] = 0xFF;
				row[vx * 4 + 2] = 0; row[vx * 4 + 3] = 0;
			}
			continue;
		}
		for (int vx = 0; vx < w; vx++) {
			size_t i = idx(wrap_x(x0 + vx), y);
			MatId m = mat_[i];
			float t = std::clamp((temp_[i] + 50.0f) * (255.0f / 1550.0f), 0.0f, 255.0f);
			row[vx * 4 + 0] = uint8_t(m & 0xFF);
			row[vx * 4 + 1] = uint8_t(m >> 8);
			row[vx * 4 + 2] = seed_[i];
			row[vx * 4 + 3] = uint8_t(t);
		}
	}
	draw_body_art(x0, y0, w, h, out);
}

void World::write_render_essences(int x0, int y0, int w, int h, uint8_t *out) const {
	for (int vy = 0; vy < h; vy++) {
		int y = y0 + vy;
		uint8_t *row = out + size_t(vy) * size_t(w) * 4;
		for (int vx = 0; vx < w; vx++) {
			if (y < 0 || y >= h_) {
				row[vx * 4 + 0] = row[vx * 4 + 1] = row[vx * 4 + 2] = row[vx * 4 + 3] = 0;
				continue;
			}
			const Essences &e = ess_[idx(wrap_x(x0 + vx), y)];
			for (int k = 0; k < 4; k++) row[vx * 4 + k] = e[size_t(k)];
		}
	}
}

void World::write_chunk_activity(uint8_t *out) const {
	for (int i = 0; i < cw_ * ch_; i++) {
		const Chunk &c = chunks_[i];
		out[i] = uint8_t((c.x0 <= c.x1 ? 1 : 0) | (c.hot ? 2 : 0));
	}
}

} // namespace alx
