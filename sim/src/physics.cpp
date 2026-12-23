// Rigid bodies for vessels: the Box2D world, vessel colliders and the static
// colliders built from the grid around moving vessels. See physics.h.
#include "physics.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace alx {

namespace {

constexpr double kPi = 3.14159265358979323846;

inline int64_t terrain_key(int cx, int cy) {
	return (int64_t(cy) << 32) | int64_t(uint32_t(cx + (1 << 20)));
}

inline int floor_div(int a, int b) {
	return a >= 0 ? a / b : -((-a + b - 1) / b);
}

inline double wrap_pi(double a) {
	a = std::fmod(a + kPi, 2.0 * kPi);
	if (a < 0) a += 2.0 * kPi;
	return a - kPi;
}

inline int vessel_id_of(b2BodyId body) {
	return int(intptr_t(b2Body_GetUserData(body))) - 1;
}

b2SurfaceMaterial surface(const VesselFeel &f) {
	b2SurfaceMaterial m = b2DefaultSurfaceMaterial();
	m.friction = f.friction;
	m.restitution = f.restitution;
	m.rollingResistance = f.rolling_resistance;
	return m;
}

b2Filter vessel_filter(bool held) {
	b2Filter f = b2DefaultFilter();
	f.categoryBits = kCatVessel;
	// A hand pushes a vessel through sand (scooping); a dropped one rests on it.
	f.maskBits = kCatSolid | kCatVessel | (held ? uint64_t(0) : uint64_t(kCatPowder));
	return f;
}

// Bodies that just came apart (a popped stopper and its vessel, shards) do
// not collide with each other until they are clear.
bool custom_filter(b2ShapeId a, b2ShapeId b, void *ctx) {
	const Physics *P = static_cast<const Physics *>(ctx);
	const int ia = vessel_id_of(b2Shape_GetBody(a)), ib = vessel_id_of(b2Shape_GetBody(b));
	if (ia < 0 || ib < 0 || ia > 255 || ib > 255) return true;
	const int32_t g = P->group[size_t(ia)];
	return g < 0 || g != P->group[size_t(ib)];
}

} // namespace

void PhysicsDeleter::operator()(Physics *p) const {
	if (!p) return;
	if (b2World_IsValid(p->world)) b2DestroyWorld(p->world);
	delete p;
}

// Called from the World constructor.
static Physics *create_physics(int w, int h, const VesselFeel &feel) {
	b2SetLengthUnitsPerMeter(kCellsPerMeter);
	auto *p = new Physics();
	b2WorldDef wd = b2DefaultWorldDef();
	wd.gravity = b2Vec2{ 0.0f, feel.gravity * kTicksPerSecond * kTicksPerSecond };
	wd.maximumLinearSpeed = 12.0f * kTicksPerSecond; // cells per second; 12 cells per tick
	wd.workerCount = 1;                               // deterministic, and vessels are few
	wd.hitEventThreshold = 0.25f * kTicksPerSecond;   // a quarter cell per tick
	p->world = b2CreateWorld(&wd);
	b2World_SetCustomFilterCallback(p->world, custom_filter, p);
	b2BodyDef bd = b2DefaultBodyDef();
	bd.type = b2_staticBody;
	p->ground = b2CreateBody(p->world, &bd);
	// The world's floor and ceiling, across the ring and a ring's width past
	// either seam (vessels are wrapped back long before they get there).
	b2ShapeDef sd = b2DefaultShapeDef();
	sd.filter.categoryBits = kCatSolid;
	sd.filter.maskBits = kCatVessel;
	sd.material = surface(feel);
	const float hw = float(w) * 1.5f;
	const b2Polygon floor = b2MakeOffsetBox(hw, 32.0f, b2Vec2{ float(w) * 0.5f, float(h) + 32.0f }, b2Rot_identity);
	const b2Polygon ceil = b2MakeOffsetBox(hw, 32.0f, b2Vec2{ float(w) * 0.5f, -32.0f }, b2Rot_identity);
	p->bounds.push_back(b2CreatePolygonShape(p->ground, &sd, &floor));
	p->bounds.push_back(b2CreatePolygonShape(p->ground, &sd, &ceil));
	return p;
}

void World::init_physics() {
	phys_.reset(create_physics(w_, h_, vessel_feel));
	applied_feel_ = vessel_feel;
	chunk_activity_tick_.assign(size_t(cw_) * size_t(ch_), 0);
}

void World::physics_on_materials_changed() {
	Physics &P = *phys_;
	P.table_size = mats_.size();
	P.phase.assign(P.table_size, uint8_t(Phase::Empty));
	P.density.assign(P.table_size, 0.0f);
	P.viscosity.assign(P.table_size, 0.0f);
	for (size_t m = 0; m < P.table_size; m++) {
		const Material &M = mats_[MatId(m)];
		if (!M.present || m == kEmpty) continue;
		P.phase[m] = uint8_t(M.phase);
		P.density[m] = std::max(0.0f, M.density) / 1000.0f;
		P.viscosity[m] = M.viscosity;
	}
	// Every terrain chunk is re-checked (on_materials_changed wakes every chunk).
}

// ------------------------------------------------------------------ bodies

void World::physics_create_body(int id, Vessel &v) {
	b2BodyDef bd = b2DefaultBodyDef();
	bd.type = b2_dynamicBody;
	bd.position = b2Pos{ float(v.pose.x), float(v.pose.y) };
	bd.rotation = b2MakeRot(float(v.pose.a));
	bd.angularDamping = vessel_feel.angular_damping;
	bd.userData = reinterpret_cast<void *>(intptr_t(id + 1));
	const b2BodyId body = b2CreateBody(phys_->world, &bd);
	v.body = b2StoreBodyId(body);
	physics_build_shapes(id, v);
}

void World::physics_destroy_body(Vessel &v) {
	if (!v.body) return;
	const b2BodyId body = b2LoadBodyId(v.body);
	if (b2Body_IsValid(body)) b2DestroyBody(body);
	v.body = 0;
	v.shapes.clear();
}

// Colliders from the mask's wall pixels: rectangles grown by kShapeRadius.
void World::physics_build_shapes(int, Vessel &v) {
	const b2BodyId body = b2LoadBodyId(v.body);
	for (uint64_t s : v.shapes) {
		const b2ShapeId sid = b2LoadShapeId(s);
		if (b2Shape_IsValid(sid)) b2DestroyShape(sid, false);
	}
	v.shapes.clear();
	const VesselShape &s = v.shape;
	std::vector<CellRect> rects;
	decompose_rects(s.w, s.h, uint8_t(kCatVessel), [&](int x, int y) { return s.at(x, y) == kVesselWall; }, rects);
	b2ShapeDef sd = b2DefaultShapeDef();
	sd.filter = vessel_filter(v.held || v.carrier >= 0);
	sd.material = surface(vessel_feel);
	sd.enableHitEvents = true;
	sd.enableCustomFiltering = true;
	sd.updateBodyMass = false;
	for (const CellRect &r : rects) {
		const float hw = float(r.x1 - r.x0 + 1) * 0.5f, hh = float(r.y1 - r.y0 + 1) * 0.5f;
		const b2Vec2 c{ float(r.x0) + hw - s.cx, float(r.y0) + hh - s.cy };
		const b2Polygon poly = b2MakeOffsetRoundedBox(hw, hh, c, b2Rot_identity, kShapeRadius);
		v.shapes.push_back(b2StoreShapeId(b2CreatePolygonShape(body, &sd, &poly)));
	}
	physics_set_mass(v);
	b2Body_SetAwake(body, true);
}

void World::physics_set_mass(Vessel &v) {
	if (!v.body) return;
	// The hand carries what sits in the body too. To Box2D the hand is only a
	// velocity, which a light rack loses to the heavy tubes resting on it: so
	// while they do, it is made much heavier than they are.
	const double firm = 1.0 + 20.0 * v.burden / std::max(v.mass, 0.05);
	b2MassData md;
	md.mass = float(std::max(v.mass, 0.05) * firm);
	md.center = b2Vec2{ float(v.com_lx), float(v.com_ly) };
	md.rotationalInertia = float(std::max(v.inertia * firm, md.mass * 0.1));
	b2Body_SetMassData(b2LoadBodyId(v.body), md);
}

// Moved by a hand, a body ploughs through powder; otherwise it rests on it.
void World::physics_set_through_powder(Vessel &v, bool on) {
	v.through_powder = on;
	const b2Filter f = vessel_filter(on);
	for (uint64_t s : v.shapes) b2Shape_SetFilter(b2LoadShapeId(s), f);
}

void World::physics_set_held(Vessel &v, bool held) {
	const b2BodyId body = b2LoadBodyId(v.body);
	physics_set_through_powder(v, held);
	b2Body_SetGravityScale(body, held ? 0.0f : 1.0f);
	b2Body_EnableSleeping(body, !held);
	b2Body_SetAwake(body, true);
}

World::Pose World::body_pose(const Vessel &v) const {
	const b2BodyId body = b2LoadBodyId(v.body);
	const b2Pos p = b2Body_GetPosition(body);
	const double a = b2Rot_GetAngle(b2Body_GetRotation(body));
	Pose out;
	out.x = p.x;
	out.y = p.y;
	// Keep the angle continuous (Box2D's is in -pi..pi), so held targets
	// past half a turn keep working.
	out.a = v.pose.a + wrap_pi(a - v.pose.a);
	return out;
}

void World::set_body_pose(Vessel &v, const Pose &p, double vx, double vy, double av) {
	const b2BodyId body = b2LoadBodyId(v.body);
	b2Body_SetTransform(body, b2Pos{ float(p.x), float(p.y) }, b2MakeRot(float(p.a)));
	b2Body_SetLinearVelocity(body, b2Vec2{ float(vx * kTicksPerSecond), float(vy * kTicksPerSecond) });
	b2Body_SetAngularVelocity(body, float(av * kTicksPerSecond));
}

void World::physics_apply_feel() {
	if (std::memcmp(&applied_feel_, &vessel_feel, sizeof(VesselFeel)) == 0) return;
	const VesselFeel &f = vessel_feel;
	b2World_SetGravity(phys_->world, b2Vec2{ 0.0f, f.gravity * kTicksPerSecond * kTicksPerSecond });
	const b2SurfaceMaterial m = surface(f);
	auto set = [&](b2ShapeId s) {
		b2Shape_SetFriction(s, m.friction);
		b2Shape_SetRestitution(s, m.restitution);
		b2Shape_SetSurfaceMaterial(s, &m);
	};
	for (b2ShapeId s : phys_->bounds) set(s);
	for (auto &kv : phys_->terrain)
		for (b2ShapeId s : kv.second.shapes) set(s);
	for (Vessel &v : vessels_) {
		if (!v.alive) continue;
		for (uint64_t s : v.shapes) set(b2LoadShapeId(s));
		const b2BodyId body = b2LoadBodyId(v.body);
		b2Body_SetAngularDamping(body, f.angular_damping);
		b2Body_SetAwake(body, true);
	}
	applied_feel_ = f;
}

// ------------------------------------------------------------------ terrain

void World::physics_clear_terrain() {
	for (auto &kv : phys_->terrain)
		for (b2ShapeId s : kv.second.shapes)
			if (b2Shape_IsValid(s)) b2DestroyShape(s, false);
	phys_->terrain.clear();
	phys_->terrain_shapes = 0;
}

// Wakes every vessel whose bounds overlap the (unwrapped) box.
void World::physics_wake_near(double x0, double y0, double x1, double y1) {
	for (Vessel &v : vessels_) {
		if (!v.alive || !v.body) continue;
		const double r = v.shape.radius + 2.0;
		const double dx = wrap_dx(v.pose.x - (x0 + x1) * 0.5);
		if (std::fabs(dx) > (x1 - x0) * 0.5 + r) continue;
		if (v.pose.y + r < y0 || v.pose.y - r > y1) continue;
		b2Body_SetAwake(b2LoadBodyId(v.body), true);
	}
}

// Makes sure the static colliders for every chunk the box touches match the
// grid. Cheap when nothing changed: a chunk is only re-read when it was awake
// since it was last read, and only re-built when its solid or powder cells
// really differ.
void World::physics_refresh_terrain(double x0, double y0, double x1, double y1) {
	Physics &P = *phys_;
	if (P.table_size != mats_.size()) physics_on_materials_changed();
	const int cx0 = floor_div(int(std::floor(x0)), kChunkSize), cx1 = floor_div(int(std::floor(x1)), kChunkSize);
	const int cy0 = std::max(0, int(std::floor(y0)) / kChunkSize);
	const int cy1 = std::min(ch_ - 1, std::max(0, int(std::floor(y1))) / kChunkSize);
	if (y1 < 0 || y0 >= h_) return;
	const uint64_t now = tick_ + 1; // > 0 even on the first tick
	for (int cy = cy0; cy <= cy1; cy++) {
		for (int cx = cx0; cx <= cx1; cx++) {
			const int cxw = ((cx % cw_) + cw_) % cw_;
			const size_t ci = size_t(cy) * cw_ + size_t(cxw);
			TerrainChunk &t = P.terrain[terrain_key(cx, cy)];
			if (t.built && t.checked_tick == now) continue;
			const Chunk &c = chunks_[ci];
			const bool active = c.x0 <= c.x1 ||
					c.nx0.load(std::memory_order_relaxed) <= c.nx1.load(std::memory_order_relaxed) ||
					chunk_activity_tick_[ci] + 1 >= t.checked_tick;
			if (t.built && !active) continue;
			t.checked_tick = now;

			// Read the chunk: solid and powder cells that belong to no vessel.
			std::array<uint64_t, kChunkSize> solid{}, powder{};
			const int bx = cxw * kChunkSize, by = cy * kChunkSize;
			for (int ly = 0; ly < kChunkSize; ly++) {
				const size_t row = idx(bx, by + ly);
				uint64_t s = 0, pw = 0;
				for (int lx = 0; lx < kChunkSize; lx++) {
					const size_t i = row + size_t(lx);
					const MatId m = mat_[i];
					if (m == kEmpty || owner_[i] != 0 || region_[i] != 0) continue;
					const uint8_t ph = m < P.phase.size() ? P.phase[m] : uint8_t(Phase::Empty);
					if (ph == uint8_t(Phase::Solid)) s |= uint64_t(1) << lx;
					else if (ph == uint8_t(Phase::Powder)) pw |= uint64_t(1) << lx;
				}
				solid[size_t(ly)] = s;
				powder[size_t(ly)] = pw;
			}
			if (t.built && solid == t.solid && powder == t.powder) continue;
			t.solid = solid;
			t.powder = powder;
			t.built = true;

			std::vector<CellRect> rects;
			decompose_rects(kChunkSize, kChunkSize, uint8_t(kCatSolid),
					[&](int x, int y) { return ((solid[size_t(y)] >> x) & 1u) != 0; }, rects);
			decompose_rects(kChunkSize, kChunkSize, uint8_t(kCatPowder),
					[&](int x, int y) { return ((powder[size_t(y)] >> x) & 1u) != 0; }, rects);
			std::sort(rects.begin(), rects.end());

			// Keep the colliders that did not change; Box2D keeps their contacts
			// so resting vessels stay put.
			std::vector<b2ShapeId> shapes;
			shapes.reserve(rects.size());
			b2ShapeDef sd = b2DefaultShapeDef();
			sd.filter.maskBits = kCatVessel;
			sd.material = surface(vessel_feel);
			sd.invokeContactCreation = true;
			sd.updateBodyMass = false;
			size_t k = 0;
			for (const CellRect &r : rects) {
				while (k < t.rects.size() && t.rects[k] < r) {
					b2DestroyShape(t.shapes[k], false);
					P.terrain_shapes--;
					k++;
				}
				if (k < t.rects.size() && t.rects[k] == r) {
					shapes.push_back(t.shapes[k]);
					k++;
					continue;
				}
				sd.filter.categoryBits = r.cat;
				const float hw = float(r.x1 - r.x0 + 1) * 0.5f, hh = float(r.y1 - r.y0 + 1) * 0.5f;
				const b2Vec2 c{ float(cx * kChunkSize + r.x0) + hw, float(by + r.y0) + hh };
				const b2Polygon poly = b2MakeOffsetBox(hw, hh, c, b2Rot_identity);
				shapes.push_back(b2CreatePolygonShape(P.ground, &sd, &poly));
				P.terrain_shapes++;
			}
			for (; k < t.rects.size(); k++) {
				b2DestroyShape(t.shapes[k], false);
				P.terrain_shapes--;
			}
			t.rects = std::move(rects);
			t.shapes = std::move(shapes);
			// Vessels resting on what changed must notice.
			physics_wake_near(cx * kChunkSize - 1.0, by - 1.0, cx * kChunkSize + kChunkSize + 1.0, by + kChunkSize + 1.0);
		}
	}
}

// ------------------------------------------------------------------ stepping

void World::physics_step() {
	stats_.awake_bodies = b2World_GetAwakeBodyCount(phys_->world);
	stats_.terrain_shapes = phys_->terrain_shapes;
	if (stats_.awake_bodies == 0) return;
	b2World_Step(phys_->world, 1.0f / kTicksPerSecond, kPhysicsSubsteps);
}

void World::physics_collect_events() {
	for (Vessel &v : vessels_) v.last_impact = 0.0f;
	if (stats_.awake_bodies == 0) return;
	const b2ContactEvents ev = b2World_GetContactEvents(phys_->world);
	for (int k = 0; k < ev.hitCount; k++) {
		const b2ContactHitEvent &h = ev.hitEvents[k];
		if (!b2Shape_IsValid(h.shapeIdA) || !b2Shape_IsValid(h.shapeIdB)) continue;
		const int a = vessel_id_of(b2Shape_GetBody(h.shapeIdA));
		const int b = vessel_id_of(b2Shape_GetBody(h.shapeIdB));
		const float speed = h.approachSpeed / kTicksPerSecond;
		for (int side = 0; side < 2; side++) {
			const int me = side == 0 ? a : b, other = side == 0 ? b : a;
			if (me < 0 || size_t(me) >= vessels_.size() || !vessels_[size_t(me)].alive) continue;
			Vessel &v = vessels_[size_t(me)];
			if (speed > v.last_impact) {
				v.hit_x = float(h.point.x);
				v.hit_y = float(h.point.y);
			}
			v.last_impact = std::max(v.last_impact, speed);
			v.max_impact = std::max(v.max_impact, speed);
			SimEvent e;
			e.tick = tick_;
			e.type = SimEventType::VesselImpact;
			e.vessel = me;
			e.x = float(std::fmod(double(h.point.x) + w_, double(w_)));
			e.y = float(h.point.y);
			e.value = speed;
			e.data = uint32_t(other + 1);
			events_.push(e);
		}
	}
}

} // namespace alx
