// The world grid: a horizontally wrapping ring of cells, split into chunks
// that sleep when nothing in them changes.
#pragma once

#include "alx/events.h"
#include "alx/line.h"
#include "alx/material.h"
#include "alx/thread_pool.h"
#include "alx/vessel.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace alx {

struct Physics; // Box2D state, private to the sim (src/physics.h)
struct PhysicsDeleter {
	void operator()(Physics *p) const;
};

constexpr int kChunkSize = 64;
// How far down a cell at a chunk border looks to tell a falling column from
// a resting pile (see World::move_cell).
constexpr int kFallLookahead = 16;
// Cells never move further than this per tick, so chunks two apart in the
// checkerboard never write to the same cells.
constexpr int kMaxReach = kChunkSize / 2 - 1;
// The open air is simulated on a coarse grid: one air cell is this many cells
// on a side, so a sim chunk holds 16 x 16 air cells.
constexpr int kAirCell = 4;
constexpr int kAirPerChunk = kChunkSize / kAirCell;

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
	double physics_ms = 0.0; // Box2D's share of vessel_ms
	int awake_bodies = 0;
	int terrain_shapes = 0;  // static colliders Box2D currently holds for the grid
	double air_ms = 0.0;
	int air_cells = 0;       // air cells stepped this tick (0 = the air is still everywhere)
	float air_max_wind = 0;  // fastest wind anywhere, cells per tick (for a wind sound)
	float air_wind_energy = 0; // sum of wind speed squared over the air cells (how windy the room is)
};

// The open air at a point (World::air_at).
struct AirSample {
	float pressure = 1.0f; // atm (1 = the room's normal pressure)
	float vx = 0, vy = 0;  // wind, cells per tick
	float temperature = 20.0f; // average over the air and gas in that air cell
	bool open = true;      // air can flow there (not solid or liquid)
};

class World {
public:
	// width must be a multiple of 2 * kChunkSize (ring wraps in x),
	// height a multiple of kChunkSize.
	World(int width, int height, unsigned threads = 0);
	~World();
	World(const World &) = delete;
	World &operator=(const World &) = delete;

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

	// Editing. x wraps; y outside the grid is ignored. Writing over a vessel
	// wall breaks that wall pixel (WallLossCause::Erase).
	void set_cell(int x, int y, MatId m);
	void set_cell(int x, int y, MatId m, float temperature);
	// Paints a disc. Vessel walls are left alone, except by the eraser
	// (m == kEmpty), which breaks them.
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
	// Where the held vessel's grab point should go, and its target angle
	// (radians). pace (0..1] slows how fast the hand moves and turns (the
	// careful key).
	void set_vessel_target(int id, float wx, float wy, float angle, float pace = 1.0f);
	void release_vessel(int id);
	// Takes the body out of the world whole, contents and all (into the
	// player's hotbar), with the bodies sitting in it (see vessel_riders).
	// Contents that are not inside it (spilt) stay behind.
	// False (and nothing changes) if there is no such body.
	bool stow_vessel(int id, StowedBody &out);
	// Puts a stowed body back upright with its wall centroid at (x, y) (moved
	// up until it fits, as add_vessel), its contents inside it. Returns the id
	// or -1.
	int unstow_vessel(const StowedBody &b, float x, float y);
	bool vessel_info(int id, VesselInfo &out) const;
	// A name for the game's use; it stays with the body when it is stowed or lifted.
	void set_vessel_name(int id, const std::string &name);
	std::string vessel_name(int id) const;
	// The bodies that sit in this one, and in those: any with its centroid, or
	// a quarter of its pixels, where the outer one's inside is. Not those
	// a clamp or the hand holds. Outer ones first.
	std::vector<int> vessel_riders(int id) const;
	// The cells a stowed body, riders and all, would cover upright at (x, y),
	// for icons. Later cells are drawn over earlier ones.
	void stowed_raster(const StowedBody &b, float x, float y, std::vector<LiftCell> &out) const {
		out.clear();
		raster_stowed(b, Pose{ x, y, 0.0 }, out);
	}

	// ---------------------------------------------------------- clamps
	// A clamp holds a body still where it is, tilt and all, by one of its
	// connection points (BodyExtras). What the clamp is fixed to is up to the
	// game layer: the World only keeps the body from moving. Grabbing, lifting
	// or stowing the body takes it out of the clamp, and the clamp loses its
	// grip when the walls it holds at the point are gone.

	// Connection points and art for a body, e.g. right after it was added.
	// Mask coordinates.
	void set_body_extras(int id, std::shared_ptr<const BodyExtras> extras);
	// World positions (x wrapped) of a body's or a lifted thing's connection points.
	std::vector<std::pair<float, float>> clamp_points(int id) const;
	std::vector<std::pair<float, float>> lift_clamp_points(int lift) const;
	// Clamps the body by that connection point. False if there is no such point
	// or nothing solid near it to hold.
	bool clamp_vessel(int id, int point);
	void unclamp_vessel(int id);
	// The conditional art (clamped, corked) that shows on a lifted thing.
	// Cells may lie over those of lift_raster.
	void lift_art(int lift, std::vector<LiftCell> &out) const;

	// ---------------------------------------------------------- lifting
	// A held body can be lifted out of the grid, towards the player: it
	// follows the hand like any held body but touches nothing, so it passes
	// in front of everything, and is put down again where there is room. A
	// handful of powder is lifted the same way, as loose grains.
	//
	// What is in a lifted body keeps moving, heating and reacting: each one
	// lives in a small World of its own (Lift::live), stepped by this one,
	// where a hand holds it as here. Whatever comes out of it (a poured
	// stream, fumes, a popped cork, a tube tipped out of its rack) moves over
	// into this World where it is, as soon as there is room there; over
	// something solid it falls on in front until there is. A vessel whose
	// walls give way under pressure comes back into this World to burst (see
	// give_way), and a body that breaks up or melts away in the hand is no
	// longer lifted: its handle is gone and the pieces are here.
	//
	// Lifts are named by handles (>= 1; 0 = none).

	// Lifts a body, held at the world point (wx, wy). 0 if there is no such body.
	int lift_vessel(int id, float wx, float wy);
	// Lifts a stowed body straight out of the hotbar, upright, centred there.
	int lift_stowed(const StowedBody &b, float x, float y);
	// Takes the loose powder within diameter / 2 of (x, y) into the hand. Only
	// grains on the same side of a vessel's wall as (x, y), and none out of
	// sealed vessels. 0 if there is none.
	int lift_powder(float x, float y, float diameter);
	// The grains lift_powder would take: world cells, x unwrapped.
	std::vector<std::pair<int, int>> powder_in_reach(float x, float y, float diameter) const;
	void set_lift_target(int lift, float wx, float wy, float angle, float pace = 1.0f);
	bool lift_info(int lift, LiftInfo &out) const;
	std::vector<int> lift_ids() const;
	// The cells it would take up where it is now, for drawing.
	bool lift_raster(int lift, std::vector<LiftCell> &out) const;
	// Whether it can be put down here, or up to `reach` cells away (the
	// nearest such place). A body needs its walls clear of solids and other
	// bodies, and nothing solid where its inside goes; loose matter gets
	// pushed aside. Nothing can be put into a sealed vessel. Powder fits
	// wherever some of it is not inside something solid.
	LiftFit lift_fit(int lift, float reach) const;
	// Puts it down (at the place lift_fit finds). True if it went, and then
	// the handle is gone and vessel is the new body's id (-1 for powder).
	// False: no room, and it stays lifted.
	bool lower_lift(int lift, float reach, int &vessel);
	// From the hand into the hotbar. False for powder and unknown handles.
	bool stow_lift(int lift, StowedBody &out);
	// Throws it away.
	void forget_lift(int lift);
	std::vector<int> vessel_ids() const;
	// Cells of material m inside the vessel right now (kNoMat = any non-empty).
	int vessel_contents(int id, MatId m = kNoMat) const;
	// Cells that vessel moves could not find room for and deleted (should stay 0).
	int vessel_lost_cells() const { return vessel_lost_; }
	// The world cells the vessel's walls and inside cover, as stamped into the
	// grid now (see scan_vessel_shape). For renderers. False if no such vessel.
	bool vessel_raster(int id, std::vector<VesselRasterCell> &out) const;
	// Called for every lost wall pixel (see WallLoss), during step().
	std::function<void(const WallLoss &)> on_wall_loss;

	// ---------------------------------------------------------- pressure
	// A vessel is sealed when part of its inside cannot reach the outside air
	// through anything but solids: a stopper in its neck, or a closed shape.
	// The sealed part's pressure, in atm, is the gas in it over the room it
	// has: every air cell counts 1 and every gas cell its gas_expansion, each
	// scaled by its absolute temperature over the ambient one. Liquids and
	// powders take room but add none. So heating a stoppered flask raises its
	// pressure, boiling water in it raises it a lot, and under pressure
	// liquids boil later (VesselFeel::boil_shift). When the overpressure
	// passes what the weakest stopper holds (its burst_pressure), the stopper
	// pops out as a rigid body and the contents spray after it; if the walls
	// are weaker (hot glass is weaker), the vessel bursts instead.
	//
	// Plugs the vessel's mouth (where its inside meets the outside, in the
	// mask) with `thickness` rows of material m, pushing whatever was there
	// aside. Returns the cells placed (0 if no such vessel or no mouth).
	int stopper_vessel(int id, MatId m, int thickness = 3);
	// ---------------------------------------------------------- lids
	// Puts a lid of material m on the vessel, in place of the one it has, or
	// (LidKind::None) takes it off, which lets the pressure out. A valve
	// starts shut. False if there is no such vessel or no mouth to close, or
	// nothing to take off.
	bool set_lid(int id, LidKind kind, MatId m = kEmpty);
	// How far a valve lid is open, 0..1. While it is, gas (and liquid that
	// reaches it) goes out through it, driven by the pressure inside and by
	// its weight, and air comes back in when the pressure inside is lower.
	// It comes out at VesselInfo's outlet, into the room.
	void set_valve(int id, float setting);

	// ---------------------------------------------------------- ports
	// Where the workshop's plumbing meets the simulation: taps, out of which
	// a substance comes, and drains, which swallow the liquid and powder that
	// gets to them. Fixed places in the world, not bodies.
	struct Port {
		bool drain = false;
		int x = 0, y = 0, w = 1, h = 1; // the cells it fills or empties (x wraps)
		MatId mat = kEmpty;             // tap: what comes out
		float rate = 0;                 // cells per tick (0 = shut)
	};
	struct PortInfo {
		Port port;
		int moved = 0;      // cells in the last tick
		int64_t total = 0;  // cells since it was made
	};
	// Ports are named by handles (>= 1). clear() removes them all.
	int add_port(const Port &p);
	void set_port_rate(int port, float rate);
	void remove_port(int port) { ports_.erase(port); }
	bool port_info(int port, PortInfo &out) const;

	// ---------------------------------------------------------- lines
	// A line joins two ends: valve lids, taps, or just somewhere in the room
	// (over a beaker, down in a basin). It hangs behind the simulation like a
	// rope and touches nothing. Inside is no simulation of its own but a queue
	// of real cells, kLineBore side by side: they keep their mixture, heat and
	// essences, cool towards the air the tube hangs in (so steam condenses on
	// the way), freeze, melt and react with their neighbours.
	//
	// The contents move by the pressure at both ends (a sealed vessel's, the
	// open air's, the depth of the liquid the end is in) and by their own
	// weight, so a line siphons; valves, taps and thick liquids slow them
	// down. What does not fit out at the far end waits.
	//
	// What goes wrong shows, and can be put right by hand:
	// - Grains fall behind at bends and on the way up. Where they fill the tube
	//   they jam: the tube swells behind the clog and runs dry past it.
	//   Squeezing and shaking the spot (work_line) loosens it, a solvent eats
	//   it, enough pressure (`blow`) pushes it through. Contents that froze
	//   solid have to be warmed.
	// - An end under too much pressure rattles, then pops off and whips about,
	//   spraying. Rattling and pulling work it loose, and a loose end leaks
	//   until it is pushed back on (seat_line_end).
	// - Flow the wrong way: raise the source, or fit a one-way valve.
	// Line* events tell of each.
	//
	// Lines are named by handles (>= 1); clear() removes them. An end is 0 or 1.
	int add_line(const LineEnd &a, const LineEnd &b); // 0 if an end cannot go there
	// Takes the line away; what was in it spills where it hung.
	void remove_line(int line);
	// Puts an end somewhere else. For the Hand kind call it every tick with
	// where the hand is: the tube gets as long as it needs to. False (and it
	// stays as it was) if there is no such valve or tap, or it is taken.
	bool set_line_end(int line, int end, const LineEnd &to);
	void seat_line_end(int line, int end); // pushes it back on
	void set_line_one_way(int line, int dir);
	// How much longer than the way between its ends the line is, 1 (pulled
	// straight, so that nothing stays behind in a sag) to 2.
	void set_line_slack(int line, float slack);
	// Squeezes and shakes the tube near (x, y); amounts add up, and at 1 the
	// grains there come loose. True if there was a clog to work on.
	bool work_line(int line, float x, float y, float amount);
	// The nearest free valve or tap within reach. False if there is none.
	bool line_port_near(float x, float y, float reach, LineEnd &out) const;
	// Everything on tap `from` goes over to tap `to` (the workshop was edited).
	void move_line_port(int from, int to);
	std::vector<int> line_ids() const;
	bool line_info(int line, LineInfo &out) const;
	// The nearest line whose tube passes within reach of (x, y), or 0, and the slot there.
	int line_at(float x, float y, float reach, int &slot) const;
	// The material in a slot (kEmpty = air), for tests and probes.
	MatId line_cell(int line, int slot, int lane) const;
	int line_contents(int line, MatId m = kNoMat) const; // kNoMat = anything but air
	// Draws the lines over a window: contents as write_render_data does (0
	// where there is none) and their essences, and the tubes as RGBA (not
	// premultiplied) to go over them. only > 0: just that line. False (and
	// nothing is written) if there is none in the window.
	bool write_line_data(int x0, int y0, int w, int h, uint8_t *cells, uint8_t *essences, uint8_t *tubes, int only = 0) const;

	// ---------------------------------------------------------- covers
	// Places something in front of the simulation hides, such as a cabinet
	// with its doors shut: nothing lifted can be put down there. What is
	// behind goes on as ever. Replaces the list; clear() empties it.
	struct Cover {
		int x = 0, y = 0, w = 0, h = 0; // cells (x wraps)
	};
	void set_covers(std::vector<Cover> covers) { covers_ = std::move(covers); }
	bool covered(int x, int y) const;

	// ---------------------------------------------------------- chunks
	// Rigid bodies made of substances: a rock, a log, a lump of salt, drawn
	// or stamped as one piece. They are vessels with a wall pixel per cell,
	// each keeping its own substance, so they fall, tumble, burn, melt and
	// break like any vessel, and fall apart when cut in two.
	struct ChunkCell {
		int x, y;  // world cell (x wraps)
		MatId mat;
	};
	// Makes one rigid body of the listed cells at their places, thrown at
	// (vx, vy) cells per tick. Cells that are not empty are left out. Returns
	// the body id, or -1 if nothing was placed.
	int add_chunk(const std::vector<ChunkCell> &cells, float vx = 0.0f, float vy = 0.0f);
	// Turns the solid at (x, y) and everything of the same substance touching
	// it into a rigid body, so it falls. Refused (-1) for walls of vessels and
	// for pieces bigger than max_cells (the floor).
	int loosen(int x, int y, int max_cells = 4096);

	// A pressure blast at (x, y): loose cells within radius are thrown
	// outwards and rigid bodies get a kick. strength ~ atm of overpressure.
	void blast(float x, float y, float strength, float radius);

	// ---------------------------------------------------------- air
	// The open air: a coarse grid of pressure and wind (one air cell per
	// kAirCell x kAirCell cells) over everything that is not solid, liquid,
	// a rigid body or a sealed vessel's inside. Pressure spreads as a wave and
	// pushes wind from high to low; hot air rises and draws cooler air in
	// behind it; the wind carries itself, the air's heat, gases, smoke and
	// fire, and when strong enough powders and liquids; pressure differences
	// and wind push rigid bodies. A sealed vessel holds against the air
	// around it, so it bursts on the difference (and a strong enough blast
	// outside crushes it); whatever a popped stopper or a burst lets out puffs
	// into the room. Explosive substances (their `explosive` field) add
	// pressure where they burn. Air sleeps where it is still, so a calm room
	// costs nothing.
	AirFeel air_feel;
	int air_width() const { return aw_; }
	int air_height() const { return ah_; }
	AirSample air_at(float x, float y) const;
	// Adds `atm` of pressure spread over a disc (negative = suction).
	void add_air_pressure(float x, float y, float radius, float atm);
	// Blows: wind (vx, vy) cells per tick over a disc, mixed in by `amount` (0..1).
	void push_air(float x, float y, float radius, float vx, float vy, float amount = 0.5f);
	// 4 bytes per air cell of the window (in air cells, x0 wraps): pressure
	// (128 + 40 x atm over the room, clamped), wind x and y (128 + 40 x cells
	// per tick), and 255 where air can flow (0 where it cannot).
	void write_air_data(int x0, int y0, int w, int h, uint8_t *out) const;

	// ---------------------------------------------------------- tools
	// Anything held is a tool. Each tick a held body works the cells next to
	// its walls: pixels of other bodies, and loose powders. How hard it works
	// them is how fast it rubs past them (relative speed) plus how hard the
	// hand pushes it on (VesselInfo::push: how far the hand is ahead of the
	// grab point, because something is in the way). Only what is no harder
	// than the tool's own surface gives: a stone pestle grinds rock to grit
	// (the substance's grind_into), crumbles salt lumps, grinds glass shards
	// to dust and squeezes juice out of herbs (squeeze_into, squeeze_left);
	// pressed hard on glass (crush_press), it cracks it. A wooden spoon only
	// crumbles softer things, and a brush (bristles of hardness ~1) just
	// sweeps. Grind and Squeeze events report the work for sound.

	// ---------------------------------------------------------- events
	// Things that happened, for sound and cosmetic effects. See events.h.
	const EventRing &events() const { return events_; }
	void push_event(const SimEvent &e) { events_.push(e); }

	// 1 byte per chunk: bit0 awake (moving), bit1 hot (heat flowing).
	int chunks_x() const { return cw_; }
	int chunks_y() const { return ch_; }
	void write_chunk_activity(uint8_t *out) const;

private:
	// The small World of a lifted body: shares the threads and the materials.
	World(int width, int height, std::shared_ptr<ThreadPool> pool);

	struct Pose {
		double x = 0, y = 0; // world position of the shape's centroid (x unwrapped)
		double a = 0;        // angle, radians
	};

	// A cell taken out of the grid: everything that moves with it.
	struct CellData {
		MatId mat;
		float temp;
		uint8_t life, seed;
		Essences ess;
		int8_t fx, fy;
	};
	// One of a vessel's contents, relative to its centroid.
	struct Carried {
		CellData d;
		double lx, ly;
	};

	struct Vessel {
		bool alive = false;
		std::string name;
		VesselShape shape;
		MatId wall_mat = kEmpty;
		Pose pose;
		Pose stamped_pose;
		bool stamped = false;
		uint64_t body = 0;               // b2BodyId (b2StoreBodyId)
		std::vector<uint64_t> shapes;    // b2ShapeIds of the wall colliders
		bool held = false;
		float grab_lx = 0, grab_ly = 0; // grab point, local mask coords
		double tx = 0, ty = 0, ta = 0;   // hand target
		double pace = 1.0;               // of the hand (set_vessel_target)
		double burden = 0;               // held: what sits in it weighs (see vessel_riders)
		int carrier = -1;                // the held body this one sits in
		bool through_powder = false;     // collision filter (physics_set_through_powder)
		bool resting = false;            // body asleep
		int rest_check = 0;
		// Loads from the last update: mass and centre of mass (body local,
		// relative to the wall centroid) and buoyancy.
		double mass = 0, com_lx = 0, com_ly = 0, inertia = 0;
		double buoy = 0, buoy_x = 0, buoy_y = 0; // lift and where it acts (world)
		double submerged = 0, drag_visc = 0;
		bool was_submerged = false;
		MatId splash_mat = kEmpty;
		double wall_mass = 0, wall_mx = 0, wall_my = 0, wall_mrr = 0; // walls only, mask coords
		int wall_pixels = 0, wall_lost = 0;
		float last_impact = 0, max_impact = 0;
		double vx = 0, vy = 0, av = 0;   // from the body, per tick
		double hist_x[2] = { 0, 0 }, hist_y[2] = { 0, 0 };
		int hist_n = 0;
		float qx = 0, qy = 0, qvx = 0, qvy = 0; // apparent gravity and its rate (slosh spring)
		double swing_a = 0, swing_w = 0; // hand swing off the target angle (radians, per tick)
		float agitation = 0;             // smoothed shaking (see VesselFeel)
		float fizz = 0;                  // gas shaken out of fizzy contents (air cells)
		float push = 0, grinding = 0;    // tool work (tools.cpp)
		bool sloshing = false;
		std::vector<float> wall_temp;       // per mask pixel
		std::vector<uint32_t> wall_cells;   // world cell indices stamped as walls
		std::vector<uint32_t> wall_local;   // matching mask pixel index
		std::vector<uint32_t> inside_cells; // world cells marked inside
		std::vector<uint32_t> gap_cells;    // wall cells another body held at the last stamp (claimed once free)
		std::vector<uint32_t> nested_cells; // inside cells that belong to a smaller body in it (claimed once free)
		std::vector<Carried> carried;       // its contents, while it is out of the grid to be stamped anew
		bool picked_up = false;
		int contents = 0;
		// Pressure (update_pressure).
		bool sealed = false;
		float pressure = 1.0f;
		float outside = 1.0f; // the open air's pressure at the weakest point
		float stopper_rating = 0.0f, wall_rating = 0.0f;
		MatId stopper_mat = kEmpty;
		uint32_t weak_wall = 0, weak_stopper = 0; // the cells that give first
		std::vector<uint32_t> pocket;       // sealed inside cells (world indices)
		uint64_t pressure_tick = 0;         // last tick the pocket was measured
		// Bodies that just came apart (a popped stopper and its vessel, the
		// shards of a shattered one) share a group and pass through each
		// other's walls until ignore_until, so they can separate.
		int parent = -1;  // the vessel this body came out of (informational)
		int group = -1;
		uint64_t ignore_until = 0;
		uint64_t sag_tick = 0;     // last tick hot walls were let sag
		float hit_x = 0, hit_y = 0; // where the hardest hit of the last tick landed
		bool clamped = false;
		float clamp_lx = 0, clamp_ly = 0; // the connection point, mask coords
		float clamp_grip = 0;             // walls this near the point hold the clamp
		VesselLid lid;
		float valve_flow = 0, valve_acc = 0; // cells through the valve last tick, and the fraction left over
	};

	// Something lifted out of the grid (lift.cpp).
	struct Lift {
		double tx = 0, ty = 0, ta = 0, pace = 1.0; // where the hand wants it
		// A handful: grains relative to the hand, which is at pose.
		bool loose = false;
		StowedBody body;
		Pose pose;
		double vx = 0, vy = 0;
		// A body: held in its own World. A cell (x, y) there is (x + ox, y + oy) here.
		std::unique_ptr<World> live;
		int id = -1;
		int ox = 0, oy = 0;
		double x = 0; // where the body last was in it
	};

	// Apparent gravity for cells inside each vessel (index = vessel id + 1).
	struct RegionGravity {
		bool active = false;
		float gx = 0, gy = 0;
		float loosen = 0; // 0..1: shaking loosens clumps and sticky cells inside by this much
	};

	// Lines (lines.cpp).
	struct LineEndState {
		LineEndKind kind = LineEndKind::Open;
		int id = -1;           // vessel or port
		uint64_t body = 0;     // the vessel's, to notice when another took over its id
		float lx = 0, ly = 0;  // Open in a vessel: where, in mask coordinates
		float side = 1;        // Valve: which side of it the tube leaves
		double x = 0, y = 0;   // x unwrapped, near the rest of the tube
		double dx = 0, dy = 1; // out of the tube
		float seat = 1, strain = 0, over = 0, leak = 0;
		bool shut = false;
	};
	struct Line {
		LineEndState end[2];
		std::vector<CellData> cells;  // kLineBore per slot
		std::vector<uint8_t> jam;     // per slot: grains stuck fast
		std::vector<uint16_t> loose;  // per slot: ticks its grains do not jam
		std::vector<float> over;      // per slot: atm over the room
		std::vector<double> x, y, px, py; // rope nodes, now and a tick ago
		std::vector<float> sx, sy, bend;  // per slot: where it is, and how sharply it turns there
		int still = 0;                // ticks the rope has hung still
		float acc[2] = { 0, 0 };      // steps not yet taken: at each end (0 also when nothing is in the way)
		float flow = 0;               // slots per tick, smoothed
		int64_t travel = 0;           // slots moved so far, for drawing
		int one_way = 0;
		float slack = 0;              // 0: as LineFeel has it
		float work = 0;               // squeezing done
		float blow = 0;
		bool clogged = false;
		int slots() const { return int(jam.size()); }
	};

	// A wall cell that changed material (melted, burnt, ...), queued by
	// whichever thread changed it and handled on the stepping thread.
	struct PendingLoss {
		uint32_t cell;
		uint8_t owner; // vessel id + 1
		WallLossCause cause;
	};

	struct Chunk {
		// Dirty rect for this tick (inclusive, chunk-local). Empty if min > max.
		int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
		// Dirty rect being built for next tick; written by neighbors too.
		std::atomic<int> nx0{ kChunkSize }, ny0{ kChunkSize }, nx1{ -1 }, ny1{ -1 };
		bool hot = false;
		std::atomic<bool> hot_next{ false };
		std::atomic<bool> waiters{ false }; // cells here waited on a falling column below this tick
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
	void move_cell(int x, int y, uint32_t &rng, bool retry);
	void retry_waiters(int cx, int cy, uint32_t rng);
	float sticky_anchor(int x, int y, MatId m, bool side_only) const;
	bool clump_supported(int x, int y, MatId m, int fdx, int fdy) const;
	bool corrode(int x, int y, const Material &M, uint32_t &rng);
	bool empty_neighbor(int x, int y, uint32_t &rng, int &ox, int &oy) const;
	// stamp_displaced = false lets whatever was at (nx, ny) still update this tick.
	bool try_move(int x, int y, int nx, int ny, bool stamp_displaced = true);
	void swap_cells(size_t a, size_t b);
	void change_material(int x, int y, MatId into, WallLossCause cause);
	void note_wall_loss(size_t i, WallLossCause cause); // any thread
	void heat_chunk(int cx, int cy);

	// Vessels (vessels.cpp)
	void update_vessels();
	void drive_held_vessel(Vessel &v, const std::vector<int> &riders);
	// How a hand carrying `mass` moves: how strong it still is (0.25..1), and
	// one tick of its velocity towards something (dx, dy) away. ax, ay: the
	// change it made.
	double hand_strength(double mass) const;
	void steer_hand(double strength, double pace, double dx, double dy, double &vx, double &vy, double &ax,
			double &ay) const;
	void settle_vessel_pose(int id, Vessel &v); // verify Box2D's pose against the grid, restamp, slosh
	void update_slosh(int id, Vessel &v);
	void update_fizz(int id, Vessel &v); // shaking a sealed vessel releases gas from fizzy liquids
	bool vessel_blocked(int id, const Vessel &v, const Pose &p) const;
	void compute_vessel_loads(int id, Vessel &v);
	void apply_vessel_loads(Vessel &v);
	void process_wall_losses();
	void wall_shape_changed(int id, Vessel &v);
	int alloc_vessel_id();
	// add_vessel at a pose: moved up until it fits, or (exact) just there.
	int add_vessel_at(const VesselShape &shape, MatId wall_material, Pose p, bool exact);
	int unstow_at(const StowedBody &b, Pose p, bool exact);
	bool stow_one(int id, StowedBody &out);      // without its riders
	int unstow_one(const StowedBody &b, Pose p, bool exact);
	static Pose rider_pose(const StowedBody &outer, const Pose &p, const StowedRider &r);
	void raster_stowed(const StowedBody &b, const Pose &p, std::vector<LiftCell> &out) const;
	void raster_one(const StowedBody &b, const Pose &p, std::vector<LiftCell> &out) const;
	MatId wall_mat_at(const Vessel &v, size_t local) const {
		return v.shape.mat.empty() ? v.wall_mat : v.shape.mat[local];
	}
	bool ignoring(const Vessel &v, uint8_t owner) const; // v passes through that vessel's walls for now
	void set_group(int id, Vessel &v, int group, uint64_t until);

	// Lifting (lift.cpp)
	void update_lifts();
	bool step_lift(Lift &l);     // one tick of a lifted body; false: it is no longer one
	void take_strays(Lift &l, bool all); // what left it (all: or is left over) comes into this World
	bool take_body(Lift &l, int id, bool all);
	void take_cell(const CellData &d, int x, int y);
	void replay_blows(Lift &l);  // its events, puffs and blasts happen here
	void give_way(Lift &l, int id);
	void end_lift(int lift);     // puts what is left of it here and forgets it
	int start_lift(const StowedBody &b, const Pose &p, double gx, double gy);
	Pose lift_pose(const Lift &l) const;
	int lift_x(const Lift &l, int x) const;
	bool in_hand(const Lift &l) const;
	void raster_live(const Lift &l, const std::vector<int> &ids, std::vector<LiftCell> &out) const;
	std::vector<int> lift_bodies(const Lift &l) const; // it and its riders, in l.live
	LiftFit fit_near(const std::vector<LiftCell> &cells, float reach) const;
	void update_ports(); // fittings.cpp
	// What touches the inside of the lid's plug (fittings.cpp).
	void plug_cells(int id, const Vessel &v, std::vector<uint32_t> &liquid, std::vector<uint32_t> &gas,
			std::vector<uint32_t> &powder, std::vector<uint32_t> &air);

	// Lines (lines.cpp)
	void update_lines();
	void update_line(int id, Line &l);
	bool line_on(LineEndKind kind, int id) const; // a line is on that valve or tap
	bool place_line_end(Line &l, int e); // finds where it is now; false if what it was on is gone
	void loosen_line_end(int id, Line &l, int e, SimEventType why);
	void fit_line_length(Line &l, int e);
	void move_rope(Line &l);
	void line_slots(Line &l) const;
	void line_chemistry(Line &l, uint32_t &rng);
	void line_settle(Line &l, uint32_t &rng);
	void line_jams(int id, Line &l);
	float head_over(int x, int y) const;
	void line_flow(int id, Line &l, uint32_t &rng);
	void line_strain(int id, Line &l, uint32_t &rng);
	bool line_blocked(const Line &l, int slot) const;
	bool line_take(Line &l, int e, bool only_matter, CellData &out, uint32_t &rng);
	bool line_give(Line &l, int e, const CellData &d, float speed, uint32_t &rng);
	bool emit_at(int x, int y, const CellData &d);
	void line_event(SimEventType t, double x, double y, float value, uint32_t data);

	bool lift_cell_blocked(int x, int y, bool wall) const;
	bool powder_can_go(int x, int y) const;
	bool drop_powder(const Lift &l);

	// Tools (tools.cpp)
	void update_tools();
	void work_with_tool(int id, Vessel &v, std::vector<std::pair<int, std::pair<float, float>>> &crush);

	// Breaking (glass.cpp)
	void update_breakage();
	void sag_vessel(int id, Vessel &v);
	// Splits the vessel into rigid shards around (x, y), each thrown outwards
	// at up to `kick` cells per tick on top of the vessel's own motion. Bits
	// too small to be bodies become the wall's shatter_into.
	void shatter_vessel(int id, double x, double y, double kick, WallLossCause cause, float value);
	bool split_if_disconnected(int id);
	int break_apart(int id, const std::vector<int> &piece_of, double x, double y, double kick, size_t min_size);

	// Air (air.cpp)
	void init_air();
	void clear_air();
	void update_air();
	void sample_air_chunk(int cx, int cy);
	void apply_air_to_bodies();
	// Pressure of the open air near (x, y), atm over the room's (open air cells
	// within `reach` air cells, averaged). 0 if there are none.
	float air_over_near(double x, double y, int reach) const;
	// Lets gas out into the room: `atm_cells` of overpressure (atm x air cells)
	// spread around (x, y), and a jet of `speed` cells per tick along (dx, dy).
	void air_puff(double x, double y, double atm_cells, double dx, double dy, double speed, AirPuffCause cause);
	// Wind at a cell for moving it (cells per tick), or false if still.
	bool air_wind(int x, int y, float &vx, float &vy) const {
		if (air_calm_) return false;
		const size_t c = size_t(y / kAirCell) * size_t(aw_) + size_t(x / kAirCell);
		vx = awx_[c];
		vy = awy_[c];
		return vx != 0.0f || vy != 0.0f;
	}
	bool air_drift(int x, int y, const Material &M, uint32_t &rng);
	void note_explosion(int x, int y, float atm); // any thread

	// Pressure (pressure.cpp)
	void update_pressures();
	void update_pressure(int id, Vessel &v);
	void pop_stopper(int id, Vessel &v);
	// Unseals the vessel: the plug that cell `seed` is part of comes out, as
	// a body thrown clear (fly) or gone (into the hand), and what was under
	// pressure after it.
	void open_stopper(int id, uint32_t seed, bool fly);
	bool lid_cell(const Vessel &v, uint32_t &cell) const; // a cell of its lid, if any is left
	void run_valve(int id, Vessel &v);
	void burst_vessel(int id, Vessel &v);
	void implode_vessel(int id, Vessel &v, float under);
	void eject_pocket(int id, double ox, double oy, double dx, double dy, double spread, int count, double reach);
	void blast_impl(double x, double y, double strength, double radius);
	bool throw_cell(CellData d, double ox, double oy, double ang, double far, uint8_t me);
	int new_bfs_mark();
	// Lifts the given cells (all solid, of one body's worth) out of the grid
	// and turns them into a new rigid body. Returns its id or -1.
	int detach_body(const std::vector<uint32_t> &cells, int parent, double vx, double vy, double av,
			bool auto_inside = false);
	int next_group_ = 0;

	// Rigid bodies (physics.cpp)
	void init_physics();
	void physics_on_materials_changed();
	void physics_create_body(int id, Vessel &v);
	void physics_destroy_body(Vessel &v);
	void physics_build_shapes(int id, Vessel &v);
	void physics_set_held(Vessel &v, bool held);
	void physics_set_through_powder(Vessel &v, bool on);
	void physics_refresh_terrain(double x0, double y0, double x1, double y1); // unwrapped cell AABB
	void physics_clear_terrain();
	void physics_wake_near(double x0, double y0, double x1, double y1);
	void physics_set_mass(Vessel &v);
	void physics_apply_feel();
	void physics_step();
	void physics_collect_events();
	Pose body_pose(const Vessel &v) const;
	void set_body_pose(Vessel &v, const Pose &p, double vx, double vy, double av); // per tick
	void raster_vessel(const Vessel &v, const Pose &p, std::vector<uint32_t> *walls,
			std::vector<uint32_t> *wall_local, std::vector<uint32_t> *inside) const;
	void restamp_vessel(int id, Vessel &v);
	void pick_up_vessel(int id, Vessel &v);
	// Fusing: a solid inside a vessel (a cork, ice, a lump drawn in it) is
	// not carried cell by cell, which shuffles it as the vessel turns; it
	// becomes a pixel of the body's mask with its own substance, so it turns
	// with the walls exactly, weighs, and blocks other bodies. Solids of the
	// world that the vessel's mouth passes over are never taken in.
	// fuse_solids returns true if anything was fused.
	bool fuse_solids(int id, Vessel &v);
	// Undoes the fusing of the mask pixel `local`: the world cell `keep`
	// (or, given kNoCell, the first one it is stamped into) becomes loose
	// contents, whatever it holds now; other copies of it are cleared.
	static constexpr uint32_t kNoCell = 0xFFFFFFFFu;
	void unfuse_pixel(int id, Vessel &v, uint32_t local, uint32_t keep);
	bool fused_cell(const Vessel &v, uint32_t cell) const; // a world cell stamped from a fused pixel
	std::vector<std::pair<float, float>> points_at(const VesselShape &s, const Pose &p) const;
	bool clamp_grips(const Vessel &v) const; // there is still wall where the clamp holds it
	void draw_body_art(int x0, int y0, int w, int h, uint8_t *out) const; // over write_render_data
	bool gap_freed(const Vessel &v) const; // a cell in gap_cells is free to claim now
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
	std::shared_ptr<ThreadPool> pool_;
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
	std::map<int, Lift> lifts_;
	int next_lift_ = 1;
	// In the small World of a lifted body: it has no open air of its own, so
	// puffs and blasts are noted for the World it is lifted out of, and a
	// vessel about to burst is only marked.
	bool aloft_ = false;
	struct Blow {
		double x, y, amount, dx, dy, reach; // reach: a puff's jet speed or a blast's radius
		bool puff;
		AirPuffCause cause;
	};
	std::vector<Blow> blows_;
	struct Gust {
		float x, y, radius, vx, vy, amount;
	};
	std::vector<Gust> gusts_; // push_air, noted the same way
	float aloft_outside_ = 0.0f; // over- or underpressure of the air around it
	int giving_way_ = -1;
	uint64_t aloft_cursor_ = 0; // of its events
	struct PortState {
		PortInfo info;
		float acc = 0; // fraction of a cell still to move
	};
	std::map<int, PortState> ports_;
	int next_port_ = 1;
	std::map<int, Line> lines_;
	int next_line_ = 1;
	std::vector<Cover> covers_;
	std::unique_ptr<Physics, PhysicsDeleter> phys_;
	VesselFeel applied_feel_;          // feel the Box2D world was last set up with
	std::vector<uint64_t> chunk_activity_tick_; // per chunk: last tick it was awake
	std::mutex loss_mu_;
	std::vector<PendingLoss> pending_losses_;
	EventRing events_;
	RegionGravity region_grav_[256];
	float region_pressure_[256];       // atm for cells inside each vessel (index = vessel id + 1; 1 = open)
	int vessel_lost_ = 0;
	std::vector<int> bfs_seen_; // scratch, tick stamp per cell
	int bfs_stamp_ = 0;

	// Air grid (air.cpp). Pressure is atm over the room's; face velocities
	// in air cells per tick: au_ on the face between an air cell and the one
	// to its right, av_ between it and the one below. awx_/awy_: the wind at
	// air cell centres in cells per tick, also filled in over closed air
	// cells from their open neighbours (the surface of a pile, a body's skin).
	int aw_ = 0, ah_ = 0;
	std::vector<float> ap_, au_, av_, ap2_, au2_, av2_, awx_, awy_;
	std::vector<uint8_t> aopen_;   // open cells in the air cell (0..kAirCell^2)
	std::vector<uint8_t> aloose_;  // gas cells (low nibble) and powder/liquid cells (high nibble), saturating at 15
	std::vector<float> atemp_;     // mean temperature of the open cells
	std::vector<uint8_t> achunk_ttl_;  // per sim chunk: ticks the air there stays awake
	std::vector<uint8_t> achunk_warm_; // per sim chunk: has air hot or cold enough to rise or sink
	std::vector<int> achunk_list_;     // scratch: chunks stepped this tick
	std::unique_ptr<std::atomic<int>[]> asrc_; // explosions this tick, per air cell (1/1000 atm)
	std::atomic<bool> asrc_any_{ false };
	bool air_calm_ = true;
	bool air_resample_all_ = true;
	float air_puff_explosion_ = 0.0f; // explosion pressure this tick, for one AirPuff event

	StepStats stats_;
};

} // namespace alx
