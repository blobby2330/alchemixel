#include "sim_world.h"

#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#define TOML_EXCEPTIONS 0
#define TOML_HEADER_ONLY 1
#include "toml.hpp"

using namespace godot;

bool SimWorld::create(int width, int height, int threads) {
	const int cw = 2 * alx::kChunkSize, chh = alx::kChunkSize;
	width = std::max(cw, (width + cw - 1) / cw * cw);
	height = std::max(chh, (height + chh - 1) / chh * chh);
	world_ = std::make_unique<alx::World>(width, height, unsigned(std::max(0, threads)));
	world_->vessel_feel = feel_;
	world_->air_feel = air_feel_;
	world_->on_wall_loss = [this](const alx::WallLoss &l) {
		emit_signal("vessel_wall_lost", l.vessel, l.x, l.y, l.mask_x, l.mask_y,
				String(alx::wall_loss_cause_name(l.cause)), l.destroyed);
	};
	return true;
}

String SimWorld::load_materials(const String &toml_text) {
	if (!world_) return "create() the world first";
	CharString utf8 = toml_text.utf8();
	std::string err;
	if (!world_->load_materials(std::string_view(utf8.get_data(), size_t(utf8.length())), err)) {
		return String::utf8(err.c_str());
	}
	return "";
}

String SimWorld::load_substances(const PackedStringArray &substance_texts, const String &reactions_text) {
	if (!world_) return "create() the world first";
	std::vector<CharString> keep;
	keep.reserve(size_t(substance_texts.size()));
	std::vector<std::string_view> views;
	for (int64_t i = 0; i < substance_texts.size(); i++) {
		keep.push_back(substance_texts[i].utf8());
		views.emplace_back(keep.back().get_data(), size_t(keep.back().length()));
	}
	CharString rx = reactions_text.utf8();
	std::string err;
	if (!world_->load_library(views, std::string_view(rx.get_data(), size_t(rx.length())), err)) {
		return String::utf8(err.c_str());
	}
	return "";
}

namespace {

Variant toml_to_variant(const toml::node &n) {
	if (auto t = n.as_table()) {
		Dictionary d;
		for (auto &&[k, v] : *t) d[String::utf8(std::string(k.str()).c_str())] = toml_to_variant(v);
		return d;
	}
	if (auto a = n.as_array()) {
		Array out;
		for (auto &v : *a) out.push_back(toml_to_variant(v));
		return out;
	}
	if (auto s = n.value_exact<std::string>()) return String::utf8(s->c_str());
	if (auto i = n.value_exact<int64_t>()) return *i;
	if (auto f = n.value_exact<double>()) return *f;
	if (auto b = n.value_exact<bool>()) return *b;
	return Variant();
}

} // namespace

Dictionary SimWorld::parse_toml(const String &text) const {
	Dictionary out;
	CharString utf8 = text.utf8();
	toml::parse_result parsed = toml::parse(std::string_view(utf8.get_data(), size_t(utf8.length())));
	if (!parsed) {
		const auto &e = parsed.error();
		out["ok"] = false;
		out["data"] = Dictionary();
		out["error"] = String::utf8(std::string(e.description()).c_str()) + " (line " + String::num_int64(e.source().begin.line) + ")";
		return out;
	}
	out["ok"] = true;
	out["data"] = toml_to_variant(parsed.table());
	out["error"] = "";
	return out;
}

void SimWorld::step() {
	if (world_) world_->step();
}

void SimWorld::paint(int x, int y, int radius, int material, bool only_empty) {
	if (!world_ || material < 0) return;
	world_->paint_circle(x, y, std::max(0, radius), alx::MatId(material), only_empty);
}

void SimWorld::heat(int x, int y, int radius, float delta) {
	if (world_) world_->heat_circle(x, y, std::max(0, radius), delta);
}

void SimWorld::paint_cells(const PackedInt32Array &cells, int material, bool only_empty) {
	if (!world_ || material < 0) return;
	for (int64_t k = 0; k + 1 < cells.size(); k += 2)
		world_->paint_circle(cells[k], cells[k + 1], 0, alx::MatId(material), only_empty);
}

void SimWorld::heat_cells(const PackedInt32Array &cells, float delta) {
	if (!world_) return;
	for (int64_t k = 0; k + 1 < cells.size(); k += 2) world_->heat_circle(cells[k], cells[k + 1], 0, delta);
}

void SimWorld::clear() {
	if (world_) world_->clear();
}

int SimWorld::get_width() const { return world_ ? world_->width() : 0; }
int SimWorld::get_height() const { return world_ ? world_->height() : 0; }
int64_t SimWorld::get_tick() const { return world_ ? int64_t(world_->tick()) : 0; }
int SimWorld::wrap_x(int x) const { return world_ ? world_->wrap_x(x) : x; }

String SimWorld::load_vessel_config(const String &toml_text) {
	CharString utf8 = toml_text.utf8();
	std::string err;
	alx::VesselFeel feel;
	alx::AirFeel air;
	std::vector<alx::VesselTypeDef> types;
	if (!alx::parse_vessel_config(std::string_view(utf8.get_data(), size_t(utf8.length())), feel, types, err, &air)) {
		return String::utf8(err.c_str());
	}
	feel_ = feel;
	air_feel_ = air;
	vessel_types_ = std::move(types);
	if (world_) {
		world_->vessel_feel = feel_;
		world_->air_feel = air_feel_;
	}
	return "";
}

Array SimWorld::get_vessel_types() const {
	Array out;
	for (const auto &t : vessel_types_) {
		Dictionary d;
		d["name"] = String::utf8(t.name.c_str());
		d["mask"] = String::utf8(t.mask.c_str());
		d["material"] = String::utf8(t.material.c_str());
		out.push_back(d);
	}
	return out;
}

int SimWorld::add_vessel(const Ref<Image> &mask, int material, float x, float y) {
	if (!world_ || mask.is_null() || material < 0) return -1;
	Ref<Image> img = mask->duplicate();
	if (img->is_compressed()) img->decompress();
	img->convert(Image::FORMAT_RGBA8);
	PackedByteArray data = img->get_data();
	alx::VesselShape shape;
	std::string err;
	if (!shape.from_rgba(data.ptr(), img->get_width(), img->get_height(), err)) {
		UtilityFunctions::push_warning(String("vessel mask: ") + String::utf8(err.c_str()));
		return -1;
	}
	return world_->add_vessel(shape, alx::MatId(material), x, y);
}

int SimWorld::add_body(int w, int h, const PackedByteArray &classes, const PackedInt32Array &mats, float x, float y) {
	if (!world_ || w <= 0 || h <= 0) return -1;
	const int64_t n = int64_t(w) * int64_t(h);
	if (classes.size() != n || mats.size() != n) return -1;
	alx::VesselShape shape;
	shape.w = w;
	shape.h = h;
	shape.px.assign(classes.ptr(), classes.ptr() + n);
	bool any_inside = false;
	std::vector<std::pair<alx::MatId, int>> counts;
	for (int64_t i = 0; i < n; i++) {
		if (shape.px[size_t(i)] > alx::kVesselInside) shape.px[size_t(i)] = alx::kVesselNone;
		if (shape.px[size_t(i)] == alx::kVesselInside) any_inside = true;
		if (shape.px[size_t(i)] != alx::kVesselWall) continue;
		const alx::MatId m = alx::MatId(std::max(0, int(mats[i])));
		if (m == 0) {
			shape.px[size_t(i)] = alx::kVesselNone;
			continue;
		}
		auto it = std::find_if(counts.begin(), counts.end(), [&](const auto &p) { return p.first == m; });
		if (it == counts.end()) counts.push_back({ m, 1 });
		else it->second++;
	}
	if (counts.empty()) return -1;
	// The most common substance is the vessel's main one (pressure ratings).
	const alx::MatId main = std::max_element(counts.begin(), counts.end(), [](const auto &a, const auto &b) {
		return a.second < b.second;
	})->first;
	if (counts.size() > 1) {
		shape.mat.assign(size_t(n), main);
		for (int64_t i = 0; i < n; i++)
			if (shape.px[size_t(i)] == alx::kVesselWall) shape.mat[size_t(i)] = alx::MatId(mats[i]);
	}
	if (!shape.finish(!any_inside)) return -1;
	return world_->add_vessel(shape, main, x, y);
}

static alx::BodyArt read_art(const Dictionary &d, const Vector2i &offset) {
	alx::BodyArt art;
	const PackedInt32Array mats = d.get("mats", PackedInt32Array());
	const int w = d.get("w", 0), h = d.get("h", 0);
	if (w <= 0 || h <= 0 || mats.size() != int64_t(w) * h) return art;
	art.x = offset.x;
	art.y = offset.y;
	art.w = w;
	art.h = h;
	for (int64_t i = 0; i < mats.size(); i++) art.mat.push_back(alx::MatId(std::max(0, int(mats[i]))));
	return art;
}

void SimWorld::set_body_extras(int id, const PackedVector2Array &points, const Dictionary &clamped, const Dictionary &corked, const Vector2i &offset) {
	if (!world_) return;
	auto e = std::make_shared<alx::BodyExtras>();
	for (int64_t i = 0; i < points.size(); i++) e->points.push_back({ float(points[i].x + offset.x), float(points[i].y + offset.y) });
	e->clamped = read_art(clamped, offset);
	e->corked = read_art(corked, offset);
	world_->set_body_extras(id, std::move(e));
}

static PackedVector2Array to_points(const std::vector<std::pair<float, float>> &pts) {
	PackedVector2Array out;
	for (const auto &p : pts) out.push_back(Vector2(p.first, p.second));
	return out;
}

PackedVector2Array SimWorld::get_clamp_points(int id) const {
	return world_ ? to_points(world_->clamp_points(id)) : PackedVector2Array();
}

PackedVector2Array SimWorld::get_lift_clamp_points(int lift) const {
	return world_ ? to_points(world_->lift_clamp_points(lift)) : PackedVector2Array();
}

bool SimWorld::clamp_vessel(int id, int point) { return world_ && world_->clamp_vessel(id, point); }

void SimWorld::unclamp_vessel(int id) {
	if (world_) world_->unclamp_vessel(id);
}

void SimWorld::remove_vessel(int id) {
	if (world_) world_->remove_vessel(id);
}

int SimWorld::vessel_at(int x, int y) const { return world_ ? world_->vessel_at(x, y) : -1; }

void SimWorld::grab_vessel(int id, float x, float y) {
	if (world_) world_->grab_vessel(id, x, y);
}

void SimWorld::set_vessel_target(int id, float x, float y, float angle, float pace) {
	if (world_) world_->set_vessel_target(id, x, y, angle, pace);
}

void SimWorld::release_vessel(int id) {
	if (world_) world_->release_vessel(id);
}

Dictionary SimWorld::get_vessel_info(int id) const {
	Dictionary d;
	alx::VesselInfo v;
	if (!world_ || !world_->vessel_info(id, v)) return d;
	d["x"] = v.x;
	d["y"] = v.y;
	d["angle"] = v.angle;
	d["grab_x"] = v.grab_x;
	d["grab_y"] = v.grab_y;
	d["held"] = v.held;
	d["resting"] = v.resting;
	d["sloshing"] = v.sloshing;
	d["gravity"] = Vector2(v.gravity_x, v.gravity_y);
	d["w"] = v.w;
	d["h"] = v.h;
	d["cx"] = v.cx;
	d["cy"] = v.cy;
	d["contents"] = v.contents;
	d["velocity"] = Vector2(v.vx, v.vy);
	d["angular_velocity"] = v.angular_velocity;
	d["mass"] = v.mass;
	d["com"] = Vector2(v.com_x, v.com_y);
	d["submerged"] = v.submerged;
	d["wall_pixels"] = v.wall_pixels;
	d["wall_lost"] = v.wall_lost;
	d["damage"] = v.damage;
	d["last_impact"] = v.last_impact;
	d["max_impact"] = v.max_impact;
	d["sealed"] = v.sealed;
	d["pressure"] = v.pressure;
	d["outside_pressure"] = v.outside_pressure;
	d["pocket"] = v.pocket;
	d["stopper_rating"] = v.stopper_rating;
	d["wall_rating"] = v.wall_rating;
	d["stopper_material"] = v.stopper_material;
	d["parent"] = v.parent;
	d["clamped"] = v.clamped;
	d["clamp"] = Vector2(v.clamp_x, v.clamp_y);
	d["lid"] = int(v.lid);
	d["valve"] = v.valve;
	d["valve_flow"] = v.valve_flow;
	d["valve_pos"] = Vector2(v.valve_x, v.valve_y);
	d["outlet"] = Vector2(v.outlet_x, v.outlet_y);
	d["outlet_dir"] = Vector2(v.outlet_dx, v.outlet_dy);
	d["agitation"] = v.agitation;
	d["swing"] = v.swing;
	d["fizz"] = v.fizz;
	d["push"] = v.push;
	d["grinding"] = v.grinding;
	return d;
}

int SimWorld::stow_vessel(int id) {
	if (!world_) return 0;
	alx::StowedBody b;
	if (!world_->stow_vessel(id, b)) return 0;
	const int token = next_stow_++;
	stowed_[token] = std::move(b);
	return token;
}

void SimWorld::set_vessel_name(int id, const String &name) {
	if (world_) world_->set_vessel_name(id, name.utf8().get_data());
}

String SimWorld::get_vessel_name(int id) const {
	return world_ ? String::utf8(world_->vessel_name(id).c_str()) : String();
}

int SimWorld::unstow_vessel(int token, float x, float y) {
	auto it = stowed_.find(token);
	if (!world_ || it == stowed_.end()) return -1;
	const int id = world_->unstow_vessel(it->second, x, y);
	if (id >= 0) stowed_.erase(it);
	return id;
}

Dictionary SimWorld::get_stowed_info(int token) const {
	Dictionary d;
	auto it = stowed_.find(token);
	if (it == stowed_.end()) return d;
	const alx::StowedBody &b = it->second;
	const alx::VesselShape &s = b.shape;
	int w = s.w, h = s.h;
	PackedInt32Array px;
	if (b.riders.empty() || !world_) {
		px.resize(int64_t(s.w) * s.h);
		for (int i = 0; i < s.w * s.h; i++) px.set(i, s.px[size_t(i)] == alx::kVesselWall ? int(s.mat.empty() ? b.wall_mat : s.mat[size_t(i)]) : 0);
		for (const alx::StowedCell &c : b.contents) {
			const int x = int(c.lx), y = int(c.ly);
			if (x >= 0 && y >= 0 && x < s.w && y < s.h && px[int64_t(y) * s.w + x] == 0) px.set(int64_t(y) * s.w + x, c.mat);
		}
	} else { // what sits in it may stick out of its mask
		std::vector<alx::LiftCell> cells;
		world_->stowed_raster(b, s.cx, s.cy, cells);
		int x0 = 0, y0 = 0, x1 = w - 1, y1 = h - 1;
		for (const auto &c : cells) {
			if (c.mat == 0) continue;
			x0 = std::min(x0, c.x);
			x1 = std::max(x1, c.x);
			y0 = std::min(y0, c.y);
			y1 = std::max(y1, c.y);
		}
		w = x1 - x0 + 1;
		h = y1 - y0 + 1;
		px.resize(int64_t(w) * h);
		px.fill(0);
		for (const auto &c : cells)
			if (c.mat != 0) px.set(int64_t(c.y - y0) * w + (c.x - x0), c.mat);
	}
	d["w"] = w;
	d["h"] = h;
	d["pixels"] = px;
	d["mass"] = b.total_mass();
	d["contents"] = b.total_contents();
	d["material"] = int(b.wall_mat);
	d["damage"] = b.wall_pixels > 0 ? float(b.wall_lost) / float(b.wall_pixels) : 0.0f;
	return d;
}

void SimWorld::forget_stowed(int token) {
	stowed_.erase(token);
}

int SimWorld::lift_vessel(int id, float x, float y) { return world_ ? world_->lift_vessel(id, x, y) : 0; }

int SimWorld::lift_stowed(int token, float x, float y) {
	auto it = stowed_.find(token);
	if (!world_ || it == stowed_.end()) return 0;
	const int lift = world_->lift_stowed(it->second, x, y);
	if (lift > 0) stowed_.erase(it);
	return lift;
}

int SimWorld::lift_powder(float x, float y, float diameter) { return world_ ? world_->lift_powder(x, y, diameter) : 0; }

PackedInt32Array SimWorld::get_powder_in_reach(float x, float y, float diameter) const {
	PackedInt32Array out;
	if (!world_) return out;
	for (const auto &c : world_->powder_in_reach(x, y, diameter)) {
		out.push_back(c.first);
		out.push_back(c.second);
	}
	return out;
}

void SimWorld::set_lift_target(int lift, float x, float y, float angle, float pace) {
	if (world_) world_->set_lift_target(lift, x, y, angle, pace);
}

Dictionary SimWorld::get_lift_info(int lift) const {
	Dictionary d;
	alx::LiftInfo l;
	if (!world_ || !world_->lift_info(lift, l)) return d;
	d["loose"] = l.loose;
	d["x"] = l.x;
	d["y"] = l.y;
	d["angle"] = l.angle;
	d["grab_x"] = l.grab_x;
	d["grab_y"] = l.grab_y;
	d["w"] = l.w;
	d["h"] = l.h;
	d["radius"] = l.radius;
	d["contents"] = l.contents;
	d["riders"] = l.riders;
	d["mass"] = l.mass;
	d["sealed"] = l.sealed;
	d["pressure"] = l.pressure;
	d["outside_pressure"] = l.outside_pressure;
	d["stopper_rating"] = l.stopper_rating;
	d["stopper_material"] = l.stopper_material;
	d["wall_rating"] = l.wall_rating;
	d["lid"] = int(l.lid);
	d["valve"] = l.valve;
	d["valve_flow"] = l.valve_flow;
	return d;
}

Dictionary SimWorld::get_lift_view(int lift) const {
	Dictionary d;
	alx::LiftInfo l;
	std::vector<alx::LiftCell> cells;
	if (!world_ || !world_->lift_info(lift, l) || !world_->lift_raster(lift, cells)) return d;
	const alx::LiftFit fit = world_->lift_fit(lift, feel_.lift_snap);
	// Room all around for a shifted outline.
	int r = int(std::ceil(l.radius)) + 3 + int(std::ceil(feel_.lift_snap));
	// ... and for what runs out of it and falls on in front of something solid.
	for (const alx::LiftCell &c : cells)
		if (c.stray) r = std::max({ r, std::abs(c.x - int(std::floor(l.x))), std::abs(c.y - int(std::floor(l.y))) });
	const int n = 2 * r + 1;
	const int x0 = int(std::floor(l.x)) - r, y0 = int(std::floor(l.y)) - r;
	PackedByteArray img[4]; // cells, essences, mask, marks
	for (PackedByteArray &a : img) {
		a.resize(int64_t(n) * n * 4);
		a.fill(0);
	}
	uint8_t *cell = img[0].ptrw(), *ess = img[1].ptrw(), *mask = img[2].ptrw(), *marks = img[3].ptrw();
	auto at = [&](int x, int y) -> int64_t {
		x -= x0;
		y -= y0;
		return x < 0 || y < 0 || x >= n || y >= n ? -1 : (int64_t(y) * n + x) * 4;
	};
	auto mark = [&](int64_t p, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha) {
		marks[p] = red;
		marks[p + 1] = green;
		marks[p + 2] = blue;
		marks[p + 3] = alpha;
	};
	std::vector<uint8_t> landing(size_t(n) * size_t(n), 0);
	const bool shifted = fit.fits && (fit.dx != 0 || fit.dy != 0);
	for (const alx::LiftCell &c : cells) {
		const int64_t p = at(c.x, c.y);
		if (p < 0) continue;
		if (c.mat != 0) {
			cell[p] = uint8_t(c.mat & 0xFF);
			cell[p + 1] = uint8_t(c.mat >> 8);
			cell[p + 2] = c.seed;
			cell[p + 3] = uint8_t(std::clamp((c.temp + 50.0f) * (255.0f / 1550.0f), 0.0f, 255.0f));
			for (int k = 0; k < 4; k++) ess[p + k] = c.ess[size_t(k)];
			std::memset(mask + p, 255, 4);
		}
		if (c.blocked && !fit.fits) mark(p, 255, 40, 30, 165);
		if (shifted && !c.stray) {
			const int64_t q = at(c.x + fit.dx, c.y + fit.dy);
			if (q >= 0) landing[size_t(q / 4)] = 1;
		}
	}
	std::vector<alx::LiftCell> art;
	world_->lift_art(lift, art);
	for (const alx::LiftCell &c : art) {
		const int64_t p = at(c.x, c.y);
		if (p < 0) continue;
		cell[p] = uint8_t(c.mat & 0xFF);
		cell[p + 1] = uint8_t(c.mat >> 8);
		cell[p + 2] = c.seed;
		if (mask[p + 3] == 0) cell[p + 3] = uint8_t((c.temp + 50.0f) * (255.0f / 1550.0f));
		std::memset(mask + p, 255, 4);
	}
	if (shifted) {
		for (int y = 1; y < n - 1; y++)
			for (int x = 1; x < n - 1; x++) {
				const size_t q = size_t(y) * size_t(n) + size_t(x);
				if (landing[q] || !(landing[q - 1] || landing[q + 1] || landing[q - size_t(n)] || landing[q + size_t(n)])) continue;
				mark(int64_t(q) * 4, 130, 255, 150, 190);
			}
	}
	d["x"] = x0;
	d["y"] = y0;
	d["fits"] = fit.fits;
	const char *names[4] = { "cells", "essences", "mask", "marks" };
	for (int k = 0; k < 4; k++) d[names[k]] = Image::create_from_data(n, n, false, Image::FORMAT_RGBA8, img[k]);
	return d;
}

Dictionary SimWorld::lower_lift(int lift) {
	Dictionary d;
	int vessel = -1;
	d["ok"] = world_ && world_->lower_lift(lift, feel_.lift_snap, vessel);
	d["vessel"] = vessel;
	return d;
}

int SimWorld::stow_lift(int lift) {
	alx::StowedBody b;
	if (!world_ || !world_->stow_lift(lift, b)) return 0;
	const int token = next_stow_++;
	stowed_[token] = std::move(b);
	return token;
}

void SimWorld::forget_lift(int lift) {
	if (world_) world_->forget_lift(lift);
}

Dictionary SimWorld::get_hand() const {
	Dictionary d;
	d["careful"] = feel_.careful;
	d["handful"] = feel_.handful;
	d["clamp_reach"] = feel_.clamp_reach;
	d["pinch"] = feel_.pinch;
	return d;
}

int SimWorld::stopper_vessel(int id, int material, int thickness) {
	if (!world_ || material < 0) return 0;
	return world_->stopper_vessel(id, alx::MatId(material), thickness);
}

bool SimWorld::set_lid(int id, int kind, int material) {
	if (!world_ || kind < 0 || kind > int(alx::LidKind::Valve) || material < 0) return false;
	return world_->set_lid(id, alx::LidKind(kind), alx::MatId(material));
}

void SimWorld::set_valve(int id, float setting) {
	if (world_) world_->set_valve(id, setting);
}

int SimWorld::add_port(const Rect2i &rect, int material, float rate) {
	if (!world_ || material < 0) return 0;
	alx::World::Port p;
	p.drain = material == 0;
	p.x = rect.position.x;
	p.y = rect.position.y;
	p.w = rect.size.x;
	p.h = rect.size.y;
	p.mat = alx::MatId(material);
	p.rate = rate;
	return world_->add_port(p);
}

void SimWorld::set_port_rate(int port, float rate) {
	if (world_) world_->set_port_rate(port, rate);
}

void SimWorld::remove_port(int port) {
	if (world_) world_->remove_port(port);
}

Dictionary SimWorld::get_port_info(int port) const {
	Dictionary d;
	alx::World::PortInfo i;
	if (!world_ || !world_->port_info(port, i)) return d;
	d["rate"] = i.port.rate;
	d["moved"] = i.moved;
	d["total"] = i.total;
	return d;
}

void SimWorld::set_covers(const Array &rects) {
	if (!world_) return;
	std::vector<alx::World::Cover> list;
	for (int64_t k = 0; k < rects.size(); k++) {
		const Rect2i r = rects[k];
		list.push_back({ r.position.x, r.position.y, r.size.x, r.size.y });
	}
	world_->set_covers(std::move(list));
}

bool SimWorld::is_covered(int x, int y) const { return world_ && world_->covered(x, y); }

void SimWorld::blast(float x, float y, float strength, float radius) {
	if (world_) world_->blast(x, y, strength, radius);
}

int SimWorld::add_chunk(const PackedInt32Array &cells, float vx, float vy) {
	if (!world_) return -1;
	std::vector<alx::World::ChunkCell> list;
	list.reserve(size_t(cells.size() / 3));
	for (int64_t k = 0; k + 2 < cells.size(); k += 3)
		list.push_back({ int(cells[k]), int(cells[k + 1]), alx::MatId(cells[k + 2]) });
	return world_->add_chunk(list, vx, vy);
}

int SimWorld::loosen(int x, int y, int max_cells) {
	return world_ ? world_->loosen(x, y, max_cells) : -1;
}

int SimWorld::material_at(int x, int y) const {
	return world_ ? int(world_->material_at(x, y)) : 0;
}

PackedInt32Array SimWorld::get_vessel_raster(int id) const {
	PackedInt32Array out;
	std::vector<alx::VesselRasterCell> cells;
	if (!world_ || !world_->vessel_raster(id, cells)) return out;
	out.resize(int64_t(cells.size()) * 4);
	int32_t *p = out.ptrw();
	for (const auto &c : cells) {
		*p++ = c.x;
		*p++ = c.y;
		*p++ = c.cls;
		*p++ = c.local;
	}
	return out;
}

int64_t SimWorld::get_event_head() const { return world_ ? int64_t(world_->events().head()) : 0; }

Dictionary SimWorld::poll_events(int64_t cursor, int max_events) const {
	Dictionary d;
	Array list;
	uint64_t cur = uint64_t(std::max<int64_t>(0, cursor));
	uint64_t dropped = 0;
	if (world_) {
		std::vector<alx::SimEvent> ev;
		dropped = world_->events().read(cur, ev, size_t(std::max(1, max_events)));
		for (const auto &e : ev) {
			Dictionary x;
			x["seq"] = int64_t(e.seq);
			x["tick"] = int64_t(e.tick);
			x["type"] = String(alx::sim_event_type_name(e.type));
			const bool wall = e.type == alx::SimEventType::VesselWallLost || e.type == alx::SimEventType::VesselDestroyed ||
					e.type == alx::SimEventType::VesselShatter;
			x["cause"] = wall ? String(alx::wall_loss_cause_name(alx::WallLossCause(e.cause))) : String();
			x["vessel"] = e.vessel;
			x["x"] = e.x;
			x["y"] = e.y;
			x["value"] = e.value;
			x["data"] = int64_t(e.data);
			list.push_back(x);
		}
	}
	d["cursor"] = int64_t(cur);
	d["dropped"] = int64_t(dropped);
	d["events"] = list;
	return d;
}

static alx::LineEnd to_line_end(int kind, int id, const Vector2 &p) {
	alx::LineEnd e;
	e.kind = alx::LineEndKind(std::clamp(kind, 0, int(alx::LineEndKind::Tap)));
	e.id = id;
	e.x = float(p.x);
	e.y = float(p.y);
	return e;
}

int SimWorld::add_line(int kind_a, int id_a, const Vector2 &a, int kind_b, int id_b, const Vector2 &b) {
	return world_ ? world_->add_line(to_line_end(kind_a, id_a, a), to_line_end(kind_b, id_b, b)) : 0;
}

void SimWorld::remove_line(int line) {
	if (world_) world_->remove_line(line);
}

bool SimWorld::set_line_end(int line, int end, int kind, int id, const Vector2 &pos) {
	return world_ && world_->set_line_end(line, end, to_line_end(kind, id, pos));
}

void SimWorld::seat_line_end(int line, int end) {
	if (world_) world_->seat_line_end(line, end);
}

void SimWorld::set_line_one_way(int line, int dir) {
	if (world_) world_->set_line_one_way(line, dir);
}

void SimWorld::set_line_slack(int line, float slack) {
	if (world_) world_->set_line_slack(line, slack);
}

bool SimWorld::work_line(int line, const Vector2 &pos, float amount) {
	return world_ && world_->work_line(line, float(pos.x), float(pos.y), amount);
}

void SimWorld::move_line_port(int from, int to) {
	if (world_) world_->move_line_port(from, to);
}

PackedInt32Array SimWorld::get_line_ids() const {
	PackedInt32Array out;
	if (!world_) return out;
	for (int id : world_->line_ids()) out.push_back(id);
	return out;
}

Dictionary SimWorld::get_line_info(int line) const {
	Dictionary d;
	alx::LineInfo l;
	if (!world_ || !world_->line_info(line, l)) return d;
	Array ends;
	for (const alx::LineEndInfo &e : l.end) {
		Dictionary o;
		o["kind"] = int(e.at.kind);
		o["id"] = e.at.id;
		o["pos"] = Vector2(e.at.x, e.at.y);
		o["dir"] = Vector2(e.dx, e.dy);
		o["over"] = e.over;
		o["seat"] = e.seat;
		o["strain"] = e.strain;
		o["leaking"] = e.leaking;
		o["shut"] = e.shut;
		ends.push_back(o);
	}
	d["ends"] = ends;
	d["length"] = l.length;
	d["flow"] = l.flow;
	d["one_way"] = l.one_way;
	d["slack"] = l.slack;
	d["filled"] = l.filled;
	d["clog"] = l.clog;
	d["clog_length"] = l.clog_length;
	d["clog_material"] = int(l.clog_mat);
	d["clog_frozen"] = l.clog_frozen;
	d["clog_pos"] = Vector2(l.clog_x, l.clog_y);
	d["clog_over"] = l.clog_over;
	return d;
}

Dictionary SimWorld::line_port_near(const Vector2 &pos, float reach) const {
	Dictionary d;
	alx::LineEnd e;
	if (!world_ || !world_->line_port_near(float(pos.x), float(pos.y), reach, e)) return d;
	d["kind"] = int(e.kind);
	d["id"] = e.id;
	d["pos"] = Vector2(e.x, e.y);
	return d;
}

Dictionary SimWorld::line_at(const Vector2 &pos, float reach) const {
	Dictionary d;
	int slot = 0;
	const int line = world_ ? world_->line_at(float(pos.x), float(pos.y), reach, slot) : 0;
	if (line <= 0) return d;
	d["line"] = line;
	d["slot"] = slot;
	const alx::MatId a = world_->line_cell(line, slot, 0);
	d["material"] = int(a != alx::kEmpty ? a : world_->line_cell(line, slot, 1));
	return d;
}

Dictionary SimWorld::get_line_view(int x0, int y0, int w, int h, int only) const {
	Dictionary d;
	if (!world_ || w <= 0 || h <= 0 || world_->line_ids().empty()) return d;
	PackedByteArray img[3];
	for (PackedByteArray &a : img) {
		a.resize(int64_t(w) * h * 4);
		a.fill(0);
	}
	if (!world_->write_line_data(x0, y0, w, h, img[0].ptrw(), img[1].ptrw(), img[2].ptrw(), only)) return d;
	const char *names[3] = { "cells", "essences", "tubes" };
	for (int k = 0; k < 3; k++) d[names[k]] = Image::create_from_data(w, h, false, Image::FORMAT_RGBA8, img[k]);
	return d;
}

PackedInt32Array SimWorld::get_vessel_ids() const {
	PackedInt32Array out;
	if (!world_) return out;
	for (int id : world_->vessel_ids()) out.push_back(id);
	return out;
}

int SimWorld::get_vessel_lost_cells() const { return world_ ? world_->vessel_lost_cells() : 0; }

PackedStringArray SimWorld::get_material_names() const {
	PackedStringArray out;
	if (!world_) return out;
	for (const auto &n : world_->materials().names()) out.push_back(String::utf8(n.c_str()));
	return out;
}

int SimWorld::find_material(const String &name) const {
	if (!world_) return -1;
	alx::MatId m = world_->materials().find(name.utf8().get_data());
	return m == alx::kNoMat ? -1 : int(m);
}

Dictionary SimWorld::get_cell_info(int x, int y) const {
	Dictionary d;
	if (!world_) return d;
	alx::CellInfo c = world_->cell_info(x, y);
	const alx::Material &m = world_->materials()[c.material];
	d["material"] = String::utf8(m.name.c_str());
	d["material_id"] = int(c.material);
	d["phase"] = String(alx::phase_name(m.phase));
	d["temperature"] = c.temperature;
	d["life"] = int(c.life);
	d["seed"] = int(c.seed);
	Array ess;
	for (uint8_t e : c.essences) ess.push_back(int(e));
	d["essences"] = ess;
	d["chunk_awake"] = c.chunk_awake;
	return d;
}

Dictionary SimWorld::get_stats() const {
	Dictionary d;
	if (!world_) return d;
	const alx::StepStats &s = world_->last_stats();
	d["awake_chunks"] = s.awake_chunks;
	d["hot_chunks"] = s.hot_chunks;
	d["move_ms"] = s.move_ms;
	d["heat_ms"] = s.heat_ms;
	d["vessel_ms"] = s.vessel_ms;
	d["physics_ms"] = s.physics_ms;
	d["awake_bodies"] = s.awake_bodies;
	d["terrain_shapes"] = s.terrain_shapes;
	d["air_ms"] = s.air_ms;
	d["air_cells"] = s.air_cells;
	d["air_max_wind"] = s.air_max_wind;
	d["air_wind_energy"] = s.air_wind_energy;
	d["total_chunks"] = world_->chunks_x() * world_->chunks_y();
	return d;
}

int SimWorld::get_air_width() const { return world_ ? world_->air_width() : 0; }
int SimWorld::get_air_height() const { return world_ ? world_->air_height() : 0; }
int SimWorld::get_air_cell() const { return alx::kAirCell; }

Dictionary SimWorld::get_air_at(float x, float y) const {
	Dictionary d;
	if (!world_) return d;
	const alx::AirSample a = world_->air_at(x, y);
	d["pressure"] = a.pressure;
	d["wind"] = Vector2(a.vx, a.vy);
	d["temperature"] = a.temperature;
	d["open"] = a.open;
	return d;
}

void SimWorld::push_air(float x, float y, float radius, float vx, float vy, float amount) {
	if (world_) world_->push_air(x, y, radius, vx, vy, amount);
}

void SimWorld::add_air_pressure(float x, float y, float radius, float atm) {
	if (world_) world_->add_air_pressure(x, y, radius, atm);
}

Ref<Image> SimWorld::get_air_image(int x0, int y0, int w, int h) const {
	if (!world_ || w <= 0 || h <= 0) return Ref<Image>();
	PackedByteArray data;
	data.resize(int64_t(w) * h * 4);
	world_->write_air_data(x0, y0, w, h, data.ptrw());
	return Image::create_from_data(w, h, false, Image::FORMAT_RGBA8, data);
}

Ref<Image> SimWorld::get_view_image(int x0, int y0, int w, int h) const {
	if (!world_ || w <= 0 || h <= 0) return Ref<Image>();
	PackedByteArray data;
	data.resize(int64_t(w) * h * 4);
	world_->write_render_data(x0, y0, w, h, data.ptrw());
	return Image::create_from_data(w, h, false, Image::FORMAT_RGBA8, data);
}

Ref<Image> SimWorld::get_view_essence_image(int x0, int y0, int w, int h) const {
	if (!world_ || w <= 0 || h <= 0) return Ref<Image>();
	PackedByteArray data;
	data.resize(int64_t(w) * h * 4);
	world_->write_render_essences(x0, y0, w, h, data.ptrw());
	return Image::create_from_data(w, h, false, Image::FORMAT_RGBA8, data);
}

Ref<Image> SimWorld::get_palette_image() const {
	if (!world_) return Ref<Image>();
	const auto &mats = world_->materials();
	int n = int(mats.size());
	PackedByteArray data;
	data.resize(int64_t(n) * 5 * 4);
	uint8_t *p = data.ptrw();
	for (int i = 0; i < n; i++) {
		const alx::Material &m = mats[alx::MatId(i)];
		for (int k = 0; k < 4; k++) {
			std::memcpy(p + (i * 5 + k) * 4, &m.colors[k], 4); // stored r,g,b,a little-endian
		}
		uint8_t *extra = p + (i * 5 + 4) * 4;
		extra[0] = uint8_t(std::clamp(m.glow, 0.0f, 1.0f) * 255.0f);
		extra[1] = uint8_t(m.phase);
		extra[2] = 0;
		extra[3] = 255;
	}
	return Image::create_from_data(5, n, false, Image::FORMAT_RGBA8, data);
}

PackedByteArray SimWorld::get_chunk_activity() const {
	PackedByteArray out;
	if (!world_) return out;
	out.resize(int64_t(world_->chunks_x()) * world_->chunks_y());
	world_->write_chunk_activity(out.ptrw());
	return out;
}

int SimWorld::get_chunks_x() const { return world_ ? world_->chunks_x() : 0; }
int SimWorld::get_chunks_y() const { return world_ ? world_->chunks_y() : 0; }
int SimWorld::get_chunk_size() const { return alx::kChunkSize; }

void SimWorld::_bind_methods() {
	ClassDB::bind_method(D_METHOD("create", "width", "height", "threads"), &SimWorld::create, DEFVAL(0));
	ClassDB::bind_method(D_METHOD("load_materials", "toml_text"), &SimWorld::load_materials);
	ClassDB::bind_method(D_METHOD("load_substances", "substance_texts", "reactions_text"), &SimWorld::load_substances);
	ClassDB::bind_method(D_METHOD("parse_toml", "text"), &SimWorld::parse_toml);
	ClassDB::bind_method(D_METHOD("step"), &SimWorld::step);
	ClassDB::bind_method(D_METHOD("paint", "x", "y", "radius", "material", "only_empty"), &SimWorld::paint, DEFVAL(false));
	ClassDB::bind_method(D_METHOD("heat", "x", "y", "radius", "delta"), &SimWorld::heat);
	ClassDB::bind_method(D_METHOD("paint_cells", "cells", "material", "only_empty"), &SimWorld::paint_cells, DEFVAL(false));
	ClassDB::bind_method(D_METHOD("heat_cells", "cells", "delta"), &SimWorld::heat_cells);
	ClassDB::bind_method(D_METHOD("clear"), &SimWorld::clear);
	ClassDB::bind_method(D_METHOD("get_width"), &SimWorld::get_width);
	ClassDB::bind_method(D_METHOD("get_height"), &SimWorld::get_height);
	ClassDB::bind_method(D_METHOD("get_tick"), &SimWorld::get_tick);
	ClassDB::bind_method(D_METHOD("wrap_x", "x"), &SimWorld::wrap_x);
	ClassDB::bind_method(D_METHOD("load_vessel_config", "toml_text"), &SimWorld::load_vessel_config);
	ClassDB::bind_method(D_METHOD("get_vessel_types"), &SimWorld::get_vessel_types);
	ClassDB::bind_method(D_METHOD("add_vessel", "mask", "material", "x", "y"), &SimWorld::add_vessel);
	ClassDB::bind_method(D_METHOD("add_body", "w", "h", "classes", "mats", "x", "y"), &SimWorld::add_body);
	ClassDB::bind_method(D_METHOD("set_body_extras", "id", "points", "clamped", "corked", "offset"), &SimWorld::set_body_extras, DEFVAL(Vector2i()));
	ClassDB::bind_method(D_METHOD("get_clamp_points", "id"), &SimWorld::get_clamp_points);
	ClassDB::bind_method(D_METHOD("get_lift_clamp_points", "lift"), &SimWorld::get_lift_clamp_points);
	ClassDB::bind_method(D_METHOD("clamp_vessel", "id", "point"), &SimWorld::clamp_vessel);
	ClassDB::bind_method(D_METHOD("unclamp_vessel", "id"), &SimWorld::unclamp_vessel);
	ClassDB::bind_method(D_METHOD("remove_vessel", "id"), &SimWorld::remove_vessel);
	ClassDB::bind_method(D_METHOD("vessel_at", "x", "y"), &SimWorld::vessel_at);
	ClassDB::bind_method(D_METHOD("grab_vessel", "id", "x", "y"), &SimWorld::grab_vessel);
	ClassDB::bind_method(D_METHOD("set_vessel_target", "id", "x", "y", "angle", "pace"), &SimWorld::set_vessel_target, DEFVAL(1.0f));
	ClassDB::bind_method(D_METHOD("release_vessel", "id"), &SimWorld::release_vessel);
	ClassDB::bind_method(D_METHOD("get_vessel_info", "id"), &SimWorld::get_vessel_info);
	ClassDB::bind_method(D_METHOD("set_vessel_name", "id", "name"), &SimWorld::set_vessel_name);
	ClassDB::bind_method(D_METHOD("get_vessel_name", "id"), &SimWorld::get_vessel_name);
	ClassDB::bind_method(D_METHOD("stow_vessel", "id"), &SimWorld::stow_vessel);
	ClassDB::bind_method(D_METHOD("unstow_vessel", "token", "x", "y"), &SimWorld::unstow_vessel);
	ClassDB::bind_method(D_METHOD("get_stowed_info", "token"), &SimWorld::get_stowed_info);
	ClassDB::bind_method(D_METHOD("forget_stowed", "token"), &SimWorld::forget_stowed);
	ClassDB::bind_method(D_METHOD("lift_vessel", "id", "x", "y"), &SimWorld::lift_vessel);
	ClassDB::bind_method(D_METHOD("lift_stowed", "token", "x", "y"), &SimWorld::lift_stowed);
	ClassDB::bind_method(D_METHOD("lift_powder", "x", "y", "diameter"), &SimWorld::lift_powder);
	ClassDB::bind_method(D_METHOD("get_powder_in_reach", "x", "y", "diameter"), &SimWorld::get_powder_in_reach);
	ClassDB::bind_method(D_METHOD("set_lift_target", "lift", "x", "y", "angle", "pace"), &SimWorld::set_lift_target, DEFVAL(1.0f));
	ClassDB::bind_method(D_METHOD("get_lift_info", "lift"), &SimWorld::get_lift_info);
	ClassDB::bind_method(D_METHOD("get_lift_view", "lift"), &SimWorld::get_lift_view);
	ClassDB::bind_method(D_METHOD("lower_lift", "lift"), &SimWorld::lower_lift);
	ClassDB::bind_method(D_METHOD("stow_lift", "lift"), &SimWorld::stow_lift);
	ClassDB::bind_method(D_METHOD("forget_lift", "lift"), &SimWorld::forget_lift);
	ClassDB::bind_method(D_METHOD("get_hand"), &SimWorld::get_hand);
	ClassDB::bind_method(D_METHOD("stopper_vessel", "id", "material", "thickness"), &SimWorld::stopper_vessel, DEFVAL(3));
	ClassDB::bind_method(D_METHOD("set_lid", "id", "kind", "material"), &SimWorld::set_lid);
	ClassDB::bind_method(D_METHOD("set_valve", "id", "setting"), &SimWorld::set_valve);
	ClassDB::bind_method(D_METHOD("add_port", "rect", "material", "rate"), &SimWorld::add_port);
	ClassDB::bind_method(D_METHOD("set_port_rate", "port", "rate"), &SimWorld::set_port_rate);
	ClassDB::bind_method(D_METHOD("remove_port", "port"), &SimWorld::remove_port);
	ClassDB::bind_method(D_METHOD("get_port_info", "port"), &SimWorld::get_port_info);
	ClassDB::bind_method(D_METHOD("set_covers", "rects"), &SimWorld::set_covers);
	ClassDB::bind_method(D_METHOD("is_covered", "x", "y"), &SimWorld::is_covered);
	ClassDB::bind_method(D_METHOD("add_line", "kind_a", "id_a", "a", "kind_b", "id_b", "b"), &SimWorld::add_line);
	ClassDB::bind_method(D_METHOD("remove_line", "line"), &SimWorld::remove_line);
	ClassDB::bind_method(D_METHOD("set_line_end", "line", "end", "kind", "id", "pos"), &SimWorld::set_line_end);
	ClassDB::bind_method(D_METHOD("seat_line_end", "line", "end"), &SimWorld::seat_line_end);
	ClassDB::bind_method(D_METHOD("set_line_one_way", "line", "dir"), &SimWorld::set_line_one_way);
	ClassDB::bind_method(D_METHOD("set_line_slack", "line", "slack"), &SimWorld::set_line_slack);
	ClassDB::bind_method(D_METHOD("work_line", "line", "pos", "amount"), &SimWorld::work_line);
	ClassDB::bind_method(D_METHOD("move_line_port", "from", "to"), &SimWorld::move_line_port);
	ClassDB::bind_method(D_METHOD("get_line_ids"), &SimWorld::get_line_ids);
	ClassDB::bind_method(D_METHOD("get_line_info", "line"), &SimWorld::get_line_info);
	ClassDB::bind_method(D_METHOD("line_port_near", "pos", "reach"), &SimWorld::line_port_near);
	ClassDB::bind_method(D_METHOD("line_at", "pos", "reach"), &SimWorld::line_at);
	ClassDB::bind_method(D_METHOD("get_line_view", "x0", "y0", "w", "h", "only"), &SimWorld::get_line_view, DEFVAL(0));
	ClassDB::bind_method(D_METHOD("blast", "x", "y", "strength", "radius"), &SimWorld::blast);
	ClassDB::bind_method(D_METHOD("add_chunk", "cells", "vx", "vy"), &SimWorld::add_chunk, DEFVAL(0.0f), DEFVAL(0.0f));
	ClassDB::bind_method(D_METHOD("loosen", "x", "y", "max_cells"), &SimWorld::loosen, DEFVAL(4096));
	ClassDB::bind_method(D_METHOD("material_at", "x", "y"), &SimWorld::material_at);
	ClassDB::bind_method(D_METHOD("get_vessel_ids"), &SimWorld::get_vessel_ids);
	ClassDB::bind_method(D_METHOD("get_vessel_lost_cells"), &SimWorld::get_vessel_lost_cells);
	ClassDB::bind_method(D_METHOD("get_vessel_raster", "id"), &SimWorld::get_vessel_raster);
	ClassDB::bind_method(D_METHOD("get_event_head"), &SimWorld::get_event_head);
	ClassDB::bind_method(D_METHOD("poll_events", "cursor", "max_events"), &SimWorld::poll_events, DEFVAL(256));
	ADD_SIGNAL(MethodInfo("vessel_wall_lost", PropertyInfo(Variant::INT, "vessel"), PropertyInfo(Variant::INT, "x"),
			PropertyInfo(Variant::INT, "y"), PropertyInfo(Variant::INT, "mask_x"), PropertyInfo(Variant::INT, "mask_y"),
			PropertyInfo(Variant::STRING, "cause"), PropertyInfo(Variant::BOOL, "destroyed")));
	ClassDB::bind_method(D_METHOD("get_material_names"), &SimWorld::get_material_names);
	ClassDB::bind_method(D_METHOD("find_material", "name"), &SimWorld::find_material);
	ClassDB::bind_method(D_METHOD("get_cell_info", "x", "y"), &SimWorld::get_cell_info);
	ClassDB::bind_method(D_METHOD("get_stats"), &SimWorld::get_stats);
	ClassDB::bind_method(D_METHOD("get_air_width"), &SimWorld::get_air_width);
	ClassDB::bind_method(D_METHOD("get_air_height"), &SimWorld::get_air_height);
	ClassDB::bind_method(D_METHOD("get_air_cell"), &SimWorld::get_air_cell);
	ClassDB::bind_method(D_METHOD("get_air_at", "x", "y"), &SimWorld::get_air_at);
	ClassDB::bind_method(D_METHOD("push_air", "x", "y", "radius", "vx", "vy", "amount"), &SimWorld::push_air, DEFVAL(0.5f));
	ClassDB::bind_method(D_METHOD("add_air_pressure", "x", "y", "radius", "atm"), &SimWorld::add_air_pressure);
	ClassDB::bind_method(D_METHOD("get_air_image", "x0", "y0", "w", "h"), &SimWorld::get_air_image);
	ClassDB::bind_method(D_METHOD("get_view_image", "x0", "y0", "w", "h"), &SimWorld::get_view_image);
	ClassDB::bind_method(D_METHOD("get_palette_image"), &SimWorld::get_palette_image);
	ClassDB::bind_method(D_METHOD("get_view_essence_image", "x0", "y0", "w", "h"), &SimWorld::get_view_essence_image);
	ClassDB::bind_method(D_METHOD("get_chunk_activity"), &SimWorld::get_chunk_activity);
	ClassDB::bind_method(D_METHOD("get_chunks_x"), &SimWorld::get_chunks_x);
	ClassDB::bind_method(D_METHOD("get_chunks_y"), &SimWorld::get_chunks_y);
	ClassDB::bind_method(D_METHOD("get_chunk_size"), &SimWorld::get_chunk_size);
}
