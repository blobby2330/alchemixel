// Godot wrapper around alx::World. Thin by design: all simulation logic lives
// in the engine-agnostic sim library.
#pragma once

#include "alx/world.h"

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/packed_string_array.hpp>

#include <memory>

namespace godot {

class SimWorld : public RefCounted {
	GDCLASS(SimWorld, RefCounted)

public:
	// Creates (or recreates) the grid. Width is rounded up to a multiple of
	// 128 and height to a multiple of 64. threads = 0 picks automatically.
	bool create(int width, int height, int threads);
	// Returns "" on success, otherwise the error message.
	String load_materials(const String &toml_text);

	void step();
	void paint(int x, int y, int radius, int material, bool only_empty);
	void heat(int x, int y, int radius, float delta);
	void clear();

	int get_width() const;
	int get_height() const;
	int64_t get_tick() const;
	int wrap_x(int x) const;

	PackedStringArray get_material_names() const;
	int find_material(const String &name) const;
	Dictionary get_cell_info(int x, int y) const;
	Dictionary get_stats() const;

	// RGBA8 image, one pixel per cell: R,G = material id, B = seed, A = temperature.
	Ref<Image> get_view_image(int x0, int y0, int w, int h) const;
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
};

} // namespace godot
