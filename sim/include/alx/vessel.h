// Vessels: rigid containers (beakers, vials, flasks) that live in the world grid.
//
// A vessel is a pixel mask. Its wall pixels are stamped into the grid as solid
// cells each tick it moves, so liquids, powders and gases collide with it like
// any other solid. Cells inside it are carried along rigidly when it moves, and
// while it accelerates they feel an apparent gravity (gravity minus the
// vessel's acceleration, with a little sloshing spring) so that swirling,
// jerking and setting it down make the contents move.
//
// Motion comes from a Box2D rigid body per vessel. The body's mass and centre
// of mass include whatever is inside it, liquids beside it push it up
// (buoyancy), and solid and powder cells near moving vessels are turned into
// static colliders. The grid stays the truth: every pose Box2D proposes is
// checked against the grid with the same conservative raster used to stamp the
// walls, and a pose that would overlap something solid is refused.
#pragma once

#include "alx/line.h"
#include "alx/material.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace alx {

// Pixel classes in a vessel mask.
enum : uint8_t { kVesselNone = 0, kVesselWall = 1, kVesselInside = 2 };

// Cells drawn over a body without being part of it: nothing touches them.
struct BodyArt {
	int x = 0, y = 0; // where its top-left cell is in the body's mask (may be outside it)
	int w = 0, h = 0;
	std::vector<MatId> mat; // w * h; 0 = nothing there
};

// What an object brings along besides its shape. It goes wherever the shape
// goes (into the hand, the hotbar and back), but not to the pieces it breaks
// into.
struct BodyExtras {
	// Where a clamp can take hold of it, in mask coordinates (pixel centres at
	// +0.5). None = it cannot be clamped.
	std::vector<std::pair<float, float>> points;
	BodyArt clamped; // shown while a clamp holds it
	BodyArt corked;  // shown while a stopper closes it
};

struct VesselShape {
	int w = 0, h = 0;
	std::vector<uint8_t> px; // w * h, kVessel* per pixel
	// Optional, w * h each: the material and look seed of every wall pixel, for
	// bodies made of more than one substance (chunks). Empty = every wall pixel
	// is the vessel's wall material, with seeds from a hash.
	std::vector<MatId> mat;
	std::vector<uint8_t> seed;
	// Optional, w * h: 1 where a wall pixel is a fused solid, not the
	// vessel's own wall: a cork, ice or a lump drawn inside that became part
	// of the body so it turns with it exactly (see World's fusing notes).
	// Such a pixel was kVesselInside, and becomes that again when the solid
	// melts, burns or pops out. Empty = nothing fused.
	std::vector<uint8_t> fused;
	float cx = 0.0f, cy = 0.0f; // wall centroid, local pixel coords (pixel centers at +0.5)
	float radius = 0.0f;        // furthest mask corner from the centroid
	int inside_count = 0;
	std::shared_ptr<const BodyExtras> extras; // may be null

	bool is_fused(size_t p) const { return !fused.empty() && fused[p] != 0; }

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

	// For shapes built in code (px filled in, w and h set): finds the inside
	// automatically if auto_inside (as from_rgba does for masks without blue)
	// and computes the centroid, radius and inside count. False if there are
	// no wall pixels.
	bool finish(bool auto_inside);
};

// What closes a vessel's mouth (World::set_lid).
enum class LidKind : uint8_t {
	None = 0,
	Cork = 1,    // pops when the pressure gets too high
	Stopper = 2, // holds until the vessel itself breaks
	Valve = 3,   // a stopper with a valve in it: lets gas and liquid through as far as it is open
};

// The lid on a vessel. The plug itself is a fused solid in the vessel's neck,
// so it burns, melts and pops as any stopper does; this says what it is for.
struct VesselLid {
	LidKind kind = LidKind::None;
	std::vector<uint32_t> px; // the mask pixels the plug was put in
	// Where the mouth lets out, in mask coordinates, and which way (unit).
	float x = 0, y = 0, nx = 0, ny = -1;
	float setting = 0; // valve: 0 shut .. 1 fully open
	float vented = 0;  // air let out through the valve that has not come back, in cells of air
};
// The valve's handle sits this many cells out from the mouth.
constexpr float kValveStem = 3.0f;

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
	// The hand. A held body's grab point follows the mouse at max_speed and
	// max_accel only while it weighs no more than hand_mass; heavier ones get
	// slower to start, stop and turn (by the square root of the ratio, down
	// to a quarter). Jerking the hand swings a body held off its centre of
	// mass about the grab point (swing), and the wrist pulls it back
	// (swing_spring, swing_damping).
	float hand_mass = 300.0f;    // in water cells (an empty 16 x 22 glass beaker weighs ~280, full of water ~520)
	float swing = 0.2f;          // 0 = rigid wrist
	float swing_spring = 0.03f;  // per tick^2: how quickly the wrist straightens it
	float swing_damping = 0.35f; // 0..1 damping ratio of the swing
	float max_swing = 25.0f;     // degrees either way
	// Shaking: a held body jiggled back and forth builds up agitation (about
	// 1 for a brisk shake, up to 4). Agitation above shake_threshold loosens
	// clumped powders and sticky liquids inside, and liquids with `fizz`
	// release gas into a sealed vessel (fizz_rate scales how fast).
	float shake_threshold = 0.4f;
	float fizz_rate = 0.02f;
	// Tools ([tools] in vessels.toml): how fast a held body wears down what it
	// rubs and presses against (grind_rate), squeezes liquid out of it
	// (squeeze_rate), and how hard a press cracks glass (crush_press: the
	// push, 0..1.5, at which a body of something that shatters breaks under
	// a tool at least as hard). The push is how far the hand is ahead of the
	// grab point, over push_reach cells.
	float grind_rate = 0.1f;
	float squeeze_rate = 0.06f;
	float crush_press = 1.2f;
	float push_reach = 8.0f;
	// The careful key and grabbing powders ([hand] in vessels.toml). The game
	// layer reads these: careful scales how far the hand moves and turns for
	// the same mouse motion, and is passed on as the pace of
	// set_vessel_target and set_lift_target.
	float careful = 0.25f;
	float handful = 8.0f;  // diameter in cells of the powder a hand takes
	float pinch = 4.0f;    // ... with the careful key held
	float lift_snap = 3.0f; // cells a lifted body may shift to fit where it is put down
	float clamp_reach = 16.0f; // cells between a connection point and a stand for a clamp to bridge
	// Rigid body contact feel (Box2D).
	float friction = 0.6f;            // against the bench and other vessels
	float restitution = 0.05f;        // bounce, 0..1
	float rolling_resistance = 0.02f; // slows round vessels rolling, 0..1
	float angular_damping = 0.05f;    // per second, always on
	float buoyancy = 1.0f;            // scales the lift liquids give (0 = vessels sink like stones)
	float fluid_drag = 8.0f;          // per second of damping when fully submerged in a thin liquid
	// Pressure in sealed vessels (see World's pressure notes in world.h).
	float boil_shift = 15.0f;   // degrees C a liquid's boiling point (and a gas's condensing point) rises per atm of overpressure
	float pop_speed = 2.5f;     // cells per tick a popped stopper leaves with at 1 atm of overpressure (grows with its square root)
	float blast = 1.0f;         // scales how hard a pop or burst throws contents and nearby things
	LineFeel lines;             // fluid and gas lines ([lines] in vessels.toml)
};

// Tuning of the open air (World's air grid, see world.h). [air] in vessels.toml.
struct AirFeel {
	bool enabled = true;
	float wave_speed = 0.45f;     // how fast pressure spreads: air cells per tick (< 0.7)
	float pressure_loss = 0.006f; // share of the over- or underpressure the room soaks up per tick
	float wind_loss = 0.012f;     // share of the wind lost per tick
	float advect = 0.4f;          // 0..1, how much the wind carries itself along (swirls, plumes); high values can ring
	float buoyancy = 0.006f;      // how hard hot air rises (and cold air sinks)
	float heat_carry = 1.0f;      // 0..1, how much the wind carries the air's heat
	float gas_drift = 1.0f;       // how readily gases, smoke and fire go with the wind
	float powder_drift = 1.0f;    // ... powders (above powder_wind)
	float liquid_drift = 1.0f;    // ... liquids (above liquid_wind)
	float powder_wind = 1.2f;     // cells per tick of wind before it moves powder of density 1000
	float liquid_wind = 2.0f;     // ... liquid of density 1000
	float body_push = 1.0f;       // scales how hard pressure and wind push rigid bodies
	float vent = 1.0f;            // scales the puff a popped stopper or a burst vessel lets into the room
};

// A vessel type from vessels.toml: a name, a mask image and a wall material.
struct VesselTypeDef {
	std::string name;
	std::string mask;     // path to the mask image, relative to the game folder (res://)
	std::string material; // wall material name
};

// Parses vessels.toml. On failure returns false and fills error; feel and types
// are only written on success.
// With air given, its [air] section is read too.
bool parse_vessel_config(std::string_view toml_text, VesselFeel &feel, std::vector<VesselTypeDef> &types,
		std::string &error, AirFeel *air = nullptr);

// Why a vessel lost a wall pixel.
enum class WallLossCause : uint8_t {
	Melt = 1,  // its temperature passed the wall material's melting point
	Burn = 2,  // a flammable wall burnt away
	React = 3, // a reaction turned it into something else (acid, ...)
	Decay = 4, // a wall material with a lifetime ran out
	Erase = 5, // edited away (erase brush, set_cell)
	Other = 6,
	Burst = 7,  // overpressure blew it out
	Impact = 8, // it shattered when something hit it hard
	Grind = 9,  // a tool wore it away, squeezed it or crushed it
};
const char *wall_loss_cause_name(WallLossCause c);

// Reported once per lost wall pixel, on the thread that calls World::step(),
// at the start of the tick after it happened (or of the next step, for edits
// made between steps).
struct WallLoss {
	int vessel = -1;
	int x = 0, y = 0;           // world cell that changed
	int mask_x = 0, mask_y = 0; // the mask pixel it belonged to
	WallLossCause cause = WallLossCause::Other;
	MatId became = 0;           // what the cell is now
	bool destroyed = false;     // that was the vessel's last wall pixel: the vessel is gone
};

struct VesselInfo {
	float x = 0, y = 0;     // world position of the wall centroid
	float angle = 0;        // radians, clockwise on screen
	float grab_x = 0, grab_y = 0; // world position of the grab point (if held)
	bool held = false;
	bool resting = false;   // the rigid body is asleep
	bool sloshing = false;
	float gravity_x = 0, gravity_y = 0; // apparent gravity the contents feel
	int w = 0, h = 0;
	float cx = 0, cy = 0;   // centroid in the mask
	int contents = 0;       // non-empty cells inside after the last move
	// Rigid body state.
	float vx = 0, vy = 0;       // centre of mass velocity, cells per tick
	float angular_velocity = 0; // radians per tick
	float mass = 0;             // walls + contents; one cell of water weighs 1
	float com_x = 0, com_y = 0; // world position of the centre of mass
	float submerged = 0;        // 0..1, share of the vessel's rows with liquid beside them
	// Damage.
	int wall_pixels = 0;    // wall pixels in the mask when the vessel was made
	int wall_lost = 0;      // wall pixels lost since (melted, burnt, eaten, erased)
	float damage = 0;       // wall_lost / wall_pixels
	float last_impact = 0;  // approach speed of the hardest hit in the last tick, cells/tick
	float max_impact = 0;   // hardest hit since the vessel was made, cells/tick
	// Pressure.
	bool sealed = false;    // part of the inside is closed off from the outside air
	float pressure = 1.0f;  // atm in the sealed part (1 = ambient; 1 when not sealed)
	float outside_pressure = 1.0f; // atm of the open air around it (what the walls hold against)
	int pocket = 0;         // cells in the sealed part (gas, air, liquid and powder)
	float stopper_rating = 0;  // overpressure the weakest stopper holds (0 = no stopper that can give)
	float wall_rating = 0;     // overpressure the weakest wall around the pocket holds (0 = never bursts)
	int stopper_material = 0;  // what the weakest stopper is made of (0 = none)
	int parent = -1;        // a stopper that popped out of this vessel (or -1)
	// Clamp (World::clamp_vessel).
	bool clamped = false;
	float clamp_x = 0, clamp_y = 0; // world position of the connection point the clamp holds
	// Lid (World::set_lid). The rest is for valves: where a line would go on.
	LidKind lid = LidKind::None;
	float valve = 0;                 // 0 shut .. 1 open
	float valve_flow = 0;            // cells that went through it in the last tick (out +, air in -)
	float valve_x = 0, valve_y = 0;  // world position of the handle
	float outlet_x = 0, outlet_y = 0;   // ... of the mouth's outer edge
	float outlet_dx = 0, outlet_dy = 0; // which way it points (unit)
	// Hand.
	float agitation = 0;    // how hard it is being shaken (0 still, ~1 brisk, up to 4)
	float swing = 0;        // radians the hand's jerks swing it off the target angle
	float fizz = 0;         // gas shaken out of fizzy liquids, in cells of air (sealed only)
	float push = 0;         // held: how hard the hand pushes it on (0..1.5): what tools press with
	float grinding = 0;     // held: pixels it wore down or squeezed in the last tick
};

// A body taken out of the world whole (into the player's hotbar): its shape,
// its walls' temperatures and its contents, cell by cell. World::stow_vessel
// makes one and World::unstow_vessel puts it back, upright.
struct StowedCell {
	float lx = 0, ly = 0; // position in the upright mask, pixel units (centres at +0.5)
	uint16_t mat = 0;
	float temp = 20.0f;
	uint8_t life = 0, seed = 0;
	std::array<uint8_t, 4> ess{};
};
struct StowedRider;
struct StowedBody {
	std::string name;             // World::set_vessel_name
	VesselShape shape;
	uint16_t wall_mat = 0;
	std::vector<float> wall_temp; // per mask pixel
	int wall_pixels = 0, wall_lost = 0;
	float mass = 0;               // walls + contents when stowed, water cells
	float max_impact = 0;
	float fizz = 0;               // gas shaken loose in it (sealed vessels)
	bool corked = false;          // a stopper closed it (for its corked art)
	VesselLid lid;
	std::vector<StowedCell> contents;
	int air = 0;                  // empty cells inside, and how warm they are on average:
	float air_temp = 0;           // cooled air would pull a sealed vessel's pressure down
	std::vector<StowedRider> riders; // bodies that sat in it (test tubes in a rack)
	// Itself and its riders.
	float total_mass() const;
	int total_contents() const;
	float reach() const; // furthest anything of it is from its wall centroid
};
// A body inside another: a test tube in a rack, a spoon in a beaker. Bodies in
// a rider are riders of the outermost one too, so riders have none themselves.
struct StowedRider {
	StowedBody body;
	float lx = 0, ly = 0; // its wall centroid, in the outer body's mask coordinates
	float a = 0;          // its angle relative to the outer body
};
inline float StowedBody::total_mass() const {
	float m = mass;
	for (const StowedRider &r : riders) m += r.body.mass;
	return m;
}
inline int StowedBody::total_contents() const {
	int n = int(contents.size());
	for (const StowedRider &r : riders) n += int(r.body.contents.size());
	return n;
}
inline float StowedBody::reach() const {
	float m = shape.radius;
	for (const StowedRider &r : riders)
		m = std::max(m, std::hypot(r.lx - shape.cx, r.ly - shape.cy) + r.body.shape.radius);
	return m;
}

// Something lifted out of the grid, in front of the world (see World's
// lifting notes in world.h).
struct LiftInfo {
	bool loose = false;  // a handful of powder rather than a body
	float x = 0, y = 0;  // world position of the wall centroid (loose: of the hand)
	float angle = 0;     // radians, clockwise on screen
	float grab_x = 0, grab_y = 0; // world position of the grab point
	int w = 0, h = 0;    // mask size
	float radius = 0;    // furthest it reaches from (x, y), cells
	int contents = 0;    // cells inside, riders' too (loose: grains)
	int riders = 0;      // bodies that came along inside it
	float mass = 0;
	// As in VesselInfo, for whichever of it and its riders is nearest to
	// giving way.
	bool sealed = false;
	float pressure = 1.0f, outside_pressure = 1.0f;
	float stopper_rating = 0, wall_rating = 0;
	int stopper_material = 0;
	// Its own lid, as in VesselInfo.
	LidKind lid = LidKind::None;
	float valve = 0, valve_flow = 0;
};

// One world cell a lifted thing would take up if put down where it is.
struct LiftCell {
	int x = 0, y = 0;    // x unwrapped
	MatId mat = 0;       // 0: an empty cell of its inside
	uint8_t seed = 0;
	float temp = 20.0f;
	Essences ess{};
	bool wall = false;
	bool blocked = false; // something here is in the way
	bool stray = false;   // on its way out of the body: does not count for fitting
};

// Whether and where a lifted thing can be put down.
struct LiftFit {
	bool fits = false;
	int dx = 0, dy = 0; // the shift that makes it fit (0, 0: just where it is)
};

// ------------------------------------------------------------- rasterizing
// The one rotate-and-rasterize used for vessels. The sim stamps walls with it,
// and renderers should use it too (World::vessel_raster) so that plate pixels
// line up with wall cells exactly.
//
// A pose is (px, py, a): (px, py) is the world position of the shape's wall
// centroid (s.cx, s.cy) and a the angle in radians, clockwise on screen
// (y points down).

// Mask coordinates -> world coordinates.
inline void vessel_local_to_world(const VesselShape &s, double px, double py, double a, double lx, double ly,
		double &wx, double &wy) {
	const double ca = std::cos(a), sa = std::sin(a);
	const double dx = lx - s.cx, dy = ly - s.cy;
	wx = px + ca * dx - sa * dy;
	wy = py + sa * dx + ca * dy;
}

// World coordinates (unwrapped, near px) -> mask coordinates.
inline void vessel_world_to_local(const VesselShape &s, double px, double py, double a, double wx, double wy,
		double &lx, double &ly) {
	const double ca = std::cos(a), sa = std::sin(a);
	const double dx = wx - px, dy = wy - py;
	lx = s.cx + ca * dx + sa * dy;
	ly = s.cy - sa * dx + ca * dy;
}

// Wall pixels are sampled at the cell centre and four inner corners, so a
// rotated wall comes out at least as thick as it is in the mask and never
// opens diagonal gaps that liquid could slip through.
constexpr double kVesselWallSamples[4][2] = { { -0.3, -0.3 }, { 0.3, -0.3 }, { -0.3, 0.3 }, { 0.3, 0.3 } };

// Visits every world cell the vessel covers at pose (px, py, a). fn(x, y, cls,
// local) gets x unwrapped, y possibly outside the world, cls kVesselWall or
// kVesselInside and the mask pixel index (y * w + x). Returning true stops the
// scan, and the function then returns true.
template <typename F>
bool scan_vessel_shape(const VesselShape &s, double px, double py, double a, F &&fn) {
	const double r = s.radius + 1.5;
	const int x0 = int(std::floor(px - r)), x1 = int(std::ceil(px + r));
	const int y0 = int(std::floor(py - r)), y1 = int(std::ceil(py + r));
	const double ca = std::cos(a), sa = std::sin(a);
	for (int y = y0; y <= y1; y++) {
		const double wy = y + 0.5 - py;
		for (int x = x0; x <= x1; x++) {
			const double wx = x + 0.5 - px;
			const double lx = s.cx + ca * wx + sa * wy;
			const double ly = s.cy - sa * wx + ca * wy;
			const int ix = int(std::floor(lx)), iy = int(std::floor(ly));
			const uint8_t c = s.at(ix, iy);
			int wall = -1;
			if (c == kVesselWall) {
				wall = iy * s.w + ix;
			} else {
				for (const auto &o : kVesselWallSamples) {
					const double sx = wx + o[0], sy = wy + o[1];
					const int jx = int(std::floor(s.cx + ca * sx + sa * sy));
					const int jy = int(std::floor(s.cy - sa * sx + ca * sy));
					if (s.at(jx, jy) == kVesselWall) {
						wall = jy * s.w + jx;
						break;
					}
				}
			}
			if (wall >= 0) {
				if (fn(x, y, uint8_t(kVesselWall), wall)) return true;
			} else if (c == kVesselInside) {
				if (fn(x, y, uint8_t(kVesselInside), iy * s.w + ix)) return true;
			}
		}
	}
	return false;
}

struct VesselRasterCell {
	int x = 0, y = 0; // world cell; x unwrapped (may be < 0 or >= width near the ring seam)
	uint8_t cls = 0;  // kVesselWall or kVesselInside
	int local = 0;    // mask pixel index, y * w + x
};

// scan_vessel_shape, collected into a list.
void raster_vessel_shape(const VesselShape &s, double px, double py, double a, std::vector<VesselRasterCell> &out);

} // namespace alx
