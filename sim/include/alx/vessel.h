// Vessels: rigid containers (beakers, vials, flasks) that live in the world grid.
//
// A vessel is a pixel mask. Its wall pixels are stamped into the grid as solid
// cells each tick it moves, so liquids, powders and gases collide with it like
// any other solid. Cells inside it are carried along rigidly when it moves, and
// while it accelerates they feel an apparent gravity (gravity minus the
// vessel's acceleration, with a little sloshing spring) so that swirling,
// jerking and setting it down make the contents move.
#pragma once

#include "alx/material.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace alx {

// Pixel classes in a vessel mask.
enum : uint8_t { kVesselNone = 0, kVesselWall = 1, kVesselInside = 2 };

struct VesselShape {
	int w = 0, h = 0;
	std::vector<uint8_t> px; // w * h, kVessel* per pixel
	float cx = 0.0f, cy = 0.0f; // wall centroid, local pixel coords (pixel centers at +0.5)
	float radius = 0.0f;        // furthest mask corner from the centroid
	int inside_count = 0;

	uint8_t at(int x, int y) const {
		return (x < 0 || y < 0 || x >= w || y >= h) ? uint8_t(kVesselNone) : px[size_t(y) * size_t(w) + size_t(x)];
	}

	// Builds a shape from RGBA8 pixels (row-major, 4 bytes per pixel).
	// Wall: opaque (alpha >= 128) and bright (r, g and b >= 128), e.g. white.
	// Inside: opaque blue (b >= 128, r < 128). Optional: when a mask has no blue
	// pixels the inside is found automatically: a cell is inside when, in the
	// upright vessel, there is wall to its left, to its right and below it.
	// Returns false (and fills error) if there are no wall pixels.
	bool from_rgba(const uint8_t *rgba, int width, int height, std::string &error);
};

// Feel tuning, all per sim tick (60 ticks per second) and in cells.
// Loaded from game/data/vessels.toml.
struct VesselFeel {
	float gravity = 0.2f;        // cells/tick^2, for dropped vessels and for the contents
	float follow = 0.35f;        // held: fraction of the distance to the hand covered per tick
	float max_speed = 5.0f;      // held: cells per tick
	float max_accel = 0.6f;       // held: cells per tick^2 (limits how hard a mouse flick jerks)
	float tilt_follow = 0.25f;   // held: fraction of the angle to the target turned per tick
	float tilt_speed = 4.0f;     // held: max degrees per tick
	float slosh_gain = 1.0f;     // how strongly the vessel's acceleration tilts the contents' gravity
	float slosh_freq = 1.0f;     // multiplies the natural slosh frequency (from vessel width)
	float slosh_damping = 0.2f;  // 0..1 damping ratio of the slosh spring
	float throw_scale = 1.0f;    // velocity kept when let go
	float ground_friction = 0.7f;
	float topple_accel = 0.004f; // radians/tick^2 when the centre of mass overhangs the support
};

// A vessel type from vessels.toml: a name, a mask image and a wall material.
struct VesselTypeDef {
	std::string name;
	std::string mask;     // path to the mask image, relative to the game folder (res://)
	std::string material; // wall material name
};

// Parses vessels.toml. On failure returns false and fills error; feel and types
// are only written on success.
bool parse_vessel_config(std::string_view toml_text, VesselFeel &feel, std::vector<VesselTypeDef> &types,
		std::string &error);

struct VesselInfo {
	float x = 0, y = 0;     // world position of the wall centroid
	float angle = 0;        // radians, clockwise on screen
	float grab_x = 0, grab_y = 0; // world position of the grab point (if held)
	bool held = false;
	bool resting = false;
	bool sloshing = false;
	float gravity_x = 0, gravity_y = 0; // apparent gravity the contents feel
	int w = 0, h = 0;
	float cx = 0, cy = 0;   // centroid in the mask
	int contents = 0;       // non-empty cells inside after the last move
};

} // namespace alx
