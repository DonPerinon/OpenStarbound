#include "StarForceField.hpp"
#include "StarJsonExtra.hpp"
#include "StarLogging.hpp"

namespace Star {

EnumMap<FieldShapeType> const FieldShapeTypeNames{
  {FieldShapeType::Circle, "circle"},
  {FieldShapeType::Rect, "rect"}
};

EnumMap<FieldState> const FieldStateNames{
  {FieldState::Online, "online"},
  {FieldState::Collapsed, "collapsed"},
  {FieldState::Disabled, "disabled"}
};

EnumMap<FieldCollapseReason> const FieldCollapseReasonNames{
  {FieldCollapseReason::None, "none"},
  {FieldCollapseReason::Overload, "overload"},
  {FieldCollapseReason::Power, "power"},
  {FieldCollapseReason::Depleted, "depleted"}
};

EnumMap<FieldPowerMode> const FieldPowerModeNames{
  {FieldPowerMode::Grid, "grid"},
  {FieldPowerMode::Script, "script"},
  {FieldPowerMode::Free, "free"}
};

EnumMap<FieldProjectileFilter> const FieldProjectileFilterNames{
  {FieldProjectileFilter::None, "none"},
  {FieldProjectileFilter::Hostile, "hostile"},
  {FieldProjectileFilter::All, "all"}
};

namespace {
  float const FieldEpsilon = 1.0e-5f;

  bool isNumber(Json const& j) {
    return j.isType(Json::Type::Float) || j.isType(Json::Type::Int);
  }

  Maybe<double> optNumber(Json const& json, String const& key) {
    auto v = json.get(key, Json());
    if (v.isNull())
      return {};
    if (!isNumber(v))
      throw FieldException::format("force field: '{}' must be a number", key);
    return v.toDouble();
  }

  double nonNegative(Json const& json, String const& key, double def) {
    double v = optNumber(json, key).value(def);
    if (!(v >= 0.0))
      throw FieldException::format("force field: '{}' must be >= 0 (got {})", key, v);
    return v;
  }

  template <typename Enum>
  Enum enumValue(EnumMap<Enum> const& names, Json const& json, String const& key, Enum def) {
    auto v = json.get(key, Json());
    if (v.isNull())
      return def;
    if (v.isType(Json::Type::Bool) && key.beginsWith("projectiles"))
      return v.toBool() ? names.getLeft("hostile") : names.getLeft("none");
    if (!v.isType(Json::Type::String) || !names.hasRightValue(v.toString()))
      throw FieldException::format("force field: '{}' has unknown value {}", key, v.repr());
    return names.getLeft(v.toString());
  }
}

// FieldShape

FieldShape FieldShape::circle(Vec2F const& center, float radius) {
  FieldShape s;
  s.type = FieldShapeType::Circle;
  s.center = center;
  s.radius = radius;
  return s;
}

FieldShape FieldShape::rect(Vec2F const& center, Vec2F const& size) {
  FieldShape s;
  s.type = FieldShapeType::Rect;
  s.center = center;
  s.halfSize = size / 2.0f;
  return s;
}

bool FieldShape::containsLocal(Vec2F const& p, float pad) const {
  if (type == FieldShapeType::Circle) {
    float r = radius + pad;
    return p.magnitudeSquared() < r * r;
  }
  return std::fabs(p[0]) < halfSize[0] + pad && std::fabs(p[1]) < halfSize[1] + pad;
}

Maybe<float> FieldShape::entryLocal(Vec2F const& a, Vec2F const& b) const {
  if (containsLocal(a))
    return {};
  Vec2F d = b - a;
  if (type == FieldShapeType::Circle) {
    float A = d * d;
    if (A < FieldEpsilon)
      return {};
    float B = 2.0f * (a * d);
    float C = a * a - radius * radius;
    float disc = B * B - 4.0f * A * C;
    if (disc < 0.0f)
      return {};
    float t = (-B - std::sqrt(disc)) / (2.0f * A);
    if (t < 0.0f || t > 1.0f)
      return {};
    // A tangent touch is not an entry.
    if (!containsLocal(a + d * min(1.0f, t + 1.0e-3f)) && !containsLocal(b))
      return {};
    return t;
  }

  float tmin = 0.0f;
  float tmax = 1.0f;
  for (size_t i = 0; i < 2; ++i) {
    if (std::fabs(d[i]) < FieldEpsilon) {
      if (std::fabs(a[i]) >= halfSize[i])
        return {};
    } else {
      float t1 = (-halfSize[i] - a[i]) / d[i];
      float t2 = (halfSize[i] - a[i]) / d[i];
      if (t1 > t2)
        std::swap(t1, t2);
      tmin = max(tmin, t1);
      tmax = min(tmax, t2);
      if (tmin > tmax)
        return {};
    }
  }
  // Touching an edge or a corner without getting inside is not an entry.
  if (tmax - tmin < FieldEpsilon)
    return {};
  return tmin;
}

Maybe<float> FieldShape::exitLocal(Vec2F const& a, Vec2F const& b) const {
  if (!containsLocal(a) || containsLocal(b))
    return {};
  Vec2F d = b - a;
  if (type == FieldShapeType::Circle) {
    float A = d * d;
    if (A < FieldEpsilon)
      return {};
    float B = 2.0f * (a * d);
    float C = a * a - radius * radius;
    float disc = max(0.0f, B * B - 4.0f * A * C);
    return clamp((-B + std::sqrt(disc)) / (2.0f * A), 0.0f, 1.0f);
  }
  float texit = 1.0f;
  for (size_t i = 0; i < 2; ++i) {
    if (std::fabs(d[i]) < FieldEpsilon)
      continue;
    float bound = d[i] > 0.0f ? halfSize[i] : -halfSize[i];
    texit = min(texit, (bound - a[i]) / d[i]);
  }
  return clamp(texit, 0.0f, 1.0f);
}

pair<Vec2F, Vec2F> FieldShape::boundaryLocal(Vec2F const& p, float pad) const {
  if (type == FieldShapeType::Circle) {
    float m = p.magnitude();
    Vec2F n = m > FieldEpsilon ? p / m : Vec2F(0.0f, 1.0f);
    return {n * (radius + pad), n};
  }
  Vec2F h = halfSize + Vec2F::filled(pad);
  // Inside: leave through the nearest side.  Outside: clamp onto the box.
  if (std::fabs(p[0]) < h[0] && std::fabs(p[1]) < h[1]) {
    float dx = h[0] - std::fabs(p[0]);
    float dy = h[1] - std::fabs(p[1]);
    if (dx < dy) {
      float s = p[0] >= 0.0f ? 1.0f : -1.0f;
      return {Vec2F(s * h[0], p[1]), Vec2F(s, 0.0f)};
    } else {
      float s = p[1] >= 0.0f ? 1.0f : -1.0f;
      return {Vec2F(p[0], s * h[1]), Vec2F(0.0f, s)};
    }
  }
  Vec2F c(clamp(p[0], -h[0], h[0]), clamp(p[1], -h[1], h[1]));
  Vec2F n = p - c;
  float m = n.magnitude();
  n = m > FieldEpsilon ? n / m : Vec2F(0.0f, 1.0f);
  return {c, n};
}

float FieldShape::perimeter() const {
  if (type == FieldShapeType::Circle)
    return 2.0f * Constants::pi * radius;
  return 4.0f * (halfSize[0] + halfSize[1]);
}

Vec2F FieldShape::extent() const {
  if (type == FieldShapeType::Circle)
    return Vec2F::filled(radius);
  return halfSize;
}

RectF FieldShape::boundBox() const {
  return RectF::withCenter(center, extent() * 2.0f);
}

Json FieldShape::toJson() const {
  if (type == FieldShapeType::Circle)
    return JsonObject{{"type", "circle"}, {"center", jsonFromVec2F(center)}, {"radius", radius}};
  return JsonObject{{"type", "rect"}, {"center", jsonFromVec2F(center)}, {"size", jsonFromVec2F(halfSize * 2.0f)}};
}

FieldShape FieldShape::fromJson(Json const& json, Vec2F const& defaultCenter) {
  if (!json.isType(Json::Type::Object))
    throw FieldException("force field: 'shape' must be an object");
  Vec2F center = defaultCenter;
  if (auto c = json.opt("center"))
    center = jsonToVec2F(*c);
  if (auto o = json.opt("offset"))
    center += jsonToVec2F(*o);
  String type = json.getString("type", "circle");
  if (type == "circle") {
    auto r = optNumber(json, "radius");
    if (!r || !(*r > 0.0))
      throw FieldException("force field: circle needs radius > 0");
    return circle(center, (float)*r);
  } else if (type == "rect") {
    Vec2F size = jsonToVec2F(json.get("size", Json()));
    if (!(size[0] > 0.0f) || !(size[1] > 0.0f))
      throw FieldException("force field: rect needs size [w, h] > 0");
    return rect(center, size);
  }
  throw FieldException::format("force field: unknown shape type '{}'", type);
}

// Config

FieldManagerConfig FieldManagerConfig::fromJson(Json const& json) {
  FieldManagerConfig c;
  if (json.isNull())
    return c;
  if (!json.isType(Json::Type::Object))
    throw FieldException("sb2_fields.config must be an object");
  auto version = json.getInt("schema_version", 1);
  if (version != 1)
    throw FieldException::format("sb2_fields.config: unknown schema_version {}", version);

  c.enabled = json.getBool("enabled", c.enabled);
  c.maxFieldsPerWorld = (size_t)nonNegative(json, "max_fields_per_world", (double)c.maxFieldsPerWorld);
  c.allowOverlap = json.getBool("allow_overlap", c.allowOverlap);
  c.maxRadius = (float)nonNegative(json, "max_radius", c.maxRadius);
  if (auto s = json.opt("max_size"))
    c.maxSize = jsonToVec2F(*s);
  c.baseWatts = nonNegative(json, "base_w", c.baseWatts);
  c.wattsPerTile = nonNegative(json, "w_per_tile", c.wattsPerTile);
  c.joulesPerDamage = nonNegative(json, "j_per_damage", c.joulesPerDamage);
  c.capacity = nonNegative(json, "capacity", c.capacity);
  c.rechargeWatts = nonNegative(json, "recharge_w", c.rechargeWatts);
  c.collapseCooldown = nonNegative(json, "collapse_cooldown_s", c.collapseCooldown);
  c.restoreFraction = nonNegative(json, "restore_fraction", c.restoreFraction);
  c.powerGrace = nonNegative(json, "power_grace_s", c.powerGrace);
  c.powerRestoreDelay = nonNegative(json, "power_restore_delay_s", c.powerRestoreDelay);
  c.minHitDamage = nonNegative(json, "min_hit_damage", c.minHitDamage);
  c.maxRemoteAbsorb = nonNegative(json, "max_remote_absorb", c.maxRemoteAbsorb);
  c.queryMargin = (float)nonNegative(json, "query_margin", c.queryMargin);
  c.hostilePushSpeed = (float)nonNegative(json, "hostile_push_speed", c.hostilePushSpeed);
  c.hitOffset = (float)nonNegative(json, "hit_offset", c.hitOffset);
  c.reapBlockedProjectiles = json.getBool("reap_blocked_projectiles", c.reapBlockedProjectiles);
  c.replicateInterval = nonNegative(json, "replicate_interval_s", c.replicateInterval);
  c.drainWindow = nonNegative(json, "drain_window_s", c.drainWindow);
  c.eventLogSize = (size_t)nonNegative(json, "event_log_size", (double)c.eventLogSize);
  if (auto v = json.opt("default_visual"))
    c.defaultVisual = *v;
  if (c.restoreFraction > 1.0)
    throw FieldException("sb2_fields.config: restore_fraction must be in [0, 1]");
  if (c.drainWindow <= 0.0)
    throw FieldException("sb2_fields.config: drain_window_s must be > 0");
  return c;
}

FieldSettings FieldSettings::fromJson(Json const& json, Vec2F const& defaultCenter) {
  return fromJson(json, defaultCenter, FieldSettings());
}

FieldSettings FieldSettings::fromJson(Json const& json, Vec2F const& defaultCenter, FieldSettings const& base) {
  FieldSettings s = base;
  if (json.isNull())
    return s;
  if (!json.isType(Json::Type::Object))
    throw FieldException("force field: settings must be a table");
  if (auto shape = json.opt("shape"))
    s.shape = FieldShape::fromJson(*shape, defaultCenter);
  else if (base.shape.radius <= 0.0f && base.shape.halfSize == Vec2F())
    throw FieldException("force field: 'shape' is required");
  if (auto team = json.opt("team")) {
    if (team->isType(Json::Type::String))
      s.team = EntityDamageTeam(TeamTypeNames.getLeft(team->toString()));
    else
      s.team = EntityDamageTeam(*team);
  }
  s.projectilesIn = enumValue(FieldProjectileFilterNames, json, "projectilesIn", s.projectilesIn);
  s.projectilesOut = enumValue(FieldProjectileFilterNames, json, "projectilesOut", s.projectilesOut);
  s.blockHostiles = json.getBool("blockHostiles", s.blockHostiles);
  s.power = enumValue(FieldPowerModeNames, json, "power", s.power);
  auto num = [&](String const& key, Maybe<double>& target) {
    if (auto v = optNumber(json, key)) {
      if (!(*v >= 0.0))
        throw FieldException::format("force field: '{}' must be >= 0", key);
      target = *v;
    }
  };
  num("capacity", s.capacity);
  num("rechargeWatts", s.rechargeWatts);
  num("idleWatts", s.idleWatts);
  num("joulesPerDamage", s.joulesPerDamage);
  num("collapseCooldown", s.collapseCooldown);
  num("charge", s.initialCharge);
  s.enabled = json.getBool("enabled", s.enabled);
  if (auto v = json.opt("visual"))
    s.visual = *v;
  return s;
}

// FieldManager

FieldManager::FieldManager(FieldManagerConfig config, WorldGeometry geometry)
  : m_config(std::move(config)), m_geometry(geometry) {}

FieldManagerConfig const& FieldManager::config() const {
  return m_config;
}

bool FieldManager::enabled() const {
  return m_config.enabled;
}

void FieldManager::setGeometry(WorldGeometry geometry) {
  m_geometry = geometry;
}

FieldManager::Field* FieldManager::field(FieldId id) {
  return m_fields.ptr(id);
}

FieldManager::Field const* FieldManager::field(FieldId id) const {
  return m_fields.ptr(id);
}

double FieldManager::capacity(Field const& f) const {
  return f.settings.capacity.value(m_config.capacity);
}

double FieldManager::rechargeWatts(Field const& f) const {
  return f.settings.rechargeWatts.value(m_config.rechargeWatts);
}

double FieldManager::idleWatts(Field const& f) const {
  if (f.settings.idleWatts)
    return *f.settings.idleWatts;
  return m_config.baseWatts + m_config.wattsPerTile * f.settings.shape.perimeter();
}

double FieldManager::joulesPerDamage(Field const& f) const {
  return f.settings.joulesPerDamage.value(m_config.joulesPerDamage);
}

float FieldManager::fraction(Field const& f) const {
  double cap = capacity(f);
  if (cap <= 0.0)
    return f.state == FieldState::Online ? 1.0f : 0.0f;
  return (float)clamp(f.charge / cap, 0.0, 1.0);
}

bool FieldManager::overlaps(FieldShape const& a, FieldShape const& b) const {
  Vec2F d = m_geometry.diff(b.center, a.center);
  if (a.type == FieldShapeType::Circle && b.type == FieldShapeType::Circle)
    return d.magnitude() < a.radius + b.radius;
  if (a.type == FieldShapeType::Rect && b.type == FieldShapeType::Rect)
    return std::fabs(d[0]) < a.halfSize[0] + b.halfSize[0] && std::fabs(d[1]) < a.halfSize[1] + b.halfSize[1];
  FieldShape const& c = a.type == FieldShapeType::Circle ? a : b;
  FieldShape const& r = a.type == FieldShapeType::Circle ? b : a;
  // circle center relative to the rect center (d = b - a)
  Vec2F p = a.type == FieldShapeType::Circle ? -d : d;
  Vec2F nearest(clamp(p[0], -r.halfSize[0], r.halfSize[0]), clamp(p[1], -r.halfSize[1], r.halfSize[1]));
  return (p - nearest).magnitude() < c.radius;
}

String FieldManager::validate(FieldSettings const& settings, FieldId ignore) const {
  auto const& shape = settings.shape;
  if (shape.type == FieldShapeType::Circle && shape.radius > m_config.maxRadius)
    return strf("radius {} exceeds max_radius {}", shape.radius, m_config.maxRadius);
  if (shape.type == FieldShapeType::Rect && (shape.halfSize[0] * 2.0f > m_config.maxSize[0] || shape.halfSize[1] * 2.0f > m_config.maxSize[1]))
    return strf("size exceeds max_size [{}, {}]", m_config.maxSize[0], m_config.maxSize[1]);
  if (!m_config.allowOverlap) {
    for (auto const& p : m_fields) {
      if (p.first != ignore && overlaps(p.second.settings.shape, shape))
        return strf("overlaps field {}", p.first);
    }
  }
  return {};
}

FieldManager::CreateResult FieldManager::create(EntityId owner, FieldSettings const& settings, double now) {
  CreateResult result;
  if (!m_config.enabled) {
    result.error = "force fields are disabled (sb2_fields.config enabled=false)";
    return result;
  }
  if (m_fields.size() >= m_config.maxFieldsPerWorld) {
    result.error = strf("max_fields_per_world ({}) reached", m_config.maxFieldsPerWorld);
    return result;
  }
  result.error = validate(settings, NullFieldId);
  if (!result.error.empty())
    return result;

  Field f;
  f.id = m_nextId++;
  f.owner = owner;
  f.settings = settings;
  f.settings.shape.center = m_geometry.xwrap(settings.shape.center);
  f.effectivePower = settings.power;
  f.charge = clamp(settings.initialCharge.value(capacity(f)), 0.0, capacity(f));
  f.state = settings.enabled ? FieldState::Online : FieldState::Disabled;
  if (f.state == FieldState::Online && capacity(f) > 0.0 && f.charge <= 0.0) {
    f.state = FieldState::Collapsed;
    f.reason = FieldCollapseReason::Depleted;
  }
  result.id = f.id;
  m_fields[f.id] = std::move(f);
  pushEvent(m_fields[result.id], "created", now);
  markDirty(owner, true);
  return result;
}

String FieldManager::configure(FieldId id, FieldSettings const& settings, double now) {
  auto f = field(id);
  if (!f)
    return strf("no field {}", id);
  auto error = validate(settings, id);
  if (!error.empty())
    return error;
  bool wasEnabled = f->settings.enabled;
  f->settings = settings;
  f->settings.shape.center = m_geometry.xwrap(settings.shape.center);
  f->effectivePower = settings.power;
  f->charge = min(f->charge, capacity(*f));
  if (wasEnabled != settings.enabled)
    setEnabled(id, settings.enabled, now);
  markDirty(f->owner, true);
  return {};
}

bool FieldManager::setEnabled(FieldId id, bool enabled, double now) {
  auto f = field(id);
  if (!f)
    return false;
  f->settings.enabled = enabled;
  if (!enabled && f->state != FieldState::Disabled) {
    f->state = FieldState::Disabled;
    pushEvent(*f, "disabled", now);
  } else if (enabled && f->state == FieldState::Disabled) {
    // Boots like a collapse: online once restore_fraction is charged.
    f->state = FieldState::Collapsed;
    f->reason = FieldCollapseReason::None;
    f->cooldown = 0.0;
    pushEvent(*f, "enabled", now);
  }
  markDirty(f->owner, true);
  return true;
}

bool FieldManager::remove(FieldId id) {
  auto f = field(id);
  if (!f)
    return false;
  EntityId owner = f->owner;
  m_fields.remove(id);
  markDirty(owner, true);
  return true;
}

void FieldManager::removeOwner(EntityId owner) {
  bool any = false;
  for (auto it = m_fields.begin(); it != m_fields.end();) {
    if (it->second.owner == owner) {
      it = m_fields.erase(it);
      any = true;
    } else {
      ++it;
    }
  }
  if (any)
    m_dirtyOwners.remove(owner);
}

bool FieldManager::charge(FieldId id, double joules) {
  auto f = field(id);
  if (!f || !(joules >= 0.0))
    return false;
  f->charge = min(capacity(*f), f->charge + joules);
  return true;
}

bool FieldManager::setCharge(FieldId id, double joules) {
  auto f = field(id);
  if (!f || !(joules >= 0.0))
    return false;
  f->charge = min(capacity(*f), joules);
  markDirty(f->owner, false);
  return true;
}

bool FieldManager::hasField(FieldId id) const {
  return m_fields.contains(id);
}

Maybe<EntityId> FieldManager::owner(FieldId id) const {
  if (auto f = field(id))
    return f->owner;
  return {};
}

Maybe<FieldSettings> FieldManager::settings(FieldId id) const {
  if (auto f = field(id))
    return f->settings;
  return {};
}

List<FieldId> FieldManager::fieldIds() const {
  return m_fields.keys();
}

List<FieldId> FieldManager::fieldsOwnedBy(EntityId owner) const {
  List<FieldId> result;
  for (auto const& p : m_fields) {
    if (p.second.owner == owner)
      result.append(p.first);
  }
  return result;
}

size_t FieldManager::size() const {
  return m_fields.size();
}

bool FieldManager::hasOnlineFields() const {
  for (auto const& p : m_fields) {
    if (p.second.state == FieldState::Online)
      return true;
  }
  return false;
}

void FieldManager::pushEvent(Field& f, String const& type, double now, Json extra) {
  JsonObject e{{"seq", ++m_eventSeq}, {"time", now}, {"field", f.id}, {"type", type},
    {"state", FieldStateNames.getRight(f.state)}, {"reason", FieldCollapseReasonNames.getRight(f.reason)}};
  if (extra.isType(Json::Type::Object)) {
    for (auto const& p : extra.iterateObject())
      e[p.first] = p.second;
  }
  f.events.append(e);
  while (f.events.size() > m_config.eventLogSize)
    f.events.takeFirst();
  m_pendingEvents.append({f.owner, e});
}

void FieldManager::markDirty(EntityId owner, bool urgent) {
  auto& u = m_dirtyOwners[owner];
  u = u || urgent;
  for (auto& p : m_fields) {
    if (p.second.owner == owner)
      p.second.dirty = true;
  }
}

void FieldManager::collapse(Field& f, FieldCollapseReason reason, double now) {
  f.state = FieldState::Collapsed;
  f.reason = reason;
  f.cooldown = reason == FieldCollapseReason::Power ? 0.0 : f.settings.collapseCooldown.value(m_config.collapseCooldown);
  if (reason != FieldCollapseReason::Power)
    f.charge = max(0.0, f.charge);
  pushEvent(f, "collapsed", now);
  markDirty(f.owner, true);
}

void FieldManager::tickPower(double dt, double now, PowerRequest const& request) {
  if (dt <= 0.0)
    return;
  for (auto& p : m_fields) {
    Field& f = p.second;

    double absorbedWatts = f.absorbedThisTick / dt;
    f.drainWatts += (absorbedWatts - f.drainWatts) * min(1.0, dt / m_config.drainWindow);
    f.absorbedThisTick = 0.0;

    if (f.state == FieldState::Disabled)
      continue;

    double cap = capacity(f);
    double idle = idleWatts(f) * dt;
    double before = f.charge;

    if (f.settings.power == FieldPowerMode::Grid) {
      Maybe<bool> granted = request ? request(f.owner, idle) : Maybe<bool>();
      FieldPowerMode effective = granted ? FieldPowerMode::Grid : FieldPowerMode::Script;
      if (effective != f.effectivePower) {
        f.effectivePower = effective;
        markDirty(f.owner, true);
      }
      if (granted) {
        bool powered = *granted;
        if (powered != f.powered) {
          f.powered = powered;
          pushEvent(f, powered ? "powered" : "unpowered", now);
          markDirty(f.owner, true);
        }
        if (powered) {
          f.unpoweredTime = 0.0;
          f.poweredTime += dt;
          if (f.charge < cap) {
            double want = min(rechargeWatts(f) * dt, cap - f.charge);
            if (want > 0.0 && request(f.owner, want).value(false))
              f.charge += want;
          }
        } else {
          f.poweredTime = 0.0;
          f.unpoweredTime += dt;
          if (f.state == FieldState::Online) {
            // The capacitor carries the idle draw through short dips.
            f.charge = max(0.0, f.charge - idle);
            if (f.unpoweredTime >= m_config.powerGrace || f.charge <= 0.0)
              collapse(f, FieldCollapseReason::Power, now);
          }
        }
      }
    } else if (f.settings.power == FieldPowerMode::Free) {
      f.effectivePower = FieldPowerMode::Free;
      f.powered = true;
      f.poweredTime += dt;
      f.charge = min(cap, f.charge + rechargeWatts(f) * dt);
    }

    if (f.effectivePower == FieldPowerMode::Script) {
      // No grid node: the owner script feeds the capacitor (forceField.charge).
      f.powered = true;
      f.poweredTime += dt;
      if (f.state == FieldState::Online) {
        f.charge = max(0.0, f.charge - idle);
        if (f.charge <= 0.0 && cap > 0.0)
          collapse(f, FieldCollapseReason::Depleted, now);
      }
    }

    if (f.state == FieldState::Collapsed) {
      if (f.powered)
        f.cooldown = max(0.0, f.cooldown - dt);
      bool powerSettled = f.effectivePower != FieldPowerMode::Grid || f.poweredTime >= m_config.powerRestoreDelay;
      if (f.powered && powerSettled && f.cooldown <= 0.0 && f.charge >= cap * m_config.restoreFraction && (cap <= 0.0 || f.charge > 0.0)) {
        f.state = FieldState::Online;
        f.reason = FieldCollapseReason::None;
        pushEvent(f, "restored", now);
        markDirty(f.owner, true);
      }
    }

    if (f.charge != before && std::fabs(fraction(f) - f.replicatedFraction) >= 0.01f)
      markDirty(f.owner, false);
  }
}

bool FieldManager::filterBlocks(FieldProjectileFilter filter, bool hostile) {
  return filter == FieldProjectileFilter::All || (filter == FieldProjectileFilter::Hostile && hostile);
}

Maybe<FieldManager::ProjectileHit> FieldManager::checkProjectile(EntityDamageTeam const& team, Vec2F const& prev, Vec2F const& cur) const {
  Maybe<ProjectileHit> best;
  float bestT = 2.0f;
  for (auto const& p : m_fields) {
    Field const& f = p.second;
    if (f.state != FieldState::Online)
      continue;
    bool hostile = team.canDamage(f.settings.team, false);
    bool blockIn = filterBlocks(f.settings.projectilesIn, hostile);
    bool blockOut = filterBlocks(f.settings.projectilesOut, hostile);
    if (!blockIn && !blockOut)
      continue;

    auto const& shape = f.settings.shape;
    Vec2F a = m_geometry.diff(prev, shape.center);
    Vec2F b = a + m_geometry.diff(cur, prev);
    // Cheap reject: both ends beyond the same side of the bounding box.
    Vec2F e = shape.extent();
    if ((a[0] > e[0] && b[0] > e[0]) || (a[0] < -e[0] && b[0] < -e[0])
        || (a[1] > e[1] && b[1] > e[1]) || (a[1] < -e[1] && b[1] < -e[1]))
      continue;

    if (blockIn) {
      if (auto t = shape.entryLocal(a, b)) {
        if (*t < bestT) {
          Vec2F local = a + (b - a) * *t;
          auto edge = shape.boundaryLocal(local, m_config.hitOffset);
          bestT = *t;
          best = ProjectileHit{f.id, f.owner, m_geometry.xwrap(shape.center + edge.first), true};
        }
      }
    }
    if (blockOut) {
      if (auto t = shape.exitLocal(a, b)) {
        if (*t < bestT) {
          Vec2F local = a + (b - a) * *t;
          auto edge = shape.boundaryLocal(local, 0.0f);
          bestT = *t;
          best = ProjectileHit{f.id, f.owner, m_geometry.xwrap(shape.center + edge.first - edge.second * m_config.hitOffset), false};
        }
      }
    }
  }
  return best;
}

double FieldManager::absorb(FieldId id, double damage, Vec2F const& point, double now, double drainMultiplier) {
  auto f = field(id);
  if (!f || f->state != FieldState::Online)
    return 0.0;
  double dmg = max(damage, m_config.minHitDamage);
  double joules = dmg * joulesPerDamage(*f) * max(0.0, drainMultiplier);
  f->charge -= joules;
  f->absorbedThisTick += joules;
  f->absorbedDamage += dmg;
  ++f->hits;
  ++m_blocked;
  f->lastHit = point;
  markDirty(f->owner, false);
  if (f->charge <= 0.0 && capacity(*f) > 0.0) {
    f->charge = 0.0;
    collapse(*f, FieldCollapseReason::Overload, now);
  }
  return joules;
}

Maybe<FieldManager::HostilePush> FieldManager::checkHostile(EntityDamageTeam const& team, Vec2F const& position, Vec2F const& velocity, float radius) const {
  for (auto const& p : m_fields) {
    Field const& f = p.second;
    if (f.state != FieldState::Online || !f.settings.blockHostiles)
      continue;
    if (!team.canDamage(f.settings.team, false))
      continue;
    auto const& shape = f.settings.shape;
    Vec2F local = m_geometry.diff(position, shape.center);
    if (!shape.containsLocal(local, radius))
      continue;
    auto edge = shape.boundaryLocal(local, radius + 0.05f);
    Vec2F v = velocity;
    float inward = v * edge.second;
    if (inward < m_config.hostilePushSpeed)
      v += edge.second * (m_config.hostilePushSpeed - inward);
    return HostilePush{f.id, m_geometry.xwrap(shape.center + edge.first), v};
  }
  return {};
}

List<RectF> FieldManager::queryRegions(bool projectiles) const {
  List<RectF> result;
  for (auto const& p : m_fields) {
    Field const& f = p.second;
    if (f.state != FieldState::Online)
      continue;
    bool wanted = projectiles
      ? (f.settings.projectilesIn != FieldProjectileFilter::None || f.settings.projectilesOut != FieldProjectileFilter::None)
      : f.settings.blockHostiles;
    if (wanted)
      result.append(f.settings.shape.boundBox().padded(m_config.queryMargin));
  }
  return result;
}

List<EntityId> FieldManager::takeDirtyOwners(double now) {
  bool intervalDue = now - m_lastReplicate >= m_config.replicateInterval;
  List<EntityId> result;
  for (auto it = m_dirtyOwners.begin(); it != m_dirtyOwners.end();) {
    if (it->second || intervalDue) {
      result.append(it->first);
      it = m_dirtyOwners.erase(it);
    } else {
      ++it;
    }
  }
  if (intervalDue)
    m_lastReplicate = now;
  for (auto owner : result) {
    for (auto& p : m_fields) {
      if (p.second.owner == owner) {
        p.second.dirty = false;
        p.second.replicatedFraction = fraction(p.second);
        p.second.replicaFraction = std::round(p.second.replicatedFraction * 100.0f) / 100.0f;
      }
    }
  }
  return result;
}

Json FieldManager::replicaFor(EntityId owner) const {
  JsonArray result;
  for (auto const& p : m_fields) {
    Field const& f = p.second;
    if (f.owner != owner)
      continue;
    JsonObject r{
      {"v", 1},
      {"id", f.id},
      {"shape", f.settings.shape.toJson()},
      {"team", f.settings.team.toJson()},
      {"in", FieldProjectileFilterNames.getRight(f.settings.projectilesIn)},
      {"out", FieldProjectileFilterNames.getRight(f.settings.projectilesOut)},
      {"hostiles", f.settings.blockHostiles},
      {"state", FieldStateNames.getRight(f.state)},
      {"reason", FieldCollapseReasonNames.getRight(f.reason)},
      {"fraction", std::round(fraction(f) * 100.0f) / 100.0f},
      {"hits", f.hits}
    };
    r["visual"] = f.settings.visual.isNull() ? m_config.defaultVisual : f.settings.visual;
    if (f.lastHit)
      r["lastHit"] = jsonFromVec2F(*f.lastHit);
    result.append(std::move(r));
  }
  if (result.empty())
    return Json();
  return result;
}

void FieldManager::setReplica(EntityId owner, Json const& replica) {
  for (auto it = m_fields.begin(); it != m_fields.end();) {
    if (it->second.owner == owner)
      it = m_fields.erase(it);
    else
      ++it;
  }
  if (!replica.isType(Json::Type::Array))
    return;
  for (auto const& r : replica.iterateArray()) {
    try {
      if (r.getInt("v", 1) != 1)
        continue;
      Field f;
      f.id = (FieldId)r.getUInt("id");
      f.owner = owner;
      f.settings.shape = FieldShape::fromJson(r.get("shape"), Vec2F());
      f.settings.team = EntityDamageTeam(r.get("team", JsonObject()));
      f.settings.projectilesIn = FieldProjectileFilterNames.getLeft(r.getString("in", "hostile"));
      f.settings.projectilesOut = FieldProjectileFilterNames.getLeft(r.getString("out", "none"));
      f.settings.blockHostiles = r.getBool("hostiles", true);
      f.settings.visual = r.get("visual", Json());
      f.state = FieldStateNames.getLeft(r.getString("state", "online"));
      f.reason = FieldCollapseReasonNames.getLeft(r.getString("reason", "none"));
      f.replicaFraction = r.getFloat("fraction", 1.0f);
      f.hits = r.getUInt("hits", 0);
      if (auto hit = r.opt("lastHit"))
        f.lastHit = jsonToVec2F(*hit);
      m_fields[f.id] = std::move(f);
    } catch (std::exception const& e) {
      Logger::warn("[SB2] fields: ignoring malformed replica from entity {}: {}", owner, outputException(e, false));
    }
  }
}

List<FieldManager::Event> FieldManager::takeEvents() {
  return std::move(m_pendingEvents);
}

Json FieldManager::status(FieldId id) const {
  auto f = field(id);
  if (!f)
    return Json();
  double cap = capacity(*f);
  double recharge = f->powered ? rechargeWatts(*f) : 0.0;
  double netDrain = f->drainWatts + (f->effectivePower == FieldPowerMode::Script ? idleWatts(*f) : 0.0) - (f->effectivePower == FieldPowerMode::Script ? 0.0 : recharge);
  JsonObject s{
    {"id", f->id},
    {"owner", f->owner},
    {"shape", f->settings.shape.toJson()},
    {"team", f->settings.team.toJson()},
    {"projectilesIn", FieldProjectileFilterNames.getRight(f->settings.projectilesIn)},
    {"projectilesOut", FieldProjectileFilterNames.getRight(f->settings.projectilesOut)},
    {"blockHostiles", f->settings.blockHostiles},
    {"enabled", f->settings.enabled},
    {"state", FieldStateNames.getRight(f->state)},
    {"reason", FieldCollapseReasonNames.getRight(f->reason)},
    {"power", FieldPowerModeNames.getRight(f->settings.power)},
    {"effectivePower", FieldPowerModeNames.getRight(f->effectivePower)},
    {"powered", f->powered},
    {"charge", f->charge},
    {"capacity", cap},
    {"fraction", fraction(*f)},
    {"idleWatts", idleWatts(*f)},
    {"rechargeWatts", rechargeWatts(*f)},
    {"joulesPerDamage", joulesPerDamage(*f)},
    {"drainWatts", f->drainWatts},
    {"cooldown", f->cooldown},
    {"hits", f->hits},
    {"absorbedDamage", f->absorbedDamage},
    {"events", JsonArray(f->events.begin(), f->events.end())}
  };
  if (f->state == FieldState::Online && netDrain > 1.0e-6)
    s["timeToCollapse"] = f->charge / netDrain;
  if (f->lastHit)
    s["lastHit"] = jsonFromVec2F(*f->lastHit);
  return s;
}

Json FieldManager::fieldsAt(Vec2F const& position) const {
  JsonArray result;
  for (auto const& p : m_fields) {
    auto const& shape = p.second.settings.shape;
    if (shape.containsLocal(m_geometry.diff(position, shape.center)))
      result.append(p.first);
  }
  return result;
}

Json FieldManager::list() const {
  JsonArray result;
  for (auto const& p : m_fields)
    result.append(JsonObject{{"id", p.first}, {"owner", p.second.owner},
        {"state", FieldStateNames.getRight(p.second.state)}, {"shape", p.second.settings.shape.toJson()}});
  return result;
}

Json FieldManager::stats() const {
  size_t online = 0;
  for (auto const& p : m_fields) {
    if (p.second.state == FieldState::Online)
      ++online;
  }
  return JsonObject{{"enabled", m_config.enabled}, {"fields", m_fields.size()}, {"online", online},
    {"maxFields", m_config.maxFieldsPerWorld}, {"projectileChecks", m_projectileChecks},
    {"blockedProjectiles", m_blocked}, {"pushedActors", m_pushed}};
}

List<FieldManager::FieldView> FieldManager::viewsOwnedBy(EntityId owner) const {
  List<FieldView> result;
  for (auto const& p : m_fields) {
    Field const& f = p.second;
    if (f.owner != owner)
      continue;
    FieldView v;
    v.id = f.id;
    v.shape = f.settings.shape;
    v.state = f.state;
    v.fraction = f.replicaFraction;
    v.hits = f.hits;
    v.lastHit = f.lastHit;
    v.visual = f.settings.visual.isNull() ? m_config.defaultVisual : f.settings.visual;
    result.append(std::move(v));
  }
  return result;
}

Json FieldManager::visual(FieldId id) const {
  if (auto f = field(id))
    return f->settings.visual.isNull() ? m_config.defaultVisual : f->settings.visual;
  return Json();
}

uint64_t FieldManager::projectileChecks() const {
  return m_projectileChecks;
}

uint64_t FieldManager::blockedProjectiles() const {
  return m_blocked;
}

uint64_t FieldManager::pushedActors() const {
  return m_pushed;
}

void FieldManager::countProjectileCheck(size_t n) {
  m_projectileChecks += n;
}

void FieldManager::countPushed(size_t n) {
  m_pushed += n;
}

}
