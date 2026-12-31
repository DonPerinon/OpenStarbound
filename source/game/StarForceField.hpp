#pragma once

// sb2: F20 force fields (docs/power-grid-pipes.md section 8 in the sb2 mod
// repo, doc/lua/openstarbound/forcefield.md here).
//
// A FieldRegion is a circle or an axis aligned rectangle owned by an object.
// While online it stops projectiles crossing its boundary (team filter per
// direction) and pushes hostile monsters and NPCs out.  Every blocked hit
// drains a capacitor; the capacitor recharges from the F17 power grid (or
// from the owner script, or for free).  At zero charge, or when the grid
// cannot cover the idle draw, the field collapses and comes back after a
// cooldown once it is powered and recharged.
//
// FieldManager is pure bookkeeping without World access so it can be unit
// tested.  The server owns the authoritative instance (WorldServer), writes
// a compact replica of each owner's fields into the owner's scripted
// animation parameter "sb2_fields", and every client feeds that replica into
// its own instance (setReplica) to render the default look and to block its
// own (client mastered) projectiles the same way.
//
// Nothing here runs unless /configs/sb2_fields.config has "enabled": true
// and an object script creates a field.

#include "StarJson.hpp"
#include "StarVector.hpp"
#include "StarRect.hpp"
#include "StarGameTypes.hpp"
#include "StarDamageTypes.hpp"
#include "StarWorldGeometry.hpp"
#include "StarBiMap.hpp"

namespace Star {

STAR_CLASS(FieldManager);
STAR_EXCEPTION(FieldException, StarException);

typedef uint32_t FieldId;
FieldId const NullFieldId = 0;

enum class FieldShapeType : uint8_t { Circle, Rect };
extern EnumMap<FieldShapeType> const FieldShapeTypeNames;

enum class FieldState : uint8_t { Online, Collapsed, Disabled };
extern EnumMap<FieldState> const FieldStateNames;

enum class FieldCollapseReason : uint8_t { None, Overload, Power, Depleted };
extern EnumMap<FieldCollapseReason> const FieldCollapseReasonNames;

// grid: idle draw and recharge from the F17 grid node of the owner
// script: no grid, the owner script feeds energy with forceField.charge and
//         the idle draw comes out of the capacitor
// free: no power needed (admin, tests, mods with their own economy)
enum class FieldPowerMode : uint8_t { Grid, Script, Free };
extern EnumMap<FieldPowerMode> const FieldPowerModeNames;

// Which projectiles are stopped crossing the boundary in one direction.
enum class FieldProjectileFilter : uint8_t { None, Hostile, All };
extern EnumMap<FieldProjectileFilter> const FieldProjectileFilterNames;

struct FieldShape {
  FieldShapeType type = FieldShapeType::Circle;
  Vec2F center;
  float radius = 0.0f;   // circle
  Vec2F halfSize;        // rect

  static FieldShape circle(Vec2F const& center, float radius);
  static FieldShape rect(Vec2F const& center, Vec2F const& size);

  // All "Local" functions take positions relative to the center (already
  // wrapped with WorldGeometry::diff).  `pad` grows the shape.
  bool containsLocal(Vec2F const& local, float pad = 0.0f) const;
  // Segment a -> b: parameter t in [0, 1] where it enters the shape from
  // outside (a outside), or leaves it (a inside).
  Maybe<float> entryLocal(Vec2F const& a, Vec2F const& b) const;
  Maybe<float> exitLocal(Vec2F const& a, Vec2F const& b) const;
  // Nearest point on the boundary grown by `pad`, and the outward normal.
  pair<Vec2F, Vec2F> boundaryLocal(Vec2F const& local, float pad) const;

  float perimeter() const;
  Vec2F extent() const; // half size of the bounding box
  RectF boundBox() const;

  Json toJson() const;
  // Accepts {type: "circle", radius} or {type: "rect", size: [w, h]}, with
  // an optional center (world position) or offset (from defaultCenter).
  static FieldShape fromJson(Json const& json, Vec2F const& defaultCenter);
};

// World wide settings from /configs/sb2_fields.config.
struct FieldManagerConfig {
  bool enabled = false;
  size_t maxFieldsPerWorld = 8;
  bool allowOverlap = false;
  float maxRadius = 64.0f;
  Vec2F maxSize = Vec2F(128.0f, 128.0f);
  double baseWatts = 20.0;
  double wattsPerTile = 0.5;
  double joulesPerDamage = 4.0;
  double capacity = 20000.0;
  double rechargeWatts = 200.0;
  double collapseCooldown = 30.0;
  double restoreFraction = 0.5;
  double powerGrace = 0.5;
  double powerRestoreDelay = 3.0;
  double minHitDamage = 1.0;
  double maxRemoteAbsorb = 5000.0;
  float queryMargin = 6.0f;
  float hostilePushSpeed = 10.0f;
  float hitOffset = 0.25f;
  bool reapBlockedProjectiles = true;
  double replicateInterval = 0.25;
  double drainWindow = 5.0;
  size_t eventLogSize = 8;
  Json defaultVisual = JsonObject{{"style", "outline"}};

  // Missing keys keep the defaults; throws FieldException on an unknown
  // schema_version or nonsense values (no silent failures).
  static FieldManagerConfig fromJson(Json const& json);
};

// Per field settings, from forceField.create / forceField.configure.
struct FieldSettings {
  FieldShape shape;
  EntityDamageTeam team = EntityDamageTeam(TeamType::Friendly);
  FieldProjectileFilter projectilesIn = FieldProjectileFilter::Hostile;
  FieldProjectileFilter projectilesOut = FieldProjectileFilter::None;
  bool blockHostiles = true;
  FieldPowerMode power = FieldPowerMode::Grid;
  Maybe<double> capacity;
  Maybe<double> rechargeWatts;
  Maybe<double> idleWatts;
  Maybe<double> joulesPerDamage;
  Maybe<double> collapseCooldown;
  Maybe<double> initialCharge;
  bool enabled = true;
  Json visual;

  // `base` supplies everything the json leaves out (used by configure).
  static FieldSettings fromJson(Json const& json, Vec2F const& defaultCenter);
  static FieldSettings fromJson(Json const& json, Vec2F const& defaultCenter, FieldSettings const& base);
};

class FieldManager {
public:
  struct CreateResult {
    FieldId id = NullFieldId;
    String error;
  };

  struct ProjectileHit {
    FieldId field = NullFieldId;
    EntityId owner = NullEntityId;
    Vec2F point;   // where the projectile is stopped (just outside the crossed boundary)
    bool inward = true;
  };

  struct HostilePush {
    FieldId field = NullFieldId;
    Vec2F position;
    Vec2F velocity;
  };

  struct Event {
    EntityId owner;
    Json event;
  };

  // What a client needs to draw a field (replica side).
  struct FieldView {
    FieldId id = NullFieldId;
    FieldShape shape;
    FieldState state = FieldState::Online;
    float fraction = 1.0f;
    uint64_t hits = 0;
    Maybe<Vec2F> lastHit;
    Json visual;
  };

  // Returns none when the owner has no grid node (or the grid is off): the
  // field then runs in script mode.  Otherwise whether the joules were granted.
  typedef function<Maybe<bool>(EntityId owner, double joules)> PowerRequest;

  FieldManager(FieldManagerConfig config = {}, WorldGeometry geometry = {});

  FieldManagerConfig const& config() const;
  bool enabled() const;
  void setGeometry(WorldGeometry geometry);

  // Authoritative side

  CreateResult create(EntityId owner, FieldSettings const& settings, double now = 0.0);
  // Reshape / reconfigure; keeps charge (clamped to the new capacity) and state.
  String configure(FieldId id, FieldSettings const& settings, double now = 0.0);
  bool setEnabled(FieldId id, bool enabled, double now = 0.0);
  bool remove(FieldId id);
  void removeOwner(EntityId owner);
  bool charge(FieldId id, double joules);
  bool setCharge(FieldId id, double joules);

  bool hasField(FieldId id) const;
  Maybe<EntityId> owner(FieldId id) const;
  Maybe<FieldSettings> settings(FieldId id) const;
  List<FieldId> fieldIds() const;
  List<FieldId> fieldsOwnedBy(EntityId owner) const;
  size_t size() const;
  bool hasOnlineFields() const;

  // Idle draw, recharge, collapse and restore.  Call every step.
  void tickPower(double dt, double now, PowerRequest const& request);

  // Crossing test for one projectile that moved prev -> cur this step.
  // Pure classification, nothing is drained.
  Maybe<ProjectileHit> checkProjectile(EntityDamageTeam const& team, Vec2F const& prev, Vec2F const& cur) const;
  // Drains the capacitor for a blocked hit; returns the joules drained.
  double absorb(FieldId id, double damage, Vec2F const& point, double now, double drainMultiplier = 1.0);

  // Hostile actor (team that can damage the field team) at `position` with
  // collision radius `radius`: new position and velocity outside the field.
  Maybe<HostilePush> checkHostile(EntityDamageTeam const& team, Vec2F const& position, Vec2F const& velocity, float radius) const;

  // Bounding boxes (padded by queryMargin) of online fields for entity
  // queries: projectiles = fields that filter projectiles, else fields
  // that block hostiles.
  List<RectF> queryRegions(bool projectiles) const;

  // Replication: owners whose replica changed (rate limited, state changes
  // at once) and the replica itself (array, null when the owner has none).
  List<EntityId> takeDirtyOwners(double now);
  Json replicaFor(EntityId owner) const;
  // Client side: replace the fields of `owner` by a replica (null removes).
  void setReplica(EntityId owner, Json const& replica);

  // Events (collapsed, restored, unpowered, powered, enabled, disabled)
  // since the last call, for the owner script callback sb2_fieldEvent.
  List<Event> takeEvents();

  // Queries
  Json status(FieldId id) const;
  Json fieldsAt(Vec2F const& position) const;
  Json list() const;
  Json stats() const;
  Json visual(FieldId id) const;
  List<FieldView> viewsOwnedBy(EntityId owner) const;

  // Counters for the cost line and tests
  uint64_t projectileChecks() const;
  uint64_t blockedProjectiles() const;
  uint64_t pushedActors() const;
  void countProjectileCheck(size_t n = 1);
  void countPushed(size_t n = 1);

private:
  struct Field {
    FieldId id = NullFieldId;
    EntityId owner = NullEntityId;
    FieldSettings settings;
    FieldState state = FieldState::Online;
    FieldCollapseReason reason = FieldCollapseReason::None;
    FieldPowerMode effectivePower = FieldPowerMode::Grid;
    double charge = 0.0;
    double cooldown = 0.0;
    bool powered = true;
    double unpoweredTime = 0.0;
    double poweredTime = 0.0;
    double drainWatts = 0.0;
    double absorbedThisTick = 0.0;
    uint64_t hits = 0;
    double absorbedDamage = 0.0;
    Maybe<Vec2F> lastHit;
    Deque<Json> events;
    // replication
    bool dirty = true;
    bool urgent = true;
    float replicatedFraction = -1.0f;
    // client replica only
    float replicaFraction = 1.0f;
  };

  Field* field(FieldId id);
  Field const* field(FieldId id) const;
  double capacity(Field const& f) const;
  double rechargeWatts(Field const& f) const;
  double idleWatts(Field const& f) const;
  double joulesPerDamage(Field const& f) const;
  float fraction(Field const& f) const;
  String validate(FieldSettings const& settings, FieldId ignore) const;
  bool overlaps(FieldShape const& a, FieldShape const& b) const;
  void collapse(Field& f, FieldCollapseReason reason, double now);
  void pushEvent(Field& f, String const& type, double now, Json extra = {});
  void markDirty(EntityId owner, bool urgent);
  static bool filterBlocks(FieldProjectileFilter filter, bool hostile);

  FieldManagerConfig m_config;
  WorldGeometry m_geometry;
  Map<FieldId, Field> m_fields;
  FieldId m_nextId = 1;
  uint64_t m_eventSeq = 0;
  List<Event> m_pendingEvents;
  HashMap<EntityId, bool> m_dirtyOwners; // owner -> urgent
  double m_lastReplicate = -1.0e9;
  uint64_t m_projectileChecks = 0;
  uint64_t m_blocked = 0;
  uint64_t m_pushed = 0;
};

}
