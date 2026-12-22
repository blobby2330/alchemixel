// Material and reaction definitions, loaded from a TOML data file.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace alx {

using MatId = uint16_t;
constexpr MatId kEmpty = 0;     // id 0 is always air / nothing
constexpr MatId kNoMat = 0xFFFF; // "no transition"
constexpr size_t kMaxMaterials = 4096;

enum class Phase : uint8_t { Empty, Solid, Powder, Liquid, Gas };

// Number of essence channels per cell. Values are 0..255. Their meaning is
// game design (defined in materials.toml), not engine code.
constexpr int kEssenceCount = 4;
using Essences = std::array<uint8_t, kEssenceCount>;

// Chance per tick that corrosion 1 eats an unprotected neighbor.
inline constexpr float kCorrosionRate = 0.1f;

struct Material {
	std::string name;
	MatId id = kEmpty;
	Phase phase = Phase::Empty;

	// Movement
	float density = 0.0f;   // relative; air = 1. Heavier things sink through lighter fluids.
	float viscosity = 0.0f; // 0..1, chance a liquid skips its sideways move this tick
	int dispersion = 1;     // max sideways cells a liquid/gas travels per tick (<= 16)

	// Heat
	float conductivity = 0.1f;  // 0..1, how fast heat crosses this cell
	float heat_capacity = 1.0f; // >= 1, how much heat it takes to change temperature
	float spawn_temp = 20.0f;   // temperature when painted or created

	// State changes (kNoMat = none)
	float melt_above = 1e9f;  MatId melt_into = kNoMat;   // solid/powder -> liquid
	float boil_above = 1e9f;  MatId boil_into = kNoMat;   // liquid -> gas
	float freeze_below = -1e9f; MatId freeze_into = kNoMat; // liquid -> solid
	float condense_below = -1e9f; MatId condense_into = kNoMat; // gas -> liquid
	// Chance per tick that a gas below condense_below actually condenses. Below
	// 1 a gas survives a while in cold surroundings (steam bubbles rising
	// through cooler water) instead of turning back the instant it cools.
	float condense_chance = 1.0f;

	// Burning
	float ignite_above = 1e9f; // flammable if finite
	MatId burn_into = kNoMat;  // what is left when fully burnt
	int burn_duration = 0;     // ticks of fuel
	float burn_temp = 0.0f;    // temperature a burning cell holds

	// Sticking: a powder or liquid touching a solid holds still with chance
	// stickiness x (1 - the solid's slick) each tick, so honey clings to glass
	// and slides down slowly. slick is the counterpart, on the surface.
	float stickiness = 0.0f; // 0..1
	float slick = 0.0f;      // 0..1, on solids: how little sticks to it

	// Clumping (powders): holds lumps, overhangs and steep walls. A cell with
	// a supported neighbor of its own kind holds still with chance clumping,
	// instead of falling or sliding. wet_clumping applies while it touches a
	// liquid (wet sand), replacing clumping when it is higher.
	float clumping = 0.0f;     // 0..1
	float wet_clumping = 0.0f; // 0..1

	// Corrosion: a corrosive cell eats neighboring solids and powders with
	// chance corrosion x (1 - their corrosion_resistance) x kCorrosionRate per
	// tick. The eaten cell becomes its corroded_into (air by default); the
	// corrosive cell is used up with chance corrosion_cost per bite and
	// becomes spent_into (air by default).
	float corrosion = 0.0f;
	float corrosion_cost = 0.0f;
	MatId spent_into = kEmpty;
	float corrosion_resistance = 0.0f;
	MatId corroded_into = kEmpty;

	// Pressure (sealed vessels). A gas cell counts as gas_expansion cells of
	// air at the same temperature: steam from boiling water fills a stoppered
	// flask with far more pressure than its cell count suggests. burst_pressure
	// is how much overpressure (atmospheres above ambient) a solid holds back
	// as a stopper or a vessel wall before it gives: a cork pops, glass bursts.
	// 0 = never gives. A wall that bursts leaves shatter_into behind (air by
	// default).
	float gas_expansion = 1.0f;
	float burst_pressure = 0.0f;
	MatId shatter_into = kEmpty;
	// Explosive: when a cell of it burns away or reacts into something else
	// it adds explosive / (kAirCell^2) atm to the open air around it, so a
	// solid patch of it the size of one air cell leaves `explosive` atm of
	// overpressure behind: a bang that throws powders and knocks things over.
	float explosive = 0.0f;
	// Fizz (liquids): shaking a sealed vessel with it inside releases gas
	// into the sealed part, fizz cells of air per cell of it per tick at an
	// agitation of 1 (scaled by VesselFeel::fizz_rate). The gas goes back in
	// once the vessel is opened or left still for a while.
	float fizz = 0.0f;

	// Tools (see World's tool notes in world.h). A held body wears down what
	// it rubs or presses against, if it is at least as hard: a solid with
	// grind_into crumbles into it a pixel at a time (rock to grit), a powder
	// pixel of a rigid body (a salt lump) comes loose, and a loose powder with
	// grind_into is ground finer (glass shards to glass dust). Pressing a
	// cell with squeeze_into hard enough squeezes a cell of that liquid out
	// of it and leaves squeeze_left behind (or the liquid itself, if none).
	float hardness = 3.0f; // 0..10: stone 6, glass 5, wood 3, salt 2.5, wax 1
	MatId grind_into = kNoMat;
	MatId squeeze_into = kNoMat;
	MatId squeeze_left = kNoMat;

	// Breaking (vessel walls and other rigid bodies). A body of it shatters
	// into rigid shards when something hits it at shatter_speed cells per
	// tick or faster (0 = never). Above 70% of its melting point it softens,
	// and with sag > 0 its walls slump under their own weight before they
	// melt (glass sags in a fire).
	float shatter_speed = 0.0f;
	float sag = 0.0f; // 0..1

	// Lifetime (fire, smoke, sparks): counts down, then becomes decay_into
	int lifetime = 0; // 0 = lives forever
	MatId decay_into = kEmpty;
	bool fixed_temp = false; // holds spawn_temp until it decays (fire)

	// Look (placeholder until the substance designer exists)
	std::array<uint32_t, 4> colors{}; // RGBA8, picked by cell seed
	float glow = 0.0f;                // 0..1 self-illumination
	Essences essences{};              // default essence vector for new cells

	// False for unused ids in a library with gaps (a deleted substance).
	// Such ids behave like air and are not findable by name.
	bool present = true;

	// Unresolved names from the data file, resolved after all materials load.
	std::string melt_name, boil_name, freeze_name, condense_name, burn_name, decay_name, spent_name, corroded_name,
			shatter_name, grind_name, squeeze_name, squeeze_left_name;

	bool flammable() const { return ignite_above < 1e8f; }
	bool moves() const { return phase == Phase::Powder || phase == Phase::Liquid || phase == Phase::Gas; }
};

// "a next to b becomes a_into and b_into". Checked for touching neighbors.
struct Reaction {
	MatId a = kEmpty, b = kEmpty;
	MatId a_into = kNoMat, b_into = kNoMat; // kNoMat = unchanged
	float chance = 1.0f;                     // per tick per contact
	float min_temp = -1e9f;                  // temperature of a must be above this
	float max_temp = 1e9f;                   // ... and below this
	float heat = 0.0f;                       // degrees added to both cells
	MatId catalyst = kNoMat;                 // must touch a or b (and is not used up)
	int essence = -1;                        // if >= 0: a's essence[essence] must be >= essence_min
	int essence_min = 0;
	MatId byproduct = kNoMat;                // spawned in an empty cell next to a or b
	std::string name;
};

class MaterialTable {
public:
	MaterialTable();

	// Replaces the whole table from one TOML text with [[material]] and
	// [[reaction]] arrays. Ids follow the order of the materials in the file.
	// On failure returns false, leaves the table unchanged and fills error.
	bool load_from_toml(std::string_view text, std::string &error);

	// Replaces the whole table from a substance library: one TOML text per
	// substance (top-level keys, including a required `id`), plus one text
	// with the [[reaction]] array. Ids are stable: they come from the files,
	// not from their order, so renaming or deleting a substance never shifts
	// another one. Gaps are allowed. Id 0 is air; a file named "empty" with
	// id 0 may override air's look and heat.
	bool load_library(const std::vector<std::string_view> &substances, std::string_view reactions,
			std::string &error);

	const Material &operator[](MatId id) const { return mats_[id]; }
	size_t size() const { return mats_.size(); }
	MatId find(std::string_view name) const; // kNoMat if unknown

	const std::vector<Reaction> &reactions() const { return reactions_; }
	// Reactions where `id` is the a side, for fast lookup.
	const std::vector<uint16_t> &reactions_for(MatId id) const { return by_a_[id]; }

	// Names by id; unused ids (gaps) give "".
	std::vector<std::string> names() const;

private:
	// Resolves names and reads reactions once all materials are in.
	bool finish(const void *reactions, std::string &error);

	std::vector<Material> mats_;
	std::vector<Reaction> reactions_;
	std::vector<std::vector<uint16_t>> by_a_;
	std::unordered_map<std::string, MatId> by_name_;
};

const char *phase_name(Phase p);

} // namespace alx
