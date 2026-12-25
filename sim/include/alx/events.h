// Sim events: a fixed-size ring buffer of things that happened in the sim
// (a vessel hit something, lost a wall pixel, splashed into a liquid). Meant
// for anything that reacts to the sim without changing it: sound, cosmetic
// effects, the alchemist's portrait, tutorials.
//
// One writer (the sim, during World::step) and any number of readers, each
// with its own cursor. Readers that fall more than the capacity behind lose
// the oldest events and are told how many. Not thread-safe: read between
// steps, on the thread that steps the world.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace alx {

enum class SimEventType : uint16_t {
	None = 0,
	VesselImpact = 1,    // value = approach speed (cells/tick), data = other vessel id + 1 (0 = the world)
	VesselWallLost = 2,  // value = damage after (0..1), cause = WallLossCause, data = material it became
	VesselDestroyed = 3, // the last wall pixel went; cause = WallLossCause
	VesselSplash = 4,    // entered a liquid; value = speed (cells/tick), data = liquid material id
	VesselPop = 5,       // a stopper gave way; value = overpressure (atm), data = stopper material id
	VesselBurst = 6,     // a wall gave way under pressure; value = overpressure (atm), data = wall material id
	Blast = 7,           // a pressure blast threw things around; value = strength, data = radius (cells)
	VesselShatter = 8,   // broke into shards; cause = WallLossCause (burst or impact), value = impact speed or overpressure, data = shard bodies made
	AirPuff = 9,         // gas let out into the open air (a pop, a burst, a bang); value = atm x air cells, data = cause (AirPuffCause)
	VesselImplode = 10,  // the air outside crushed a sealed vessel; value = how much stronger outside was (atm), data = wall material id
	Grind = 11,          // a held tool wore pixels down this tick; vessel = the tool, value = pixels, data = material ground (the last one)
	Squeeze = 12,        // a held tool squeezed liquid out this tick; vessel = the tool, value = cells, data = liquid material id
	Lid = 13,            // a lid was put on or taken off by hand; value = LidKind (0 = off), data = its material id
	LineClog = 14,       // a line clogged there; value = the pressure behind it (atm over the room), data = what with
	LineClear = 15,      // ... and it is free again; data = what had clogged it
	LineRattle = 16,     // an end strains against the pressure (about twice a second); value = strain 0..1
	LinePop = 17,        // ... and popped off; value = overpressure (atm)
	LineLeak = 18,       // a loose end lets a cell out; value = overpressure, data = material (0 = air)
	LineOn = 19,         // an end was put on a valve or tap, or pushed back on
	LineOff = 20,        // an end came off without a bang (pulled off, or what it was on is gone)
};
enum class AirPuffCause : uint32_t {
	Pop = 1,       // a stopper popped
	Burst = 2,     // a vessel burst
	Explosion = 3, // explosive cells went off (value summed over the tick)
	Blast = 4,     // World::blast
	Tool = 5,      // the bellows / an edit
};
const char *sim_event_type_name(SimEventType t);

struct SimEvent {
	uint64_t seq = 0;   // 1, 2, 3, ... in order of writing
	uint64_t tick = 0;  // World::tick() when it happened
	SimEventType type = SimEventType::None;
	uint8_t cause = 0;  // type specific (WallLossCause for wall events)
	int32_t vessel = -1;
	float x = 0, y = 0; // world position (cells)
	float value = 0;    // type specific
	uint32_t data = 0;  // type specific
};

class EventRing {
public:
	explicit EventRing(size_t capacity = 4096) : buf_(capacity ? capacity : 1) {}

	void push(SimEvent e) {
		e.seq = ++head_;
		buf_[size_t(e.seq % buf_.size())] = e;
	}

	// Sequence number of the newest event (0 if none yet). A new reader that
	// only wants future events starts its cursor here.
	uint64_t head() const { return head_; }
	size_t capacity() const { return buf_.size(); }

	// Appends to out the events after cursor (at most max_events) and moves the
	// cursor past them. Returns how many events were lost because the reader
	// fell too far behind.
	uint64_t read(uint64_t &cursor, std::vector<SimEvent> &out, size_t max_events = SIZE_MAX) const {
		uint64_t dropped = 0;
		const uint64_t oldest = head_ >= buf_.size() ? head_ - buf_.size() + 1 : 1;
		if (cursor + 1 < oldest) {
			dropped = oldest - (cursor + 1);
			cursor = oldest - 1;
		}
		if (cursor > head_) cursor = head_;
		while (cursor < head_ && max_events > 0) {
			cursor++;
			out.push_back(buf_[size_t(cursor % buf_.size())]);
			max_events--;
		}
		return dropped;
	}

private:
	std::vector<SimEvent> buf_;
	uint64_t head_ = 0;
};

} // namespace alx
