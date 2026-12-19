// The world grid: a horizontally wrapping ring of cells, split into chunks
// that sleep when nothing in them changes.
#pragma once

#include "alx/material.h"
#include "alx/thread_pool.h"
#include "alx/vessel.h"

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
	double vessel_ms = 0.0;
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
	// Replaces the material table from a substance library (see
	// MaterialTable::load_library). Ids are stable across reloads; cells of a
	// substance that no longer exists become air.
	bool load_library(const std::vector<std::string_view> &substances, std::string_view reactions,
			std::string &error);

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
	// The same window, 4 bytes per cell: the cell's four essences.
	void write_render_essences(int x0, int y0, int w, int h, uint8_t *out) const;

	// ---------------------------------------------------------- vessels
	// See vessel.h. Ids are small integers, reused after removal.
	VesselFeel vessel_feel;

	// Adds a vessel whose wall centroid sits at (x, y). If that spot is
	// blocked it is moved up until it fits. Returns the id, or -1 if the
	// shape is empty or 255 vessels already exist.
	int add_vessel(const VesselShape &shape, MatId wall_material, float x, float y);
	// Removes the walls; whatever was inside stays (and spills).
	void remove_vessel(int id);
	void clear_vessels();
	// The vessel whose wall or inside covers the cell, or -1.
	int vessel_at(int x, int y) const;
	// Picks the vessel up by the world point (wx, wy).
	void grab_vessel(int id, float wx, float wy);
	// Where the held vessel's grab point should go, and its target angle (radians).
	void set_vessel_target(int id, float wx, float wy, float angle);
	void release_vessel(int id);
	bool vessel_info(int id, VesselInfo &out) const;
	std::vector<int> vessel_ids() const;
	// Cells of material m inside the vessel right now (kNoMat = any non-empty).
	int vessel_contents(int id, MatId m = kNoMat) const;
	// Cells that vessel moves could not find room for and deleted (should stay 0).
	int vessel_lost_cells() const { return vessel_lost_; }

	// 1 byte per chunk: bit0 awake (moving), bit1 hot (heat flowing).
	int chunks_x() const { return cw_; }
	int chunks_y() const { return ch_; }
	void write_chunk_activity(uint8_t *out) const;

private:
	struct Pose {
		double x = 0, y = 0; // world position of the shape's centroid (x unwrapped)
		double a = 0;        // angle, radians
	};

	struct Vessel {
		bool alive = false;
		VesselShape shape;
		MatId wall_mat = kEmpty;
		Pose pose;
		Pose stamped_pose;
		bool stamped = false;
		double vx = 0, vy = 0, av = 0; // per tick
		bool held = false;
		float grab_lx = 0, grab_ly = 0; // grab point, local mask coords
		double tx = 0, ty = 0, ta = 0;   // hand target
		bool resting = false;
		int rest_check = 0;
		int still_ticks = 0;
		double hist_x[2] = { 0, 0 }, hist_y[2] = { 0, 0 };
		int hist_n = 0;
		float qx = 0, qy = 0, qvx = 0, qvy = 0; // apparent gravity and its rate (slosh spring)
		bool sloshing = false;
		std::vector<float> wall_temp;       // per mask pixel
		std::vector<uint32_t> wall_cells;   // world cell indices stamped as walls
		std::vector<uint32_t> wall_local;   // matching mask pixel index
		std::vector<uint32_t> inside_cells; // world cells marked inside
		int contents = 0;
	};

	// Apparent gravity for cells inside each vessel (index = vessel id + 1).
	struct RegionGravity {
		bool active = false;
		float gx = 0, gy = 0;
	};

	// A lifted cell: everything that moves with it.
	struct CellData {
		MatId mat;
		float temp;
		uint8_t life, seed;
		Essences ess;
		int8_t fx, fy;
	};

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
	bool touches(int x, int y, MatId m) const; // a 4-neighbor is m
	bool touches_phase(int x, int y, Phase p) const;
	bool in_motion(size_t j) const;
	float sticky_anchor(int x, int y, MatId m, bool side_only) const;
	bool clump_supported(int x, int y, MatId m, int fdx, int fdy) const;
	bool corrode(int x, int y, const Material &M, uint32_t &rng);
	bool empty_neighbor(int x, int y, uint32_t &rng, int &ox, int &oy) const;
	// stamp_displaced = false lets whatever was at (nx, ny) still update this tick.
	bool try_move(int x, int y, int nx, int ny, bool stamp_displaced = true);
	void swap_cells(size_t a, size_t b);
	void change_material(int x, int y, MatId into);
	void heat_chunk(int cx, int cy);

	// Vessels (vessels.cpp)
	void update_vessels();
	void update_vessel(int id, Vessel &v);
	void advance_vessel(int id, Vessel &v, double dx, double dy, double da, bool pivot_grab,
			double pivot_x, double pivot_y, bool &hit_x, bool &hit_y, bool &hit_a);
	bool vessel_blocked(int id, const Vessel &v, const Pose &p) const;
	bool vessel_supported(int id, const Vessel &v, const Pose &p, double *min_x, double *max_x, double *cy) const;
	void raster_vessel(const Vessel &v, const Pose &p, std::vector<uint32_t> *walls,
			std::vector<uint32_t> *wall_local, std::vector<uint32_t> *inside) const;
	void restamp_vessel(int id, Vessel &v);
	void unstamp_vessel(int id, Vessel &v);
	void place_displaced(int id, std::vector<CellData> &cells, std::vector<uint32_t> &origins);
	CellData read_cell(size_t i) const;
	void write_cell(size_t i, const CellData &d);
	void clear_cell(size_t i);
	double wrap_dx(double dx) const;
	void wake_box(double x, double y, double r);
	bool area_quiet(double x, double y, double r) const;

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
	std::vector<int8_t> fx_, fy_;    // sub-cell offset (1/256 cell) so carried cells move smoothly
	std::vector<uint8_t> owner_;     // vessel id + 1 for stamped wall cells (positional)
	std::vector<uint8_t> region_;    // vessel id + 1 for cells inside a vessel (positional)

	std::vector<Vessel> vessels_;
	RegionGravity region_grav_[256];
	int vessel_lost_ = 0;
	std::vector<int> bfs_seen_; // scratch, tick stamp per cell
	int bfs_stamp_ = 0;

	StepStats stats_;
};

} // namespace alx
