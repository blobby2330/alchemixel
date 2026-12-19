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

struct Test {
	const char *name;
	std::function<void()> fn;
};

int main() {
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
			 CHECK(count_inside(*w, v, water) >= n * 9 / 10);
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
				 for (int y = 176; y < 192; y++)
					 for (int x = 43; x < 198; x++) w->set_cell(x, y, water);
				 run(*w, 60);
				 int v = w->add_vessel(beaker_shape(20, 30), glass, 80.0f + k * 23.0f, 40.0f + k * 31.0f);
				 run(*w, 400);
				 dry_total += count_inside(*w, v, water);
				 lost += w->vessel_lost_cells();
			 }
			 std::printf("    water inside dropped beakers: %d\n", dry_total);
			 CHECK(dry_total <= 2);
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
					 for (int y = 0; y < 200; y++) scattered += w->material_at(99, y) == sand || w->material_at(101, y) == sand;
			 }
			 std::printf("    off-column stream cells: %d\n", scattered);
			 CHECK(scattered == 0);
		 } },
	};

	for (auto &t : tests) {
		int before = g_failed;
		t.fn();
		std::printf("%s %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
	}

	// Rough benchmark: a busy workbench-sized region.
	{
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

	// Many vessels resting on the floor should cost next to nothing.
	{
		auto w = make_world(3840, 128);
		VesselShape s = beaker_shape(30, 40);
		for (int k = 0; k < 100; k++) w->add_vessel(s, id(*w, "glass"), 20.0f + k * 38.0f, 60.0f);
		run(*w, 300);
		auto t0 = std::chrono::steady_clock::now();
		double vms = 0;
		for (int t = 0; t < 300; t++) { w->step(); vms += w->last_stats().vessel_ms; }
		double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		std::printf("bench: 100 resting vessels, %.3f ms/tick (vessels %.3f ms)\n", ms / 300.0, vms / 300.0);
	}

	std::printf("%d checks, %d failed\n", g_checks, g_failed);
	return g_failed == 0 ? 0 : 1;
}
