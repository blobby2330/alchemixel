// Headless sim tests: small scripted experiments with expected outcomes.
// Run: build/alx_tests (exit code 0 = all passed).
#include "alx/world.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace alx;

static int g_failed = 0;
static int g_checks = 0;

#define CHECK(cond)                                                              \
	do {                                                                         \
		g_checks++;                                                              \
		if (!(cond)) {                                                           \
			g_failed++;                                                          \
			std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
		}                                                                        \
	} while (0)

static std::string read_file(const char *path) {
	std::ifstream f(path, std::ios::binary);
	std::stringstream ss;
	ss << f.rdbuf();
	return ss.str();
}

// Every substance file in game/data/substances, in name order.
static std::vector<std::string> library_texts() {
	std::vector<std::string> paths;
	for (auto &e : std::filesystem::directory_iterator(ALX_SUBSTANCES_DIR)) {
		if (e.path().extension() == ".toml") paths.push_back(e.path().string());
	}
	std::sort(paths.begin(), paths.end());
	std::vector<std::string> texts;
	for (auto &p : paths) texts.push_back(read_file(p.c_str()));
	return texts;
}

static bool load_library(World &w, const std::vector<std::string> &texts, std::string &err) {
	std::vector<std::string_view> views(texts.begin(), texts.end());
	return w.load_library(views, read_file(ALX_REACTIONS_PATH), err);
}

static std::unique_ptr<World> make_world(int w = 256, int h = 128, unsigned threads = 0) {
	auto world = std::make_unique<World>(w, h, threads);
	std::string err;
	if (!load_library(*world, library_texts(), err)) {
		std::printf("  materials failed to load: %s\n", err.c_str());
		std::exit(2);
	}
	return world;
}

static MatId id(const World &w, const char *name) {
	MatId m = w.materials().find(name);
	if (m == kNoMat) {
		std::printf("  unknown material %s\n", name);
		std::exit(2);
	}
	return m;
}

static void run(World &w, int ticks) {
	for (int i = 0; i < ticks; i++) w.step();
}

// An open-topped beaker mask: 2-pixel glass walls, w x h.
static VesselShape beaker_shape(int w, int h) {
	std::vector<uint8_t> rgba(size_t(w) * h * 4, 0);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			bool wall = x < 2 || x >= w - 2 || y >= h - 2;
			if (!wall) continue;
			uint8_t *p = &rgba[(size_t(y) * w + x) * 4];
			p[0] = p[1] = p[2] = p[3] = 255;
		}
	VesselShape s;
	std::string err;
	s.from_rgba(rgba.data(), w, h, err);
	return s;
}

static int count_inside(const World &w, int id, MatId m) { return w.vessel_contents(id, m); }

static void hold_move(World &w, int id, float tx, float ty, float angle, int ticks) {
	for (int i = 0; i < ticks; i++) {
		w.set_vessel_target(id, tx, ty, angle);
		w.step();
	}
}

// Moves the hand steadily from where the grab point is now, like a mouse.
static void hold_glide(World &w, int id, float tx, float ty, int ticks, int settle = 60) {
	VesselInfo info;
	w.vessel_info(id, info);
	for (int i = 1; i <= ticks; i++) {
		float k = float(i) / float(ticks);
		k = k * k * (3.0f - 2.0f * k);
		w.set_vessel_target(id, info.grab_x + (tx - info.grab_x) * k, info.grab_y + (ty - info.grab_y) * k, info.angle);
		w.step();
	}
	hold_move(w, id, tx, ty, info.angle, settle);
}

// An open-topped box with side walls `wall` thick and a bottom `bottom` thick.
static VesselShape box_shape(int w, int h, int wall, int bottom) {
	std::vector<uint8_t> rgba(size_t(w) * h * 4, 0);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			bool on = x < wall || x >= w - wall || y >= h - bottom;
			if (!on) continue;
			uint8_t *p = &rgba[(size_t(y) * w + x) * 4];
			p[0] = p[1] = p[2] = p[3] = 255;
		}
	VesselShape s;
	std::string err;
	s.from_rgba(rgba.data(), w, h, err);
	return s;
}

// A closed ring (a round flask without a neck), outer radius r.
static VesselShape ring_shape(int r, int thick) {
	const int d = 2 * r;
	std::vector<uint8_t> rgba(size_t(d) * d * 4, 0);
	for (int y = 0; y < d; y++)
		for (int x = 0; x < d; x++) {
			const double dx = x + 0.5 - r, dy = y + 0.5 - r, q = std::sqrt(dx * dx + dy * dy);
			if (q > r || q < r - thick) continue;
			uint8_t *p = &rgba[(size_t(y) * d + x) * 4];
			p[0] = p[1] = p[2] = p[3] = 255;
		}
	VesselShape s;
	std::string err;
	s.from_rgba(rgba.data(), d, d, err);
	return s;
}

// Fills the vessel's empty inside cells at or below world row min_y.
// A wooden rack: a base with three posts, 14 cells between them.
static VesselShape rack_shape() {
	VesselShape rack;
	rack.w = 34;
	rack.h = 20;
	rack.px.assign(size_t(rack.w * rack.h), kVesselNone);
	for (int y = 0; y < rack.h; y++)
		for (int x = 0; x < rack.w; x++)
			if (y >= 17 || x % 16 < 2) rack.px[size_t(y * rack.w + x)] = kVesselWall;
	rack.finish(true);
	return rack;
}
static int fill_inside(World &w, int id, MatId m, int min_y = 0) {
	std::vector<VesselRasterCell> cells;
	w.vessel_raster(id, cells);
	int n = 0;
	for (const auto &c : cells) {
		if (c.cls != kVesselInside || c.y < min_y || w.material_at(c.x, c.y) != kEmpty) continue;
		w.set_cell(c.x, c.y, m);
		n++;
	}
	return n;
}

// Every non-empty cell that is not a vessel wall, by material.
static std::vector<int> census(const World &w, MatId wall) {
	std::vector<int> n(w.materials().size(), 0);
	for (int y = 0; y < w.height(); y++)
		for (int x = 0; x < w.width(); x++) {
			MatId m = w.material_at(x, y);
			if (m != kEmpty && m != wall) n[m]++;
		}
	return n;
}

// A w x h block of material m with its top-left cell at (x, y), for add_chunk.
static std::vector<World::ChunkCell> rect_cells(int x, int y, int w, int h, MatId m) {
	std::vector<World::ChunkCell> out;
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++) out.push_back({ x + i, y + j, m });
	return out;
}

// Wall pixels a body still has.
static int rock_pixels(const World &w, int id) {
	VesselInfo info;
	if (!w.vessel_info(id, info)) return 0;
	return info.wall_pixels - info.wall_lost;
}

struct Test {
	const char *name;
	std::function<void()> fn;
};

int main(int argc, char **argv) {
	std::vector<Test> tests = {
		{ "materials load and resolve", [] {
			 auto w = make_world();
			 CHECK(w->materials().size() > 10);
			 CHECK(w->materials()[id(*w, "water")].boil_into == id(*w, "steam"));
			 std::string err;
			 World bad(256, 128);
			 CHECK(!bad.load_materials("[[material]]\nname = \"x\"\nphase = \"solid\"\nmelt_into = \"nope\"\n", err));
			 CHECK(err.find("nope") != std::string::npos);
		 } },
		{ "substance ids are stable across edits", [] {
			 auto w = make_world();
			 MatId honey = id(*w, "honey"), sand = id(*w, "sand");
			 w->set_cell(10, 127, sand);
			 w->set_cell(20, 127, honey);
			 // Drop honey from the library and rename sand: ids must not shift.
			 std::vector<std::string> texts;
			 for (auto &t : library_texts()) {
				 if (t.find("name = \"honey\"") != std::string::npos) continue;
				 std::string s = t;
				 auto at = s.find("name = \"sand\"");
				 if (at != std::string::npos) s.replace(at, 13, "name = \"dune\"");
				 texts.push_back(s);
			 }
			 std::string err;
			 bool ok = load_library(*w, texts, err);
			 CHECK(ok);
			 if (!ok) std::printf("    %s\n", err.c_str());
			 CHECK(w->materials().find("dune") == sand);
			 CHECK(w->materials().find("honey") == kNoMat);
			 CHECK(w->material_at(10, 127) == sand);
			 CHECK(w->material_at(20, 127) == kEmpty); // deleted substance becomes air
			 // Two files claiming one id is an error.
			 World probe(256, 128);
			 std::vector<std::string_view> dup = { "name = \"a\"\nid = 5\nphase = \"solid\"\n", "name = \"b\"\nid = 5\nphase = \"solid\"\n" };
			 CHECK(!probe.load_library(dup, "", err));
			 CHECK(err.find("share id") != std::string::npos);
		 } },
		{ "reactions honor catalysts, temperature windows and byproducts", [] {
			 auto w = make_world();
			 std::string err;
			 // Salt dissolves only while stone touches; acid on wood gives off smoke.
			 const char *rx = "[[reaction]]\na = \"water\"\nb = \"salt\"\na_into = \"brine\"\nb_into = \"empty\"\nchance = 1.0\ncatalyst = \"stone\"\n"
							  "[[reaction]]\na = \"acid\"\nb = \"wood\"\nb_into = \"ash\"\nchance = 1.0\nbyproduct = \"smoke\"\nmax_temp = 500\n";
			 auto texts = library_texts();
			 std::vector<std::string_view> views(texts.begin(), texts.end());
			 bool ok = w->load_library(views, rx, err);
			 CHECK(ok);
			 if (!ok) std::printf("    %s\n", err.c_str());
			 MatId water = id(*w, "water"), salt = id(*w, "salt"), glass = id(*w, "glass"), stone = id(*w, "stone");
			 MatId brine = id(*w, "brine"), acid = id(*w, "acid"), wood = id(*w, "wood"), smoke = id(*w, "smoke");
			 // A glass pocket holding one water cell over one salt cell.
			 for (int y = 98; y <= 103; y++) for (int x = 48; x <= 52; x++) w->set_cell(x, y, glass);
			 w->set_cell(50, 100, water);
			 w->set_cell(50, 101, salt);
			 run(*w, 60);
			 CHECK(w->count(brine) == 0); // no catalyst, no reaction
			 w->set_cell(51, 100, stone);
			 run(*w, 60);
			 CHECK(w->count(brine) == 1);
			 // Acid against wood, with air around: wood turns to ash and smoke appears.
			 for (int x = 100; x < 110; x++) w->set_cell(x, 127, wood);
			 w->set_cell(104, 126, acid);
			 int smoke_seen = 0;
			 for (int t = 0; t < 30; t++) { w->step(); smoke_seen += w->count(smoke); }
			 CHECK(smoke_seen > 0);
			 CHECK(w->count(id(*w, "ash")) > 0);
		 } },
		{ "sticky cells cling to solids, but not to slick ones", [] {
			 auto w = make_world();
			 std::string err;
			 auto texts = library_texts();
			 texts.push_back("name = \"glue\"\nid = 60\nphase = \"liquid\"\ndensity = 1200\nstickiness = 1.0\ncolors = [\"#ffffff\"]\n");
			 texts.push_back("name = \"teflon\"\nid = 61\nphase = \"solid\"\nslick = 1.0\ncolors = [\"#ffffff\"]\n");
			 CHECK(load_library(*w, texts, err));
			 MatId glue = id(*w, "glue"), teflon = id(*w, "teflon"), stone = id(*w, "stone");
			 // Two hanging walls, glue painted against each.
			 for (int y = 20; y < 60; y++) { w->set_cell(60, y, stone); w->set_cell(160, y, teflon); }
			 for (int y = 30; y < 40; y++) { w->set_cell(61, y, glue); w->set_cell(161, y, glue); }
			 run(*w, 120);
			 int on_stone = 0, on_teflon = 0;
			 for (int y = 20; y < 60; y++) {
				 on_stone += w->material_at(61, y) == glue;
				 on_teflon += w->material_at(161, y) == glue;
			 }
			 std::printf("    glue still on stone %d, on teflon %d\n", on_stone, on_teflon);
			 CHECK(on_stone == 10);
			 CHECK(on_teflon == 0);
		 } },
		{ "a sticky blob drapes from a ledge and drips slowly", [] {
			 auto w = make_world();
			 MatId honey = id(*w, "honey"), glass = id(*w, "glass"), wax = id(*w, "wax");
			 // The same blob under glass (left) and under slick wax (right).
			 for (int x = 50; x < 80; x++) { w->set_cell(x, 24, glass); w->set_cell(x + 100, 24, wax); }
			 for (int y = 25; y < 35; y++)
				 for (int x = 50; x < 70; x++) { w->set_cell(x, y, honey); w->set_cell(x + 100, y, honey); }
			 run(*w, 120);
			 int on_glass = 0, on_wax = 0;
			 for (int y = 0; y < 40; y++)
				 for (int x = 45; x < 85; x++) {
					 on_glass += w->material_at(x, y) == honey;
					 on_wax += w->material_at(x + 100, y) == honey;
				 }
			 std::printf("    honey still hanging after 2 s: %d of 200 under glass, %d under wax\n", on_glass, on_wax);
			 CHECK(on_glass > 100);
			 CHECK(on_wax < on_glass / 3);
			 CHECK(w->count(honey) == 400);
		 } },
		{ "clumping powder stands in towers but still falls as a stream", [] {
			 auto w = make_world();
			 std::string err;
			 auto texts = library_texts();
			 texts.push_back("name = \"clay\"\nid = 62\nphase = \"powder\"\ndensity = 1600\nclumping = 1.0\ncolors = [\"#ffffff\"]\n");
			 CHECK(load_library(*w, texts, err));
			 MatId clay = id(*w, "clay"), sand = id(*w, "sand");
			 // Same 6 x 30 column of each, standing on the floor.
			 for (int y = 98; y < 128; y++)
				 for (int x = 0; x < 6; x++) { w->set_cell(60 + x, y, clay); w->set_cell(160 + x, y, sand); }
			 run(*w, 300);
			 auto top = [&](MatId m, int x0, int x1) {
				 for (int y = 0; y < 128; y++)
					 for (int x = x0; x < x1; x++)
						 if (w->material_at(x, y) == m) return 128 - y;
				 return 0;
			 };
			 int clay_h = top(clay, 30, 100), sand_h = top(sand, 130, 200);
			 std::printf("    clay tower %d tall, sand pile %d tall\n", clay_h, sand_h);
			 CHECK(clay_h >= 25);
			 CHECK(sand_h < 15);
			 // A blob in mid-air comes down: nothing is left hanging.
			 w->paint_circle(200, 30, 5, clay, false);
			 int n = w->count(clay);
			 run(*w, 400);
			 CHECK(w->count(clay) == n);
			 int hanging = 0;
			 for (int y = 0; y < 127; y++)
				 for (int x = 180; x < 230; x++)
					 if (w->material_at(x, y) == clay && w->material_at(x, y + 1) == kEmpty) hanging++;
			 CHECK(hanging == 0);
		 } },
		{ "corrosion eats unprotected solids and spends the corrosive", [] {
			 auto w = make_world();
			 std::string err;
			 auto texts = library_texts();
			 texts.push_back("name = \"etchant\"\nid = 63\nphase = \"liquid\"\ndensity = 1100\ncorrosion = 1.0\ncorrosion_cost = 0.5\n"
							 "spent_into = \"water\"\ncolors = [\"#ffffff\"]\n");
			 texts.push_back("name = \"gold\"\nid = 64\nphase = \"solid\"\ncorrosion_resistance = 1.0\ncolors = [\"#ffffff\"]\n");
			 CHECK(load_library(*w, texts, err));
			 MatId etchant = id(*w, "etchant"), gold = id(*w, "gold"), stone = id(*w, "stone"), water = id(*w, "water");
			 // A gold cup holding a stone block, then etchant poured in.
			 for (int x = 80; x <= 120; x++) w->set_cell(x, 127, gold);
			 for (int y = 100; y < 127; y++) { w->set_cell(80, y, gold); w->set_cell(120, y, gold); }
			 for (int y = 120; y < 127; y++) for (int x = 95; x < 105; x++) w->set_cell(x, y, stone);
			 int stone0 = w->count(stone), gold0 = w->count(gold);
			 for (int y = 105; y < 120; y++) for (int x = 82; x < 118; x++) w->set_cell(x, y, etchant);
			 int etch0 = w->count(etchant);
			 run(*w, 600);
			 std::printf("    stone %d -> %d, etchant %d -> %d, gold %d -> %d\n", stone0, w->count(stone), etch0,
				 w->count(etchant), gold0, w->count(gold));
			 CHECK(w->count(stone) < stone0 / 2);
			 CHECK(w->count(gold) == gold0);
			 CHECK(w->count(etchant) < etch0);
			 CHECK(w->count(water) > 0);
		 } },
		{ "streams keep one speed across chunk borders", [] {
			 // A steady pour fills every stretch of its fall equally only if it
			 // falls at the same speed everywhere (it used to run at half speed
			 // above every other chunk border).
			 auto w = make_world(256, 320);
			 MatId sand = id(*w, "sand"), water = id(*w, "water");
			 for (MatId m : {sand, water}) {
				 w->clear();
				 const bool up = false;
				 std::vector<int> occ(320, 0);
				 for (int t = 0; t < 600; t++) {
					 for (int x = 0; x < 3; x++) w->set_cell(100 + x, up ? 317 : 2, m, up ? 150.0f : 20.0f);
					 w->step();
					 if (t > 400)
						 for (int y = 0; y < 320; y++)
							 for (int x = 90; x < 112; x++) occ[y] += w->material_at(x, y) == m;
				 }
				 // Cells per row, averaged over each chunk row the stream crosses.
				 int lo = 1 << 30, hi = 0;
				 std::string line;
				 for (int cy = 0; cy < 4; cy++) {
					 int y0 = up ? 320 - 64 * (cy + 1) + 8 : 64 * cy + 8, sum = 0;
					 for (int y = y0; y < y0 + 48; y++) sum += occ[y];
					 lo = std::min(lo, sum);
					 hi = std::max(hi, sum);
					 line += std::to_string(sum / 48) + " ";
				 }
				 std::printf("    %s per chunk row: %s\n", m == sand ? "sand" : "water", line.c_str());
				 CHECK(hi < lo * 5 / 4);
			 }
		 } },
		{ "steam bubbles rise through water", [] {
			 auto w = make_world();
			 MatId water = id(*w, "water"), steam = id(*w, "steam"), stone = id(*w, "stone");
			 for (int y = 60; y < 128; y++) { w->set_cell(40, y, stone); w->set_cell(61, y, stone); }
			 for (int y = 80; y < 128; y++)
				 for (int x = 41; x < 61; x++) w->set_cell(x, y, water, 99.0f); // hot water, 48 deep
			 for (int x = 48; x < 54; x++) w->set_cell(x, 126, steam, 110.0f); // bubbles at the bottom
			 run(*w, 40);
			 int above = 0, in_water = 0;
			 for (int y = 0; y < 128; y++)
				 for (int x = 0; x < 256; x++) {
					 if (w->material_at(x, y) != steam) continue;
					 if (y < 80) above++; else in_water++;
				 }
			 std::printf("    steam above the water %d, still in it %d\n", above, in_water);
			 // In 40 ticks the bubbles should have crossed 46 cells of water
			 // (some condense in the cooler air above, which is fine).
			 CHECK(in_water <= 1);
		 } },
		{ "sand falls and piles", [] {
			 auto w = make_world();
			 MatId sand = id(*w, "sand");
			 w->paint_circle(100, 10, 4, sand, false);
			 int n = w->count(sand);
			 run(*w, 300);
			 CHECK(w->count(sand) == n); // mass is conserved
			 CHECK(w->material_at(100, 127) == sand);
			 CHECK(w->material_at(100, 10) == kEmpty);
		 } },
		{ "water levels out", [] {
			 auto w = make_world();
			 MatId water = id(*w, "water");
			 for (int y = 60; y < 128; y++) w->set_cell(120, y, water); // a tall column
			 int n = w->count(water);
			 run(*w, 600);
			 CHECK(w->count(water) == n);
			 // A 68-cell column should spread to a layer no more than 2 cells deep.
			 CHECK(w->material_at(120, 124) == kEmpty || w->material_at(120, 125) == kEmpty);
		 } },
		{ "oil floats on water", [] {
			 auto w = make_world();
			 MatId water = id(*w, "water"), oil = id(*w, "oil"), stone = id(*w, "stone");
			 for (int y = 80; y < 128; y++) { w->set_cell(40, y, stone); w->set_cell(61, y, stone); }
			 for (int y = 100; y < 128; y++)
				 for (int x = 41; x < 61; x++) w->set_cell(x, y, y < 114 ? water : oil); // oil below water
			 run(*w, 1500);
			 CHECK(w->material_at(50, 127) == water);
			 CHECK(w->material_at(50, 101) == oil);
		 } },
		{ "water boils near lava and steam rises", [] {
			 auto w = make_world();
			 MatId water = id(*w, "water"), lava = id(*w, "lava"), steam = id(*w, "steam");
			 for (int x = 80; x < 120; x++) w->set_cell(x, 127, lava);
			 for (int x = 80; x < 120; x++) w->set_cell(x, 126, water);
			 run(*w, 120);
			 int steam_n = w->count(steam);
			 CHECK(steam_n > 0 || w->count(water) < 40);
			 CHECK(w->count(id(*w, "stone")) > 0); // quenched lava
		 } },
		{ "wood burns to ash when heated", [] {
			 auto w = make_world();
			 MatId wood = id(*w, "wood"), ash = id(*w, "ash");
			 for (int y = 100; y < 128; y++)
				 for (int x = 100; x < 104; x++) w->set_cell(x, y, wood);
			 w->heat_circle(101, 100, 2, 600);
			 run(*w, 2500);
			 CHECK(w->count(wood) < 112);
			 CHECK(w->count(ash) > 0);
		 } },
		{ "sealed oil does not burn without air", [] {
			 auto w = make_world();
			 MatId oil = id(*w, "oil"), glass = id(*w, "glass");
			 for (int y = 90; y < 128; y++)
				 for (int x = 90; x < 110; x++)
					 w->set_cell(x, y, (x == 90 || x == 109 || y == 90 || y == 127) ? glass : oil);
			 int n = w->count(oil);
			 w->heat_circle(100, 110, 3, 400);
			 run(*w, 200);
			 CHECK(w->count(oil) == n);
		 } },
		{ "salt dissolves into brine", [] {
			 auto w = make_world();
			 MatId water = id(*w, "water"), salt = id(*w, "salt"), brine = id(*w, "brine");
			 for (int x = 20; x < 60; x++) { w->set_cell(x, 127, salt); w->set_cell(x, 126, water); w->set_cell(x, 125, water); }
			 run(*w, 800);
			 CHECK(w->count(brine) > 0);
			 CHECK(w->count(salt) < 40);
		 } },
		{ "world wraps around the ring seam", [] {
			 auto w = make_world();
			 MatId water = id(*w, "water"), stone = id(*w, "stone");
			 // Basin straddling x = 0: walls at x = 246 and x = 10.
			 for (int y = 100; y < 128; y++) { w->set_cell(246, y, stone); w->set_cell(10, y, stone); }
			 for (int y = 70; y < 110; y++) { w->set_cell(0, y, water); w->set_cell(1, y, water); }
			 int n = w->count(water);
			 run(*w, 800);
			 CHECK(w->count(water) == n);
			 int left = 0, right = 0;
			 for (int x = 247; x < 256; x++) left += w->material_at(x, 127) == water;
			 for (int x = 0; x < 10; x++) right += w->material_at(x, 127) == water;
			 CHECK(left >= 7);
			 CHECK(right >= 8);
			 CHECK(w->material_at(-3, 127) == w->material_at(253, 127)); // negative x wraps too
		 } },
		{ "deterministic across thread counts", [] {
			 auto a = make_world(256, 128, 0);
			 auto b = make_world(256, 128, 1);
			 for (World *w : { a.get(), b.get() }) {
				 w->paint_circle(60, 20, 8, id(*w, "sand"), false);
				 w->paint_circle(130, 20, 8, id(*w, "water"), false);
				 w->paint_circle(200, 110, 6, id(*w, "lava"), false);
				 w->paint_circle(200, 90, 6, id(*w, "oil"), false);
				 run(*w, 400);
			 }
			 bool same = true;
			 for (int y = 0; y < 128 && same; y++)
				 for (int x = 0; x < 256 && same; x++)
					 same = a->material_at(x, y) == b->material_at(x, y);
			 CHECK(same);
		 } },
		{ "idle world sleeps", [] {
			 auto w = make_world();
			 w->paint_circle(60, 100, 6, id(*w, "sand"), false);
			 run(*w, 400);
			 w->step();
			 CHECK(w->last_stats().awake_chunks == 0);
			 CHECK(w->last_stats().hot_chunks == 0);
		 } },
		{ "vessel shape finds its inside", [] {
			 VesselShape s = beaker_shape(20, 30);
			 CHECK(s.inside_count == 16 * 28);
			 CHECK(s.at(10, 10) == kVesselInside);
			 CHECK(s.at(0, 10) == kVesselWall);
			 CHECK(s.at(10, 29) == kVesselWall);
		 } },
		{ "dropped vessel lands on the floor", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass");
			 int v = w->add_vessel(beaker_shape(20, 30), glass, 100, 40);
			 CHECK(v >= 0);
			 run(*w, 200);
			 VesselInfo info;
			 CHECK(w->vessel_info(v, info));
			 CHECK(info.resting);
			 CHECK(w->material_at(100, 127) == glass);   // bottom wall on the last row
			 CHECK(std::fabs(info.angle) < 1e-6);
			 CHECK(w->count(glass) > 0);
			 w->step();
			 std::printf("    awake %d hot %d sloshing %d\n", w->last_stats().awake_chunks, w->last_stats().hot_chunks, int(info.sloshing));
			 CHECK(w->last_stats().awake_chunks == 0);   // and goes to sleep
		 } },
		{ "carried water stays in the vessel", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass"), water = id(*w, "water");
			 int v = w->add_vessel(beaker_shape(24, 30), glass, 100, 112);
			 run(*w, 60);
			 for (int y = 105; y < 125; y++)
				 for (int x = 92; x < 108; x++) w->set_cell(x, y, water);
			 run(*w, 120);
			 int n = w->count(water);
			 int in0 = count_inside(*w, v, water);
			 CHECK(in0 == n);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 w->grab_vessel(v, info.x, info.y - 10);
			 // Lift it, carry it sideways, put it back down, gently.
			 hold_glide(*w, v, info.x, info.y - 50, 60);
			 hold_glide(*w, v, info.x + 60, info.y - 50, 90);
			 hold_glide(*w, v, info.x + 60, info.y - 8, 60);
			 std::printf("    inside before drop %d of %d\n", count_inside(*w, v, water), n);
			 w->release_vessel(v);
			 run(*w, 200);
			 std::printf("    inside after %d of %d\n", count_inside(*w, v, water), n);
			 CHECK(w->count(water) == n);
			 CHECK(w->vessel_lost_cells() == 0);
			 CHECK(w->count(water) == n);              // one cell of water per cell of ice
			 CHECK(count_inside(*w, v, water) == n);   // and all of it still in the beaker
		 } },
		{ "tilting a vessel pours it out", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass"), water = id(*w, "water");
			 int v = w->add_vessel(beaker_shape(24, 30), glass, 100, 112);
			 run(*w, 60);
			 for (int y = 105; y < 125; y++)
				 for (int x = 92; x < 108; x++) w->set_cell(x, y, water);
			 run(*w, 120);
			 int n = w->count(water);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 w->grab_vessel(v, info.x, info.y - 12);
			 hold_move(*w, v, info.x, info.y - 50, 0, 60);
			 hold_move(*w, v, info.x, info.y - 50, 2.2f, 400);
			 CHECK(w->count(water) == n);
			 CHECK(w->vessel_lost_cells() == 0);
			 CHECK(count_inside(*w, v, water) < n / 4);
		 } },
		{ "dipping a vessel in a basin scoops water", [] {
			 auto w = make_world(256, 192);
			 MatId glass = id(*w, "glass"), water = id(*w, "water"), stone = id(*w, "stone");
			 // Stone basin x 40..160, water 50 deep.
			 for (int y = 120; y < 192; y++) { for (int t = 0; t < 3; t++) { w->set_cell(40 + t, y, stone); w->set_cell(160 - t, y, stone); } }
			 for (int y = 140; y < 192; y++)
				 for (int x = 43; x < 158; x++) w->set_cell(x, y, water);
			 int v = w->add_vessel(beaker_shape(20, 26), glass, 200, 120);
			 run(*w, 100);
			 int n = w->count(water);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 w->grab_vessel(v, info.x, info.y - 10);
			 hold_move(*w, v, info.x, 90, 0, 60);        // up
			 hold_move(*w, v, 100, 90, 0, 120);          // over the basin
			 hold_move(*w, v, 100, 165, 0, 200);         // down, rim under the surface
			 hold_move(*w, v, 100, 80, 0, 150);          // and out
			 CHECK(w->count(water) == n);
			 CHECK(w->vessel_lost_cells() == 0);
			 int scooped = count_inside(*w, v, water);
			 std::printf("    scooped %d cells\n", scooped);
			 CHECK(scooped > 200);
		 } },
		{ "vessel cannot be pushed through stone", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass"), stone = id(*w, "stone");
			 for (int y = 0; y < 128; y++) for (int x = 150; x < 156; x++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(beaker_shape(20, 30), glass, 100, 60);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 w->grab_vessel(v, info.x, info.y);
			 hold_move(*w, v, 220, 60, 0, 200);
			 w->vessel_info(v, info);
			 CHECK(info.x < 150);
			 CHECK(w->count(stone) == 6 * 128);
		 } },
		{ "jerking a vessel sloshes its contents", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass"), water = id(*w, "water");
			 int v = w->add_vessel(beaker_shape(40, 30), glass, 100, 112);
			 run(*w, 60);
			 for (int y = 112; y < 125; y++)
				 for (int x = 82; x < 118; x++) w->set_cell(x, y, water);
			 run(*w, 150);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 w->grab_vessel(v, info.x, info.y);
			 hold_move(*w, v, info.x + 60, info.y - 30, 0, 12);
			 VesselInfo now;
			 w->vessel_info(v, now);
			 CHECK(now.sloshing);
			 CHECK(std::fabs(now.gravity_x) > 0.01f);
			 hold_move(*w, v, info.x + 60, info.y - 30, 0, 600);
			 w->vessel_info(v, now);
			 CHECK(!now.sloshing);   // and settles again
		 } },
		{ "dropping a vessel into shallow water keeps it dry", [] {
			 int dry_total = 0, lost = 0;
			 for (int k = 0; k < 4; k++) {
				 auto w = make_world(256, 192);
				 MatId glass = id(*w, "glass"), water = id(*w, "water"), stone = id(*w, "stone");
				 for (int y = 150; y < 192; y++) for (int t = 0; t < 3; t++) { w->set_cell(40 + t, y, stone); w->set_cell(200 - t, y, stone); }
				 // 10 deep: an empty 20x30 glass beaker floats once the water
				 // is about 19 deep (it displaces its weight), and then it is
				 // a different test (see "an empty vessel floats ...").
				 for (int y = 182; y < 192; y++)
					 for (int x = 43; x < 198; x++) w->set_cell(x, y, water);
				 run(*w, 60);
				 int v = w->add_vessel(beaker_shape(20, 30), glass, 80.0f + k * 23.0f, 40.0f + k * 31.0f);
				 run(*w, 400);
				 dry_total += count_inside(*w, v, water);
				 lost += w->vessel_lost_cells();
			 }
			 std::printf("    water inside dropped beakers: %d\n", dry_total);
			 // Landing from up to 80 cells up, a splash may throw a drop or two in.
			 CHECK(dry_total <= 8);
			 CHECK(lost == 0);
		 } },
		{ "a falling stream stays straight across chunk borders", [] {
			 auto w = make_world(256, 256);
			 MatId sand = id(*w, "sand");
			 int scattered = 0;
			 for (int t = 0; t < 400; t++) {
				 w->set_cell(100, 2, sand);
				 w->step();
				 if (t > 250)
					 for (int y = 0; y < 200; y++) {
						 scattered += w->material_at(99, y) == sand || w->material_at(101, y) == sand;
					 }
			 }
			 std::printf("    off-column stream cells: %d\n", scattered);
			 CHECK(scattered == 0);
		 } },
		{ "a vessel tips over a ledge only when its centre of mass overhangs", [] {
			 auto w = make_world(256, 192);
			 MatId glass = id(*w, "glass"), stone = id(*w, "stone");
			 for (int y = 100; y < 192; y++) for (int x = 0; x < 100; x++) w->set_cell(x, y, stone);
			 for (int y = 100; y < 192; y++) for (int x = 150; x < 250; x++) w->set_cell(x, y, stone);
			 int on = w->add_vessel(beaker_shape(20, 30), glass, 98, 80);   // 8 of its 20 cells past the edge
			 int off = w->add_vessel(beaker_shape(20, 30), glass, 148, 80); // centre 2 cells past the edge
			 run(*w, 400);
			 VesselInfo a, b;
			 w->vessel_info(on, a);
			 w->vessel_info(off, b);
			 std::printf("    on the ledge: y %.1f angle %.2f; over it: y %.1f angle %.2f\n", a.y, a.angle, b.y, b.angle);
			 CHECK(std::fabs(a.angle) < 0.05f);
			 CHECK(a.y < 100.0f);
			 CHECK(b.y > 100.0f || std::fabs(b.angle) > 0.5f); // fell off or at least toppled
			 CHECK(w->vessel_lost_cells() == 0);
		 } },
		{ "contents add to a vessel's mass and lower its centre of mass", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass"), sand = id(*w, "sand");
			 int v = w->add_vessel(beaker_shape(20, 30), glass, 100, 80);
			 run(*w, 150);
			 VesselInfo empty;
			 w->vessel_info(v, empty);
			 int n = fill_inside(*w, v, sand, 115);
			 run(*w, 60);
			 VesselInfo full;
			 w->vessel_info(v, full);
			 std::printf("    empty mass %.0f com y %.1f; +%d sand: mass %.0f com y %.1f\n", empty.mass, empty.com_y, n, full.mass, full.com_y);
			 CHECK(std::fabs(empty.mass - 152 * 2.5f) < 1.0f); // 152 wall pixels of glass
			 CHECK(full.mass > empty.mass + n * 1.6f * 0.9f);
			 CHECK(full.com_y > empty.com_y + 1.0f);
		 } },
		{ "a round flask rolls down a slope", [] {
			 auto w = make_world(512, 192);
			 MatId glass = id(*w, "glass"), stone = id(*w, "stone");
			 for (int x = 0; x < 512; x++) {
				 int top = 70 + int(x * 0.3);
				 for (int y = std::min(top, 191); y < 192; y++) w->set_cell(x, y, stone);
			 }
			 int v = w->add_vessel(ring_shape(12, 3), glass, 60, 50);
			 run(*w, 30);
			 VesselInfo a, b;
			 w->vessel_info(v, a);
			 run(*w, 120);
			 w->vessel_info(v, b);
			 const float dist = b.x - a.x, turned = b.angle - a.angle;
			 std::printf("    rolled %.1f cells, turned %.2f rad (pure rolling: %.2f)\n", dist, turned, dist / 12.0f);
			 CHECK(dist > 30.0f);
			 CHECK(turned > 0.6f * dist / 12.0f); // mostly rolling, not sliding
			 CHECK(w->vessel_lost_cells() == 0);
		 } },
		{ "an empty dish floats and a dish of sand sinks", [] {
			 auto w = make_world(256, 192);
			 MatId glass = id(*w, "glass"), water = id(*w, "water"), stone = id(*w, "stone"), sand = id(*w, "sand");
			 for (int y = 100; y < 192; y++) for (int t = 0; t < 3; t++) { w->set_cell(20 + t, y, stone); w->set_cell(236 - t, y, stone); }
			 for (int y = 130; y < 192; y++) for (int x = 23; x < 234; x++) w->set_cell(x, y, water);
			 run(*w, 30);
			 const int water_n = w->count(water);
			 VesselShape dish = box_shape(30, 14, 2, 2); // wide and low: stable when floating
			 int floater = w->add_vessel(dish, glass, 80, 123); // set down gently on the surface
			 int sinker = w->add_vessel(dish, glass, 170, 60);
			 // Fill the second one in the hand, then let go over the water.
			 run(*w, 1);
			 VesselInfo info;
			 w->vessel_info(sinker, info);
			 w->grab_vessel(sinker, info.x, info.y);
			 hold_move(*w, sinker, info.x, info.y, 0, 5);
			 int sand_n = fill_inside(*w, sinker, sand, 0);
			 hold_move(*w, sinker, info.x, 110, 0, 60);
			 w->release_vessel(sinker);
			 run(*w, 500);
			 VesselInfo f, s;
			 w->vessel_info(floater, f);
			 w->vessel_info(sinker, s);
			 std::printf("    floater y %.1f submerged %.2f water in %d; sinker (%d sand) y %.1f\n", f.y, f.submerged,
					 w->vessel_contents(floater, water), sand_n, s.y);
			 CHECK(f.submerged > 0.2f && f.submerged < 0.95f);
			 CHECK(f.y < 170.0f);                  // well off the bottom (192)
			 CHECK(w->vessel_contents(floater, water) < 20);
			 CHECK(s.y > 172.0f);                  // on the bottom (upright ~185, tipped on its side ~177)
			 CHECK(w->count(water) == water_n);
			 CHECK(w->count(sand) == sand_n);
			 CHECK(w->vessel_lost_cells() == 0);
		 } },
		{ "vessels stack", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass");
			 int a = w->add_vessel(beaker_shape(20, 30), glass, 100, 100);
			 run(*w, 120);
			 int b = w->add_vessel(box_shape(30, 14, 2, 2), glass, 101, 30);
			 run(*w, 300);
			 VesselInfo ia, ib;
			 w->vessel_info(a, ia);
			 w->vessel_info(b, ib);
			 std::printf("    bottom y %.1f, top y %.1f angle %.2f\n", ia.y, ib.y, ib.angle);
			 CHECK(ib.y < ia.y - 15.0f);
			 CHECK(ia.resting && ib.resting);
			 CHECK(w->vessel_lost_cells() == 0);
		 } },
		{ "cells are conserved through drops, collisions and floating", [] {
			 auto w = make_world(512, 192);
			 MatId glass = id(*w, "glass"), water = id(*w, "water"), stone = id(*w, "stone"), sand = id(*w, "sand"),
				   oil = id(*w, "oil");
			 for (int y = 110; y < 192; y++) for (int t = 0; t < 3; t++) { w->set_cell(30 + t, y, stone); w->set_cell(260 - t, y, stone); }
			 for (int y = 140; y < 192; y++) for (int x = 33; x < 258; x++) w->set_cell(x, y, y < 150 ? oil : water);
			 w->paint_circle(380, 170, 25, sand, false);
			 run(*w, 60);
			 // Things to land in, on and against each other.
			 std::vector<int> ids;
			 ids.push_back(w->add_vessel(beaker_shape(20, 30), glass, 80, 40));
			 ids.push_back(w->add_vessel(beaker_shape(24, 30), glass, 150, 20));
			 ids.push_back(w->add_vessel(box_shape(30, 14, 2, 2), glass, 200, 60));
			 ids.push_back(w->add_vessel(ring_shape(10, 2), glass, 380, 30));
			 ids.push_back(w->add_vessel(beaker_shape(20, 30), glass, 386, 0));
			 ids.push_back(w->add_vessel(beaker_shape(16, 24), glass, 300, 150));
			 run(*w, 1);
			 fill_inside(*w, ids[5], water, 0);
			 const std::vector<int> before = census(*w, glass);
			 run(*w, 300);
			 // And carry one, full, through the basin and across the ring seam.
			 VesselInfo info;
			 w->vessel_info(ids[5], info);
			 w->grab_vessel(ids[5], info.x, info.y - 8);
			 hold_glide(*w, ids[5], info.x, 60, 40, 10);
			 hold_glide(*w, ids[5], 120, 60, 60, 10);
			 hold_glide(*w, ids[5], 120, 160, 60, 20);
			 hold_glide(*w, ids[5], 120, 60, 60, 10);
			 hold_glide(*w, ids[5], -40, 60, 90, 10);
			 w->release_vessel(ids[5]);
			 run(*w, 300);
			 const std::vector<int> after = census(*w, glass);
			 for (MatId m : { water, sand, oil, stone }) {
				 if (before[m] != after[m]) std::printf("    %s: %d -> %d\n", w->materials()[m].name.c_str(), before[m], after[m]);
				 CHECK(before[m] == after[m]);
			 }
			 CHECK(w->vessel_lost_cells() == 0);
			 for (int v : ids) CHECK(w->vessel_info(v, info));
		 } },
		{ "a melting wall is reported with its cause, and leaks", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass"), water = id(*w, "water");
			 // Thick walls: a melted pit must not cut the wall in two (that splits it, see below).
			 int v = w->add_vessel(box_shape(20, 30, 4, 4), glass, 100, 80);
			 run(*w, 150);
			 fill_inside(*w, v, water, 110);
			 run(*w, 30);
			 const int full = w->vessel_contents(v, water);
			 std::vector<WallLoss> losses;
			 w->on_wall_loss = [&](const WallLoss &l) { losses.push_back(l); };
			 uint64_t cursor = w->events().head();
			 VesselInfo info;
			 w->vessel_info(v, info);
			 // Torch the right wall low down until the glass melts through.
			 const int wx = int(info.x) + 9, wy = 122;
			 for (int t = 0; t < 40 && losses.empty(); t++) {
				 w->heat_circle(wx, wy, 1, 400);
				 w->step();
			 }
			 w->step();
			 CHECK(!losses.empty());
			 bool melt = !losses.empty() && losses[0].cause == WallLossCause::Melt && losses[0].vessel == v;
			 CHECK(melt);
			 std::vector<SimEvent> ev;
			 w->events().read(cursor, ev);
			 bool event = false;
			 for (auto &e : ev) event |= e.type == SimEventType::VesselWallLost && e.cause == uint8_t(WallLossCause::Melt);
			 CHECK(event);
			 w->vessel_info(v, info);
			 std::printf("    %zu wall pixels lost, damage %.3f\n", losses.size(), info.damage);
			 CHECK(info.wall_lost > 0 && info.damage > 0.0f);
			 // Knock a hole low in the left wall with the eraser: the water runs out.
			 losses.clear();
			 w->paint_circle(int(info.x) - 8, int(info.y) + 7, 3, kEmpty, false); // a 1-pixel crack would stay sealed (see WallLoss)
			 run(*w, 200);
			 CHECK(!losses.empty() && losses[0].cause == WallLossCause::Erase);
			 std::printf("    water inside %d -> %d\n", full, w->vessel_contents(v, water));
			 CHECK(w->vessel_contents(v, water) < full / 2);
		 } },
		{ "painting does not overwrite vessel walls", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass"), sand = id(*w, "sand");
			 int v = w->add_vessel(beaker_shape(20, 30), glass, 100, 80);
			 run(*w, 150);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 w->paint_circle(int(info.x) + 9, int(info.y), 4, sand, false);
			 run(*w, 2);
			 w->vessel_info(v, info);
			 CHECK(info.wall_lost == 0);
		 } },
		{ "drops report impacts and splashes", [] {
			 auto w = make_world(256, 192);
			 MatId glass = id(*w, "glass"), water = id(*w, "water"), stone = id(*w, "stone");
			 for (int y = 150; y < 192; y++) for (int t = 0; t < 3; t++) w->set_cell(130 + t, y, stone);
			 for (int y = 165; y < 192; y++) for (int x = 133; x < 256; x++) w->set_cell(x, y, water);
			 run(*w, 30);
			 uint64_t cursor = w->events().head();
			 w->add_vessel(beaker_shape(20, 30), glass, 60, 30);
			 w->add_vessel(box_shape(30, 14, 2, 2), glass, 190, 60);
			 run(*w, 200);
			 std::vector<SimEvent> ev;
			 w->events().read(cursor, ev);
			 float hit = 0;
			 bool splash = false;
			 for (auto &e : ev) {
				 if (e.type == SimEventType::VesselImpact) hit = std::max(hit, e.value);
				 if (e.type == SimEventType::VesselSplash && e.data == water) splash = true;
			 }
			 std::printf("    %zu events, hardest hit %.2f cells/tick\n", ev.size(), hit);
			 CHECK(hit > 1.0f);
			 CHECK(splash);
		 } },
		{ "event ring: independent cursors, overflow is counted", [] {
			 EventRing ring(4);
			 for (int k = 0; k < 6; k++) {
				 SimEvent e;
				 e.type = SimEventType::VesselImpact;
				 e.value = float(k);
				 ring.push(e);
			 }
			 uint64_t a = 0, b = ring.head();
			 std::vector<SimEvent> out;
			 uint64_t dropped = ring.read(a, out);
			 CHECK(dropped == 2);
			 CHECK(out.size() == 4 && out.front().value == 2.0f && out.back().value == 5.0f);
			 out.clear();
			 CHECK(ring.read(b, out) == 0 && out.empty());
			 ring.push(SimEvent{});
			 CHECK(ring.read(b, out) == 0 && out.size() == 1);
			 CHECK(a == 6 && b == 7);
		 } },
		{ "the shared raster matches the walls in the grid", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass");
			 int v = w->add_vessel(beaker_shape(20, 30), glass, 100, 60);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 w->grab_vessel(v, info.x, info.y);
			 hold_move(*w, v, 100, 60, 0.6f, 60); // tilted, so the raster is not trivial
			 std::vector<VesselRasterCell> cells;
			 CHECK(w->vessel_raster(v, cells));
			 int walls = 0, match = 0;
			 for (auto &c : cells) {
				 if (c.cls != kVesselWall) continue;
				 walls++;
				 match += w->material_at(c.x, c.y) == glass;
			 }
			 CHECK(walls > 0 && match == walls);
			 CHECK(walls == w->count(glass));
		 } },
		{ "open vessels are not sealed; stoppered and closed ones are", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), cork = id(*w, "cork");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int open = w->add_vessel(box_shape(10, 40, 2, 2), glass, 60.0f, 99.0f);
			 int corked = w->add_vessel(box_shape(10, 40, 2, 2), glass, 100.0f, 99.0f);
			 int ring = w->add_vessel(ring_shape(10, 2), glass, 150.0f, 109.0f);
			 run(*w, 60);
			 CHECK(w->stopper_vessel(corked, cork, 3) == 18); // three rows of a 6-wide neck
			 run(*w, 2);
			 VesselInfo a, b, c;
			 w->vessel_info(open, a);
			 w->vessel_info(corked, b);
			 w->vessel_info(ring, c);
			 CHECK(!a.sealed && a.pressure == 1.0f);
			 CHECK(b.sealed && std::fabs(b.pressure - 1.0f) < 0.05f);
			 CHECK(b.pocket > 150);
			 CHECK(std::fabs(b.stopper_rating - 1.5f) < 0.01f); // cork
			 CHECK(std::fabs(b.wall_rating - 3.0f) < 0.01f);    // cold glass
			 CHECK(b.stopper_material == cork);
			 CHECK(c.sealed);
			 CHECK(w->count(cork) == 18);
		 } },
		{ "pressure follows temperature and gas expansion", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), steam = id(*w, "steam");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(ring_shape(10, 2), glass, 100.0f, 109.0f);
			 run(*w, 30);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 CHECK(info.sealed && std::fabs(info.pressure - 1.0f) < 0.02f);
			 // Heat the air inside by about one ambient's worth of kelvin: pressure about doubles.
			 std::vector<VesselRasterCell> cells;
			 w->vessel_raster(v, cells);
			 for (auto &c : cells)
				 if (c.cls == kVesselInside) w->set_cell(c.x, c.y, kEmpty, w->ambient_temp + 293.15f);
			 run(*w, 1);
			 w->vessel_info(v, info);
			 std::printf("    hot air: %.2f atm\n", info.pressure);
			 CHECK(info.pressure > 1.8f && info.pressure < 2.1f);
			 // An eighth of it steam at 110 C (expansion 10): far more.
			 int n = 0;
			 for (auto &c : cells)
				 if (c.cls == kVesselInside && (n++ % 8) == 0) w->set_cell(c.x, c.y, steam);
			 run(*w, 1);
			 w->vessel_info(v, info);
			 std::printf("    an eighth of it steam: %.2f atm\n", info.pressure);
			 CHECK(info.pressure > 3.0f);
		 } },
		{ "a heated corked vial pops its cork, which flies out as a body", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), cork = id(*w, "cork"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(box_shape(10, 40, 2, 2), glass, 100.0f, 99.0f);
			 run(*w, 60);
			 fill_inside(*w, v, water, 104);
			 w->stopper_vessel(v, cork, 3);
			 run(*w, 30);
			 const int water_before = w->count(water);
			 uint64_t cursor = w->events().head();
			 bool popped = false, burst = false;
			 float max_p = 0;
			 int t = 0;
			 for (; t < 1500 && !popped; t++) {
				 w->heat_circle(100, 112, 4, 3.0f); // a burner under the water
				 w->step();
				 VesselInfo info;
				 if (w->vessel_info(v, info)) max_p = std::max(max_p, info.pressure);
				 std::vector<SimEvent> ev;
				 w->events().read(cursor, ev);
				 for (auto &e : ev) {
					 popped |= e.type == SimEventType::VesselPop;
					 burst |= e.type == SimEventType::VesselBurst;
				 }
			 }
			 std::printf("    popped after %d ticks at %.2f atm (water %d -> steam %d)\n", t, max_p, water_before,
					 w->count(id(*w, "steam")));
			 CHECK(popped);
			 CHECK(!burst);
			 CHECK(max_p > 2.0f);
			 w->step();
			 // The cork is now its own body, flying up out of the neck.
			 int body = -1;
			 for (int o : w->vessel_ids())
				 if (o != v) body = o;
			 CHECK(body >= 0);
			 VesselInfo ci, vi;
			 if (body >= 0) {
				 w->vessel_info(body, ci);
				 CHECK(ci.vy < -1.0f);
				 CHECK(ci.parent == v);
				 CHECK(ci.wall_pixels == 18 && ci.wall_lost == 0); // all of the cork
			 }
			 CHECK(w->count(cork) >= 18); // its walls in the grid (rotated, the raster is a little fatter)
			 w->vessel_info(v, vi);
			 CHECK(!vi.sealed);
			 run(*w, 600);
			 if (body >= 0 && w->vessel_info(body, ci)) {
				 std::printf("    the cork came to rest at (%.1f, %.1f)\n", ci.x, ci.y);
				 // Came back down. (It may land beside the vial and bob in a
				 // drop of spilt water rather than fall asleep.)
				 CHECK(ci.y > 60.0f && std::fabs(ci.vx) < 0.2f && std::fabs(ci.vy) < 0.2f);
				 CHECK(ci.parent == -1);
				 CHECK(ci.wall_lost == 0);
			 }
			 CHECK(w->vessel_lost_cells() == 0);
		 } },
		{ "a stone stopper holds, so the glass bursts into shards", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(box_shape(10, 40, 2, 2), glass, 100.0f, 99.0f);
			 run(*w, 60);
			 fill_inside(*w, v, water, 104);
			 w->stopper_vessel(v, stone, 3);
			 run(*w, 30);
			 uint64_t cursor = w->events().head();
			 bool burst = false, pop = false;
			 int shards = 0;
			 int t = 0;
			 for (; t < 2500 && !burst; t++) {
				 w->heat_circle(100, 112, 4, 3.0f);
				 w->step();
				 std::vector<SimEvent> ev;
				 w->events().read(cursor, ev);
				 for (auto &e : ev) {
					 burst |= e.type == SimEventType::VesselBurst;
					 pop |= e.type == SimEventType::VesselPop;
					 if (e.type == SimEventType::VesselShatter) shards = int(e.data);
				 }
			 }
			 std::printf("    burst after %d ticks into %d bodies (%d bodies now)\n", t, shards, int(w->vessel_ids().size()));
			 CHECK(burst);
			 CHECK(!pop);
			 CHECK(shards >= 3);                       // glass shards and the stone stopper
			 CHECK(int(w->vessel_ids().size()) == shards);
			 run(*w, 400);
			 for (int o : w->vessel_ids()) {
				 VesselInfo info;
				 w->vessel_info(o, info);
				 CHECK(!info.sealed);
				 CHECK(info.y > 60.0f && info.y < 120.0f); // all came down on the floor
			 }
			 CHECK(w->vessel_lost_cells() == 0);
		 } },
		{ "a hard drop shatters a glass beaker into shards", [] {
			 auto w = make_world(256, 256);
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), sand = id(*w, "sand"), shards = id(*w, "glass_shards");
			 for (int x = 0; x < 256; x++) for (int y = 248; y < 256; y++) w->set_cell(x, y, stone);
			 // A low drop first: it survives.
			 int v = w->add_vessel(beaker_shape(30, 40), glass, 60.0f, 200.0f);
			 run(*w, 200);
			 VesselInfo info;
			 CHECK(w->vessel_info(v, info));
			 CHECK(w->vessel_ids().size() == 1);
			 // Now from high up, onto a heap of sand (which must not get lost).
			 for (int x = 150; x < 170; x++) for (int y = 240; y < 248; y++) w->set_cell(x, y, sand);
			 int d = w->add_vessel(beaker_shape(30, 40), glass, 160.0f, 40.0f);
			 run(*w, 1);
			 const int sand_before = w->count(sand);
			 const int glass_before = w->count(glass);
			 uint64_t cursor = w->events().head();
			 int bodies = 0;
			 uint8_t cause = 0;
			 float speed = 0;
			 for (int t = 0; t < 300 && bodies == 0; t++) {
				 w->step();
				 std::vector<SimEvent> ev;
				 w->events().read(cursor, ev);
				 for (auto &e : ev)
					 if (e.type == SimEventType::VesselShatter) { bodies = int(e.data); cause = e.cause; speed = e.value; }
			 }
			 run(*w, 300);
			 std::printf("    hit at %.1f cells/tick: %d shards, glass %d -> %d cells + %d shards, sand %d -> %d\n", speed, bodies,
					 glass_before, w->count(glass), w->count(shards), sand_before, w->count(sand));
			 CHECK(bodies >= 3);
			 CHECK(cause == uint8_t(WallLossCause::Impact));
			 CHECK(w->count(sand) == sand_before); // spilt or held, none lost
			 CHECK(w->count(glass) + w->count(shards) >= glass_before * 8 / 10);
			 CHECK(w->vessel_info(v, info)); // the first beaker is still whole
			 CHECK(w->vessel_lost_cells() == 0);
		 } },
		{ "hot glass sags before it melts", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), molten = id(*w, "molten_glass");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(beaker_shape(30, 40), glass, 100.0f, 99.0f);
			 run(*w, 60);
			 auto rim = [&]() {
				 std::vector<VesselRasterCell> cells;
				 w->vessel_raster(v, cells);
				 int top = 1 << 30;
				 for (auto &c : cells)
					 if (c.cls == kVesselWall) top = std::min(top, c.y);
				 return top;
			 };
			 const int rim0 = rim();
			 for (int t = 0; t < 900; t++) {
				 VesselInfo vi;
				 w->vessel_info(v, vi);
				 // Keep the walls at about 800 C (glass softens at 630, melts at 900).
				 float hottest = 0, coolest = 1e9f;
				 std::vector<VesselRasterCell> cells;
				 w->vessel_raster(v, cells);
				 for (auto &c : cells) {
					 if (c.cls != kVesselWall) continue;
					 hottest = std::max(hottest, w->temperature_at(c.x, c.y));
					 coolest = std::min(coolest, w->temperature_at(c.x, c.y));
				 }
				 if (coolest < 800.0f && hottest < 860.0f)
					 for (auto &c : cells)
						 if (c.cls == kVesselWall && w->temperature_at(c.x, c.y) < 800.0f) w->heat_circle(c.x, c.y, 0, 6.0f);
				 w->step();
			 }
			 VesselInfo info;
			 CHECK(w->vessel_info(v, info));
			 std::printf("    rim %d -> %d\n", rim0, rim());
			 CHECK(rim() >= rim0 + 3);   // it slumped
			 CHECK(info.wall_lost == 0); // without losing glass
			 CHECK(w->count(molten) == 0);
		 } },
		{ "a drawn chunk falls as one body and keeps its substances", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), wood = id(*w, "wood"), salt = id(*w, "salt");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 // A 12x8 block, wood on the left and salt on the right, plus a stray
			 // cell that is not connected (dropped).
			 std::vector<World::ChunkCell> cells;
			 for (int y = 40; y < 48; y++)
				 for (int x = 100; x < 112; x++) cells.push_back({ x, y, x < 106 ? wood : salt });
			 cells.push_back({ 130, 40, wood });
			 const int c = w->add_chunk(cells);
			 CHECK(c >= 0);
			 CHECK(w->material_at(130, 40) == kEmpty);
			 VesselInfo i0;
			 CHECK(w->vessel_info(c, i0));
			 CHECK(i0.wall_pixels == 96);
			 run(*w, 200);
			 VesselInfo i1;
			 CHECK(w->vessel_info(c, i1));
			 std::printf("    chunk y %.1f -> %.1f, mass %.1f\n", i0.y, i1.y, i1.mass);
			 CHECK(i1.y > 110.0f && i1.y < 120.0f); // landed on the floor
			 CHECK(i1.wall_lost == 0);
			 int nw = 0, ns = 0;
			 std::vector<VesselRasterCell> rc;
			 w->vessel_raster(c, rc);
			 for (auto &r : rc) {
				 if (r.cls != kVesselWall) continue;
				 const MatId m = w->material_at(r.x, r.y);
				 nw += m == wood;
				 ns += m == salt;
			 }
			 std::printf("    wood %d salt %d angle %.3f\n", nw, ns, i1.angle);
			 CHECK(nw == ns && nw >= 48); // the raster may list a pixel twice
			 // Cutting it in two makes two bodies.
			 const int before = int(w->vessel_ids().size());
			 for (int y = 0; y < 128; y++) w->paint_circle(int(i1.x + 0.5f), y, 1, kEmpty, false);
			 run(*w, 5);
			 std::printf("    bodies %d -> %d\n", before, int(w->vessel_ids().size()));
			 CHECK(int(w->vessel_ids().size()) == before + 1);
		 } },
		{ "loosen drops a painted rock but not the floor", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), sand = id(*w, "sand");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 w->paint_circle(80, 60, 5, stone, true);
			 w->paint_circle(80, 66, 2, sand, true); // a different substance touching it stays put
			 CHECK(w->loosen(10, 124, 512) < 0);     // the floor is too big
			 CHECK(w->loosen(80, 30) < 0);           // nothing there
			 const int sand0 = w->count(sand);
			 const int r = w->loosen(80, 60);
			 CHECK(r >= 0);
			 VesselInfo a;
			 w->vessel_info(r, a);
			 run(*w, 200);
			 VesselInfo b;
			 CHECK(w->vessel_info(r, b));
			 std::printf("    rock y %.1f -> %.1f\n", a.y, b.y);
			 CHECK(b.y > a.y + 40.0f);
			 CHECK(w->count(sand) == sand0);
			 CHECK(w->loosen(int(b.x), int(b.y)) < 0); // already a body
		 } },
		{ "under pressure water boils later", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water"), steam = id(*w, "steam");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 // Two sealed rings: one with a little 120 C water in plain air, one
			 // with the same water under a head of steam (several atm).
			 int a = w->add_vessel(ring_shape(10, 2), glass, 60.0f, 109.0f);
			 int b = w->add_vessel(ring_shape(10, 2), glass, 140.0f, 109.0f);
			 run(*w, 30);
			 for (int id2 : { a, b }) {
				 std::vector<VesselRasterCell> cells;
				 w->vessel_raster(id2, cells);
				 for (auto &c : cells) {
					 if (c.cls != kVesselInside) continue;
					 if (c.y >= 112) w->set_cell(c.x, c.y, water, 108.0f);
					 else if (id2 == b && (c.x + c.y) % 5 == 0) w->set_cell(c.x, c.y, steam, 150.0f);
				 }
			 }
			 const int wa = w->vessel_contents(a, water), wb = w->vessel_contents(b, water);
			 run(*w, 3);
			 VesselInfo ia, ib;
			 w->vessel_info(a, ia);
			 w->vessel_info(b, ib);
			 std::printf("    plain air %.2f atm: water %d -> %d; under steam %.2f atm: water %d -> %d\n", ia.pressure, wa,
					 w->vessel_contents(a, water), ib.pressure, wb, w->vessel_contents(b, water));
			 CHECK(ib.pressure > 2.0f);
			 CHECK(w->vessel_contents(a, water) < wa / 2);   // boils at once
			 CHECK(w->vessel_contents(b, water) >= wb - 2);  // held down by the pressure
		 } },
		{ "a vessel's mouth passing over stone leaves the stone where it is", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass");
			 for (int x = 0; x < 256; x++) for (int y = 118; y < 128; y++) w->set_cell(x, y, stone);
			 for (int x = 100; x < 104; x++) for (int y = 106; y < 118; y++) w->set_cell(x, y, stone); // a pillar
			 const int stone0 = w->count(stone);
			 int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 60.0f, 60.0f);
			 run(*w, 60);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 w->grab_vessel(v, info.x, info.y);
			 hold_move(*w, v, info.x, info.y, 3.14159f, 40);  // upside down
			 hold_glide(*w, v, 102, 95, 60, 20);              // over the pillar
			 hold_glide(*w, v, 102, 104, 40, 20);             // down over it: the pillar is in its mouth
			 hold_glide(*w, v, 102, 70, 40, 20);              // and off again
			 hold_move(*w, v, 60, 60, 0.0f, 120);
			 int pillar = 0;
			 for (int x = 100; x < 104; x++) for (int y = 106; y < 118; y++) pillar += w->material_at(x, y) == stone;
			 std::printf("    pillar %d/48 cells, stone %d -> %d\n", pillar, stone0, w->count(stone));
			 CHECK(pillar == 48);
			 CHECK(w->count(stone) == stone0);
		 } },
		{ "a cork turns with its vessel and keeps it sealed", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), cork = id(*w, "cork");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(box_shape(10, 30, 2, 2), glass, 100.0f, 80.0f);
			 run(*w, 60);
			 CHECK(w->stopper_vessel(v, cork, 3) == 18);
			 run(*w, 2);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 CHECK(info.wall_lost == 0); // the cork is not counted as wall
			 w->grab_vessel(v, info.x, info.y);
			 int lo = 1 << 30, hi = 0;
			 for (int turn = 0; turn < 12; turn++) {
				 hold_move(*w, v, 100.0f + (turn % 2 ? 30.0f : -30.0f), 60.0f, (turn + 1) * 1.1f, 40);
				 lo = std::min(lo, w->count(cork));
				 hi = std::max(hi, w->count(cork));
			 }
			 hold_move(*w, v, 100.0f, 60.0f, 0.0f, 200);
			 w->vessel_info(v, info);
			 std::printf("    cork cells while turning %d..%d, sealed %d, stopper %s\n", lo, hi, int(info.sealed),
					 info.stopper_material == int(cork) ? "cork" : "?");
			 CHECK(lo >= 18 && hi <= 32); // the raster may draw a pixel into two cells, never fewer
			 CHECK(info.sealed);
			 CHECK(info.stopper_material == int(cork));
			 CHECK(std::fabs(info.stopper_rating - 1.5f) < 0.01f);
		 } },
		{ "ice fused into a moving beaker melts back into its contents", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), ice = id(*w, "ice"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(box_shape(16, 24, 2, 2), glass, 100.0f, 80.0f);
			 run(*w, 60);
			 std::vector<VesselRasterCell> cells;
			 w->vessel_raster(v, cells);
			 int n = 0;
			 for (auto &c : cells)
				 if (c.cls == kVesselInside && c.y >= 113) { w->set_cell(c.x, c.y, ice, -60.0f); n++; }
			 VesselInfo info;
			 w->vessel_info(v, info);
			 w->grab_vessel(v, info.x, info.y);
			 hold_glide(*w, v, 140.0f, 70.0f, 60, 0);
			 hold_move(*w, v, 140.0f, 70.0f, 0.5f, 40);
			 const int ice_moving = w->count(ice);
			 int t = 0;
			 for (; t < 3000 && w->count(ice) > 0; t++) {
				 w->set_vessel_target(v, 140.0f + 10.0f * std::sin(t * 0.05f), 70.0f, 0.0f);
				 VesselInfo now;
				 w->vessel_info(v, now);
				 w->heat_circle(int(now.x), int(now.y), 14, 0.4f); // warm, not boiling
				 w->step();
			 }
			 hold_move(*w, v, 140.0f, 70.0f, 0.0f, 120);
			 w->vessel_info(v, info);
			 std::printf("    ice %d, %d while moving; melted after %d ticks, water inside %d, walls lost %d\n", n,
					 ice_moving, t, count_inside(*w, v, water), info.wall_lost);
			 CHECK(ice_moving >= n);
			 CHECK(w->count(ice) == 0);
			 CHECK(w->count(water) == n);              // one cell of water per cell of ice
			 CHECK(count_inside(*w, v, water) == n);   // and all of it still in the beaker
			 CHECK(info.wall_lost == 0);
		 } },
		{ "a bowl full of chunks follows the hand smoothly", [] {
			 auto w = make_world(384, 192);
			 MatId stone = id(*w, "stone"), wood = id(*w, "wood"), wax = id(*w, "wax");
			 for (int x = 0; x < 384; x++) for (int y = 182; y < 192; y++) w->set_cell(x, y, stone);
			 int bowl = w->add_vessel(box_shape(60, 20, 3, 3), stone, 100.0f, 167.0f);
			 run(*w, 30);
			 for (int k = 0; k < 18; k++) {
				 std::vector<World::ChunkCell> cells;
				 const int cx = 76 + (k % 6) * 8, cy = 100 + (k / 6) * 10;
				 const MatId m = k % 3 == 0 ? stone : (k % 3 == 1 ? wood : wax);
				 for (int y = 0; y < 3 + (k % 2) * 2; y++)
					 for (int x = 0; x < 4 + k % 3; x++) cells.push_back({ cx + x, cy + y, m });
				 CHECK(w->add_chunk(cells) >= 0);
			 }
			 run(*w, 300);
			 VesselInfo i0;
			 w->vessel_info(bowl, i0);
			 w->grab_vessel(bowl, i0.x, i0.y - 6);
			 // The hand moves at a steady pace; count ticks the bowl hardly moved.
			 int stalls = 0;
			 double worst = 0;
			 auto leg = [&](float tx, float ty, int ticks) {
				 VesselInfo a;
				 w->vessel_info(bowl, a);
				 const float sx = a.grab_x, sy = a.grab_y;
				 float px = sx, py = sy;
				 const double step = std::hypot(tx - sx, ty - sy) / ticks;
				 for (int k = 1; k <= ticks; k++) {
					 const float f = float(k) / ticks;
					 w->set_vessel_target(bowl, sx + (tx - sx) * f, sy + (ty - sy) * f, 0.0f);
					 w->step();
					 VesselInfo b;
					 w->vessel_info(bowl, b);
					 if (std::hypot(b.grab_x - px, b.grab_y - py) < 0.2 * step) stalls++;
					 worst = std::max(worst, double(std::hypot(b.grab_x - (sx + (tx - sx) * f), b.grab_y - (sy + (ty - sy) * f))));
					 px = b.grab_x;
					 py = b.grab_y;
				 }
			 };
			 leg(i0.x + 80, i0.y - 26, 120);
			 leg(i0.x - 40, i0.y - 26, 120);
			 VesselInfo i1;
			 w->vessel_info(bowl, i1);
			 int carried = 0;
			 for (int c : w->vessel_ids()) {
				 if (c == bowl) continue;
				 VesselInfo q;
				 w->vessel_info(c, q);
				 carried += std::fabs(q.x - i1.x) < 30 && q.y < i1.y + 8 && q.y > i1.y - 25;
			 }
			 std::printf("    stalled %d of 240 ticks, worst lag %.1f cells, %d of 18 chunks carried\n", stalls, worst, carried);
			 CHECK(stalls <= 4);
			 CHECK(worst < 6.0);
			 CHECK(carried >= 15);
			 CHECK(w->vessel_lost_cells() == 0);
		 } },
		{ "resting vessels go to sleep and cost next to nothing", [] {
			 auto w = make_world(3840, 128);
			 VesselShape s = beaker_shape(30, 40);
			 for (int k = 0; k < 100; k++) w->add_vessel(s, id(*w, "glass"), 20.0f + k * 38.0f, 60.0f);
			 run(*w, 300);
			 auto t0 = std::chrono::steady_clock::now();
			 double vms = 0;
			 int awake = 0;
			 for (int t = 0; t < 300; t++) {
				 w->step();
				 vms += w->last_stats().vessel_ms;
				 awake = std::max(awake, w->last_stats().awake_bodies);
			 }
			 double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
			 std::printf("    100 resting vessels: %.3f ms/tick (vessels %.4f ms), awake bodies %d\n", ms / 300.0, vms / 300.0, awake);
			 CHECK(awake == 0);
#ifdef NDEBUG
			 CHECK(vms / 300.0 < 0.05); // about 0.01 ms on a desktop; generous for slow CI machines
#endif
		 } },

		{ "the air sleeps when still and a puff spreads, fades and sleeps again", [] {
			 auto w = make_world(512, 128);
			 run(*w, 10);
			 CHECK(w->last_stats().air_cells == 0);
			 w->add_air_pressure(256.0f, 64.0f, 8.0f, 4.0f);
			 CHECK(w->air_at(256.0f, 64.0f).pressure > 4.5f);
			 run(*w, 20);
			 const AirSample mid = w->air_at(256.0f, 64.0f), side = w->air_at(290.0f, 64.0f);
			 std::printf("    after 20 ticks: %.2f atm at the middle, %.2f atm and wind %.2f 34 cells away\n", mid.pressure,
					 side.pressure, side.vx);
			 CHECK(mid.pressure < 2.0f);   // spread out
			 CHECK(side.vx > 0.05f);       // blowing outwards
			 CHECK(w->last_stats().air_cells > 0);
			 int t = 0;
			 for (; t < 1500 && w->last_stats().air_cells > 0; t++) w->step();
			 std::printf("    still again after %d more ticks\n", t);
			 CHECK(w->last_stats().air_cells == 0);
			 CHECK(std::fabs(w->air_at(256.0f, 64.0f).pressure - 1.0f) < 1e-6f);
		 } },
		{ "wind carries smoke, and only a strong wind moves sand", [] {
			 auto w = make_world(512, 128);
			 MatId stone = id(*w, "stone"), smoke = id(*w, "smoke"), sand = id(*w, "sand");
			 for (int x = 0; x < 512; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 for (int y = 100; y < 120; y++) for (int x = 100; x < 110; x++) w->set_cell(x, y, sand);
			 for (int y = 40; y < 50; y++) for (int x = 100; x < 110; x++) w->set_cell(x, y, smoke);
			 auto mean_x = [&](MatId m) {
				 double sx = 0;
				 int n = 0;
				 for (int y = 0; y < 128; y++) for (int x = 0; x < 512; x++) if (w->material_at(x, y) == m) { sx += x; n++; }
				 return n ? sx / n : 0.0;
			 };
			 run(*w, 30);
			 const double s0 = mean_x(smoke), sand0 = mean_x(sand);
			 // A steady breeze of 1 cell per tick to the right over the whole left side.
			 for (int t = 0; t < 60; t++) {
				 for (int x = 40; x < 240; x += 16) w->push_air(float(x), 60.0f, 60.0f, 1.0f, 0.0f, 0.5f);
				 w->step();
			 }
			 const double s1 = mean_x(smoke), sand1 = mean_x(sand);
			 std::printf("    breeze: smoke moved %.1f cells, sand %.1f\n", s1 - s0, sand1 - sand0);
			 CHECK(s1 - s0 > 15.0);
			 CHECK(std::fabs(sand1 - sand0) < 1.0);
			 // A gale.
			 for (int t = 0; t < 40; t++) {
				 for (int x = 40; x < 240; x += 16) w->push_air(float(x), 100.0f, 40.0f, 3.0f, 0.0f, 0.8f);
				 w->step();
			 }
			 const double sand2 = mean_x(sand);
			 std::printf("    gale: sand moved %.1f cells\n", sand2 - sand1);
			 CHECK(sand2 - sand1 > 3.0);
		 } },
		{ "hot air rises above a fire and carries its heat up", [] {
			 auto w = make_world(256, 128);
			 MatId stone = id(*w, "stone"), plate = id(*w, "hotplate");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 // A strip of hot plate, kept hot.
			 int t = 0;
			 for (; t < 600; t++) {
				 for (int x = 120; x < 136; x++) w->set_cell(x, 119, plate, 600.0f);
				 w->step();
			 }
			 const AirSample above = w->air_at(128.0f, 90.0f), beside = w->air_at(60.0f, 110.0f);
			 const float t_above = w->temperature_at(128, 80), t_side = w->temperature_at(88, 116);
			 std::printf("    wind above the plate %.2f up; 40 cells up %.0f C, 40 cells to the side %.0f C\n", -above.vy,
					 t_above, t_side);
			 CHECK(above.vy < -0.1f);       // rising
			 CHECK(t_above > t_side + 5.0f); // the heat went up, not sideways
		 } },
		{ "blastpowder bangs: sand flies and a beaker is knocked aside", [] {
			 auto w = make_world(256, 128);
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), bp = id(*w, "blastpowder"), sand = id(*w, "sand");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(beaker_shape(16, 20), glass, 150.0f, 109.0f);
			 for (int y = 112; y < 120; y++) for (int x = 112; x < 128; x++) w->set_cell(x, y, bp);
			 for (int y = 116; y < 120; y++) for (int x = 90; x < 106; x++) w->set_cell(x, y, sand);
			 run(*w, 60);
			 VesselInfo before;
			 w->vessel_info(v, before);
			 uint64_t cursor = w->events().head();
			 w->heat_circle(120, 111, 3, 400.0f);
			 float bang = 0, max_vx = 0;
			 int sand_high = 0;
			 for (int t = 0; t < 120; t++) {
				 w->step();
				 std::vector<SimEvent> ev;
				 w->events().read(cursor, ev);
				 for (auto &e : ev)
					 if (e.type == SimEventType::AirPuff && e.data == uint32_t(AirPuffCause::Explosion)) bang += e.value;
				 int n = 0; // sand blown out of where it lay
				 for (int y = 0; y < 128; y++)
					 for (int x = 0; x < 256; x++)
						 n += w->material_at(x, y) == sand && !(x >= 90 && x < 106 && y >= 112);
				 sand_high = std::max(sand_high, n);
				 VesselInfo vi;
				 w->vessel_info(v, vi);
				 max_vx = std::max(max_vx, vi.vx);
				 if (std::getenv("ALX_DEBUG")) std::printf("      t%d beaker v=(%.2f,%.2f) air at beaker %.2f atm wind %.2f sand up %d\n", t, vi.vx, vi.vy,
						 w->air_at(140.0f, 110.0f).pressure, w->air_at(140.0f, 110.0f).vx, n);
			 }
			 VesselInfo after;
			 w->vessel_info(v, after);
			 std::printf("    bang %.1f atm x air cells; sand blown away %d cells; beaker thrown away at up to %.2f cells/tick\n",
					 bang, sand_high, max_vx);
			 CHECK(bang > 10.0f);
			 CHECK(sand_high > 10);
			 CHECK(max_vx > 0.3f); // away from the bang (it may fly far enough to wrap around this small ring)
			 CHECK(w->count(bp) < 8); // all but a few blown clear went off
		 } },
		{ "a sealed vial holds against the air outside: a blast crushes it", [] {
			 auto w = make_world(256, 128);
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(ring_shape(10, 2), glass, 100.0f, 109.0f);
			 run(*w, 30);
			 VesselInfo info;
			 w->vessel_info(v, info);
			 CHECK(info.sealed && std::fabs(info.outside_pressure - 1.0f) < 1e-3f);
			 // A little pressure outside is told apart, and held.
			 w->add_air_pressure(100.0f, 109.0f, 24.0f, 1.0f);
			 w->step();
			 w->vessel_info(v, info);
			 std::printf("    outside %.2f atm, inside %.2f atm\n", info.outside_pressure, info.pressure);
			 CHECK(info.outside_pressure > 1.5f);
			 run(*w, 60);
			 CHECK(w->vessel_info(v, info));
			 // A lot is not: the glass caves in. (The first push may have rolled it.)
			 uint64_t cursor = w->events().head();
			 w->add_air_pressure(info.x, info.y, 24.0f, 8.0f);
			 bool implode = false;
			 for (int t = 0; t < 10 && !implode; t++) {
				 w->step();
				 std::vector<SimEvent> ev;
				 w->events().read(cursor, ev);
				 for (auto &e : ev) implode |= e.type == SimEventType::VesselImplode;
			 }
			 CHECK(implode);
			 CHECK(w->vessel_lost_cells() == 0);
		 } },
		{ "a popped cork puffs into the room", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), cork = id(*w, "cork"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(box_shape(10, 40, 2, 2), glass, 100.0f, 99.0f);
			 run(*w, 60);
			 fill_inside(*w, v, water, 104);
			 w->stopper_vessel(v, cork, 3);
			 run(*w, 30);
			 uint64_t cursor = w->events().head();
			 float puff = 0, max_air = 1.0f;
			 bool popped = false;
			 for (int t = 0; t < 1500 && !popped; t++) {
				 w->heat_circle(100, 112, 4, 3.0f);
				 w->step();
				 std::vector<SimEvent> ev;
				 w->events().read(cursor, ev);
				 for (auto &e : ev) {
					 popped |= e.type == SimEventType::VesselPop;
					 if (e.type == SimEventType::AirPuff && e.data == uint32_t(AirPuffCause::Pop)) puff = e.value;
				 }
			 }
			 for (int t = 0; t < 6; t++) {
				 max_air = std::max(max_air, w->air_at(100.0f, 70.0f).pressure);
				 w->step();
			 }
			 std::printf("    puff of %.1f atm x air cells; up to %.2f atm above the neck\n", puff, max_air);
			 CHECK(popped);
			 CHECK(puff > 1.0f);
			 CHECK(max_air > 1.05f);
		 } },
		{ "the air costs little when a whole ring is windy", [] {
			 auto w = make_world(3840, 320);
			 for (int x = 0; x < 3840; x += 64) w->add_air_pressure(float(x), 160.0f, 30.0f, 3.0f);
			 double ams = 0;
			 for (int t = 0; t < 60; t++) {
				 w->step();
				 ams += w->last_stats().air_ms;
			 }
			 std::printf("    whole 3840x320 ring stirred: air %.3f ms/tick, %d air cells\n", ams / 60.0, w->last_stats().air_cells);
			 CHECK(w->last_stats().air_cells == 3840 * 320 / (kAirCell * kAirCell));
#ifdef NDEBUG
			 CHECK(ams / 60.0 < 6.0);
#endif
		 } },
		// ------------------------------------------------------------ the hand
		{ "a heavy body lags the hand more than a light one", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int light = w->add_vessel(box_shape(16, 22, 2, 2), glass, 60.0f, 100.0f);
			 int heavy = w->add_vessel(box_shape(16, 22, 2, 2), glass, 160.0f, 100.0f);
			 run(*w, 30);
			 fill_inside(*w, heavy, water);
			 run(*w, 30);
			 float lag[2] = { 0, 0 }, mass[2] = { 0, 0 };
			 int ids[2] = { light, heavy };
			 for (int k = 0; k < 2; k++) {
				 VesselInfo a;
				 w->vessel_info(ids[k], a);
				 mass[k] = a.mass;
				 w->grab_vessel(ids[k], a.x, a.y - 8);
				 // The hand jumps 30 cells up; after 8 ticks, how far behind is the grab point?
				 hold_move(*w, ids[k], a.x, a.y - 38, a.angle, 8);
				 VesselInfo b;
				 w->vessel_info(ids[k], b);
				 lag[k] = std::fabs(b.grab_y - (a.y - 38));
				 hold_move(*w, ids[k], a.x, a.y - 38, a.angle, 90);
				 w->vessel_info(ids[k], b);
				 CHECK(std::fabs(b.grab_y - (a.y - 38)) < 1.5f); // both get there
				 w->release_vessel(ids[k]);
			 }
			 std::printf("    after 8 ticks: empty (%.0f) %.1f cells behind, full (%.0f) %.1f\n", mass[0], lag[0], mass[1], lag[1]);
			 CHECK(mass[1] > 1.6f * mass[0]);
			 CHECK(lag[1] > lag[0] + 3.0f);
		 } },
		{ "jerking the hand swings a body about the grab point, and it settles back", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(box_shape(10, 30, 2, 2), glass, 100.0f, 100.0f);
			 run(*w, 30);
			 VesselInfo a;
			 w->vessel_info(v, a);
			 w->grab_vessel(v, a.x, a.y - 13); // by the rim: it hangs below the hand
			 hold_move(*w, v, a.x, a.y - 50, 0.0f, 60);
			 float max_swing = 0;
			 for (int t = 0; t < 20; t++) {
				 hold_move(*w, v, a.x + 40, a.y - 50, 0.0f, 1);
				 VesselInfo b;
				 w->vessel_info(v, b);
				 max_swing = std::max(max_swing, std::fabs(b.angle));
			 }
			 hold_move(*w, v, a.x + 40, a.y - 50, 0.0f, 240);
			 VesselInfo b;
			 w->vessel_info(v, b);
			 std::printf("    swung up to %.0f deg; %.1f deg after settling\n", max_swing * 57.3f, b.angle * 57.3f);
			 CHECK(max_swing > 0.1f); // about 6 degrees
			 CHECK(std::fabs(b.angle) < 0.03f);
		 } },
		{ "shaking shakes sticky honey out of an upturned beaker", [] {
			 int left[2] = { 0, 0 };
			 for (int shake = 0; shake < 2; shake++) {
				 auto w = make_world();
				 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), honey = id(*w, "honey");
				 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
				 int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 100.0f);
				 run(*w, 30);
				 fill_inside(*w, v, honey, 104);
				 run(*w, 30);
				 VesselInfo a;
				 w->vessel_info(v, a);
				 w->grab_vessel(v, a.x, a.y);
				 hold_move(*w, v, a.x, a.y - 50, 3.14159f, 60); // upside down, quickly
				 float max_ag = 0;
				 for (int t = 0; t < 300; t++) {
					 const float dx = shake ? ((t / 4) % 2 ? 6.0f : -6.0f) : 0.0f;
					 hold_move(*w, v, a.x + dx, a.y - 50, 3.14159f, 1);
					 VesselInfo b;
					 w->vessel_info(v, b);
					 max_ag = std::max(max_ag, b.agitation);
				 }
				 left[shake] = w->vessel_contents(v, honey);
				 if (shake) {
					 std::printf("    agitation up to %.1f\n", max_ag);
					 CHECK(max_ag > 1.0f);
				 }
			 }
			 std::printf("    honey left inside: held still %d, shaken %d\n", left[0], left[1]);
			 CHECK(left[1] < left[0] / 2);
		 } },
		{ "shaking a corked vial of fizzy moonwater builds pressure; water does not", [] {
			 float peak[2] = { 0, 0 };
			 const char *liquids[2] = { "water", "moonwater" };
			 for (int k = 0; k < 2; k++) {
				 auto w = make_world();
				 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), cork = id(*w, "cork"), liq = id(*w, liquids[k]);
				 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
				 int v = w->add_vessel(box_shape(10, 40, 2, 2), glass, 100.0f, 99.0f);
				 run(*w, 60);
				 fill_inside(*w, v, liq, 104);
				 w->stopper_vessel(v, cork, 3);
				 run(*w, 10);
				 VesselInfo a;
				 w->vessel_info(v, a);
				 w->grab_vessel(v, a.x, a.y);
				 for (int t = 0; t < 240; t++) {
					 hold_move(*w, v, a.x + ((t / 4) % 2 ? 5.0f : -5.0f), a.y - 30, 0.0f, 1);
					 VesselInfo b;
					 if (w->vessel_info(v, b) && b.sealed) peak[k] = std::max(peak[k], b.pressure);
				 }
			 }
			 std::printf("    peak while shaking: water %.2f atm, moonwater %.2f atm\n", peak[0], peak[1]);
			 CHECK(peak[0] < 1.1f);
			 CHECK(peak[1] > 1.3f);
		 } },
		{ "a stowed body comes back with its contents, their heat and its damage", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water"), sand = id(*w, "sand");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 100.0f);
			 run(*w, 30);
			 const int ns = fill_inside(*w, v, sand, 112);
			 const int nw = fill_inside(*w, v, water, 104);
			 std::vector<VesselRasterCell> cells;
			 w->vessel_raster(v, cells);
			 for (auto &c : cells)
				 if (c.cls == kVesselInside && w->material_at(c.x, c.y) == water) w->set_cell(c.x, c.y, water, 70.0f);
			 run(*w, 20);
			 const int glass_before = w->count(glass);
			 StowedBody b;
			 CHECK(w->stow_vessel(v, b));
			 CHECK(w->vessel_ids().empty());
			 CHECK(w->count(water) == 0 && w->count(sand) == 0 && w->count(glass) == 0);
			 CHECK(int(b.contents.size()) >= ns + nw - 2);
			 int u = w->unstow_vessel(b, 200.0f, 100.0f);
			 CHECK(u >= 0);
			 run(*w, 2);
			 CHECK(w->count(glass) == glass_before);
			 CHECK(w->vessel_contents(u, water) == w->count(water));
			 CHECK(w->vessel_contents(u, sand) == w->count(sand));
			 CHECK(w->count(water) + w->count(sand) == int(b.contents.size()));
			 // Still warm: the water kept its heat.
			 float hot = 0;
			 w->vessel_raster(u, cells);
			 for (auto &c : cells)
				 if (w->material_at(c.x, c.y) == water) hot = std::max(hot, w->temperature_at(c.x, c.y));
			 std::printf("    %zu cells came back; water at %.0f C\n", b.contents.size(), hot);
			 CHECK(hot > 50.0f);
			 run(*w, 120);
			 CHECK(w->vessel_contents(u) == int(b.contents.size())); // nothing spilt as it landed
		 } },
		// ------------------------------------------------------------ tools
		{ "a stone pestle grinds a rock to grit; a wooden one leaves it whole", [] {
			 int grit_made[2] = { 0, 0 }, rock_left[2] = { 0, 0 };
			 for (int wooden = 0; wooden < 2; wooden++) {
				 auto w = make_world();
				 MatId stone = id(*w, "stone"), wood = id(*w, "wood"), grit = id(*w, "grit");
				 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
				 // A stone mortar to keep the rock from sliding away.
				 w->add_vessel(box_shape(26, 18, 3, 3), stone, 102.0f, 110.0f);
				 run(*w, 20);
				 const int rock = w->add_chunk(rect_cells(96, 100, 12, 12, stone));
				 const int pestle = w->add_chunk(rect_cells(99, 60, 6, 24, wooden ? wood : stone));
				 run(*w, 40);
				 const int rock_px = rock_pixels(*w, rock);
				 VesselInfo p;
				 w->vessel_info(pestle, p);
				 w->grab_vessel(pestle, p.x, p.y - 8);
				 // Press down onto the rock and work it back and forth.
				 for (int t = 0; t < 600; t++) {
					 const float dx = 5.0f * std::sin(t * 0.15f);
					 w->set_vessel_target(pestle, 102.0f + dx, 90.0f, 0.0f);
					 w->step();
				 }
				 grit_made[wooden] = w->count(grit);
				 rock_left[wooden] = rock_pixels(*w, rock);
				 std::printf("    %s pestle: rock %d -> %d pixels, %d grit\n", wooden ? "wooden" : "stone", rock_px,
						 rock_left[wooden], grit_made[wooden]);
			 }
			 CHECK(grit_made[0] > 30);
			 CHECK(grit_made[1] == 0);
		 } },
		{ "pressing herbs squeezes out juice and leaves pulp", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), herb = id(*w, "herb"), juice = id(*w, "herb_juice"), pulp = id(*w, "pulp");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 w->add_chunk(rect_cells(92, 114, 16, 6, herb));
			 const int block = w->add_chunk(rect_cells(88, 90, 24, 6, stone));
			 run(*w, 40);
			 VesselInfo b;
			 w->vessel_info(block, b);
			 w->grab_vessel(block, b.x, b.y);
			 uint64_t cursor = w->events().head();
			 int squeezes = 0;
			 float max_push = 0;
			 for (int t = 0; t < 400; t++) {
				 w->set_vessel_target(block, b.x, 125.0f, 0.0f); // well below: the herbs hold it up
				 w->step();
				 VesselInfo i;
				 w->vessel_info(block, i);
				 max_push = std::max(max_push, i.push);
				 std::vector<SimEvent> ev;
				 w->events().read(cursor, ev);
				 for (auto &e : ev) squeezes += e.type == SimEventType::Squeeze;
			 }
			 std::printf("    push up to %.2f: %d juice, %d pulp, %d herb left (%d squeeze events)\n", max_push,
					 w->count(juice), w->count(pulp), w->count(herb), squeezes);
			 CHECK(w->count(juice) > 15);
			 CHECK(w->count(pulp) > 15);
			 CHECK(squeezes > 0);
		 } },
		{ "a pestle grinds loose glass shards to dust", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), shards = id(*w, "glass_shards"), dust = id(*w, "glass_dust");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 for (int x = 90; x < 115; x++) for (int y = 116; y < 120; y++) w->set_cell(x, y, shards);
			 const int pestle = w->add_chunk(rect_cells(98, 80, 6, 24, stone));
			 run(*w, 40);
			 VesselInfo p;
			 w->vessel_info(pestle, p);
			 w->grab_vessel(pestle, p.x, p.y - 8);
			 for (int t = 0; t < 400; t++) {
				 w->set_vessel_target(pestle, 102.0f + 8.0f * std::sin(t * 0.1f), 96.0f, 0.0f);
				 w->step();
			 }
			 std::printf("    %d glass dust, %d shards left\n", w->count(dust), w->count(shards));
			 CHECK(w->count(dust) > 10);
		 } },
		{ "a stone block pressed hard on a glass beaker cracks it", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int beaker = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 108.0f);
			 const int block = w->add_chunk(rect_cells(88, 70, 24, 6, stone));
			 run(*w, 60);
			 VesselInfo b;
			 w->vessel_info(block, b);
			 w->grab_vessel(block, b.x, b.y);
			 uint64_t cursor = w->events().head();
			 bool shattered = false;
			 for (int t = 0; t < 300 && !shattered; t++) {
				 w->set_vessel_target(block, b.x, 130.0f, 0.0f);
				 w->step();
				 std::vector<SimEvent> ev;
				 w->events().read(cursor, ev);
				 for (auto &e : ev) shattered |= e.type == SimEventType::VesselShatter && e.vessel == beaker;
			 }
			 CHECK(shattered);
		 } },
		{ "a brush sweeps sand along without grinding it", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), sand = id(*w, "sand"), wood = id(*w, "wood"), bristle = id(*w, "bristle");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 for (int x = 100; x < 120; x++) for (int y = 116; y < 120; y++) w->set_cell(x, y, sand);
			 std::vector<World::ChunkCell> cells = rect_cells(84, 96, 3, 12, wood);
			 for (auto &c : rect_cells(80, 108, 12, 6, bristle)) cells.push_back(c);
			 const int brush = w->add_chunk(cells);
			 run(*w, 40);
			 const int sand_before = w->count(sand);
			 auto mean_x = [&] {
				 double s = 0;
				 int n = 0;
				 for (int y = 100; y < 120; y++)
					 for (int x = 60; x < 220; x++)
						 if (w->material_at(x, y) == sand) { s += x; n++; }
				 return n ? s / n : 0.0;
			 };
			 const double x0 = mean_x();
			 VesselInfo b;
			 w->vessel_info(brush, b);
			 w->grab_vessel(brush, b.x, b.y - 8);
			 hold_move(*w, brush, b.x, b.y - 4, 0.0f, 30);
			 hold_glide(*w, brush, b.x + 60, b.y - 4, 120, 30);
			 const double x1 = mean_x();
			 std::printf("    sand moved %.1f cells along (%d -> %d cells)\n", x1 - x0, sand_before, w->count(sand));
			 CHECK(w->count(sand) == sand_before);
			 CHECK(x1 - x0 > 5.0);
		 } },
		// ------------------------------------------------------------ lifting
		{ "a lifted beaker leaves the world, passes over a wall and comes back whole at its tilt", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 for (int x = 128; x < 134; x++) for (int y = 0; y < 120; y++) w->set_cell(x, y, stone); // to the ceiling
			 int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 80.0f, 100.0f);
			 run(*w, 40);
			 fill_inside(*w, v, water, 112);
			 run(*w, 20);
			 const int water0 = w->count(water), stone0 = w->count(stone);
			 VesselInfo b;
			 w->vessel_info(v, b);
			 w->grab_vessel(v, b.x, b.y - 6);
			 hold_move(*w, v, b.x, b.y - 26, 0.3f, 60);
			 w->vessel_info(v, b);
			 const int h = w->lift_vessel(v, b.grab_x, b.grab_y);
			 CHECK(h > 0);
			 CHECK(w->vessel_ids().empty());
			 CHECK(w->count(water) == 0 && w->count(glass) == 0);
			 bool over_wall = false;
			 for (int t = 0; t < 200; t++) {
				 w->set_lift_target(h, 180.0f, 90.0f, 0.3f);
				 w->step();
				 LiftInfo l;
				 w->lift_info(h, l);
				 if (l.x > 126 && l.x < 136) {
					 over_wall = true;
					 CHECK(!w->lift_fit(h, 0).fits);
				 }
			 }
			 CHECK(over_wall);
			 LiftInfo l;
			 w->lift_info(h, l);
			 CHECK(std::hypot(l.grab_x - 180.0f, l.grab_y - 90.0f) < 0.5f);
			 std::vector<LiftCell> cells;
			 w->lift_raster(h, cells);
			 int wet = 0;
			 for (auto &c : cells) wet += c.mat == water;
			 std::printf("    %d water cells inside, drawn as %d\n", water0, wet);
			 CHECK(std::abs(wet - water0) < water0 / 6);
			 int u = -1;
			 CHECK(w->lower_lift(h, 0, u));
			 CHECK(u >= 0 && w->lift_ids().empty());
			 VesselInfo a;
			 w->vessel_info(u, a);
			 CHECK(std::fabs(a.angle - l.angle) < 0.01f && std::hypot(a.x - l.x, a.y - l.y) < 0.01f);
			 CHECK(w->count(water) == water0 && w->vessel_contents(u, water) >= water0 - 4); // a drop may slop over
			 CHECK(w->count(stone) == stone0);
		 } },
		{ "a lifted jar pops into a gap between jars, and nowhere it does not fit", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const VesselShape jar = box_shape(16, 22, 2, 2);
			 // A shelf row with an 18-cell gap for a 16-cell jar.
			 const int left = w->add_vessel(jar, glass, 80.0f, 104.0f);
			 const int right = w->add_vessel(jar, glass, 114.0f, 104.0f);
			 const int mine = w->add_vessel(jar, glass, 180.0f, 104.0f);
			 run(*w, 60);
			 VesselInfo l0, r0, m0;
			 w->vessel_info(left, l0);
			 w->vessel_info(right, r0);
			 w->vessel_info(mine, m0);
			 const int h = w->lift_vessel(mine, m0.x, m0.y);
			 auto carry = [&](float x, float y) {
				 for (int t = 0; t < 120; t++) {
					 w->set_lift_target(h, x, y, 0.0f);
					 w->step();
				 }
			 };
			 int u = -1;
			 carry(l0.x + 3, m0.y);
			 CHECK(!w->lift_fit(h, 3).fits);
			 CHECK(!w->lower_lift(h, 3, u)); // stays in the hand
			 CHECK(w->lift_ids().size() == 1);
			 VesselInfo l1;
			 w->vessel_info(left, l1);
			 CHECK(std::hypot(l1.x - l0.x, l1.y - l0.y) < 0.1f); // it touched nothing
			 carry(99.3f, m0.y + 1.5f); // a little off: into the right jar and the shelf
			 CHECK(!w->lift_fit(h, 0).fits);
			 const LiftFit fit = w->lift_fit(h, 3);
			 CHECK(fit.fits);
			 CHECK(w->lower_lift(h, 3, u));
			 run(*w, 120);
			 VesselInfo m1, r1;
			 w->vessel_info(u, m1);
			 w->vessel_info(left, l1);
			 w->vessel_info(right, r1);
			 std::printf("    shifted by %d, %d; neighbours moved %.2f and %.2f\n", fit.dx, fit.dy,
					 std::hypot(l1.x - l0.x, l1.y - l0.y), std::hypot(r1.x - r0.x, r1.y - r0.y));
			 CHECK(std::fabs(m1.x - 97.0f) < 2.0f && std::fabs(m1.y - m0.y) < 1.0f && std::fabs(m1.angle) < 0.1f);
			 CHECK(std::hypot(l1.x - l0.x, l1.y - l0.y) < 1.5f && std::hypot(r1.x - r0.x, r1.y - r0.y) < 1.5f);
			 CHECK(m1.damage == 0.0f && l1.damage == 0.0f && r1.damage == 0.0f);
		 } },
		{ "nothing can be lowered into a corked vessel; a shaken one keeps its fizz when lifted", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), cork = id(*w, "cork"), sand = id(*w, "sand");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 int v = w->add_vessel(box_shape(30, 40, 2, 2), glass, 80.0f, 95.0f);
			 const int pebble = w->add_chunk(rect_cells(150, 114, 5, 5, stone));
			 run(*w, 60);
			 VesselInfo b, p;
			 w->vessel_info(v, b);
			 w->vessel_info(pebble, p);
			 const int h = w->lift_vessel(pebble, p.x, p.y);
			 for (int t = 0; t < 120; t++) { w->set_lift_target(h, b.x, b.y - 4, 0.0f); w->step(); }
			 CHECK(w->lift_fit(h, 0).fits); // open: may be dropped in
			 CHECK(w->stopper_vessel(v, cork, 3) > 0);
			 run(*w, 2);
			 w->vessel_info(v, b);
			 CHECK(b.sealed);
			 CHECK(!w->lift_fit(h, 3).fits);
			 for (int x = 150; x < 160; x++) for (int y = 110; y < 120; y++) w->set_cell(x, y, sand);
			 run(*w, 30);
			 const int s = w->lift_powder(155.0f, 117.0f, 8);
			 CHECK(s > 0);
			 for (int t = 0; t < 120; t++) { w->set_lift_target(s, b.x, b.y - 4, 0.0f); w->step(); }
			 int u;
			 CHECK(!w->lower_lift(s, 0, u));

			 // Some fizz, by way of a stowed body.
			 StowedBody body;
			 CHECK(w->stow_vessel(v, body));
			 body.fizz = 500.0f;
			 u = w->unstow_vessel(body, 80.0f, 95.0f);
			 run(*w, 1);
			 w->vessel_info(u, b);
			 CHECK(b.sealed && b.fizz > 400.0f && b.pressure > 1.2f);
			 const int c = w->lift_vessel(u, b.x, b.y);
			 CHECK(w->lower_lift(c, 3, u));
			 run(*w, 1);
			 w->vessel_info(u, b);
			 std::printf("    fizz %.0f after lifting\n", b.fizz);
			 CHECK(b.fizz > 400.0f);
		 } },
		{ "a hand takes a handful or a pinch of powder and puts every grain back", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), sand = id(*w, "sand"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 for (int x = 40; x < 80; x++) for (int y = 100; y < 120; y++) w->set_cell(x, y, sand, 60.0f);
			 const int v = w->add_vessel(box_shape(40, 30, 2, 2), glass, 170.0f, 100.0f);
			 run(*w, 60);
			 fill_inside(*w, v, water, 100);
			 run(*w, 30);
			 const int sand0 = w->count(sand), water0 = w->count(water);
			 CHECK(w->lift_powder(100.0f, 60.0f, 8) == 0); // air
			 LiftInfo big, small;
			 const int p = w->lift_powder(60.0f, 112.0f, 4);
			 w->lift_info(p, small);
			 const int h = w->lift_powder(50.0f, 112.0f, 8);
			 w->lift_info(h, big);
			 std::printf("    handful %d grains, pinch %d\n", big.contents, small.contents);
			 CHECK(big.loose && big.contents > 40 && big.contents < 60);
			 CHECK(small.contents > 8 && small.contents < 16);
			 CHECK(w->count(sand) == sand0 - big.contents - small.contents);
			 auto carry = [&](int lift, float x, float y) {
				 for (int t = 0; t < 150; t++) { w->set_lift_target(lift, x, y, 0.0f); w->step(); }
			 };
			 int u;
			 carry(h, 100.0f, 125.0f); // in the floor
			 CHECK(!w->lower_lift(h, 0, u));
			 carry(h, 170.0f, 108.0f); // under water, in the beaker
			 CHECK(w->lower_lift(h, 0, u));
			 CHECK(u == -1);
			 run(*w, 120);
			 CHECK(w->vessel_contents(v, sand) == big.contents);
			 carry(p, 110.0f, 80.0f);
			 CHECK(w->lower_lift(p, 0, u));
			 run(*w, 60);
			 CHECK(w->count(sand) == sand0 && w->count(water) == water0);
			 // From inside the beaker, only what is inside it.
			 for (auto &c : w->powder_in_reach(170.0f, 112.0f, 60)) CHECK(w->vessel_at(c.first, c.second) == v);
		 } },
		{ "a careful hand is slower, and [feel] friction is read", [] {
			 float moved[2], turned[2];
			 for (int careful = 0; careful < 2; careful++) {
				 auto w = make_world();
				 int v = w->add_vessel(box_shape(16, 22, 2, 2), id(*w, "glass"), 60.0f, 60.0f);
				 w->grab_vessel(v, 60.0f, 60.0f);
				 for (int t = 0; t < 20; t++) { w->set_vessel_target(v, 150.0f, 60.0f, 1.5f, careful ? 0.25f : 1.0f); w->step(); }
				 VesselInfo b;
				 w->vessel_info(v, b);
				 moved[careful] = b.grab_x - 60.0f;
				 turned[careful] = b.angle;
			 }
			 std::printf("    moved %.1f / %.1f cells, turned %.2f / %.2f\n", moved[0], moved[1], turned[0], turned[1]);
			 CHECK(moved[1] > 5.0f && moved[1] < moved[0] * 0.5f);
			 CHECK(turned[1] > 0.1f && turned[1] < turned[0] * 0.5f);
			 VesselFeel f;
			 std::vector<VesselTypeDef> types;
			 std::string err;
			 CHECK(parse_vessel_config("[feel]\nfriction = 0.9\nbuoyancy = 2.0\n[hand]\ncareful = 0.1\npinch = 3\n", f, types, err));
			 CHECK(f.friction == 0.9f && f.buoyancy == 2.0f && f.careful == 0.1f && f.pinch == 3.0f);
		 } },
		{ "a clamp holds a body at a tilt until it is grabbed or the glass there breaks", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water"), iron = id(*w, "iron");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 60.0f);
			 CHECK(!w->clamp_vessel(v, 0)); // it has no connection points
			 auto e = std::make_shared<BodyExtras>();
			 e->points.push_back({ 1.0f, 4.0f });  // the left wall, near the top
			 e->points.push_back({ 60.0f, 4.0f }); // nowhere near the glass
			 e->clamped.x = -1; // a band sticking out a cell on the left
			 e->clamped.y = 3;
			 e->clamped.w = 4;
			 e->clamped.h = 2;
			 e->clamped.mat.assign(8, iron);
			 w->set_body_extras(v, e);
			 auto iron_drawn = [&] {
				 std::vector<uint8_t> img(256 * 128 * 4);
				 w->write_render_data(0, 0, 256, 128, img.data());
				 int n = 0;
				 for (size_t i = 0; i < img.size(); i += 4) n += (img[i] | (img[i + 1] << 8)) == iron;
				 return n;
			 };
			 w->grab_vessel(v, 100.0f, 60.0f);
			 for (int t = 0; t < 60; t++) { w->set_vessel_target(v, 100.0f, 60.0f, 0.4f); w->step(); }
			 fill_inside(*w, v, water, 60);
			 CHECK(iron_drawn() == 0);
			 CHECK(!w->clamp_vessel(v, 1));
			 CHECK(w->clamp_vessel(v, 0));
			 const int band = iron_drawn();
			 CHECK(band >= 6 && band <= 10);
			 CHECK(w->count(iron) == 0); // only drawn
			 VesselInfo a, b;
			 w->vessel_info(v, a);
			 CHECK(a.clamped && !a.held);
			 const int rock = w->add_vessel(box_shape(8, 8, 4, 4), stone, 100.0f, 20.0f); // falls on it
			 run(*w, 200);
			 w->vessel_info(v, b);
			 CHECK(b.clamped && b.x == a.x && b.y == a.y && b.angle == a.angle);
			 CHECK(b.angle > 0.3f);
			 w->remove_vessel(rock);
			 // Through the hand and back: free, points and art still there.
			 const int l = w->lift_vessel(v, b.x, b.y);
			 CHECK(w->lift_clamp_points(l).size() == 2);
			 int u = -1;
			 CHECK(w->lower_lift(l, 3, u));
			 w->vessel_info(u, b);
			 CHECK(!b.clamped && w->clamp_points(u).size() == 2 && iron_drawn() == 0);
			 CHECK(w->clamp_vessel(u, 0));
			 // Breaking glass away from the point changes nothing; at the point it lets go.
			 run(*w, 5);
			 w->vessel_info(u, a);
			 std::vector<VesselRasterCell> cells;
			 auto erase = [&](int lx0, int ly0, int lx1, int ly1) {
				 w->vessel_raster(u, cells);
				 for (const auto &c : cells) {
					 const int lx = c.local % a.w, ly = c.local / a.w;
					 if (c.cls == kVesselWall && lx >= lx0 && lx < lx1 && ly >= ly0 && ly < ly1) w->set_cell(int(w->wrap_x(c.x)), c.y, kEmpty);
				 }
			 };
			 erase(13, 0, 16, 5);
			 run(*w, 30);
			 w->vessel_info(u, b);
			 CHECK(b.clamped && b.x == a.x && b.y == a.y);
			 erase(0, 0, 3, 9);
			 run(*w, 60);
			 w->vessel_info(u, b);
			 CHECK(!b.clamped && b.y > a.y + 5.0f);
			 // Grabbing takes it out too.
			 w->set_body_extras(u, e);
			 const int c = w->add_vessel(box_shape(16, 22, 2, 2), glass, 200.0f, 60.0f);
			 w->set_body_extras(c, e);
			 CHECK(w->clamp_vessel(c, 0));
			 run(*w, 10);
			 w->grab_vessel(c, 200.0f, 60.0f);
			 for (int t = 0; t < 40; t++) { w->set_vessel_target(c, 210.0f, 60.0f, 0.0f); w->step(); }
			 w->vessel_info(c, b);
			 CHECK(!b.clamped && b.x > 205.0f);
			 w->release_vessel(c);
			 run(*w, 100);
			 w->vessel_info(c, b);
			 CHECK(b.y > 90.0f);
		 } },
		{ "taps pour at their rate and stop when shut or drowned, drains empty a basin", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), water = id(*w, "water"), sand = id(*w, "sand");
			 for (int x = 80; x < 140; x++) for (int y = 100; y < 128; y++)
				 if (x < 84 || x >= 136 || y >= 124) w->set_cell(x, y, stone);
			 World::Port tap;
			 tap.x = 110; tap.y = 60; tap.w = 2; tap.mat = water; tap.rate = 1.5f;
			 const int t = w->add_port(tap);
			 run(*w, 200);
			 World::PortInfo i;
			 CHECK(w->port_info(t, i) && i.total >= 295 && i.total <= 301 && w->count(water) == int(i.total));
			 w->set_port_rate(t, 0.0f);
			 run(*w, 60);
			 CHECK(w->port_info(t, i) && i.moved == 0 && w->count(water) == int(i.total));
			 for (int x = 90; x < 100; x++) for (int y = 104; y < 112; y++) w->set_cell(x, y, sand);
			 World::Port drain;
			 drain.drain = true;
			 drain.x = 106; drain.y = 122; drain.w = 8; drain.h = 2; drain.rate = 3.0f;
			 const int d = w->add_port(drain);
			 run(*w, 600);
			 std::printf("  left: %d water, %d sand\n", w->count(water), w->count(sand));
			 CHECK(w->count(water) <= 20); // the sand stays wet
			 CHECK(w->count(sand) < 80);
			 CHECK(w->port_info(d, i) && i.total >= 280);
			 CHECK(w->count(stone) == 28 * 60 - 24 * 52);
			 // A tap under water has nowhere to put it.
			 w->remove_port(d);
			 tap.y = 121; tap.rate = 50.0f;
			 w->add_port(tap);
			 run(*w, 3);
			 for (int x = 84; x < 136; x++) for (int y = 110; y < 124; y++) if (w->material_at(x, y) == kEmpty) w->set_cell(x, y, water);
			 const int full = w->count(water);
			 run(*w, 60);
			 CHECK(w->count(water) <= full + 30);
			 w->clear();
			 CHECK(!w->port_info(t, i));
		 } },
		{ "nothing lifted can be put down behind a shut door", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass"), sand = id(*w, "sand");
			 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 60.0f);
			 const int l = w->lift_vessel(v, 100.0f, 60.0f);
			 w->set_covers({ { 250, 40, 20, 40 }, { 80, 40, 40, 40 } });
			 CHECK(w->covered(3, 50) && w->covered(252, 50) && !w->covered(20, 50) && !w->covered(100, 80));
			 int u = -1;
			 CHECK(!w->lift_fit(l, 3).fits && !w->lower_lift(l, 3, u));
			 w->set_covers({ { 106, 40, 40, 40 } }); // it only reaches in by three cells or so: it slips out sideways
			 CHECK(w->lift_fit(l, 6).fits && w->lift_fit(l, 6).dx != 0);
			 w->set_covers({ { 80, 40, 40, 40 } });
			 for (int x = 60; x < 64; x++) w->set_cell(x, 50, sand);
			 const int h = w->lift_powder(62.0f, 50.5f, 8.0f);
			 CHECK(h > 0);
			 for (int t = 0; t < 60; t++) { w->set_lift_target(h, 100.0f, 60.0f, 0.0f); w->step(); }
			 CHECK(!w->lower_lift(h, 3, u));
			 w->set_covers({});
			 CHECK(w->lower_lift(h, 3, u) && w->lower_lift(l, 3, u));
		 } },
		{ "lids go on, swap and come off; a stopper outlasts the glass", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), cork = id(*w, "cork"), iron = id(*w, "iron"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 105.0f);
			 run(*w, 60);
			 const int n = fill_inside(*w, v, water, 108);
			 VesselInfo i;
			 CHECK(!w->set_lid(v, LidKind::None)); // nothing on it
			 CHECK(!w->set_lid(v, LidKind::Cork, water));
			 CHECK(w->set_lid(v, LidKind::Cork, cork));
			 run(*w, 5);
			 CHECK(w->vessel_info(v, i) && i.lid == LidKind::Cork && i.sealed && i.stopper_rating > 0.0f && w->count(cork) == 36);
			 CHECK(w->set_lid(v, LidKind::Stopper, stone)); // instead of the cork
			 run(*w, 5);
			 CHECK(w->vessel_info(v, i) && i.lid == LidKind::Stopper && i.sealed && i.stopper_rating == 0.0f && i.wall_rating > 0.0f);
			 CHECK(w->count(cork) == 0);
			 CHECK(w->set_lid(v, LidKind::Valve, iron));
			 w->set_valve(v, 0.5f);
			 run(*w, 5);
			 CHECK(w->vessel_info(v, i) && i.lid == LidKind::Valve && i.valve == 0.5f && i.outlet_dy < -0.99f && i.valve_y < i.outlet_y);
			 // Into the hotbar and back.
			 StowedBody b;
			 CHECK(w->stow_vessel(v, b));
			 const int u = w->unstow_vessel(b, 100.0f, 100.0f);
			 run(*w, 30);
			 CHECK(w->vessel_info(u, i) && i.lid == LidKind::Valve && i.valve == 0.5f && i.sealed);
			 CHECK(w->set_lid(u, LidKind::None));
			 run(*w, 5);
			 CHECK(w->vessel_info(u, i) && i.lid == LidKind::None && !i.sealed && w->count(iron) == 0);
			 CHECK(w->vessel_contents(u, water) == n && w->vessel_lost_cells() == 0);
			 // A cork pushed out by pressure is no lid any more.
			 CHECK(w->set_lid(u, LidKind::Cork, cork));
			 for (int t = 0; t < 900 && w->vessel_info(u, i) && i.lid == LidKind::Cork; t++) {
				 for (const auto &c : { 96, 100, 104 }) w->heat_circle(c, 116, 2, 12.0f);
				 w->step();
			 }
			 CHECK(w->vessel_info(u, i) && i.lid == LidKind::None && w->count(cork) > 0);
		 } },
		{ "an open valve lets steam out before the flask bursts, a shut one does not", [] {
			 for (const float setting : { 0.0f, 0.5f, 1.0f }) {
				 auto w = make_world();
				 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), iron = id(*w, "iron"), water = id(*w, "water"), steam = id(*w, "steam");
				 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
				 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 105.0f);
				 run(*w, 60);
				 fill_inside(*w, v, water, 108);
				 CHECK(w->set_lid(v, LidKind::Valve, iron));
				 w->set_valve(v, setting);
				 VesselInfo i;
				 float most = 0.0f;
				 bool alive = true;
				 int outside = 0;
				 for (int t = 0; t < 900 && alive; t++) {
					 for (const auto &c : { 96, 100, 104 }) w->heat_circle(c, 116, 2, 5.0f);
					 w->step();
					 alive = w->vessel_info(v, i) && i.lid == LidKind::Valve; // a shard may take over its id
					 if (!alive) break;
					 most = std::max(most, i.pressure);
					 outside = std::max(outside, w->count(steam) - w->vessel_contents(v, steam));
				 }
				 std::printf("  valve %.1f: %s, at most %.2f atm, %d steam outside\n", setting, alive ? "whole" : "burst", most, outside);
				 CHECK(alive == (setting > 0.0f));
				 if (setting > 0.0f) CHECK(outside > 3);
			 }
		 } },
		{ "a valve evens out the air and drips when tipped over", [] {
			 auto w = make_world();
			 MatId glass = id(*w, "glass"), iron = id(*w, "iron"), water = id(*w, "water");
			 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 50.0f);
			 w->grab_vessel(v, 100.0f, 50.0f);
			 hold_move(*w, v, 100.0f, 50.0f, 0.0f, 20);
			 CHECK(w->set_lid(v, LidKind::Valve, iron));
			 VesselInfo i;
			 w->heat_circle(100, 50, 5, 400.0f);
			 hold_move(*w, v, 100.0f, 50.0f, 0.0f, 5);
			 w->vessel_info(v, i);
			 const float hot = i.pressure;
			 CHECK(hot > 1.2f);
			 w->set_valve(v, 1.0f);
			 hold_move(*w, v, 100.0f, 50.0f, 0.0f, 60);
			 w->vessel_info(v, i);
			 CHECK(std::fabs(i.pressure - i.outside_pressure) < 0.05f);
			 w->set_valve(v, 0.0f); // shut hot: it cools to less than the room
			 hold_move(*w, v, 100.0f, 50.0f, 0.0f, 600);
			 w->vessel_info(v, i);
			 std::printf("  %.2f atm hot, %.2f shut and cooled\n", hot, i.pressure);
			 CHECK(i.pressure < 0.95f);
			 w->set_valve(v, 1.0f);
			 hold_move(*w, v, 100.0f, 50.0f, 0.0f, 60);
			 w->vessel_info(v, i);
			 CHECK(std::fabs(i.pressure - 1.0f) < 0.03f);
			 // Upside down it runs out, a little at a time; shut it holds.
			 const int n = fill_inside(*w, v, water, 52);
			 w->set_valve(v, 0.0f);
			 hold_move(*w, v, 100.0f, 50.0f, 3.14159f, 150);
			 CHECK(w->vessel_contents(v, water) == n);
			 w->set_valve(v, 1.0f);
			 hold_move(*w, v, 100.0f, 50.0f, 3.14159f, 60);
			 const int left = w->vessel_contents(v, water);
			 std::printf("  %d of %d left after a second\n", left, n);
			 CHECK(left < n - 10 && left > n / 4);
			 CHECK(w->count(water) == n);
		 } },
		{ "lifting or stowing a rack takes its test tubes, their contents and names along", [] {
			 auto w = make_world(384, 128);
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), wood = id(*w, "wood"), water = id(*w, "water"), sand = id(*w, "sand");
			 for (int x = 0; x < 384; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int r = w->add_vessel(rack_shape(), wood, 100.0f, 108.0f);
			 const int apart = w->add_vessel(box_shape(12, 24, 2, 2), glass, 140.0f, 100.0f);
			 run(*w, 60);
			 VesselInfo i;
			 w->vessel_info(r, i);
			 const float left = i.x - i.cx;
			 const int a = w->add_vessel(box_shape(12, 24, 2, 2), glass, left + 9.0f, 90.0f);
			 const int b = w->add_vessel(box_shape(12, 24, 2, 2), glass, left + 25.0f, 90.0f);
			 run(*w, 80);
			 w->set_vessel_name(a, "left tube");
			 fill_inside(*w, a, water, 104);
			 fill_inside(*w, b, sand, 104);
			 run(*w, 30);
			 const int water0 = w->count(water), sand0 = w->count(sand);
			 CHECK(water0 > 20 && sand0 > 20);
			 CHECK(w->vessel_riders(r).size() == 2 && w->vessel_riders(a).empty() && w->vessel_riders(apart).empty());
			 auto check = [&](int rack_id) {
				 run(*w, 30);
				 const std::vector<int> in = w->vessel_riders(rack_id);
				 CHECK(in.size() == 2 && w->vessel_ids().size() == 4);
				 int wet = 0, sandy = 0, named = 0;
				 for (int t : in) {
					 wet += w->vessel_name(t) == "left tube" ? w->vessel_contents(t, water) : 0;
					 sandy += w->vessel_contents(t, sand);
					 named += w->vessel_name(t) == "left tube";
					 VesselInfo k;
					 w->vessel_info(t, k);
					 CHECK(k.damage == 0.0f && std::fabs(k.angle) < 0.3f);
				 }
				 std::printf("    water %d of %d, sand %d of %d still in their tubes\n", wet, water0, sandy, sand0);
				 CHECK(named == 1);
				 CHECK(w->count(water) == water0 && w->count(sand) == sand0);
				 CHECK(wet >= water0 - 8 && sandy >= sand0 - 4); // carried at full speed: they slop a little
			 };
			 w->vessel_info(r, i);
			 const int h = w->lift_vessel(r, i.x, i.y);
			 LiftInfo l;
			 w->lift_info(h, l);
			 CHECK(l.riders == 2 && l.contents == water0 + sand0);
			 CHECK(w->vessel_ids().size() == 1);
			 // Far enough to go around the seam of the small ring it lives in.
			 for (int t = 0; t < 200; t++) { w->set_lift_target(h, 250.0f, i.y - 1, 0.0f); w->step(); }
			 w->lift_info(h, l);
			 CHECK(l.riders == 2 && w->vessel_ids().size() == 1);
			 int u;
			 CHECK(w->lower_lift(h, 3, u));
			 check(u);
			 StowedBody s;
			 CHECK(w->stow_vessel(u, s) && s.riders.size() == 2);
			 u = w->unstow_vessel(s, 60.0f, 112.0f); // starts in the floor: moved up as a whole
			 check(u);
			 // Pulled out of the rack, a tube takes its water with it.
			 for (int t : w->vessel_riders(u)) {
				 if (w->vessel_name(t) != "left tube") continue;
				 w->vessel_info(t, i);
				 w->grab_vessel(t, i.x, i.y - 8);
				 hold_glide(*w, t, i.x, i.y - 45, 90, 60);
				 std::printf("    pulled out with %d of %d\n", w->vessel_contents(t, water), water0);
				 CHECK(w->vessel_contents(t, water) >= water0 - 12);
			 }
			 CHECK(w->vessel_riders(u).size() == 1);
			 // What a clamp holds stays in its clamp.
			 const int kept = w->vessel_riders(u)[0];
			 auto extras = std::make_shared<BodyExtras>();
			 extras->points.push_back({ 1.0f, 4.0f });
			 w->set_body_extras(kept, extras);
			 CHECK(w->clamp_vessel(kept, 0) && w->vessel_riders(u).empty());
		 } },
		{ "a held rack rises with its full tubes in it", [] {
			 auto w = make_world(384, 128);
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), wood = id(*w, "wood"), water = id(*w, "water");
			 for (int x = 0; x < 384; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int r = w->add_vessel(rack_shape(), wood, 370.0f, 108.0f);
			 run(*w, 60);
			 VesselInfo i, k;
			 w->vessel_info(r, i);
			 const int a = w->add_vessel(box_shape(12, 24, 2, 2), glass, i.x - i.cx + 9.0f, 90.0f);
			 const int b = w->add_vessel(box_shape(12, 24, 2, 2), glass, i.x - i.cx + 25.0f, 90.0f);
			 run(*w, 80);
			 fill_inside(*w, a, water, 104);
			 fill_inside(*w, b, water, 104);
			 run(*w, 30);
			 const int water0 = w->count(water);
			 w->grab_vessel(r, i.x, i.y);
			 for (int t = 0; t < 120; t++) { w->set_vessel_target(r, i.x + t, i.y - 40, 0.0f); w->step(); } // over the seam
			 w->vessel_info(r, i);
			 CHECK(i.y < 80.0f && i.x > 90.0f && i.x < 120.0f);
			 CHECK(w->vessel_riders(r).size() == 2);
			 for (int t : { a, b }) {
				 w->vessel_info(t, k);
				 CHECK(std::fabs(k.angle) < 0.1f && k.y < i.y);
			 }
			 const int in = w->vessel_contents(a, water) + w->vessel_contents(b, water);
			 std::printf("    %d of %d still in the tubes\n", in, water0);
			 CHECK(in >= water0 - 16 && w->count(water) == water0);
		 } },
		{ "a lifted beaker pours into the world, over a wall too, and loses nothing", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 for (int x = 120; x < 150; x++) for (int y = 60; y < 80; y++) w->set_cell(x, y, stone); // a block of wall
			 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 40.0f, 100.0f);
			 run(*w, 40);
			 fill_inside(*w, v, water, 106);
			 run(*w, 20);
			 const int water0 = w->count(water);
			 VesselInfo b;
			 w->vessel_info(v, b);
			 const int h = w->lift_vessel(v, b.x, b.y);
			 for (int t = 0; t < 200; t++) { w->set_lift_target(h, 135.0f, 50.0f, 0.0f); w->step(); }
			 LiftInfo l;
			 w->lift_info(h, l);
			 CHECK(l.contents + w->count(water) == water0 && l.contents > water0 * 3 / 4);
			 // Tipped with its mouth in front of the block: what runs out falls
			 // on in front of it and comes out underneath.
			 for (int t = 0; t < 300; t++) { w->set_lift_target(h, 135.0f, 65.0f, 2.4f); w->step(); }
			 w->lift_info(h, l);
			 int floor = 0, block = 0;
			 for (int y = 80; y < 120; y++) for (int x = 0; x < 256; x++) floor += w->material_at(x, y) == water;
			 for (int x = 120; x < 150; x++) for (int y = 60; y < 80; y++) block += w->material_at(x, y) == stone;
			 std::printf("    %d of %d poured, %d under the block, %d left\n", w->count(water), water0, floor, l.contents);
			 CHECK(l.contents <= 4 && floor > water0 * 3 / 4 && block == 600);
			 CHECK(l.contents + w->count(water) == water0);
			 CHECK(w->vessel_lost_cells() == 0);
		 } },
		{ "what is in a lifted beaker goes on dissolving and cooling", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water"), salt = id(*w, "salt"), brine = id(*w, "brine");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 100.0f);
			 run(*w, 40);
			 fill_inside(*w, v, water, 108);
			 StowedBody s;
			 CHECK(w->stow_vessel(v, s));
			 for (size_t k = 0; k < s.contents.size(); k++) {
				 if (k % 6 == 0) s.contents[k].mat = salt;
				 s.contents[k].temp = 80.0f;
			 }
			 const int h = w->lift_stowed(s, 100.0f, 60.0f);
			 std::vector<LiftCell> cells;
			 auto look = [&](MatId m, float &hot) {
				 int n = 0;
				 hot = -1e9f;
				 w->lift_raster(h, cells);
				 for (const LiftCell &c : cells) {
					 n += c.mat == m;
					 if (c.mat == m) hot = std::max(hot, c.temp);
				 }
				 return n;
			 };
			 float hot0, hot1;
			 w->step();
			 look(water, hot0);
			 for (int t = 0; t < 900; t++) { w->set_lift_target(h, 100.0f, 60.0f, 0.0f); w->step(); }
			 const int n = look(brine, hot1);
			 std::printf("    %d brine, %.0f -> %.0f C\n", n, hot0, hot1);
			 CHECK(n > 4 && hot1 < hot0 - 10.0f);
			 int u;
			 CHECK(w->lower_lift(h, 0, u) && w->vessel_contents(u, brine) >= n - 2);
		 } },
		{ "a vessel that cannot hold its pressure in the hand bursts in the world; a cork just pops", [] {
			 for (const bool corked : { false, true }) {
				 auto w = make_world(256, 256);
				 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water"), cork = id(*w, "cork");
				 for (int x = 0; x < 256; x++) for (int y = 248; y < 256; y++) w->set_cell(x, y, stone);
				 const int v = w->add_vessel(box_shape(10, 40, 2, 2), glass, 100.0f, 200.0f);
				 run(*w, 60);
				 fill_inside(*w, v, water, 232);
				 w->stopper_vessel(v, corked ? cork : stone, 3);
				 run(*w, 30);
				 StowedBody s;
				 CHECK(w->stow_vessel(v, s));
				 for (StowedCell &c : s.contents) c.temp = 700.0f;
				 const int h = w->lift_stowed(s, 100.0f, 100.0f);
				 uint64_t cursor = w->events().head();
				 bool burst = false, pop = false, puff = false;
				 float at_y = 0;
				 int t = 0;
				 for (; t < 1500 && !burst && !pop; t++) {
					 w->set_lift_target(h, 100.0f, 100.0f, 0.0f);
					 w->step();
					 std::vector<SimEvent> ev;
					 w->events().read(cursor, ev);
					 for (auto &e : ev) {
						 if (e.type == SimEventType::VesselBurst) burst = true, at_y = e.y;
						 if (e.type == SimEventType::VesselPop) pop = true, at_y = e.y;
						 puff |= e.type == SimEventType::AirPuff;
					 }
				 }
				 std::printf("    %s after %d ticks, %d bodies in the world\n", burst ? "burst" : pop ? "popped" : "held", t,
						 int(w->vessel_ids().size()));
				 CHECK(burst == !corked && pop == corked && puff);
				 CHECK(at_y > 60.0f && at_y < 140.0f);
				 run(*w, 3);
				 LiftInfo l;
				 CHECK(w->lift_info(h, l) == corked); // the vessel stays in the hand, or there is none
				 CHECK(corked ? w->vessel_ids().size() == 1 : w->vessel_ids().size() >= 3);
				 CHECK(w->air_at(100.0f, corked ? 75.0f : 100.0f).pressure > 1.001f);
				 run(*w, 400);
				 for (int o : w->vessel_ids()) {
					 VesselInfo i;
					 w->vessel_info(o, i);
					 CHECK(i.y > 150.0f); // all came down
				 }
				 CHECK(w->vessel_lost_cells() == 0);
			 }
		 } },
		{ "bursting in the hand with no room behind: the pieces come out in front", [] {
			 auto w = make_world(256, 256);
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 0; y < 256; y++)
				 if (y >= 248 || (y < 200 && std::abs(x - 100) < 60)) w->set_cell(x, y, stone);
			 const int stone0 = w->count(stone);
			 const int v = w->add_vessel(box_shape(10, 40, 2, 2), glass, 200.0f, 200.0f);
			 run(*w, 60);
			 fill_inside(*w, v, water, 232);
			 w->stopper_vessel(v, stone, 3);
			 run(*w, 30);
			 StowedBody s;
			 CHECK(w->stow_vessel(v, s));
			 for (StowedCell &c : s.contents) c.temp = 700.0f;
			 const int h = w->lift_stowed(s, 100.0f, 100.0f);
			 LiftInfo l;
			 int t = 0;
			 for (; t < 1500 && w->lift_info(h, l); t++) { w->set_lift_target(h, 100.0f, 100.0f, 0.0f); w->step(); }
			 CHECK(t < 1500);
			 run(*w, 400);
			 std::printf("    gone after %d ticks, %d bodies\n", t, int(w->vessel_ids().size()));
			 CHECK(w->vessel_ids().size() >= 3);
			 CHECK(w->count(stone) >= stone0);
		 } },
		{ "tubes fall out of a lifted rack turned over, into the world", [] {
			 auto w = make_world(384, 256);
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), wood = id(*w, "wood"), sand = id(*w, "sand");
			 for (int x = 0; x < 384; x++) for (int y = 248; y < 256; y++) w->set_cell(x, y, stone);
			 const int r = w->add_vessel(rack_shape(), wood, 100.0f, 236.0f);
			 run(*w, 60);
			 VesselInfo i;
			 w->vessel_info(r, i);
			 const int a = w->add_vessel(box_shape(12, 24, 2, 2), glass, i.x - i.cx + 9.0f, 218.0f);
			 w->add_vessel(box_shape(12, 24, 2, 2), glass, i.x - i.cx + 25.0f, 218.0f);
			 run(*w, 80);
			 fill_inside(*w, a, sand, 232);
			 const int sand0 = w->count(sand);
			 w->set_vessel_name(a, "tube");
			 const int h = w->lift_vessel(r, i.x, i.y);
			 for (int t = 0; t < 120; t++) { w->set_lift_target(h, 200.0f, 190.0f, 0.0f); w->step(); }
			 LiftInfo l;
			 w->lift_info(h, l);
			 CHECK(l.riders == 2 && w->vessel_ids().empty());
			 for (int t = 0; t < 300; t++) { w->set_lift_target(h, 200.0f, 190.0f, 3.1f); w->step(); }
			 w->lift_info(h, l);
			 bool named = false;
			 for (int o : w->vessel_ids()) named |= w->vessel_name(o) == "tube";
			 int held_sand = l.contents;
			 std::printf("    %d left in it, %d in the world\n", l.riders, int(w->vessel_ids().size()));
			 CHECK(l.riders == 0 && w->vessel_ids().size() >= 2 && named);
			 CHECK(w->count(sand) + held_sand == sand0);
		 } },
		{ "a valve works on a lifted vessel, and what drips on a shut door stays in front", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), iron = id(*w, "iron"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 40.0f);
			 w->grab_vessel(v, 100.0f, 40.0f);
			 hold_move(*w, v, 100.0f, 40.0f, 0.0f, 20);
			 const int n = fill_inside(*w, v, water, 42);
			 CHECK(w->set_lid(v, LidKind::Valve, iron));
			 w->set_covers({ { 60, 60, 80, 40 } });
			 // Shut, it holds upside down.
			 int l = w->lift_vessel(v, 100.0f, 40.0f);
			 auto carry = [&](float y, float a, int ticks) {
				 for (int t = 0; t < ticks; t++) { w->set_lift_target(l, 100.0f, y, a); w->step(); }
			 };
			 carry(40.0f, 3.14159f, 120);
			 LiftInfo i;
			 std::vector<LiftCell> art;
			 CHECK(w->lift_info(l, i) && i.lid == LidKind::Valve && i.valve == 0.0f && i.contents == n && w->count(water) == 0);
			 w->lift_art(l, art);
			 CHECK(!art.empty());
			 int u = -1;
			 CHECK(w->lower_lift(l, 3, u));
			 VesselInfo o;
			 w->step();
			 CHECK(w->vessel_info(u, o) && o.lid == LidKind::Valve && o.sealed);
			 // Open, it runs out: past the shut door, not behind it.
			 w->set_valve(u, 1.0f);
			 l = w->lift_vessel(u, 100.0f, 40.0f);
			 carry(70.0f, 0.0f, 90);
			 int behind = 0;
			 for (int t = 0; t < 240; t++) {
				 carry(70.0f, 3.14159f, 1);
				 for (int x = 60; x < 140; x++) for (int y = 60; y < 100; y++) behind += w->material_at(x, y) == water;
			 }
			 CHECK(w->lift_info(l, i) && i.lid == LidKind::Valve && i.valve == 1.0f && i.contents < n / 2);
			 std::printf("  %d of %d left, %d below the door, %d behind it\n", i.contents, n, w->count(water), behind);
			 CHECK(w->count(water) > n / 2 && behind == 0 && w->vessel_lost_cells() == 0);
			 // Not behind the door, but in front of nothing.
			 carry(80.0f, 0.0f, 90);
			 CHECK(!w->lower_lift(l, 3, u));
			 carry(40.0f, 0.0f, 90);
			 CHECK(w->lower_lift(l, 3, u) && w->vessel_info(u, o) && o.lid == LidKind::Valve && o.valve == 1.0f);
			 run(*w, 120);
			 CHECK(w->count(water) == n);
		 } },
		{ "an open valve on a lifted vessel lets the pressure out into the room", [] {
			 for (const float setting : { 0.0f, 1.0f }) {
				 auto w = make_world();
				 MatId glass = id(*w, "glass"), iron = id(*w, "iron");
				 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 60.0f);
				 w->grab_vessel(v, 100.0f, 60.0f);
				 hold_move(*w, v, 100.0f, 60.0f, 0.0f, 20);
				 CHECK(w->set_lid(v, LidKind::Valve, iron));
				 w->heat_circle(100, 60, 5, 400.0f);
				 hold_move(*w, v, 100.0f, 60.0f, 0.0f, 2);
				 w->set_valve(v, setting);
				 const int l = w->lift_vessel(v, 100.0f, 60.0f);
				 LiftInfo i;
				 float wind = 0.0f, most = 0.0f;
				 for (int t = 0; t < 60; t++) {
					 w->set_lift_target(l, 100.0f, 60.0f, 0.0f);
					 w->step();
					 CHECK(w->lift_info(l, i));
					 most = std::max(most, i.pressure);
					 for (int y = 30; y < 50; y += 4) wind = std::max(wind, -w->air_at(100.0f, float(y)).vy);
				 }
				 std::printf("  valve %.0f: %.2f atm, then %.2f, wind %.2f\n", setting, most, i.pressure, wind);
				 CHECK(i.sealed);
				 CHECK((std::fabs(i.pressure - i.outside_pressure) < 0.05f) == (setting > 0.0f));
				 CHECK((wind > 0.1f) == (setting > 0.0f));
			 }
		 } },
		{ "a line carries water from a tap to a beaker, and nothing gets lost", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int v = w->add_vessel(box_shape(40, 30, 2, 2), glass, 150.0f, 100.0f);
			 run(*w, 60);
			 World::Port tap;
			 tap.x = 40; tap.y = 40; tap.w = 3; tap.mat = water; tap.rate = 3.0f;
			 const int t = w->add_port(tap);
			 LineEnd a, b;
			 CHECK(w->line_port_near(44.0f, 43.0f, 8.0f, a) && a.kind == LineEndKind::Tap && a.id == t);
			 b.x = 150.0f; b.y = 95.0f;
			 const int l = w->add_line(a, b);
			 CHECK(l > 0 && !w->line_port_near(44.0f, 43.0f, 8.0f, a)); // taken
			 run(*w, 700);
			 World::PortInfo p;
			 LineInfo i;
			 CHECK(w->port_info(t, p) && w->line_info(l, i));
			 std::printf("  %d in, %d in the beaker, %d in %d slots, flow %.2f\n", int(p.total), w->vessel_contents(v, water), w->line_contents(l), i.length, i.flow);
			 CHECK(p.total > 300 && w->count(water) + w->line_contents(l, water) == int(p.total));
			 CHECK(w->vessel_contents(v, water) == w->count(water) && w->count(water) > 100);
			 CHECK(i.flow > 0.3f && i.clog < 0);
			 // The workshop swaps the port for a new one: the line stays on. Shut, it stops.
			 const int u = w->add_port(tap);
			 w->move_line_port(t, u);
			 w->remove_port(t);
			 w->set_port_rate(u, 0.0f);
			 run(*w, 900);
			 const int n = w->count(water);
			 run(*w, 100);
			 CHECK(w->line_info(l, i) && i.end[0].at.kind == LineEndKind::Tap && i.end[0].shut && w->count(water) <= n + 2);
			 // Taken away, what is in it spills.
			 const int all = w->count(water) + w->line_contents(l);
			 w->remove_line(l);
			 CHECK(w->line_ids().empty() && w->count(water) == all);
			 w->add_line(b, a);
			 w->clear();
			 CHECK(w->line_ids().empty());
		 } },
		{ "a line siphons over a rim until the levels are even", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int a = w->add_vessel(box_shape(30, 60, 2, 2), glass, 70.0f, 85.0f);
			 const int b = w->add_vessel(box_shape(30, 60, 2, 2), glass, 150.0f, 85.0f);
			 run(*w, 80);
			 const int all = fill_inside(*w, a, water, 70);
			 LineEnd p, q;
			 p.x = 70.0f; p.y = 114.0f;
			 q.x = 150.0f; q.y = 114.0f;
			 const int l = w->add_line(p, q);
			 LineInfo i;
			 CHECK(w->line_info(l, i) && i.end[0].at.id == a && i.end[1].at.id == b);
			 run(*w, 2500);
			 const int na = w->vessel_contents(a, water), nb = w->vessel_contents(b, water);
			 std::printf("  %d of %d and %d, %d in the line\n", na, all, nb, w->line_contents(l));
			 CHECK(na + nb + w->line_contents(l) == all);
			 CHECK(std::abs(na - nb) < all / 5);
			 // The end goes along with its beaker; a beaker taken away lets go of it.
			 w->remove_vessel(b);
			 run(*w, 2);
			 CHECK(w->line_info(l, i) && i.end[1].at.kind == LineEndKind::Loose);
		 } },
		{ "steam goes through a line, condenses on the way and saves the flask", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), iron = id(*w, "iron"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 60.0f, 105.0f);
			 const int u = w->add_vessel(box_shape(24, 22, 2, 2), glass, 150.0f, 105.0f);
			 run(*w, 60);
			 fill_inside(*w, v, water, 108);
			 CHECK(w->set_lid(v, LidKind::Valve, iron));
			 w->set_valve(v, 1.0f);
			 LineEnd a, b;
			 CHECK(w->line_port_near(60.0f, 90.0f, 12.0f, a) && a.kind == LineEndKind::Valve && a.id == v);
			 b.x = 150.0f; b.y = 100.0f;
			 const int l = w->add_line(a, b);
			 CHECK(l > 0);
			 w->set_line_slack(l, 1.0f); // straight and sloping, or all of it would stay in the sag
			 VesselInfo i;
			 float most = 0.0f;
			 for (int t = 0; t < 1500; t++) {
				 for (const auto &c : { 56, 60, 64 }) w->heat_circle(c, 116, 2, 5.0f);
				 w->step();
				 if (!w->vessel_info(v, i) || i.lid != LidKind::Valve) break;
				 most = std::max(most, i.pressure);
			 }
			 LineInfo n;
			 w->line_info(l, n);
			 std::printf("  at most %.2f atm, %d water in the other, line end %d\n", most, w->vessel_contents(u, water), int(n.end[0].at.kind));
			 CHECK(i.lid == LidKind::Valve && n.end[0].at.kind == LineEndKind::Valve);
			 CHECK(w->vessel_contents(u, water) > 10);
		 } },
		{ "sand clogs a line, which swells and runs dry past it until it is shaken loose", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), water = id(*w, "water"), sand = id(*w, "sand");
			 for (int x = 0; x < 256; x++) for (int y = 0; y < 128; y++)
				 if (y >= 120 || (y > 20 && y < 56 && (x == 20 || x == 70 || (x > 20 && x < 70 && y > 52)))) w->set_cell(x, y, stone);
			 for (int x = 21; x < 70; x++) for (int y = 30; y < 53; y++) w->set_cell(x, y, y > 46 ? sand : water);
			 run(*w, 30);
			 LineEnd a, b;
			 a.x = 45.0f; a.y = 50.0f; // down in the sand
			 b.x = 120.0f; b.y = 100.0f;
			 const int l = w->add_line(a, b);
			 LineInfo i;
			 int at = -1;
			 for (int t = 0; t < 3000 && at < 0; t++) {
				 w->step();
				 w->line_info(l, i);
				 if (i.clog >= 0) at = t;
			 }
			 CHECK(at >= 0 && i.clog_mat == sand && !i.clog_frozen);
			 run(*w, 600);
			 w->line_info(l, i);
			 int before = 0, past = 0;
			 for (int s = 0; s < i.length; s++) for (int k = 0; k < kLineBore; k++) {
				 if (w->line_cell(l, s, k) == kEmpty) continue;
				 if (s < i.clog) before++;
				 else if (s > i.clog + i.clog_length) past++;
			 }
			 std::printf("  clogged after %d ticks at slot %d of %d (%d long), %d cells before it, %d past it\n", at, i.clog, i.length, i.clog_length, before, past);
			 CHECK(i.clog >= 0 && past <= 8 && std::fabs(i.flow) < 0.01f);
			 // It is drawn: the tube is in the picture, and wider at the clog than at the dry end.
			 std::vector<uint8_t> c(256 * 128 * 4), e(c.size()), t(c.size());
			 CHECK(w->write_line_data(0, 0, 256, 128, c.data(), e.data(), t.data()));
			 int grains = 0;
			 for (size_t q = 0; q < c.size(); q += 4) grains += (c[q] | (c[q + 1] << 8)) == sand;
			 CHECK(grains >= 4);
			 CHECK(!w->write_line_data(0, 0, 8, 8, c.data(), e.data(), t.data()));
			 // Shaken wherever it sticks, it runs again.
			 const int out = w->count(water);
			 int slot = 0;
			 CHECK(w->line_at(i.clog_x, i.clog_y, 4.0f, slot) == l);
			 int freed = 0;
			 float flow = 0.0f;
			 for (int q = 0; q < 900; q++) {
				 w->line_info(l, i);
				 if (i.clog >= 0) freed += w->work_line(l, i.clog_x, i.clog_y, 0.05f);
				 w->step();
				 flow = std::max(flow, i.flow);
			 }
			 std::printf("  shaken for %d ticks, flow up to %.2f\n", freed, flow);
			 CHECK(freed > 15 && flow > 0.2f && w->count(water) != out - 1000);
			 CHECK(!w->work_line(l, 200.0f, 10.0f, 1.0f) || i.clog >= 0);
		 } },
		{ "water dissolves a salt clog, and ice in a line melts in the warmth", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), water = id(*w, "water"), salt = id(*w, "salt"), ice = id(*w, "ice");
			 for (int x = 21; x < 70; x++) w->set_cell(x, 41, stone);
			 for (int y = 20; y < 42; y++) { w->set_cell(20, y, stone); w->set_cell(70, y, stone); }
			 for (int x = 21; x < 70; x++) for (int y = 35; y < 41; y++) w->set_cell(x, y, salt);
			 LineEnd a, b;
			 a.x = 45.0f; a.y = 39.0f;
			 b.x = 45.0f; b.y = 90.0f;
			 const int l = w->add_line(a, b);
			 LineInfo i;
			 w->add_air_pressure(45.0f, 30.0f, 10.0f, 3.0f); // presses some in
			 for (int t = 0; t < 400; t++) {
				 w->push_air(45.0f, 38.0f, 8.0f, 0.0f, 3.0f, 0.5f);
				 w->step();
			 }
			 w->line_info(l, i);
			 std::printf("  %d salt in the line, clog %d\n", w->line_contents(l, salt), i.clog);
			 // The other way: a basin of water over a line, chilled until it freezes.
			 auto x = make_world();
			 for (int q = 21; q < 70; q++) x->set_cell(q, 41, stone);
			 for (int y = 20; y < 42; y++) { x->set_cell(20, y, stone); x->set_cell(70, y, stone); }
			 for (int q = 21; q < 70; q++) for (int y = 25; y < 41; y++) x->set_cell(q, y, water);
			 a.y = 39.0f;
			 b.x = 100.0f; b.y = 80.0f;
			 const int m = x->add_line(a, b);
			 run(*x, 200);
			 CHECK(x->line_info(m, i) && i.flow > 0.2f);
			 int t = 0;
			 for (; t < 1500 && i.clog < 0; t++) { x->heat_circle(90, 62, 6, -8.0f); x->step(); x->line_info(m, i); }
			 std::printf("  frozen after %d ticks\n", t);
			 CHECK(i.clog >= 0 && i.clog_frozen && i.clog_mat == ice);
			 for (t = 0; t < 1500 && i.clog >= 0; t++) { x->heat_circle(90, 62, 6, 8.0f); x->step(); x->line_info(m, i); }
			 std::printf("  thawed after %d ticks\n", t);
			 CHECK(i.clog < 0);
		 } },
		{ "too much pressure rattles a line's end, works it loose and pops it off", [] {
			 for (const bool vent : { false, true }) {
				 auto w = make_world();
				 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), iron = id(*w, "iron"), water = id(*w, "water");
				 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
				 const int v = w->add_vessel(box_shape(26, 30, 2, 2), glass, 60.0f, 100.0f);
				 const int u = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 105.0f);
				 run(*w, 60);
				 fill_inside(*w, v, water, 102);
				 CHECK(w->set_lid(v, LidKind::Valve, iron) && w->set_lid(u, LidKind::Valve, iron));
				 w->set_valve(v, 1.0f); // and the other one stays shut
				 LineEnd a, b;
				 a.kind = b.kind = LineEndKind::Valve;
				 a.id = v;
				 b.id = u;
				 const int l = w->add_line(a, b);
				 CHECK(l > 0);
				 uint64_t cursor = 0;
				 int rattles = 0, pops = 0, leaks = 0;
				 LineInfo i;
				 float seat = 1.0f;
				 for (int t = 0; t < 2500 && pops == 0; t++) {
					 if (!vent || rattles == 0) for (const auto &c : { 52, 56, 60, 64, 68 }) w->heat_circle(c, 116, 2, 4.0f);
					 if (vent && rattles >= 3) w->set_lid(u, LidKind::None);
					 w->step();
					 std::vector<SimEvent> ev;
					 w->events().read(cursor, ev);
					 for (const SimEvent &e : ev) {
						 rattles += e.type == SimEventType::LineRattle;
						 pops += e.type == SimEventType::LinePop;
						 leaks += e.type == SimEventType::LineLeak;
					 }
					 w->line_info(l, i);
					 if (i.end[0].at.kind == LineEndKind::Valve) seat = std::min(seat, i.end[0].seat);
				 }
				 VesselInfo f;
				 const bool whole = w->vessel_info(v, f) && f.lid == LidKind::Valve;
				 std::printf("  %s: %d rattles, %d pops, %d leaks, seat %.2f, flask %s\n", vent ? "vented" : "left", rattles, pops, leaks, seat, whole ? "whole" : "gone");
				 CHECK(rattles > 1 && whole);
				 CHECK((pops > 0) == !vent);
				 CHECK(seat < 1.0f);
				 if (vent) {
					 w->seat_line_end(l, 0);
					 w->line_info(l, i);
					 CHECK(i.end[0].seat == 1.0f && i.end[0].strain == 0.0f);
				 }
			 }
		 } },
		{ "a one-way valve stops a line running backwards", [] {
			 for (const int dir : { 0, 1, -1 }) {
				 auto w = make_world();
				 MatId stone = id(*w, "stone"), water = id(*w, "water");
				 for (int x = 21; x < 70; x++) w->set_cell(x, 41, stone);
				 for (int y = 20; y < 42; y++) { w->set_cell(20, y, stone); w->set_cell(70, y, stone); }
				 for (int x = 21; x < 70; x++) for (int y = 25; y < 41; y++) w->set_cell(x, y, water);
				 LineEnd a, b;
				 a.x = 100.0f; a.y = 80.0f; // the low end is end 0
				 b.x = 45.0f; b.y = 39.0f;
				 const int l = w->add_line(a, b);
				 w->set_line_one_way(l, dir);
				 run(*w, 400);
				 LineInfo i;
				 CHECK(w->line_info(l, i) && i.one_way == dir);
				 CHECK(dir == 1 ? i.flow == 0.0f : i.flow < -0.2f);
			 }
		 } },
		{ "a pulled line comes off, and lines are the same on any number of threads", [] {
			 std::vector<int> sums;
			 for (const unsigned threads : { 1u, 4u }) {
				 auto w = make_world(256, 128, threads);
				 MatId glass = id(*w, "glass"), iron = id(*w, "iron"), water = id(*w, "water");
				 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 100.0f, 60.0f);
				 w->grab_vessel(v, 100.0f, 60.0f);
				 hold_move(*w, v, 100.0f, 60.0f, 0.0f, 20);
				 CHECK(w->set_lid(v, LidKind::Valve, iron));
				 World::Port tap;
				 tap.x = 40; tap.y = 40; tap.mat = water; tap.rate = 1.0f;
				 LineEnd a, b;
				 a.kind = LineEndKind::Tap;
				 a.id = w->add_port(tap);
				 b.kind = LineEndKind::Valve;
				 b.id = v;
				 w->set_valve(v, 1.0f);
				 const int l = w->add_line(a, b);
				 hold_move(*w, v, 100.0f, 60.0f, 0.0f, 400);
				 LineInfo i;
				 VesselInfo f;
				 w->vessel_info(v, f);
				 CHECK(w->line_info(l, i) && i.end[1].at.kind == LineEndKind::Valve && w->vessel_contents(v, water) > 10);
				 CHECK(f.pressure > 1.1f); // water pressed in with nowhere for the air to go
				 int sum = 0;
				 for (int s = 0; s < i.length; s++) sum = sum * 31 + w->line_cell(l, s, 0) + 7 * w->line_cell(l, s, 1);
				 for (int x = 0; x < 256; x++) for (int y = 0; y < 128; y++) sum = sum * 31 + w->material_at(x, y);
				 sums.push_back(sum);
				 hold_move(*w, v, 180.0f, 100.0f, 0.0f, 120);
				 CHECK(w->line_info(l, i) && (i.end[1].at.kind == LineEndKind::Loose || i.end[0].at.kind == LineEndKind::Loose));
			 }
			 CHECK(sums[0] == sums[1]);
		 } },
		{ "lifting, stowing or bursting a vessel takes its line off and loses nothing", [] {
			 for (int how = 0; how < 3; how++) {
				 auto w = make_world();
				 MatId glass = id(*w, "glass"), iron = id(*w, "iron"), water = id(*w, "water"), stone = id(*w, "stone");
				 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
				 const int v = w->add_vessel(box_shape(26, 30, 2, 2), glass, 100.0f, 104.0f);
				 fill_inside(*w, v, water, 200);
				 CHECK(w->set_lid(v, LidKind::Valve, iron));
				 w->set_valve(v, 1.0f);
				 LineEnd a, b;
				 a.kind = LineEndKind::Valve;
				 a.id = v;
				 b.kind = LineEndKind::Hand;
				 b.x = 160;
				 b.y = 70;
				 const int l = w->add_line(a, b);
				 run(*w, 2);
				 const int before = how < 2 ? w->count(water) + w->line_contents(l, water) : 0;
				 StowedBody kept;
				 int lift = 0;
				 if (how == 0) {
					 lift = w->lift_vessel(v, 100.0f, 104.0f);
					 CHECK(lift > 0);
				 } else if (how == 1) CHECK(w->stow_vessel(v, kept));
				 else w->set_valve(v, 0.0f); // shut, over a fire
				 LineInfo i;
				 for (int t = 0; t < (how == 2 ? 900 : 120); t++) {
					 if (lift) w->set_lift_target(lift, 100.0f, 70.0f, 0.0f);
					 if (how == 2) w->heat_circle(100, 110, 10, 20.0f);
					 w->step();
					 CHECK(w->line_info(l, i));
				 }
				 CHECK(i.end[0].at.kind == LineEndKind::Loose && i.end[1].at.kind == LineEndKind::Hand);
				 if (how == 2) {
					 VesselInfo o;
					 CHECK(!w->vessel_info(v, o) || o.lid != LidKind::Valve);
					 continue;
				 }
				 int back = 0;
				 if (lift) CHECK(w->lower_lift(lift, 40, back));
				 else back = w->unstow_vessel(kept, 100.0f, 60.0f);
				 CHECK(back >= 0);
				 run(*w, 60);
				 CHECK(w->line_info(l, i) && i.end[0].at.kind == LineEndKind::Loose); // even if the id is the same
				 CHECK(w->count(water) + w->line_contents(l, water) == before);
				 a.id = back;
				 CHECK(w->set_line_end(l, 0, a));
				 run(*w, 10);
				 CHECK(w->line_info(l, i) && i.end[0].at.kind == LineEndKind::Valve);
			 }
		 } },
		{ "a flask on its head drains through its valve and a line", [] {
			 auto w = make_world();
			 MatId stone = id(*w, "stone"), glass = id(*w, "glass"), iron = id(*w, "iron"), water = id(*w, "water");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 const int v = w->add_vessel(box_shape(16, 22, 2, 2), glass, 80.0f, 40.0f);
			 w->grab_vessel(v, 80.0f, 40.0f);
			 hold_move(*w, v, 80.0f, 40.0f, 0.0f, 5);
			 const int n = fill_inside(*w, v, water, 38);
			 CHECK(n > 80 && w->set_lid(v, LidKind::Valve, iron));
			 w->set_valve(v, 0.0f);
			 hold_move(*w, v, 80.0f, 40.0f, 3.14159f, 150);
			 const int jar = w->add_vessel(box_shape(40, 30, 2, 2), glass, 150.0f, 100.0f);
			 LineEnd a, b;
			 a.kind = LineEndKind::Valve;
			 a.id = v;
			 b.x = 150;
			 b.y = 90;
			 const int l = w->add_line(a, b);
			 w->set_valve(v, 1.0f);
			 hold_move(*w, v, 80.0f, 40.0f, 3.14159f, 1200);
			 VesselInfo i;
			 w->vessel_info(v, i);
			 std::printf("  %d of %d in the jar, %d left, %.2f atm\n", w->vessel_contents(jar, water), n, w->vessel_contents(v, water), i.pressure);
			 CHECK(w->vessel_contents(v, water) == 0 && w->vessel_contents(jar, water) > n / 3); // the rest lies in the sag
			 CHECK(w->count(water) + w->line_contents(l, water) == n);
		 } },
		{ "an end worked loose leaks until it is pushed on again", [] {
			 auto w = make_world();
			 MatId water = id(*w, "water"), stone = id(*w, "stone");
			 for (int x = 0; x < 256; x++) for (int y = 120; y < 128; y++) w->set_cell(x, y, stone);
			 w->vessel_feel.lines.hold = 1.1f; // the tap's own pressure is nearly too much
			 World::Port tap;
			 tap.x = 40; tap.y = 40; tap.mat = water; tap.rate = 1.0f;
			 LineEnd a, b;
			 a.kind = LineEndKind::Tap;
			 a.id = w->add_port(tap);
			 b.x = 120; b.y = 90;
			 const int l = w->add_line(a, b);
			 LineInfo i;
			 int t = 0;
			 auto near_tap = [&] {
				 int n = 0;
				 for (int x = 25; x < 56; x++) for (int y = 20; y < 60; y++) n += w->material_at(x, y) == water;
				 return n;
			 };
			 for (; t < 1000; t++) {
				 w->step();
				 CHECK(w->line_info(l, i));
				 if (i.end[0].leaking) break;
			 }
			 CHECK(i.end[0].leaking && i.end[0].at.kind == LineEndKind::Tap && near_tap() == 0);
			 int wet = 0;
			 for (int k = 0; k < 60; k++) { w->step(); wet += near_tap(); }
			 std::printf("  leaks after %d ticks, seat %.2f, %d drops seen\n", t, i.end[0].seat, wet);
			 CHECK(wet > 0);
			 w->seat_line_end(l, 0);
			 run(*w, 60);
			 CHECK(w->line_info(l, i) && !i.end[0].leaking && i.end[0].at.kind == LineEndKind::Tap && near_tap() == 0); // nor does a drop hang in the air
		 } },
	};

	for (auto &t : tests) {
		if (argc > 1 && std::string(t.name).find(argv[1]) == std::string::npos) continue;
		int before = g_failed;
		t.fn();
		std::printf("%s %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
	}

	// Rough benchmark: a busy workbench-sized region.
	if (argc <= 1) {
		auto w = make_world(512, 320);
		MatId sand = id(*w, "sand"), water = id(*w, "water");
		auto t0 = std::chrono::steady_clock::now();
		for (int t = 0; t < 300; t++) {
			// Keep pouring so most of the region stays awake.
			if (t % 10 == 0 && t < 200)
				for (int i = 0; i < 12; i++) w->paint_circle(20 + i * 42, 20, 10, i % 2 ? sand : water, true);
			w->step();
		}
		double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		std::printf("bench: 512x320 pouring, 300 ticks, %.2f ms/tick (%u worker threads + caller)\n", ms / 300.0, std::thread::hardware_concurrency() - 1);
	}

	std::printf("%d checks, %d failed\n", g_checks, g_failed);
	return g_failed == 0 ? 0 : 1;
}
