#include "alx/material.h"

#define TOML_EXCEPTIONS 0
#define TOML_HEADER_ONLY 1
#include "toml.hpp"

#include <algorithm>
#include <cstdio>

namespace alx {

const char *phase_name(Phase p) {
	switch (p) {
		case Phase::Empty: return "empty";
		case Phase::Solid: return "solid";
		case Phase::Powder: return "powder";
		case Phase::Liquid: return "liquid";
		case Phase::Gas: return "gas";
	}
	return "?";
}

namespace {

bool parse_phase(std::string_view s, Phase &out) {
	if (s == "empty") out = Phase::Empty;
	else if (s == "solid") out = Phase::Solid;
	else if (s == "powder") out = Phase::Powder;
	else if (s == "liquid") out = Phase::Liquid;
	else if (s == "gas") out = Phase::Gas;
	else return false;
	return true;
}

// "#rrggbb" or "#rrggbbaa" -> RGBA8 packed as 0xAABBGGRR (little-endian byte order r,g,b,a).
bool parse_color(std::string_view s, uint32_t &out) {
	if (s.size() != 7 && s.size() != 9) return false;
	if (s[0] != '#') return false;
	unsigned v[4] = { 0, 0, 0, 255 };
	for (size_t i = 0; i < (s.size() - 1) / 2; i++) {
		unsigned byte = 0;
		for (int k = 0; k < 2; k++) {
			char c = s[1 + i * 2 + k];
			byte <<= 4;
			if (c >= '0' && c <= '9') byte |= unsigned(c - '0');
			else if (c >= 'a' && c <= 'f') byte |= unsigned(c - 'a' + 10);
			else if (c >= 'A' && c <= 'F') byte |= unsigned(c - 'A' + 10);
			else return false;
		}
		v[i] = byte;
	}
	out = v[0] | (v[1] << 8) | (v[2] << 16) | (v[3] << 24);
	return true;
}

template <typename T>
void get(const toml::table &t, const char *key, T &out) {
	if (auto v = t[key].value<T>()) out = *v;
}

void get_f(const toml::table &t, const char *key, float &out) {
	if (auto v = t[key].value<double>()) out = float(*v);
}

} // namespace

MaterialTable::MaterialTable() {
	Material air;
	air.name = "empty";
	air.phase = Phase::Empty;
	air.density = 1.2f;
	air.conductivity = 0.05f;
	air.colors = { 0xff201814u, 0xff221a15u, 0xff1f1713u, 0xff231b16u };
	mats_.push_back(air);
	by_a_.resize(1);
	by_name_["empty"] = kEmpty;
}

MatId MaterialTable::find(std::string_view name) const {
	auto it = by_name_.find(std::string(name));
	return it == by_name_.end() ? kNoMat : it->second;
}

std::vector<std::string> MaterialTable::names() const {
	std::vector<std::string> out;
	for (auto &m : mats_) out.push_back(m.present ? m.name : std::string());
	return out;
}

namespace {

std::string toml_error(const toml::parse_error &e, const std::string &where) {
	char buf[64];
	std::snprintf(buf, sizeof(buf), " (line %u)", unsigned(e.source().begin.line));
	return where + std::string(e.description()) + buf;
}

// Applies the overridable fields of air ("empty").
bool parse_air(const toml::table &t, Material &air, std::string &error) {
	get_f(t, "conductivity", air.conductivity);
	if (auto c = t["colors"].as_array()) {
		for (size_t i = 0; i < 4 && i < c->size(); i++) {
			auto s = (*c)[i].value<std::string>();
			if (!s || !parse_color(*s, air.colors[i])) {
				error = "empty: bad color";
				return false;
			}
		}
	}
	return true;
}

// Fills m from one material table. Names of other materials are stored
// unresolved (resolve_names does that once every id is known).
bool parse_material(const toml::table &t, Material &m, std::string &error) {
	get(t, "name", m.name);
	if (m.name.empty()) {
		error = "a material has no name";
		return false;
	}
	std::string phase = "solid";
	get(t, "phase", phase);
	if (!parse_phase(phase, m.phase) || m.phase == Phase::Empty) {
		error = "material '" + m.name + "': bad phase '" + phase + "'";
		return false;
	}
	get_f(t, "density", m.density);
	get_f(t, "viscosity", m.viscosity);
	m.viscosity = std::clamp(m.viscosity, 0.0f, 1.0f);
	int64_t disp = m.dispersion;
	get(t, "dispersion", disp);
	m.dispersion = int(std::clamp<int64_t>(disp, 1, 16));
	get_f(t, "conductivity", m.conductivity);
	get_f(t, "heat_capacity", m.heat_capacity);
	m.heat_capacity = std::max(1.0f, m.heat_capacity);
	m.conductivity = std::clamp(m.conductivity, 0.0f, 1.0f);
	get_f(t, "spawn_temp", m.spawn_temp);

	get_f(t, "melt_above", m.melt_above); get(t, "melt_into", m.melt_name);
	get_f(t, "boil_above", m.boil_above); get(t, "boil_into", m.boil_name);
	get_f(t, "freeze_below", m.freeze_below); get(t, "freeze_into", m.freeze_name);
	get_f(t, "condense_below", m.condense_below); get(t, "condense_into", m.condense_name);
	get_f(t, "condense_chance", m.condense_chance);
	m.condense_chance = std::clamp(m.condense_chance, 0.0f, 1.0f);

	get_f(t, "ignite_above", m.ignite_above);
	get(t, "burn_into", m.burn_name);
	int64_t bd = 0; get(t, "burn_duration", bd); m.burn_duration = int(std::clamp<int64_t>(bd, 0, 255));
	get_f(t, "burn_temp", m.burn_temp);

	auto unit = [&](const char *key, float &out) {
		get_f(t, key, out);
		out = std::clamp(out, 0.0f, 1.0f);
	};
	unit("stickiness", m.stickiness);
	unit("slick", m.slick);
	unit("clumping", m.clumping);
	unit("wet_clumping", m.wet_clumping);
	unit("corrosion", m.corrosion);
	unit("corrosion_cost", m.corrosion_cost);
	unit("corrosion_resistance", m.corrosion_resistance);
	get(t, "spent_into", m.spent_name);
	get(t, "corroded_into", m.corroded_name);

	get_f(t, "gas_expansion", m.gas_expansion);
	m.gas_expansion = std::clamp(m.gas_expansion, 0.0f, 100.0f);
	get_f(t, "burst_pressure", m.burst_pressure);
	m.burst_pressure = std::clamp(m.burst_pressure, 0.0f, 1000.0f);
	unit("fizz", m.fizz);
	get_f(t, "explosive", m.explosive);
	m.explosive = std::clamp(m.explosive, 0.0f, 100.0f);
	get(t, "shatter_into", m.shatter_name);
	get_f(t, "shatter_speed", m.shatter_speed);
	m.shatter_speed = std::clamp(m.shatter_speed, 0.0f, 100.0f);
	unit("sag", m.sag);
	get_f(t, "hardness", m.hardness);
	m.hardness = std::clamp(m.hardness, 0.0f, 10.0f);
	get(t, "grind_into", m.grind_name);
	get(t, "squeeze_into", m.squeeze_name);
	get(t, "squeeze_left", m.squeeze_left_name);

	int64_t life = 0; get(t, "lifetime", life); m.lifetime = int(std::clamp<int64_t>(life, 0, 255));
	get(t, "decay_into", m.decay_name);
	get(t, "fixed_temp", m.fixed_temp);

	get_f(t, "glow", m.glow);
	if (auto c = t["colors"].as_array()) {
		if (c->empty()) {
			error = "material '" + m.name + "': colors is empty";
			return false;
		}
		for (size_t i = 0; i < 4; i++) {
			auto s = (*c)[i % c->size()].value<std::string>();
			if (!s || !parse_color(*s, m.colors[i])) {
				error = "material '" + m.name + "': bad color";
				return false;
			}
		}
	} else {
		m.colors = { 0xffff00ffu, 0xffff00ffu, 0xffff00ffu, 0xffff00ffu }; // magenta = missing
	}
	if (auto e = t["essences"].as_array()) {
		for (size_t i = 0; i < size_t(kEssenceCount) && i < e->size(); i++) {
			if (auto v = (*e)[i].value<int64_t>()) m.essences[i] = uint8_t(std::clamp<int64_t>(*v, 0, 255));
		}
	}
	return true;
}

} // namespace

bool MaterialTable::finish(const void *reactions_arr, std::string &error) {
	const toml::array *reactions = static_cast<const toml::array *>(reactions_arr);
	std::vector<Material> &mats = mats_;
	// Resolve transition names now that every material has an id.
	auto resolve = [&](const Material &m, const std::string &name, MatId &out) -> bool {
		if (name.empty()) return true;
		MatId id = find(name);
		if (id == kNoMat) {
			error = "material '" + m.name + "' refers to unknown material '" + name + "'";
			return false;
		}
		out = id;
		return true;
	};
	for (Material &m : mats) {
		if (!m.present) continue;
		if (!resolve(m, m.melt_name, m.melt_into) || !resolve(m, m.boil_name, m.boil_into) ||
				!resolve(m, m.freeze_name, m.freeze_into) || !resolve(m, m.condense_name, m.condense_into) ||
				!resolve(m, m.burn_name, m.burn_into) || !resolve(m, m.decay_name, m.decay_into) ||
				!resolve(m, m.spent_name, m.spent_into) || !resolve(m, m.corroded_name, m.corroded_into) ||
				!resolve(m, m.shatter_name, m.shatter_into) || !resolve(m, m.grind_name, m.grind_into) ||
				!resolve(m, m.squeeze_name, m.squeeze_into) || !resolve(m, m.squeeze_left_name, m.squeeze_left)) {
			return false;
		}
		if (m.flammable() && m.burn_into == kNoMat) m.burn_into = kEmpty;
	}

	if (reactions) {
		for (const auto &node : *reactions) {
			const toml::table *t = node.as_table();
			if (!t) continue;
			Reaction r;
			std::string a, b, ai, bi;
			get(*t, "a", a); get(*t, "b", b); get(*t, "a_into", ai); get(*t, "b_into", bi);
			get(*t, "name", r.name);
			r.a = find(a);
			r.b = find(b);
			if (r.a == kNoMat || r.b == kNoMat) {
				error = "reaction '" + a + " + " + b + "' uses an unknown material";
				return false;
			}
			if (!ai.empty() && (r.a_into = find(ai)) == kNoMat) { error = "reaction: unknown material '" + ai + "'"; return false; }
			if (!bi.empty() && (r.b_into = find(bi)) == kNoMat) { error = "reaction: unknown material '" + bi + "'"; return false; }
			get_f(*t, "chance", r.chance);
			get_f(*t, "min_temp", r.min_temp);
			get_f(*t, "max_temp", r.max_temp);
			get_f(*t, "heat", r.heat);
			std::string cat, by;
			get(*t, "catalyst", cat);
			get(*t, "byproduct", by);
			if (!cat.empty() && (r.catalyst = find(cat)) == kNoMat) { error = "reaction: unknown catalyst '" + cat + "'"; return false; }
			if (!by.empty() && (r.byproduct = find(by)) == kNoMat) { error = "reaction: unknown byproduct '" + by + "'"; return false; }
			int64_t ess = -1, ess_min = 0;
			get(*t, "essence", ess);
			get(*t, "essence_min", ess_min);
			r.essence = (ess >= 0 && ess < kEssenceCount) ? int(ess) : -1;
			r.essence_min = int(std::clamp<int64_t>(ess_min, 0, 255));
			reactions_.push_back(r);
		}
	}
	by_a_.assign(mats.size(), {});
	for (size_t i = 0; i < reactions_.size(); i++) {
		by_a_[reactions_[i].a].push_back(uint16_t(i));
	}
	return true;
}

bool MaterialTable::load_from_toml(std::string_view text, std::string &error) {
	toml::parse_result parsed = toml::parse(text);
	if (!parsed) {
		error = toml_error(parsed.error(), "");
		return false;
	}
	const toml::table &root = parsed.table();

	MaterialTable next; // starts with "empty" as id 0
	std::vector<Material> &mats = next.mats_;

	const toml::array *mat_arr = root["material"].as_array();
	if (!mat_arr) {
		error = "no [[material]] entries";
		return false;
	}
	for (const auto &node : *mat_arr) {
		const toml::table *t = node.as_table();
		if (!t) continue;
		std::string name;
		get(*t, "name", name);
		if (name == "empty") {
			// Allow overriding the look and heat of air, but not its phase.
			if (!parse_air(*t, mats[0], error)) return false;
			continue;
		}
		Material m;
		if (!parse_material(*t, m, error)) return false;
		if (next.by_name_.count(m.name)) {
			error = "duplicate material '" + m.name + "'";
			return false;
		}
		if (mats.size() >= kMaxMaterials) {
			error = "too many materials";
			return false;
		}
		m.id = MatId(mats.size());
		next.by_name_[m.name] = m.id;
		mats.push_back(std::move(m));
	}
	if (!next.finish(root["reaction"].as_array(), error)) return false;
	*this = std::move(next);
	return true;
}

bool MaterialTable::load_library(const std::vector<std::string_view> &substances, std::string_view reactions,
		std::string &error) {
	MaterialTable next; // starts with "empty" as id 0
	std::vector<Material> &mats = next.mats_;
	for (std::string_view text : substances) {
		toml::parse_result parsed = toml::parse(text);
		if (!parsed) {
			// Name the substance if the text gets far enough to say it.
			std::string where;
			size_t at = text.find("name = \"");
			if (at != std::string_view::npos) {
				size_t end = text.find('"', at + 8);
				if (end != std::string_view::npos) where = std::string(text.substr(at + 8, end - at - 8)) + ": ";
			}
			error = toml_error(parsed.error(), where);
			return false;
		}
		const toml::table &t = parsed.table();
		std::string name;
		get(t, "name", name);
		int64_t id = -1;
		get(t, "id", id);
		if (name == "empty") {
			if (id != 0) {
				error = "empty: id must be 0";
				return false;
			}
			if (!parse_air(t, mats[0], error)) return false;
			continue;
		}
		Material m;
		if (!parse_material(t, m, error)) return false;
		if (id < 1 || id >= int64_t(kMaxMaterials)) {
			error = "material '" + m.name + "': id must be between 1 and " + std::to_string(kMaxMaterials - 1);
			return false;
		}
		if (next.by_name_.count(m.name)) {
			error = "duplicate material '" + m.name + "'";
			return false;
		}
		if (size_t(id) < mats.size() && mats[size_t(id)].present) {
			error = "materials '" + mats[size_t(id)].name + "' and '" + m.name + "' share id " + std::to_string(id);
			return false;
		}
		if (size_t(id) >= mats.size()) {
			Material gap;
			gap.present = false;
			gap.phase = Phase::Empty;
			gap.colors = mats[0].colors;
			mats.resize(size_t(id) + 1, gap);
		}
		m.id = MatId(id);
		next.by_name_[m.name] = m.id;
		mats[size_t(id)] = std::move(m);
	}
	// Gaps look like air (air may have been overridden after they were made).
	for (Material &m : mats) {
		if (!m.present) m.colors = mats[0].colors;
	}

	const toml::array *rx = nullptr;
	toml::parse_result parsed_rx;
	if (!reactions.empty()) {
		parsed_rx = toml::parse(reactions);
		if (!parsed_rx) {
			error = toml_error(parsed_rx.error(), "reactions: ");
			return false;
		}
		rx = parsed_rx.table()["reaction"].as_array();
	}
	if (!next.finish(rx, error)) return false;
	*this = std::move(next);
	return true;
}

} // namespace alx
