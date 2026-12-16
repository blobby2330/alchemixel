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
	for (auto &m : mats_) out.push_back(m.name);
	return out;
}

bool MaterialTable::load_from_toml(std::string_view text, std::string &error) {
	toml::parse_result parsed = toml::parse(text);
	if (!parsed) {
		const auto &e = parsed.error();
		char buf[64];
		std::snprintf(buf, sizeof(buf), " (line %u)", unsigned(e.source().begin.line));
		error = std::string(e.description()) + buf;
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
		Material m;
		get(*t, "name", m.name);
		if (m.name.empty()) {
			error = "a material has no name";
			return false;
		}
		if (m.name == "empty") {
			// Allow overriding the look and heat of air, but not its phase.
			Material &air = mats[0];
			get_f(*t, "conductivity", air.conductivity);
			if (auto c = (*t)["colors"].as_array()) {
				for (size_t i = 0; i < 4 && i < c->size(); i++) {
					if (auto s = (*c)[i].value<std::string>()) parse_color(*s, air.colors[i]);
				}
			}
			continue;
		}
		if (next.by_name_.count(m.name)) {
			error = "duplicate material '" + m.name + "'";
			return false;
		}
		std::string phase = "solid";
		get(*t, "phase", phase);
		if (!parse_phase(phase, m.phase) || m.phase == Phase::Empty) {
			error = "material '" + m.name + "': bad phase '" + phase + "'";
			return false;
		}
		get_f(*t, "density", m.density);
		get_f(*t, "viscosity", m.viscosity);
		int64_t disp = m.dispersion;
		get(*t, "dispersion", disp);
		m.dispersion = int(std::clamp<int64_t>(disp, 1, 16));
		get_f(*t, "conductivity", m.conductivity);
		get_f(*t, "heat_capacity", m.heat_capacity);
		m.heat_capacity = std::max(1.0f, m.heat_capacity);
		m.conductivity = std::clamp(m.conductivity, 0.0f, 1.0f);
		get_f(*t, "spawn_temp", m.spawn_temp);

		get_f(*t, "melt_above", m.melt_above); get(*t, "melt_into", m.melt_name);
		get_f(*t, "boil_above", m.boil_above); get(*t, "boil_into", m.boil_name);
		get_f(*t, "freeze_below", m.freeze_below); get(*t, "freeze_into", m.freeze_name);
		get_f(*t, "condense_below", m.condense_below); get(*t, "condense_into", m.condense_name);

		get_f(*t, "ignite_above", m.ignite_above);
		get(*t, "burn_into", m.burn_name);
		int64_t bd = 0; get(*t, "burn_duration", bd); m.burn_duration = int(std::clamp<int64_t>(bd, 0, 255));
		get_f(*t, "burn_temp", m.burn_temp);

		int64_t life = 0; get(*t, "lifetime", life); m.lifetime = int(std::clamp<int64_t>(life, 0, 255));
		get(*t, "decay_into", m.decay_name);
		get(*t, "fixed_temp", m.fixed_temp);

		get_f(*t, "glow", m.glow);
		if (auto c = (*t)["colors"].as_array()) {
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
		if (auto e = (*t)["essences"].as_array()) {
			for (size_t i = 0; i < size_t(kEssenceCount) && i < e->size(); i++) {
				if (auto v = (*e)[i].value<int64_t>()) m.essences[i] = uint8_t(std::clamp<int64_t>(*v, 0, 255));
			}
		}

		if (mats.size() >= 4096) {
			error = "too many materials";
			return false;
		}
		m.id = MatId(mats.size());
		next.by_name_[m.name] = m.id;
		mats.push_back(std::move(m));
	}

	// Resolve transition names now that every material has an id.
	auto resolve = [&](const Material &m, const std::string &name, MatId &out) -> bool {
		if (name.empty()) return true;
		MatId id = next.find(name);
		if (id == kNoMat) {
			error = "material '" + m.name + "' refers to unknown material '" + name + "'";
			return false;
		}
		out = id;
		return true;
	};
	for (Material &m : mats) {
		if (!resolve(m, m.melt_name, m.melt_into) || !resolve(m, m.boil_name, m.boil_into) ||
				!resolve(m, m.freeze_name, m.freeze_into) || !resolve(m, m.condense_name, m.condense_into) ||
				!resolve(m, m.burn_name, m.burn_into) || !resolve(m, m.decay_name, m.decay_into)) {
			return false;
		}
		if (m.flammable() && m.burn_into == kNoMat) m.burn_into = kEmpty;
	}

	if (const toml::array *rx = root["reaction"].as_array()) {
		for (const auto &node : *rx) {
			const toml::table *t = node.as_table();
			if (!t) continue;
			Reaction r;
			std::string a, b, ai, bi;
			get(*t, "a", a); get(*t, "b", b); get(*t, "a_into", ai); get(*t, "b_into", bi);
			get(*t, "name", r.name);
			r.a = next.find(a);
			r.b = next.find(b);
			if (r.a == kNoMat || r.b == kNoMat) {
				error = "reaction '" + a + " + " + b + "' uses an unknown material";
				return false;
			}
			if (!ai.empty() && (r.a_into = next.find(ai)) == kNoMat) { error = "reaction: unknown material '" + ai + "'"; return false; }
			if (!bi.empty() && (r.b_into = next.find(bi)) == kNoMat) { error = "reaction: unknown material '" + bi + "'"; return false; }
			get_f(*t, "chance", r.chance);
			get_f(*t, "min_temp", r.min_temp);
			get_f(*t, "heat", r.heat);
			next.reactions_.push_back(r);
		}
	}
	next.by_a_.assign(mats.size(), {});
	for (size_t i = 0; i < next.reactions_.size(); i++) {
		next.by_a_[next.reactions_[i].a].push_back(uint16_t(i));
	}

	*this = std::move(next);
	return true;
}

} // namespace alx
