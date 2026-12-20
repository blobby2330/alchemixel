#include "gif_recorder.h"

#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/core/class_db.hpp>

#include <algorithm>
#include <unordered_map>

namespace alx_gif {
namespace {

// Builds a palette of at most 256 colors: every color if they fit, else the
// most used 5-5-5 buckets (each the average of its colors).
std::vector<uint32_t> make_palette(const std::vector<std::vector<uint32_t>> &frames) {
	std::unordered_map<uint32_t, uint32_t> counts;
	for (const auto &f : frames)
		for (uint32_t c : f) {
			counts[c]++;
			if (counts.size() > 4096) break;
		}
	std::vector<uint32_t> pal;
	if (counts.size() <= 255) {
		for (auto &kv : counts) pal.push_back(kv.first);
		std::sort(pal.begin(), pal.end());
		return pal;
	}
	struct Bucket { uint64_t r = 0, g = 0, b = 0, n = 0; };
	std::vector<Bucket> buckets(32768);
	for (const auto &f : frames)
		for (uint32_t c : f) {
			uint32_t r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
			Bucket &k = buckets[((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)];
			k.r += r; k.g += g; k.b += b; k.n++;
		}
	std::vector<int> order;
	for (int i = 0; i < 32768; i++)
		if (buckets[size_t(i)].n) order.push_back(i);
	std::sort(order.begin(), order.end(), [&](int a, int b) { return buckets[size_t(a)].n > buckets[size_t(b)].n; });
	if (order.size() > 255) order.resize(255); // index 255 is "unchanged"
	for (int i : order) {
		const Bucket &k = buckets[size_t(i)];
		pal.push_back(uint32_t((k.r / k.n) << 16 | (k.g / k.n) << 8 | (k.b / k.n)));
	}
	return pal;
}

struct BitWriter {
	std::vector<uint8_t> &out;
	std::vector<uint8_t> block;
	uint32_t acc = 0;
	int bits = 0;
	void put(uint32_t code, int size) {
		acc |= code << bits;
		bits += size;
		while (bits >= 8) {
			byte(uint8_t(acc & 255));
			acc >>= 8;
			bits -= 8;
		}
	}
	void byte(uint8_t b) {
		block.push_back(b);
		if (block.size() == 255) flush_block();
	}
	void flush_block() {
		if (block.empty()) return;
		out.push_back(uint8_t(block.size()));
		out.insert(out.end(), block.begin(), block.end());
		block.clear();
	}
	void finish() {
		if (bits > 0) byte(uint8_t(acc & 255));
		acc = 0;
		bits = 0;
		flush_block();
		out.push_back(0); // block terminator
	}
};

// LZW-compresses palette indices (min code size 8).
void lzw(std::vector<uint8_t> &out, const std::vector<uint8_t> &idx) {
	const int min_size = 8;
	const uint32_t clear = 1u << min_size, eoi = clear + 1;
	out.push_back(uint8_t(min_size));
	BitWriter bw{ out };
	std::unordered_map<uint32_t, uint32_t> dict; // (prefix << 8 | byte) -> code
	dict.reserve(8192);
	uint32_t next = eoi + 1;
	int size = min_size + 1;
	bw.put(clear, size);
	if (idx.empty()) {
		bw.put(eoi, size);
		bw.finish();
		return;
	}
	uint32_t prefix = idx[0];
	for (size_t i = 1; i < idx.size(); i++) {
		uint32_t key = (prefix << 8) | idx[i];
		auto it = dict.find(key);
		if (it != dict.end()) {
			prefix = it->second;
			continue;
		}
		bw.put(prefix, size);
		if (next < 4096) {
			dict.emplace(key, next++);
			if (next > (1u << size) && size < 12) size++;
		} else {
			bw.put(clear, size);
			dict.clear();
			next = eoi + 1;
			size = min_size + 1;
		}
		prefix = idx[i];
	}
	bw.put(prefix, size);
	bw.put(eoi, size);
	bw.finish();
}

void u16(std::vector<uint8_t> &o, int v) {
	o.push_back(uint8_t(v & 255));
	o.push_back(uint8_t((v >> 8) & 255));
}

} // namespace

std::vector<uint8_t> encode(const std::vector<std::vector<uint32_t>> &frames, int w, int h, int delay_cs, int scale) {
	std::vector<uint8_t> o;
	if (frames.empty() || w <= 0 || h <= 0) return o;
	scale = std::max(1, scale);
	const int W = w * scale, H = h * scale;
	std::vector<uint32_t> pal = make_palette(frames);
	const size_t used = pal.size();
	pal.resize(256, 0);
	const uint8_t kSame = 255; // transparent: the pixel did not change
	std::unordered_map<uint32_t, uint8_t> lookup;
	auto index_of = [&](uint32_t c) -> uint8_t {
		auto it = lookup.find(c);
		if (it != lookup.end()) return it->second;
		int best = 0;
		long bd = 1L << 40;
		for (int i = 0; i < int(used); i++) {
			long dr = long((c >> 16) & 255) - long((pal[size_t(i)] >> 16) & 255);
			long dg = long((c >> 8) & 255) - long((pal[size_t(i)] >> 8) & 255);
			long db = long(c & 255) - long(pal[size_t(i)] & 255);
			long d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
			if (d < bd) { bd = d; best = i; }
		}
		lookup.emplace(c, uint8_t(best));
		return uint8_t(best);
	};
	const char *head = "GIF89a";
	o.insert(o.end(), head, head + 6);
	u16(o, W);
	u16(o, H);
	o.push_back(0xF7); // global color table, 8 bits, 256 entries
	o.push_back(0);
	o.push_back(0);
	for (uint32_t c : pal) {
		o.push_back(uint8_t((c >> 16) & 255));
		o.push_back(uint8_t((c >> 8) & 255));
		o.push_back(uint8_t(c & 255));
	}
	// Loop forever.
	const uint8_t loop[] = { 0x21, 0xFF, 0x0B, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 0x03, 0x01, 0x00, 0x00, 0x00 };
	o.insert(o.end(), loop, loop + sizeof(loop));
	std::vector<uint8_t> idx(size_t(W) * size_t(H));
	const std::vector<uint32_t> *prev = nullptr;
	for (const auto &f : frames) {
		// After the first frame, pixels that did not change are transparent
		// over the frame before (kept: disposal 1). Still backgrounds then
		// cost next to nothing.
		const uint8_t flags = prev ? 0x05 : 0x04;
		const uint8_t gce[] = { 0x21, 0xF9, 0x04, flags, uint8_t(delay_cs & 255), uint8_t((delay_cs >> 8) & 255), kSame, 0x00 };
		o.insert(o.end(), gce, gce + sizeof(gce));
		o.push_back(0x2C);
		u16(o, 0);
		u16(o, 0);
		u16(o, W);
		u16(o, H);
		o.push_back(0);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				const size_t src = size_t(y / scale) * size_t(w) + size_t(x / scale);
				const uint32_t c = f[src];
				// Same palette entry as before counts as unchanged too.
				uint8_t k = index_of(c);
				if (prev && index_of((*prev)[src]) == k) k = kSame;
				idx[size_t(y) * size_t(W) + size_t(x)] = k;
			}
		lzw(o, idx);
		prev = &f;
	}
	o.push_back(0x3B);
	return o;
}

} // namespace alx_gif

namespace godot {

void GifRecorder::start(int width, int height, int delay_cs, int scale) {
	w_ = std::max(1, width);
	h_ = std::max(1, height);
	delay_ = std::clamp(delay_cs, 2, 100);
	scale_ = std::clamp(scale, 1, 8);
	frames_.clear();
}

void GifRecorder::add_frame(const Ref<Image> &image) {
	if (image.is_null() || image->is_empty()) return;
	Ref<Image> img = image->duplicate();
	if (img->get_width() != w_ || img->get_height() != h_) img->resize(w_, h_, Image::INTERPOLATE_NEAREST);
	img->convert(Image::FORMAT_RGB8);
	PackedByteArray data = img->get_data();
	std::vector<uint32_t> f(size_t(w_) * size_t(h_));
	const uint8_t *p = data.ptr();
	for (size_t i = 0; i < f.size(); i++) f[i] = uint32_t(p[i * 3]) << 16 | uint32_t(p[i * 3 + 1]) << 8 | p[i * 3 + 2];
	frames_.push_back(std::move(f));
}

String GifRecorder::save(const String &path) {
	if (frames_.empty()) return "nothing recorded";
	std::vector<uint8_t> bytes = alx_gif::encode(frames_, w_, h_, delay_, scale_);
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE);
	if (f.is_null()) return "could not write " + path;
	PackedByteArray arr;
	arr.resize(int64_t(bytes.size()));
	std::copy(bytes.begin(), bytes.end(), arr.ptrw());
	f->store_buffer(arr);
	f->close();
	return "";
}

void GifRecorder::_bind_methods() {
	ClassDB::bind_method(D_METHOD("start", "width", "height", "delay_cs", "scale"), &GifRecorder::start);
	ClassDB::bind_method(D_METHOD("add_frame", "image"), &GifRecorder::add_frame);
	ClassDB::bind_method(D_METHOD("get_frame_count"), &GifRecorder::get_frame_count);
	ClassDB::bind_method(D_METHOD("get_width"), &GifRecorder::get_width);
	ClassDB::bind_method(D_METHOD("get_height"), &GifRecorder::get_height);
	ClassDB::bind_method(D_METHOD("save", "path"), &GifRecorder::save);
	ClassDB::bind_method(D_METHOD("clear"), &GifRecorder::clear);
}

} // namespace godot
