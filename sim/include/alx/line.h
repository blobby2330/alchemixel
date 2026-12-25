// Fluid and gas lines: soft see-through tubes that carry substances from one
// place in the shop to another. See World's notes on lines in world.h.
#pragma once

#include "alx/material.h"

#include <cstdint>

namespace alx {

// Cells side by side in a tube. A tube of length L holds L slots of kLineBore cells.
constexpr int kLineBore = 2;

// Tuning ([lines] in vessels.toml). Per tick and in cells, pressures in atm.
struct LineFeel {
	float head = 0.005f;      // pressure per cell of height of a liquid as heavy as water
	float speed = 1.2f;       // how fast contents move at 1 atm of difference (slots per tick), before max_speed
	float max_speed = 0.8f;   // slots per tick (< 1)
	float tap_pressure = 0.8f; // how hard a tap pushes, atm over the room
	float hold = 2.0f;        // overpressure a well seated end holds back
	float blow = 1.2f;        // difference across a clog of grains that pushes it through
	float slip = 0.03f;       // chance per step that a grain falls behind the flow (more at bends and going up)
	float cooling = 0.004f;   // share of the difference to the air around it a tube's contents lose per tick
	float slack = 1.05f;      // a new line is this much longer than the way it has to go
	float max_length = 320.0f;
};

// What an end of a line is on.
enum class LineEndKind : uint8_t {
	Open = 0,  // fixed where it was put, in the room or in an open vessel (then it goes along with it)
	Hand = 1,  // in the player's hand
	Loose = 2, // hangs and whips about
	Valve = 3, // on a vessel's valve lid
	Tap = 4,   // on a tap (World::Port)
};
struct LineEnd {
	LineEndKind kind = LineEndKind::Open;
	float x = 0, y = 0; // world position (Valve and Tap: found by the World)
	int id = -1;        // Valve: vessel. Tap: port. Open: the vessel it hangs in, or -1 (found by the World)
};

struct LineEndInfo {
	LineEnd at;
	float dx = 0, dy = 1;  // which way it points, out of the tube
	float over = 0;        // pressure in the tube there, atm over the room
	float seat = 1;        // 1 pushed on tight .. 0 falling off; it leaks below kLineLeak
	float strain = 0;      // 0 .. 1: rattling, and at 1 it pops off
	bool leaking = false;
	bool shut = false;     // nothing gets through (a shut valve or tap, a tip against something solid)
};
constexpr float kLineLeak = 0.7f;

struct LineInfo {
	LineEndInfo end[2];
	int length = 0;       // slots
	float flow = 0;       // cells per tick through it, smoothed; + is from end 0 to end 1
	float slack = 1;      // how much longer it is made than the way it has to go
	int one_way = 0;      // a one-way valve in it: +1 lets only 0 -> 1 through, -1 only 1 -> 0, 0 none
	int filled = 0;       // cells that are not air
	// The first clog, if any.
	int clog = -1;        // slot in its middle, or -1
	int clog_length = 0;  // slots
	MatId clog_mat = kEmpty;
	bool clog_frozen = false; // something solid: it has to melt (grains can be shaken loose)
	float clog_x = 0, clog_y = 0;
	float clog_over = 0;  // the pressure behind it, atm over the room
};

} // namespace alx
