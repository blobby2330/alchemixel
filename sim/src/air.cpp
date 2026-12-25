// The open air: pressure and wind on a coarse grid, and what they do to
// cells, heat and rigid bodies. See the air notes in alx/world.h.
//
// The solver is a small compressible-air scheme on a staggered grid (the kind
// falling-sand games have used for years because it is cheap and makes good
// blast waves): wind on the faces between air cells is pushed by the pressure
// difference across them, pressure changes by how much wind flows in or out,
// and the wind carries itself along (semi-Lagrangian). Hot air is lighter,
// so it gets a push up. Losses to "the rest of the room" bring everything
// back to still air, and still air sleeps, chunk by chunk.
#include "physics.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace alx {

namespace {

constexpr float kMaxFace = 3.0f;      // air cells per tick through a face (a sanity bound)
constexpr float kMaxTrace = 0.75f;    // air cells the wind's self-advection looks back per tick
constexpr float kMaxWind = 4.0f;      // cells per tick the wind moves things with
constexpr float kMaxOver = 60.0f;     // atm over the room
constexpr float kMinOver = -0.95f;    // no less than a near vacuum
constexpr float kWarmBand = 6.0f;     // degrees from the room's before air rises or sinks
constexpr float kStill = 0.003f;      // below this (atm, air cells per tick) the air is still
constexpr uint8_t kAirTtl = 20;       // ticks still air stays awake before it sleeps
constexpr int kOpenMin = kAirCell * kAirCell / 2; // open cells for air to flow through an air cell
constexpr float kPressureForce = 30000.0f; // body force per atm per cell of skin (Box2D units)
constexpr float kWindDrag = 0.25f;       // body drag per (cell/tick)^2 per cell of width, in 1/3600

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline uint32_t hash32a(uint32_t x) {
	x ^= x >> 16; x *= 0x7feb352dU;
	x ^= x >> 15; x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

inline uint32_t next_rand_a(uint32_t &s) {
	s ^= s << 13; s ^= s >> 17; s ^= s << 5;
	return s;
}
inline float rand01_a(uint32_t &s) { return float(next_rand_a(s) >> 8) * (1.0f / 16777216.0f); }

using Clock = std::chrono::steady_clock;

} // namespace

// ------------------------------------------------------------------ setup

void World::init_air() {
	aw_ = w_ / kAirCell;
	ah_ = h_ / kAirCell;
	const size_t n = size_t(aw_) * size_t(ah_);
	ap_.assign(n, 0.0f);
	au_.assign(n, 0.0f);
	av_.assign(n, 0.0f);
	ap2_.assign(n, 0.0f);
	au2_.assign(n, 0.0f);
	av2_.assign(n, 0.0f);
	awx_.assign(n, 0.0f);
	awy_.assign(n, 0.0f);
	aopen_.assign(n, uint8_t(kAirCell * kAirCell));
	aloose_.assign(n, 0);
	atemp_.assign(n, ambient_temp);
	achunk_ttl_.assign(size_t(cw_) * size_t(ch_), 0);
	achunk_warm_.assign(size_t(cw_) * size_t(ch_), 0);
	asrc_ = std::make_unique<std::atomic<int>[]>(n);
	for (size_t i = 0; i < n; i++) asrc_[i].store(0, std::memory_order_relaxed);
	asrc_any_ = false;
	air_calm_ = true;
	air_resample_all_ = true;
}

void World::clear_air() {
	std::fill(ap_.begin(), ap_.end(), 0.0f);
	std::fill(au_.begin(), au_.end(), 0.0f);
	std::fill(av_.begin(), av_.end(), 0.0f);
	std::fill(awx_.begin(), awx_.end(), 0.0f);
	std::fill(awy_.begin(), awy_.end(), 0.0f);
	std::fill(achunk_ttl_.begin(), achunk_ttl_.end(), uint8_t(0));
	std::fill(achunk_warm_.begin(), achunk_warm_.end(), uint8_t(0));
	for (size_t i = 0; i < ap_.size(); i++) asrc_[i].store(0, std::memory_order_relaxed);
	asrc_any_ = false;
	air_calm_ = true;
	air_resample_all_ = true;
}

// ------------------------------------------------------------------ reading the cells

// What the air can flow through in one sim chunk, and how warm it is there.
void World::sample_air_chunk(int cx, int cy) {
	bool warm = false;
	const int ax0 = cx * kAirPerChunk, ay0 = cy * kAirPerChunk;
	for (int ay = ay0; ay < ay0 + kAirPerChunk; ay++) {
		for (int ax = ax0; ax < ax0 + kAirPerChunk; ax++) {
			int open = 0, gas = 0, heavy = 0;
			float tsum = 0.0f;
			for (int y = ay * kAirCell; y < (ay + 1) * kAirCell; y++) {
				for (int x = ax * kAirCell; x < (ax + 1) * kAirCell; x++) {
					const size_t i = idx(x, y);
					const MatId m = mat_[i];
					const Phase ph = mats_[m].phase;
					if (owner_[i] != 0) continue;
					if (m != kEmpty && ph != Phase::Gas && ph != Phase::Powder) {
						if (ph == Phase::Liquid) heavy++;
						continue;
					}
					const uint8_t reg = region_[i];
					if (reg != 0 && size_t(reg - 1) < vessels_.size() && vessels_[size_t(reg - 1)].sealed) continue;
					open++;
					tsum += temp_[i];
					if (ph == Phase::Gas) gas++;
					else if (ph == Phase::Powder) heavy++;
				}
			}
			const size_t c = size_t(ay) * size_t(aw_) + size_t(ax);
			aopen_[c] = uint8_t(open);
			aloose_[c] = uint8_t(std::min(gas, 15) | (std::min(heavy, 15) << 4));
			atemp_[c] = open > 0 ? tsum / float(open) : ambient_temp;
			if (open >= kOpenMin && std::fabs(atemp_[c] - ambient_temp) > kWarmBand) warm = true;
		}
	}
	achunk_warm_[size_t(cy) * cw_ + cx] = warm ? 1 : 0;
}

// ------------------------------------------------------------------ stepping

void World::update_air() {
	const auto t0 = Clock::now();
	const int n_chunks = cw_ * ch_;
	if (aloft_) { // no air of its own: a bang throws what is in the vessel, and is felt outside
		if (!asrc_any_.exchange(false)) return;
		double total = 0.0, sx = 0.0, sy = 0.0, x0 = 0.0;
		for (size_t c = 0; c < ap_.size(); c++) {
			const int v = asrc_[c].exchange(0, std::memory_order_relaxed);
			if (v == 0) continue;
			const double atm = v * 0.001, x = (double(c % size_t(aw_)) + 0.5) * kAirCell;
			if (total == 0.0) x0 = x;
			total += atm;
			sx += wrap_dx(x - x0) * atm;
			sy += (double(c / size_t(aw_)) + 0.5) * kAirCell * atm;
		}
		if (total <= 0.0) return;
		const double x = x0 + sx / total, y = sy / total, r = std::sqrt(total);
		air_puff(x, y, total, 0.0, 0.0, 0.0, AirPuffCause::Explosion);
		blast_impl(x, y, std::min(0.9 * r, 12.0) * air_feel.vent, std::min(10.0 + 4.0 * r, 64.0));
		return;
	}
	if (!air_feel.enabled) {
		if (!air_calm_) clear_air();
		air_resample_all_ = true;
		return;
	}

	// 1. Re-read the chunks where cells moved, heat flowed or bodies went by.
	std::vector<int> &list = achunk_list_;
	list.clear();
	for (int i = 0; i < n_chunks; i++) {
		const Chunk &c = chunks_[i];
		const bool changed = air_resample_all_ || c.hot || chunk_activity_tick_[size_t(i)] + 2 >= tick_ ||
				c.nx0.load(std::memory_order_relaxed) <= c.nx1.load(std::memory_order_relaxed);
		if (changed) list.push_back(i);
	}
	air_resample_all_ = false;
	pool_->parallel_for(int(list.size()), [&](int k) { sample_air_chunk(list[k] % cw_, list[k] / cw_); });

	// 2. Explosions from the last tick: their pressure goes into the air, and
	// each chunk's worth of bang also throws loose cells and kicks bodies at
	// once (like a pop or a burst), since cells have no momentum of their own
	// for the wind to build up.
	if (asrc_any_.exchange(false)) {
		struct Bang {
			double total = 0, sx = 0, sy = 0;
		};
		std::vector<Bang> bangs(static_cast<size_t>(n_chunks));
		for (size_t c = 0; c < ap_.size(); c++) {
			const int v = asrc_[c].exchange(0, std::memory_order_relaxed);
			if (v == 0) continue;
			const float atm = float(v) * 0.001f;
			ap_[c] = clampf(ap_[c] + atm, kMinOver, kMaxOver);
			const int ax = int(c % size_t(aw_)), ay = int(c / size_t(aw_));
			const size_t ci = size_t(ay / kAirPerChunk) * cw_ + size_t(ax / kAirPerChunk);
			achunk_ttl_[ci] = kAirTtl;
			Bang &b = bangs[ci];
			b.total += atm;
			b.sx += (double(ax % kAirPerChunk) + 0.5) * atm; // within the chunk, so no wrap trouble
			b.sy += (double(ay) + 0.5) * atm;
		}
		for (int ci = 0; ci < n_chunks; ci++) {
			const Bang &b = bangs[size_t(ci)];
			if (b.total <= 0.0) continue;
			const double x = (double((ci % cw_) * kAirPerChunk) + b.sx / b.total) * kAirCell;
			const double y = b.sy / b.total * kAirCell;
			SimEvent e;
			e.tick = tick_;
			e.type = SimEventType::AirPuff;
			e.x = float(x);
			e.y = float(y);
			e.value = float(b.total);
			e.data = uint32_t(AirPuffCause::Explosion);
			events_.push(e);
			const double r = std::sqrt(b.total);
			blast_impl(x, y, std::min(0.9 * r, 12.0) * air_feel.vent, std::min(10.0 + 4.0 * r, 64.0));
		}
	}

	// 3. Which chunks to step: the awake ones, the warm ones, and their
	// neighbours (so wind can blow into still air).
	std::vector<uint8_t> step_mark(size_t(n_chunks), 0);
	bool any = false;
	for (int i = 0; i < n_chunks; i++) {
		if (achunk_ttl_[size_t(i)] == 0 && !achunk_warm_[size_t(i)]) continue;
		any = true;
		const int cx = i % cw_, cy = i / cw_;
		for (int dy = -1; dy <= 1; dy++) {
			const int ny = cy + dy;
			if (ny < 0 || ny >= ch_) continue;
			for (int dx = -1; dx <= 1; dx++) step_mark[size_t(ny) * cw_ + size_t((cx + dx + cw_) % cw_)] = 1;
		}
	}
	if (!any) {
		if (!air_calm_) {
			std::fill(awx_.begin(), awx_.end(), 0.0f);
			std::fill(awy_.begin(), awy_.end(), 0.0f);
		}
		air_calm_ = true;
		stats_.air_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
		return;
	}
	air_calm_ = false;
	list.clear();
	for (int i = 0; i < n_chunks; i++)
		if (step_mark[size_t(i)]) list.push_back(i);
	stats_.air_cells = int(list.size()) * kAirPerChunk * kAirPerChunk;

	const AirFeel &F = air_feel;
	const float k = F.wave_speed;
	const float T0 = ambient_temp;
	const int AW = aw_, AH = ah_;
	auto open = [&](size_t c) { return aopen_[c] >= kOpenMin; };
	auto right = [&](int ax, int ay) { return size_t(ay) * size_t(AW) + size_t(ax + 1 == AW ? 0 : ax + 1); };
	auto left = [&](int ax, int ay) { return size_t(ay) * size_t(AW) + size_t(ax == 0 ? AW - 1 : ax - 1); };
	auto lift = [&](size_t c) -> float { // relative lightness of the air: + rises, - sinks
		const float d = atemp_[c] - T0;
		if (std::fabs(d) <= kWarmBand) return 0.0f;
		const float ex = d > 0.0f ? d - kWarmBand : d + kWarmBand;
		return clampf(ex / (atemp_[c] + 273.15f), -0.5f, 0.8f);
	};
	auto for_chunks = [&](auto &&fn) {
		pool_->parallel_for(int(list.size()), [&](int n) {
			const int ci = list[size_t(n)];
			const int ax0 = (ci % cw_) * kAirPerChunk, ay0 = (ci / cw_) * kAirPerChunk;
			for (int ay = ay0; ay < ay0 + kAirPerChunk; ay++)
				for (int ax = ax0; ax < ax0 + kAirPerChunk; ax++) fn(ax, ay, size_t(ay) * size_t(AW) + size_t(ax));
		});
	};

	// 4a. Pressure from the wind flowing in and out.
	for_chunks([&](int ax, int ay, size_t c) {
		if (!open(c)) {
			ap2_[c] = ap_[c];
			return;
		}
		const float div = au_[c] - au_[left(ax, ay)] + av_[c] - (ay > 0 ? av_[c - size_t(AW)] : 0.0f);
		ap2_[c] = ap_[c] - k * div;
	});
	// 4b. A little smoothing (keeps the grid from ringing) and the room's losses.
	// Closed cells take their open neighbours' pressure, for whoever reads it
	// there (the skin of a body, a sealed vessel's outside).
	// Strong over- or underpressure leaks away faster: a bang is a short
	// shove, a gentle draft lasts.
	for_chunks([&](int ax, int ay, size_t c) {
		float sum = 0.0f;
		int n = 0;
		const size_t nb[4] = { left(ax, ay), right(ax, ay), ay > 0 ? c - size_t(AW) : c, ay + 1 < AH ? c + size_t(AW) : c };
		for (size_t j : nb) {
			if (j == c || !open(j)) continue;
			sum += ap2_[j];
			n++;
		}
		float p;
		if (open(c)) p = n > 0 ? ap2_[c] + 0.12f * (sum / float(n) - ap2_[c]) : ap2_[c];
		else p = n > 0 ? sum / float(n) : ap2_[c];
		const float keep_p = std::max(0.0f, 1.0f - F.pressure_loss * (1.0f + 0.5f * std::fabs(p)));
		ap_[c] = clampf(p * keep_p, kMinOver, kMaxOver);
	});
	// 4c. Wind on the faces: pushed from high pressure to low, and hot air up.
	const float keep_v = 1.0f - F.wind_loss;
	for_chunks([&](int ax, int ay, size_t c) {
		const bool oc = open(c);
		const size_t r = right(ax, ay);
		if (oc && open(r)) au_[c] = clampf(au_[c] * keep_v + k * (ap_[c] - ap_[r]), -kMaxFace, kMaxFace);
		else au_[c] = 0.0f;
		if (ay + 1 < AH && oc && open(c + size_t(AW))) {
			const size_t d = c + size_t(AW);
			const float b = 0.5f * (lift(c) + lift(d)) * F.buoyancy;
			av_[c] = clampf(av_[c] * keep_v + k * (ap_[c] - ap_[d]) - b, -kMaxFace, kMaxFace);
		} else {
			av_[c] = 0.0f;
		}
	});
	// 4d. The wind carries itself along.
	if (F.advect > 0.0f) {
		const float adv = F.advect;
		// Bilinear sample of a face field whose samples sit at (i + ox, j + oy).
		auto sample = [&](const std::vector<float> &f, float px, float py, float ox, float oy) {
			const float fx = px - ox, fy = clampf(py - oy, 0.0f, float(AH - 1));
			const float flx = std::floor(fx), fly = std::floor(fy);
			const float tx = fx - flx, ty = fy - fly;
			int x0 = int(flx) % AW;
			if (x0 < 0) x0 += AW;
			const int x1 = x0 + 1 == AW ? 0 : x0 + 1;
			const int y0 = int(fly), y1 = std::min(y0 + 1, AH - 1);
			const float a = f[size_t(y0) * AW + x0], b = f[size_t(y0) * AW + x1];
			const float cc = f[size_t(y1) * AW + x0], d = f[size_t(y1) * AW + x1];
			return (a + (b - a) * tx) + ((cc + (d - cc) * tx) - (a + (b - a) * tx)) * ty;
		};
		for_chunks([&](int ax, int ay, size_t c) {
			const size_t r = right(ax, ay);
			if (au_[c] != 0.0f) {
				// au sits at (ax + 1, ay + 0.5).
				const size_t up = ay > 0 ? c - size_t(AW) : c, upr = ay > 0 ? r - size_t(AW) : r;
				const float vv = 0.25f * (av_[c] + av_[r] + (ay > 0 ? av_[up] + av_[upr] : 0.0f));
				au2_[c] = sample(au_, float(ax) + 1.0f - clampf(au_[c] * adv, -kMaxTrace, kMaxTrace),
						float(ay) + 0.5f - clampf(vv * adv, -kMaxTrace, kMaxTrace), 1.0f, 0.5f);
			} else {
				au2_[c] = 0.0f;
			}
			if (av_[c] != 0.0f) {
				// av sits at (ax + 0.5, ay + 1).
				const size_t d = c + size_t(AW), l = left(ax, ay);
				const float uu = 0.25f * (au_[c] + au_[l] + au_[d] + au_[d - c + l]);
				av2_[c] = sample(av_, float(ax) + 0.5f - clampf(uu * adv, -kMaxTrace, kMaxTrace),
						float(ay) + 1.0f - clampf(av_[c] * adv, -kMaxTrace, kMaxTrace), 0.5f, 1.0f);
			} else {
				av2_[c] = 0.0f;
			}
		});
		for_chunks([&](int, int, size_t c) {
			au_[c] = au2_[c];
			av_[c] = av2_[c];
		});
	}
	// 4e. Wind at the centres, in cells per tick.
	const float scale = float(kAirCell);
	for_chunks([&](int ax, int ay, size_t c) {
		if (!open(c)) {
			awx_[c] = awy_[c] = 0.0f;
			return;
		}
		awx_[c] = clampf(0.5f * (au_[left(ax, ay)] + au_[c]) * scale, -kMaxWind, kMaxWind);
		awy_[c] = clampf(0.5f * ((ay > 0 ? av_[c - size_t(AW)] : 0.0f) + av_[c]) * scale, -kMaxWind, kMaxWind);
	});
	// ... and over closed air cells from their open neighbours, so the wind
	// reaches the surface of a pile or the skin of a body.
	for_chunks([&](int ax, int ay, size_t c) {
		if (open(c)) return;
		float sx = 0.0f, sy = 0.0f;
		int n = 0;
		const size_t nb[4] = { left(ax, ay), right(ax, ay), ay > 0 ? c - size_t(AW) : c, ay + 1 < AH ? c + size_t(AW) : c };
		for (size_t j : nb) {
			if (j == c || !open(j)) continue;
			const int jx = int(j % size_t(AW)), jy = int(j / size_t(AW));
			sx += 0.5f * (au_[left(jx, jy)] + au_[j]);
			sy += 0.5f * ((jy > 0 ? av_[j - size_t(AW)] : 0.0f) + av_[j]);
			n++;
		}
		awx_[c] = n > 0 ? clampf(sx / float(n) * scale, -kMaxWind, kMaxWind) : 0.0f;
		awy_[c] = n > 0 ? clampf(sy / float(n) * scale, -kMaxWind, kMaxWind) : 0.0f;
	});

	// 5. Sleep, wake, stats. Per chunk: still air goes to sleep after a
	// while; moving air wakes the cells it can move.
	std::vector<float> max_wind(list.size(), 0.0f), energy(list.size(), 0.0f);
	const float gas_wake = 0.02f;
	const float heavy_wake = std::min(F.powder_wind * 0.5f, F.liquid_wind * 0.5f);
	pool_->parallel_for(int(list.size()), [&](int n) {
		const int ci = list[size_t(n)];
		const int ax0 = (ci % cw_) * kAirPerChunk, ay0 = (ci / cw_) * kAirPerChunk;
		float most = 0.0f, mw = 0.0f, en = 0.0f;
		for (int ay = ay0; ay < ay0 + kAirPerChunk; ay++) {
			for (int ax = ax0; ax < ax0 + kAirPerChunk; ax++) {
				const size_t c = size_t(ay) * size_t(AW) + size_t(ax);
				most = std::max({ most, std::fabs(ap_[c]), std::fabs(au_[c]), std::fabs(av_[c]) });
				const float s = std::fabs(awx_[c]) + std::fabs(awy_[c]);
				if (open(c)) {
					mw = std::max(mw, s);
					en += awx_[c] * awx_[c] + awy_[c] * awy_[c];
				}
				const int gas = aloose_[c] & 15, heavy = aloose_[c] >> 4;
				if ((gas > 0 && s > gas_wake) || (heavy > 0 && s > heavy_wake))
					wake_area(ax * kAirCell + kAirCell / 2, ay * kAirCell + kAirCell / 2, kAirCell / 2 + 1);
			}
		}
		max_wind[size_t(n)] = mw;
		energy[size_t(n)] = en;
		uint8_t &ttl = achunk_ttl_[size_t(ci)];
		if (most > kStill) ttl = kAirTtl;
		else if (ttl > 0) ttl--;
		if (ttl == 0 && !achunk_warm_[size_t(ci)]) {
			for (int ay = ay0; ay < ay0 + kAirPerChunk; ay++) {
				const size_t row = size_t(ay) * size_t(AW) + size_t(ax0);
				std::fill(ap_.begin() + row, ap_.begin() + row + kAirPerChunk, 0.0f);
				std::fill(au_.begin() + row, au_.begin() + row + kAirPerChunk, 0.0f);
				std::fill(av_.begin() + row, av_.begin() + row + kAirPerChunk, 0.0f);
				std::fill(awx_.begin() + row, awx_.begin() + row + kAirPerChunk, 0.0f);
				std::fill(awy_.begin() + row, awy_.begin() + row + kAirPerChunk, 0.0f);
			}
		}
	});
	for (size_t n = 0; n < list.size(); n++) {
		stats_.air_max_wind = std::max(stats_.air_max_wind, max_wind[n]);
		stats_.air_wind_energy += energy[n];
	}
	stats_.air_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

// ------------------------------------------------------------------ cells in the wind

// Moves a loose cell with the wind, if the wind is strong enough for it.
// Gases go with any breeze; powders and liquids only with a strong wind
// (more for heavier ones). Returns true if the cell moved.
bool World::air_drift(int x, int y, const Material &M, uint32_t &rng) {
	float wx, wy;
	if (!air_wind(x, y, wx, wy)) return false;
	const size_t i = idx(x, y);
	const uint8_t reg = region_[i];
	if (reg != 0 && size_t(reg - 1) < vessels_.size() && vessels_[size_t(reg - 1)].sealed) return false;
	const float s = std::sqrt(wx * wx + wy * wy);
	float eff;
	const float heft = std::max(M.density, 1.0f) / 1000.0f;
	switch (M.phase) {
		case Phase::Gas: eff = s * air_feel.gas_drift; break;
		case Phase::Powder: {
			const float thr = air_feel.powder_wind * heft;
			eff = (s - thr) / std::max(thr, 0.3f) * air_feel.powder_drift;
			break;
		}
		case Phase::Liquid: {
			const float thr = air_feel.liquid_wind * heft;
			eff = (s - thr) / std::max(thr, 0.3f) * air_feel.liquid_drift;
			break;
		}
		default: return false;
	}
	if (eff <= 0.0f) return false;
	eff = std::min(eff, 3.0f);
	int steps = int(eff);
	if (rand01_a(rng) < eff - float(steps)) steps++;
	if (steps == 0) return false;

	// Dither between the two nearest of the 8 directions.
	static const int D8x[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
	static const int D8y[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
	const float oct = std::atan2(wy, wx) * (4.0f / 3.14159265f);
	const float lo = std::floor(oct);
	const int dk = (int(lo) + (rand01_a(rng) < oct - lo ? 1 : 0)) & 7;
	const uint8_t stamp = uint8_t((tick_ & 0x7F) | 0x80);
	bool moved = false;
	int cx = x, cy = y;
	for (int n = 0; n < steps; n++) {
		bool went = false;
		// Straight on, else glance off to one side.
		const int side = (next_rand_a(rng) & 1) ? 1 : -1;
		const int tries[3] = { dk, (dk + side) & 7, (dk - side) & 7 };
		for (int t = 0; t < (n == 0 ? 3 : 1) && !went; t++) {
			const int tx = wrap_x(cx + D8x[tries[t]]), ty = cy + D8y[tries[t]];
			if (ty < 0 || ty >= h_) continue;
			const size_t j = idx(tx, ty);
			if (owner_[j] != 0 || stamp_[j] == stamp) continue;
			const MatId q = mat_[j];
			bool ok = q == kEmpty;
			// Powders and liquids blow through gases, pushing them aside.
			if (!ok && M.phase != Phase::Gas && mats_[q].phase == Phase::Gas) ok = true;
			if (!ok) continue;
			try_move(cx, cy, tx, ty);
			cx = tx;
			cy = ty;
			went = moved = true;
		}
		if (!went) break;
	}
	return moved;
}

void World::note_explosion(int x, int y, float atm) {
	const size_t c = size_t(y / kAirCell) * size_t(aw_) + size_t(x / kAirCell);
	asrc_[c].fetch_add(int(atm * 1000.0f), std::memory_order_relaxed);
	asrc_any_.store(true, std::memory_order_relaxed);
}

// ------------------------------------------------------------------ bodies in the wind

// Pressure around a body pushes it from high to low, and wind drags it.
// Measured on a ring just outside it.
void World::apply_air_to_bodies() {
	if (air_calm_ || air_feel.body_push <= 0.0f) return;
	const float g = vessel_feel.gravity * kTicksPerSecond * kTicksPerSecond;
	constexpr int kRing = 16;
	for (Vessel &v : vessels_) {
		if (!v.alive || !v.body || v.held) continue;
		const b2BodyId body = b2LoadBodyId(v.body);
		const b2Pos pos = b2Body_GetPosition(body);
		const double R = double(v.shape.radius) + 1.5;
		double fx = 0.0, fy = 0.0, wx = 0.0, wy = 0.0;
		int n = 0;
		for (int k = 0; k < kRing; k++) {
			const double a = (double(k) + 0.5) * (6.283185307 / kRing);
			const double nx = std::cos(a), ny = std::sin(a);
			const int ay = int(std::floor((double(pos.y) + ny * R) / kAirCell));
			if (ay < 0 || ay >= ah_) continue;
			const int ax = wrap_x(int(std::floor(double(pos.x) + nx * R))) / kAirCell;
			const size_t c = size_t(ay) * size_t(aw_) + size_t(ax);
			fx -= double(ap_[c]) * nx;
			fy -= double(ap_[c]) * ny;
			wx += awx_[c];
			wy += awy_[c];
			n++;
		}
		if (n == 0) continue;
		const double skin = 6.283185307 * R / kRing;
		fx *= skin * kPressureForce;
		fy *= skin * kPressureForce;
		wx /= n;
		wy /= n;
		if (std::fabs(wx) + std::fabs(wy) > 0.02) {
			const b2Vec2 bv = b2Body_GetLinearVelocity(body);
			const double rx = wx - double(bv.x) / kTicksPerSecond, ry = wy - double(bv.y) / kTicksPerSecond;
			const double rs = std::hypot(rx, ry);
			const double d = kWindDrag * 2.0 * R * kTicksPerSecond * kTicksPerSecond * rs;
			fx += d * rx;
			fy += d * ry;
		}
		fx *= air_feel.body_push;
		fy *= air_feel.body_push;
		const double mass = std::max(0.01f, b2Body_GetMass(body));
		// Gentle drafts do not wake a body at rest.
		if (std::hypot(fx, fy) < 0.03 * mass * g) continue;
		b2Body_ApplyForce(body, b2Vec2{ float(fx), float(fy) }, pos, true);
	}
}

// ------------------------------------------------------------------ vessels and the room

float World::air_over_near(double x, double y, int reach) const {
	if (aloft_) return aloft_outside_;
	if (air_calm_) return 0.0f;
	const int ax = wrap_x(int(std::floor(x))) / kAirCell, ay = int(std::floor(y)) / kAirCell;
	double sum = 0.0;
	int n = 0;
	for (int dy = -reach; dy <= reach; dy++) {
		const int yy = ay + dy;
		if (yy < 0 || yy >= ah_) continue;
		for (int dx = -reach; dx <= reach; dx++) {
			const size_t c = size_t(yy) * size_t(aw_) + size_t(((ax + dx) % aw_ + aw_) % aw_);
			if (aopen_[c] < kOpenMin) continue;
			sum += ap_[c];
			n++;
		}
	}
	return n > 0 ? float(sum / n) : 0.0f;
}

void World::air_puff(double x, double y, double atm_cells, double dx, double dy, double speed, AirPuffCause cause) {
	if (!air_feel.enabled || (!(atm_cells > 0.0) && speed <= 0.0)) return;
	if (aloft_) {
		blows_.push_back({ x, y, atm_cells, dx, dy, speed, true, cause });
		return;
	}
	SimEvent e;
	e.tick = tick_;
	e.type = SimEventType::AirPuff;
	e.x = float(std::fmod(std::fmod(x, double(w_)) + w_, double(w_)));
	e.y = float(y);
	e.value = float(atm_cells);
	e.data = uint32_t(cause);
	events_.push(e);
	// Spread so no air cell takes more than a few atm at once.
	const double per = 4.0;
	const double r = std::clamp(std::sqrt(std::max(atm_cells, 0.0) / per / 3.14159), 1.0, 6.0);
	const int R = int(std::ceil(r));
	const int ax = wrap_x(int(std::floor(x))) / kAirCell, ay = int(std::floor(y)) / kAirCell;
	std::vector<size_t> cells;
	for (int oy = -R; oy <= R; oy++) {
		const int yy = ay + oy;
		if (yy < 0 || yy >= ah_) continue;
		for (int ox = -R; ox <= R; ox++) {
			if (ox * ox + oy * oy > r * r + 0.5) continue;
			cells.push_back(size_t(yy) * size_t(aw_) + size_t(((ax + ox) % aw_ + aw_) % aw_));
		}
	}
	if (cells.empty()) return;
	const float each = float(std::max(atm_cells, 0.0) / double(cells.size()));
	const float ju = float(dx * speed / kAirCell), jv = float(dy * speed / kAirCell);
	for (size_t c : cells) {
		ap_[c] = clampf(ap_[c] + each, kMinOver, kMaxOver);
		au_[c] = clampf(au_[c] + ju, -kMaxFace, kMaxFace);
		av_[c] = clampf(av_[c] + jv, -kMaxFace, kMaxFace);
		const int cx = int(c % size_t(aw_)) / kAirPerChunk, cy = int(c / size_t(aw_)) / kAirPerChunk;
		achunk_ttl_[size_t(cy) * cw_ + cx] = kAirTtl;
	}
	air_calm_ = false;
}

void World::add_air_pressure(float x, float y, float radius, float atm) {
	const double r = std::max(1.0, double(radius) / kAirCell);
	const int R = int(std::ceil(r));
	const int ax = wrap_x(int(std::floor(x))) / kAirCell, ay = int(std::floor(y)) / kAirCell;
	for (int oy = -R; oy <= R; oy++) {
		const int yy = ay + oy;
		if (yy < 0 || yy >= ah_) continue;
		for (int ox = -R; ox <= R; ox++) {
			if (ox * ox + oy * oy > r * r + 0.5) continue;
			const int xx = ((ax + ox) % aw_ + aw_) % aw_;
			const size_t c = size_t(yy) * size_t(aw_) + size_t(xx);
			ap_[c] = clampf(ap_[c] + atm, kMinOver, kMaxOver);
			achunk_ttl_[size_t(yy / kAirPerChunk) * cw_ + size_t(xx / kAirPerChunk)] = kAirTtl;
		}
	}
	air_calm_ = false;
}

void World::push_air(float x, float y, float radius, float vx, float vy, float amount) {
	if (aloft_) {
		gusts_.push_back({ x, y, radius, vx, vy, amount });
		return;
	}
	const double r = std::max(1.0, double(radius) / kAirCell);
	const int R = int(std::ceil(r));
	const int ax = wrap_x(int(std::floor(x))) / kAirCell, ay = int(std::floor(y)) / kAirCell;
	const float a = clampf(amount, 0.0f, 1.0f);
	const float tu = clampf(vx / kAirCell, -kMaxFace, kMaxFace), tv = clampf(vy / kAirCell, -kMaxFace, kMaxFace);
	for (int oy = -R; oy <= R; oy++) {
		const int yy = ay + oy;
		if (yy < 0 || yy >= ah_) continue;
		for (int ox = -R; ox <= R; ox++) {
			if (ox * ox + oy * oy > r * r + 0.5) continue;
			const int xx = ((ax + ox) % aw_ + aw_) % aw_;
			const size_t c = size_t(yy) * size_t(aw_) + size_t(xx);
			au_[c] += (tu - au_[c]) * a;
			av_[c] += (tv - av_[c]) * a;
			achunk_ttl_[size_t(yy / kAirPerChunk) * cw_ + size_t(xx / kAirPerChunk)] = kAirTtl;
		}
	}
	air_calm_ = false;
}

AirSample World::air_at(float x, float y) const {
	AirSample s;
	s.temperature = ambient_temp;
	const int iy = int(std::floor(y));
	if (iy < 0 || iy >= h_) return s;
	const size_t c = size_t(iy / kAirCell) * size_t(aw_) + size_t(wrap_x(int(std::floor(x))) / kAirCell);
	s.pressure = 1.0f + ap_[c];
	s.vx = awx_[c];
	s.vy = awy_[c];
	s.temperature = atemp_[c];
	s.open = aopen_[c] >= kOpenMin;
	return s;
}

void World::write_air_data(int x0, int y0, int w, int h, uint8_t *out) const {
	auto byte = [](float v) { return uint8_t(clampf(128.0f + 40.0f * v, 0.0f, 255.0f) + 0.5f); };
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			uint8_t *o = out + (size_t(y) * size_t(w) + size_t(x)) * 4;
			const int ay = y0 + y;
			if (ay < 0 || ay >= ah_) {
				o[0] = o[1] = o[2] = 128;
				o[3] = 0;
				continue;
			}
			const size_t c = size_t(ay) * size_t(aw_) + size_t(((x0 + x) % aw_ + aw_) % aw_);
			o[0] = byte(ap_[c]);
			o[1] = byte(awx_[c]);
			o[2] = byte(awy_[c]);
			o[3] = aopen_[c] >= kOpenMin ? 255 : 0;
		}
	}
}

} // namespace alx
