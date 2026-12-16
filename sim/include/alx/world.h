// The world grid: a horizontally wrapping ring of cells, split into chunks
// that sleep when nothing in them changes.
#pragma once

#include "alx/material.h"
#include "alx/thread_pool.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace alx {

constexpr int kChunkSize = 64;
// Cells never move further than this per tick, so chunks two apart in the
// checkerboard never write to the same cells.
constexpr int kMaxReach = kChunkSize / 2 - 1;

struct CellInfo {
	MatId material = kEmpty;
	float temperature = 0.0f;
	uint8_t life = 0;
	uint8_t seed = 0;
	Essences essences{};
	bool chunk_awake = false;
};

struct StepStats {
	int awake_chunks = 0;
	int hot_chunks = 0;
	double move_ms = 0.0;
	double heat_ms = 0.0;
};

class World {
public:
	// width must be a multiple of 2 * kChunkSize (ring wraps in x),
	// height a multiple of kChunkSize.
	World(int width, int height, unsigned threads = 0);

	int width() const { return w_; }
	int height() const { return h_; }
	uint64_t tick() const { return tick_; }

	const MaterialTable &materials() const { return mats_; }
	// Replaces the material table from TOML text. Cells keep their ids, so
	// reorder materials only by appending. Returns false and fills error on failure.
	bool load_materials(std::string_view toml_text, std::string &error);

	void step();
	const StepStats &last_stats() const { return stats_; }

	float ambient_temp = 20.0f;

	// Editing. x wraps; y outside the grid is ignored.
	void set_cell(int x, int y, MatId m);
	void set_cell(int x, int y, MatId m, float temperature);
	void paint_circle(int cx, int cy, int radius, MatId m, bool only_empty);
	void heat_circle(int cx, int cy, int radius, float delta);
	void clear();

	MatId material_at(int x, int y) const;
	float temperature_at(int x, int y) const;
	CellInfo cell_info(int x, int y) const;
	int count(MatId m) const;

	int wrap_x(int x) const {
		x %= w_;
		return x < 0 ? x + w_ : x;
	}

	// Writes 4 bytes per cell for the renderer: material id (lo, hi),
	// seed, temperature (-50..1500 C mapped to 0..255). x0 wraps.
	void write_render_data(int x0, int y0, int w, int h, uint8_t *out) const;

	// 1 byte per chunk: bit0 awake (moving), bit1 hot (heat flowing).
	int chunks_x() const { return cw_; }
	int chunks_y() const { return ch_; }
	void write_chunk_activity(uint8_t *out) const;

private:
	struct Chunk {
		// Dirty rect for this tick (inclusive, chunk-local). Empty if min > max.
		int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
		// Dirty rect being built for next tick; written by neighbors too.
		std::atomic<int> nx0{ kChunkSize }, ny0{ kChunkSize }, nx1{ -1 }, ny1{ -1 };
		bool hot = false;
		std::atomic<bool> hot_next{ false };
	};

	size_t idx(int x, int y) const { return size_t(y) * size_t(w_) + size_t(x); }
	Chunk &chunk_at(int x, int y) { return chunks_[size_t(y / kChunkSize) * cw_ + size_t(x / kChunkSize)]; }

	void on_materials_changed();
	void wake(int x, int y); // x already wrapped, y in range
	void wake_area(int x, int y, int r);
	void init_cell(size_t i, MatId m, float temperature);

	void update_chunk(int cx, int cy, uint32_t rng_seed);
	void update_cell(int x, int y, uint32_t &rng);
	bool try_move(int x, int y, int nx, int ny);
	void swap_cells(size_t a, size_t b);
	void change_material(int x, int y, MatId into);
	void heat_chunk(int cx, int cy);

	int w_, h_, cw_, ch_;
	uint64_t tick_ = 0;
	MaterialTable mats_;
	MatId fire_id_ = kNoMat;
	std::unique_ptr<ThreadPool> pool_;
	std::unique_ptr<Chunk[]> chunks_; // atomics: not movable, so not a vector

	// Cell arrays (structure of arrays).
	std::vector<MatId> mat_;
	std::vector<float> temp_;
	std::vector<float> temp_next_;
	std::vector<uint8_t> life_;
	std::vector<uint8_t> seed_;
	std::vector<uint8_t> stamp_; // tick stamp of the last move, so a cell moves once per tick
	std::vector<Essences> ess_;

	StepStats stats_;
};

} // namespace alx
