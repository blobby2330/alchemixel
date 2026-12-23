#pragma once
// CellLayer: a still picture made of substances, for the workshop's layers
// around the simulation (the wall, fixtures behind and in front of the
// workbench). It is the size of the world, wraps around the ring like it, and
// hands out views in the same format as SimWorld.get_view_image, so
// cells.gdshader draws it with the same looks. Nothing in it ever moves: it
// costs two bytes per cell and no time.

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/packed_int32_array.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace godot {

class CellLayer : public RefCounted {
	GDCLASS(CellLayer, RefCounted)

public:
	// Makes it w x h cells, all empty.
	void create(int width, int height);
	void clear();
	int get_width() const { return w_; }
	int get_height() const { return h_; }
	bool is_empty() const;

	// x wraps around the ring; rows outside the layer are skipped.
	void fill_rect(int x, int y, int w, int h, int material);
	// mats: w * h material ids, row by row; 0 leaves the cell as it is.
	void stamp(int x, int y, int w, int h, const PackedInt32Array &mats);
	// How many of those cells are taken already.
	int overlap(int x, int y, int w, int h, const PackedInt32Array &mats) const;
	int material_at(int x, int y) const;

	Ref<CellLayer> copy() const;
	// Cells that differ from an older version of the same size, as x, y, old
	// material, new material. Everything that is not empty, if the size differs.
	PackedInt32Array changes_since(const Ref<CellLayer> &old) const;

	// RGBA8, one texel per cell: material id (lo, hi), seed, temperature (room).
	Ref<Image> get_view_image(int x0, int y0, int w, int h) const;

protected:
	static void _bind_methods();

private:
	int w_ = 0, h_ = 0;
	std::vector<uint16_t> mat_;
	std::shared_ptr<const std::vector<uint8_t>> seeds_; // the same for every layer of a size

	int wrap(int x) const {
		x %= w_;
		return x < 0 ? x + w_ : x;
	}
	size_t idx(int x, int y) const { return size_t(y) * size_t(w_) + size_t(x); }
};

} // namespace godot
