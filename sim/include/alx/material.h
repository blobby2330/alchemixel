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

enum class Phase : uint8_t { Empty, Solid, Powder, Liquid, Gas };

// Number of essence channels per cell. Values are 0..255. Their meaning is
// game design (defined in materials.toml), not engine code.
constexpr int kEssenceCount = 4;
using Essences = std::array<uint8_t, kEssenceCount>;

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

	// Burning
	float ignite_above = 1e9f; // flammable if finite
	MatId burn_into = kNoMat;  // what is left when fully burnt
	int burn_duration = 0;     // ticks of fuel
	float burn_temp = 0.0f;    // temperature a burning cell holds

	// Lifetime (fire, smoke, sparks): counts down, then becomes decay_into
	int lifetime = 0; // 0 = lives forever
	MatId decay_into = kEmpty;
	bool fixed_temp = false; // holds spawn_temp until it decays (fire)

	// Look (placeholder until the substance designer exists)
	std::array<uint32_t, 4> colors{}; // RGBA8, picked by cell seed
	float glow = 0.0f;                // 0..1 self-illumination
	Essences essences{};              // default essence vector for new cells

	// Unresolved names from the data file, resolved after all materials load.
	std::string melt_name, boil_name, freeze_name, condense_name, burn_name, decay_name;

	bool flammable() const { return ignite_above < 1e8f; }
	bool moves() const { return phase == Phase::Powder || phase == Phase::Liquid || phase == Phase::Gas; }
};

// "a next to b becomes a_into and b_into". Checked for touching neighbors.
struct Reaction {
	MatId a = kEmpty, b = kEmpty;
	MatId a_into = kNoMat, b_into = kNoMat; // kNoMat = unchanged
	float chance = 1.0f;                     // per tick per contact
	float min_temp = -1e9f;                  // temperature of a must be above this
	float heat = 0.0f;                       // degrees added to both cells
	std::string name;
};

class MaterialTable {
public:
	MaterialTable();

	// Replaces the whole table from TOML text. On failure returns false, leaves
	// the table unchanged and fills error.
	bool load_from_toml(std::string_view text, std::string &error);

	const Material &operator[](MatId id) const { return mats_[id]; }
	size_t size() const { return mats_.size(); }
	MatId find(std::string_view name) const; // kNoMat if unknown

	const std::vector<Reaction> &reactions() const { return reactions_; }
	// Reactions where `id` is the a side, for fast lookup.
	const std::vector<uint16_t> &reactions_for(MatId id) const { return by_a_[id]; }

	std::vector<std::string> names() const;

private:
	std::vector<Material> mats_;
	std::vector<Reaction> reactions_;
	std::vector<std::vector<uint16_t>> by_a_;
	std::unordered_map<std::string, MatId> by_name_;
};

const char *phase_name(Phase p);

} // namespace alx
