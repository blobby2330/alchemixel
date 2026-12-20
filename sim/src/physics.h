// Box2D state behind World's vessels. Private to the sim library.
//
// Units: Box2D's length unit is one cell (b2SetLengthUnitsPerMeter tells it
// how many cells make a metre, which scales its tolerances), time is seconds
// (one sim tick = 1/60 s) and mass is "water cells": one cell of water weighs 1.
#pragma once

#include "alx/world.h"

#include <box2d/box2d.h>

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace alx {

// Box2D is tuned for objects 0.1 to 10 metres across. A 30-cell beaker at 20
// cells per metre is 1.5 m, and the solver's slop is 0.1 cell.
constexpr float kCellsPerMeter = 20.0f;
constexpr float kTicksPerSecond = 60.0f;
constexpr int kPhysicsSubsteps = 4;

// Vessel colliders are the mask's wall rectangles grown by this much (a
// rounded box). The grid raster marks a cell as wall when a wall pixel comes
// within 0.3 cells of its centre, per axis, so two vessels whose rasters
// would touch the same cell are always at least ~0.85 cells apart. Growing
// both colliders by half a cell (less Box2D's slop) keeps their rasters apart
// whenever Box2D keeps their colliders apart. Against terrain any gap works,
// because a terrain cell's samples lie inside the cell.
constexpr float kShapeRadius = 0.5f;

// Collision categories.
enum : uint64_t {
	kCatSolid = 1,  // solid cells (and the floor and ceiling)
	kCatPowder = 2, // powder cells: dropped vessels rest on sand, held ones scoop through it
	kCatVessel = 4,
};

// An axis-aligned run of cells, inclusive, in some local grid.
struct CellRect {
	int16_t x0, y0, x1, y1;
	uint8_t cat;
	bool operator<(const CellRect &o) const {
		if (y0 != o.y0) return y0 < o.y0;
		if (x0 != o.x0) return x0 < o.x0;
		if (y1 != o.y1) return y1 < o.y1;
		if (x1 != o.x1) return x1 < o.x1;
		return cat < o.cat;
	}
	bool operator==(const CellRect &o) const {
		return x0 == o.x0 && y0 == o.y0 && x1 == o.x1 && y1 == o.y1 && cat == o.cat;
	}
};

// Greedy split of a w x h bitmap into rectangles: each run in a row grows
// down as far as the cells under it are all set and unclaimed.
template <typename F>
void decompose_rects(int w, int h, uint8_t cat, F &&is_set, std::vector<CellRect> &out) {
	std::vector<uint8_t> claimed(size_t(w) * size_t(h), 0);
	for (int y = 0; y < h; y++) {
		int x = 0;
		while (x < w) {
			if (claimed[size_t(y) * w + x] || !is_set(x, y)) {
				x++;
				continue;
			}
			int x1 = x;
			while (x1 + 1 < w && !claimed[size_t(y) * w + x1 + 1] && is_set(x1 + 1, y)) x1++;
			int y1 = y;
			for (;;) {
				const int ny = y1 + 1;
				if (ny >= h) break;
				bool full = true;
				for (int k = x; k <= x1 && full; k++) full = !claimed[size_t(ny) * w + k] && is_set(k, ny);
				if (!full) break;
				y1 = ny;
			}
			for (int yy = y; yy <= y1; yy++)
				for (int k = x; k <= x1; k++) claimed[size_t(yy) * w + k] = 1;
			out.push_back(CellRect{ int16_t(x), int16_t(y), int16_t(x1), int16_t(y1), cat });
			x = x1 + 1;
		}
	}
}

// Static colliders for one chunk of the grid. Keyed by unwrapped chunk x, so
// the chunks next to the ring seam can exist twice: once on each side.
struct TerrainChunk {
	bool built = false;
	uint64_t checked_tick = 0;
	std::array<uint64_t, kChunkSize> solid{}, powder{}; // one bit per cell
	std::vector<CellRect> rects;                       // chunk-local, sorted
	std::vector<b2ShapeId> shapes;                     // parallel to rects
};

struct Physics {
	b2WorldId world = b2_nullWorldId;
	b2BodyId ground = b2_nullBodyId; // holds the terrain, floor and ceiling shapes
	std::unordered_map<int64_t, TerrainChunk> terrain;
	std::vector<b2ShapeId> bounds;   // floor and ceiling
	int terrain_shapes = 0;
	std::vector<uint8_t> phase;      // material id -> Phase, refreshed with the material table
	std::vector<float> density;      // material id -> density / 1000 (water = 1)
	std::vector<float> viscosity;    // material id -> viscosity
	size_t table_size = 0;
	// Per vessel id: the vessel whose walls it passes through for now (a
	// stopper popping out of a neck), or -1. See World::ignoring.
	std::array<int16_t, 256> ignore_parent;
	Physics() { ignore_parent.fill(-1); }
};

} // namespace alx
