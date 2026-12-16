// Headless sim tests: small scripted experiments with expected outcomes.
// Run: build/alx_tests (exit code 0 = all passed).
#include "alx/world.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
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

static std::unique_ptr<World> make_world(int w = 256, int h = 128, unsigned threads = 0) {
	auto world = std::make_unique<World>(w, h, threads);
	std::string err;
	if (!world->load_materials(read_file(ALX_MATERIALS_PATH), err)) {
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

	std::printf("%d checks, %d failed\n", g_checks, g_failed);
	return g_failed == 0 ? 0 : 1;
}
