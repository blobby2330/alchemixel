// Godot wrapper around alx::World. Thin by design: all simulation logic lives
// in the engine-agnostic sim library.
#pragma once

#include "alx/world.h"

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/packed_string_array.hpp>
#include <godot_cpp/variant/packed_int32_array.hpp>
#include <godot_cpp/variant/rect2i.hpp>
#include <godot_cpp/variant/packed_vector2_array.hpp>
#include <godot_cpp/variant/array.hpp>

#include <map>
#include <memory>
#include <vector>

namespace godot {

class SimWorld : public RefCounted {
	GDCLASS(SimWorld, RefCounted)

public:
	// Creates (or recreates) the grid. Width is rounded up to a multiple of
	// 128 and height to a multiple of 64. threads = 0 picks automatically.
	bool create(int width, int height, int threads);
	// Returns "" on success, otherwise the error message.
	String load_materials(const String &toml_text);
	// Loads a substance library: one TOML text per substance plus the
	// reactions text. Ids come from the files and stay stable. Returns "" on
	// success, otherwise the error message (the old table stays in use).
	String load_substances(const PackedStringArray &substance_texts, const String &reactions_text);
	// Parses any TOML text into Godot values: {ok, data (Dictionary), error}.
	// Tables become Dictionaries, arrays Arrays. Usable without create().
	Dictionary parse_toml(const String &text) const;

	void step();
	void paint(int x, int y, int radius, int material, bool only_empty);
	void heat(int x, int y, int radius, float delta);
	// Brush footprints of any shape: cells = x, y pairs.
	void paint_cells(const PackedInt32Array &cells, int material, bool only_empty);
	void heat_cells(const PackedInt32Array &cells, float delta);
	void clear();

	int get_width() const;
	int get_height() const;
	int64_t get_tick() const;
	int wrap_x(int x) const;

	// ---- vessels (see sim/include/alx/vessel.h)
	// Parses vessels.toml: feel tuning and the list of vessel types.
	// Returns "" on success, otherwise the error message.
	String load_vessel_config(const String &toml_text);
	// [{name, mask, material}] from the last loaded config.
	Array get_vessel_types() const;
	// Adds a vessel from a mask image (white = wall, optional blue = inside)
	// with its wall centroid at (x, y). Returns the id, or -1.
	int add_vessel(const Ref<Image> &mask, int material, float x, float y);
	// A vessel from the object editor: classes = w * h of 0 none, 1 wall,
	// 2 inside; mats = w * h material ids (only wall pixels are read). With no
	// inside pixels the inside is found as for masks.
	int add_body(int w, int h, const PackedByteArray &classes, const PackedInt32Array &mats, float x, float y);
	// What an object has besides its shape (see BodyExtras in vessel.h), for a
	// body that was just added: points where a clamp can hold it, and the art
	// that shows only while it is clamped or corked ({w, h, mats}, or {}). All
	// in the coordinates of the cells given to add_body; offset shifts them
	// for a body whose mask starts elsewhere (chunks).
	void set_body_extras(int id, const PackedVector2Array &points, const Dictionary &clamped, const Dictionary &corked, const Vector2i &offset);
	// World positions of a body's or a lifted thing's connection points.
	PackedVector2Array get_clamp_points(int id) const;
	PackedVector2Array get_lift_clamp_points(int lift) const;
	// Fixes a body where it is by one of those points, until it is grabbed,
	// lifted, stowed or unclamped, or the wall there breaks.
	bool clamp_vessel(int id, int point);
	void unclamp_vessel(int id);
	void remove_vessel(int id);
	int vessel_at(int x, int y) const;
	void grab_vessel(int id, float x, float y);
	// pace (0..1] slows the hand down (the careful key).
	void set_vessel_target(int id, float x, float y, float angle, float pace);
	void release_vessel(int id);
	// {x, y, angle, grab_x, grab_y, held, resting, sloshing, gravity (Vector2),
	//  w, h, cx, cy, contents, velocity (Vector2, cells/tick), angular_velocity,
	//  mass, com (Vector2), submerged, wall_pixels, wall_lost, damage,
	//  last_impact, max_impact, sealed, pressure (atm), pocket (cells),
	//  stopper_rating, wall_rating (atm of overpressure; 0 = never gives),
	//  stopper_material, parent, outside_pressure (atm of the air around it),
	//  agitation (how hard it is being shaken: ~1 brisk), swing (radians),
	//  fizz (gas shaken loose in it, cells of air), push (0..1.5: how hard the
	//  hand presses it on), grinding (pixels it ground or squeezed last tick)};
	//  empty if no such vessel.
	Dictionary get_vessel_info(int id) const;
	// ---- the hotbar: bodies taken out of the world whole
	// Takes the body out of the world with its contents and keeps it here.
	// Returns a token for it (>= 1), or 0 if there is no such body.
	int stow_vessel(int id);
	// A name that stays with the body when it is stowed, lifted or rides in another.
	void set_vessel_name(int id, const String &name);
	String get_vessel_name(int id) const;
	// Puts a stowed body back, upright, its wall centroid at (x, y) (moved up
	// until it fits). The token is used up. Returns the new id, or -1.
	int unstow_vessel(int token, float x, float y);
	// {w, h, pixels (PackedInt32Array, w * h material ids: walls and the
	// contents where they sit, 0 = nothing), mass, contents (cells),
	// material (the wall's substance id), damage}; empty for an unknown token.
	Dictionary get_stowed_info(int token) const;
	// Throws a stowed body away.
	void forget_stowed(int token);
	// ---- lifting: things carried in front of the world, touching nothing
	// (see the lifting notes in sim/include/alx/world.h). Handles are >= 1.
	// Lifts a body by the world point (x, y); 0 if there is no such body.
	int lift_vessel(int id, float x, float y);
	// Lifts a stowed body (its token is used up), or 0.
	int lift_stowed(int token, float x, float y);
	// Takes the loose powder in a disc into the hand; 0 if there is none.
	int lift_powder(float x, float y, float diameter);
	// The cells lift_powder would take: x, y pairs, x unwrapped.
	PackedInt32Array get_powder_in_reach(float x, float y, float diameter) const;
	void set_lift_target(int lift, float x, float y, float angle, float pace);
	// {loose (a handful of powder), x, y, angle, grab_x, grab_y, w, h, radius,
	//  contents (cells), riders (bodies in it), mass}; empty for an unknown handle.
	Dictionary get_lift_info(int lift) const;
	// For drawing it where it is: {x, y (world cell of the images' top-left, x
	// unwrapped), cells and essences (as get_view_image), mask (white where it
	// is), marks (red on what is in its way; if it would shift to fit, green
	// around where it will go), fits}. All images are one size, which only
	// depends on the thing itself.
	Dictionary get_lift_view(int lift) const;
	// Puts it down where it is, or up to [hand] lift_snap cells away. {ok,
	// vessel (the body's id, -1 for powder)}; not ok = no room, still lifted.
	Dictionary lower_lift(int lift);
	// From the hand into the hotbar: a token, or 0 (powder, unknown handle).
	int stow_lift(int lift);
	void forget_lift(int lift);
	// {careful, handful, pinch, clamp_reach} from [hand] in vessels.toml.
	Dictionary get_hand() const;
	// Plugs the vessel's mouth with `thickness` rows of material (a cork).
	// Returns the cells placed.
	int stopper_vessel(int id, int material, int thickness);
	// ---- fittings (see the notes on lids, ports and covers in world.h)
	// Puts a lid on the vessel in place of the one it has: kind 1 cork, 2
	// stopper, 3 valve; 0 takes it off. False if that cannot be done.
	// get_vessel_info has lid and, for a valve, valve (0..1), valve_flow,
	// valve_pos (its handle), outlet and outlet_dir.
	bool set_lid(int id, int kind, int material);
	void set_valve(int id, float setting);
	// Taps (material > 0) fill the cells of rect, drains (material 0) empty
	// them of liquid and powder, `rate` cells per tick. Returns a handle.
	// create() and clear() forget them.
	int add_port(const Rect2i &rect, int material, float rate);
	void set_port_rate(int port, float rate);
	void remove_port(int port);
	// {rate, moved (cells last tick), total}, empty if there is no such port.
	Dictionary get_port_info(int port) const;
	// Where shut doors hide the simulation (Array of Rect2i): nothing lifted
	// can be put down there.
	void set_covers(const Array &rects);
	bool is_covered(int x, int y) const;
	// ---- fluid and gas lines (see the notes on lines in world.h). Handles are
	// >= 1. An end is 0 or 1; its kind is 0 open (fixed at pos), 1 in the hand,
	// 2 loose, 3 on a valve lid (id = vessel), 4 on a tap (id = port).
	int add_line(int kind_a, int id_a, const Vector2 &a, int kind_b, int id_b, const Vector2 &b); // 0 if it cannot be
	void remove_line(int line); // what was in it spills
	bool set_line_end(int line, int end, int kind, int id, const Vector2 &pos);
	void seat_line_end(int line, int end); // pushes a loose end back on
	void set_line_one_way(int line, int dir);
	void set_line_slack(int line, float slack);
	bool work_line(int line, const Vector2 &pos, float amount); // squeezes and shakes it: true if a clog is there
	void move_line_port(int from, int to);
	PackedInt32Array get_line_ids() const;
	// {ends: [{kind, id, pos, dir, over (atm over the room), seat (1 tight .. 0),
	// strain (0..1, pops off at 1), leaking, shut}, ...], length, flow (cells
	// per tick, + from end 0 to 1), one_way, slack, filled, clog (slot, or -1),
	// clog_length, clog_material, clog_frozen, clog_pos, clog_over}; {} if none.
	Dictionary get_line_info(int line) const;
	// The nearest free valve or tap: {kind, id, pos}, or {}.
	Dictionary line_port_near(const Vector2 &pos, float reach) const;
	// The nearest line there: {line, slot, material (0 = air)}, or {}.
	Dictionary line_at(const Vector2 &pos, float reach) const;
	// The lines over a window: {cells, essences (as get_view_image), tubes
	// (RGBA, drawn over them)}, or {} if there are none in it. only > 0: that one.
	Dictionary get_line_view(int x0, int y0, int w, int h, int only) const;
	// A pressure blast: throws loose cells outwards and kicks bodies.
	void blast(float x, float y, float strength, float radius);
	// Rigid chunks. cells holds (x, y, material) triples in world cells; the
	// biggest connected piece becomes one body thrown at (vx, vy) cells/tick.
	// Returns the body id or -1.
	int add_chunk(const PackedInt32Array &cells, float vx, float vy);
	// Turns the solid under (x, y), and all of the same substance touching it,
	// into a body. -1 for vessel walls and pieces over max_cells.
	int loosen(int x, int y, int max_cells);
	// The substance id in a cell (0 = empty), cheap enough to call per pixel.
	int material_at(int x, int y) const;
	PackedInt32Array get_vessel_ids() const;
	int get_vessel_lost_cells() const;
	// The world cells the vessel covers as stamped now, 4 ints per cell:
	// x (unwrapped), y, class (1 wall, 2 inside), mask pixel index (y * w + x).
	// The same raster the sim stamps walls with, for drawing plates on them.
	PackedInt32Array get_vessel_raster(int id) const;

	// ---- open air (see the air notes in sim/include/alx/world.h)
	// Size of the air grid in air cells (one per get_air_cell() x get_air_cell() cells).
	int get_air_width() const;
	int get_air_height() const;
	int get_air_cell() const;
	// {pressure (atm, 1 = the room), wind (Vector2, cells/tick), temperature, open}
	Dictionary get_air_at(float x, float y) const;
	// Wind over a disc: (vx, vy) cells per tick, mixed in by amount (0..1). A bellows.
	void push_air(float x, float y, float radius, float vx, float vy, float amount);
	// Adds atm of pressure over a disc (negative = suction).
	void add_air_pressure(float x, float y, float radius, float atm);
	// RGBA8, one pixel per air cell of the window (in air cells; x0 wraps):
	// R = pressure (128 + 40 x atm over the room), G, B = wind x, y
	// (128 + 40 x cells per tick), A = 255 where air flows, 0 where it cannot.
	// For debug overlays and for effects (heat shimmer, mist blown about).
	Ref<Image> get_air_image(int x0, int y0, int w, int h) const;

	// ---- sim events (see sim/include/alx/events.h)
	// Sequence number of the newest event; start a reader's cursor here.
	int64_t get_event_head() const;
	// Events after cursor: {cursor (pass back next time), dropped, events:
	// [{seq, tick, type (String), cause (String, wall events), vessel, x, y,
	// value, data}]}. Each reader (sound, effects, ...) keeps its own cursor.
	Dictionary poll_events(int64_t cursor, int max_events) const;
	// Also: signal vessel_wall_lost(vessel, x, y, mask_x, mask_y, cause, destroyed),
	// emitted during step().

	// Index = material id. Unused ids (deleted substances) are "".
	PackedStringArray get_material_names() const;
	int find_material(const String &name) const;
	Dictionary get_cell_info(int x, int y) const;
	Dictionary get_stats() const;

	// RGBA8 image, one pixel per cell: R,G = material id, B = seed, A = temperature.
	Ref<Image> get_view_image(int x0, int y0, int w, int h) const;
	// RGBA8 image of the same window: the four essences of each cell.
	Ref<Image> get_view_essence_image(int x0, int y0, int w, int h) const;
	// 5 x N image: columns 0..3 are a material's colors, column 4 holds
	// (glow, phase, 0, 255). Row = material id.
	Ref<Image> get_palette_image() const;
	// 1 byte per chunk, row-major: bit0 = moving, bit1 = heat flowing.
	PackedByteArray get_chunk_activity() const;
	int get_chunks_x() const;
	int get_chunks_y() const;
	int get_chunk_size() const;

protected:
	static void _bind_methods();

private:
	std::unique_ptr<alx::World> world_;
	alx::VesselFeel feel_;
	alx::AirFeel air_feel_;
	std::vector<alx::VesselTypeDef> vessel_types_;
	std::map<int, alx::StowedBody> stowed_;
	int next_stow_ = 1;
};

} // namespace godot
