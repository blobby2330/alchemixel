#pragma once
// GifRecorder: collects frames (Godot Images) and writes an animated GIF.
// Used by the Devkit's F9 recording (bug reports, sharing a substance).
// Pure C++ inside; colors are reduced to one 256-color palette for the
// whole animation (exact when the frames use 256 colors or fewer).

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/ref_counted.hpp>

#include <cstdint>
#include <vector>

namespace godot {

class GifRecorder : public RefCounted {
	GDCLASS(GifRecorder, RefCounted)

public:
	// Starts a new recording; frames are w x h pixels, shown delay_cs
	// centiseconds each, written scale times bigger.
	void start(int width, int height, int delay_cs, int scale);
	// Adds a frame. Images of another size are resized (nearest).
	void add_frame(const Ref<Image> &image);
	// Colors raw cell data (SimWorld.get_view_image) on the CPU with the look
	// table (one row per substance, as cells.gdshader reads it): the shader's
	// still layers (ramp, grain, edges, depth, glow tint, heat, relief,
	// quantize), without its animated ones. For recording where reading the
	// screen back from the GPU fails. origin = world cell of the top-left,
	// world_width = ring width for wrapping world grain (0 = none).
	// see_through leaves empty cells transparent (the shader's see_through),
	// tint is its layer_tint.
	Ref<Image> colorize(const Ref<Image> &cells, const Ref<Image> &look, int origin_x, int origin_y, int world_width,
			bool see_through = false, const Color &tint = Color(1, 1, 1, 1)) const;
	int get_frame_count() const { return int(frames_.size()); }
	int get_width() const { return w_; }
	int get_height() const { return h_; }
	// Writes the GIF. Returns "" or the reason it failed.
	String save(const String &path);
	void clear() { frames_.clear(); }

protected:
	static void _bind_methods();

private:
	int w_ = 0, h_ = 0, delay_ = 4, scale_ = 1;
	std::vector<std::vector<uint32_t>> frames_; // 0xRRGGBB per pixel
};

} // namespace godot

// Engine-free core, also usable from tests.
namespace alx_gif {
// frames: w*h 0xRRGGBB each. Returns the GIF file bytes.
std::vector<uint8_t> encode(const std::vector<std::vector<uint32_t>> &frames, int w, int h, int delay_cs, int scale);
}
