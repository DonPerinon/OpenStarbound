#include "StarPowerGrid.hpp"
#include "StarJsonExtra.hpp"
#include "StarLogging.hpp"
#include "StarHash.hpp"

// sb2: F17 native power grid, see StarPowerGrid.hpp

namespace Star {

EnumMap<PowerNodeType> const PowerNodeTypeNames{
  {PowerNodeType::Output, "output"},
  {PowerNodeType::Battery, "battery"},
  {PowerNodeType::Input, "input"},
  {PowerNodeType::Relay, "relay"},
  {PowerNodeType::Probe, "probe"},
  {PowerNodeType::Unknown, "unknown"}
};

EnumMap<PowerNetworkState> const PowerNetworkStateNames{
  {PowerNetworkState::Ok, "ok"},
  {PowerNetworkState::OnBattery, "on_battery"},
  {PowerNetworkState::Brownout, "brownout"},
  {PowerNetworkState::Blackout, "blackout"},
  {PowerNetworkState::Partial, "partial"}
};

static double const PowerEpsilon = 1e-6;

PowerGridConfig PowerGridConfig::fromJson(Json const& json) {
  PowerGridConfig config;
  if (json.isNull())
    return config;
  if (!json.isType(Json::Type::Object))
    throw PowerGridException("sb2 power grid config is not an object");

  auto schema = json.optInt("schema_version").value(1);
  if (schema != 1)
    throw PowerGridException::format("sb2 power grid config has unknown schema_version {}, grid disabled", schema);

  config.enabled = json.getBool("enabled", config.enabled);
  config.demandWindow = max(0.1, json.getDouble("demand_window_s", config.demandWindow));
  config.partialGrace = max(0.0, json.getDouble("partial_grace_s", config.partialGrace));
  config.restoreMargin = max(0.0, json.getDouble("restore_margin", config.restoreMargin));
  config.restoreDelay = max(0.0, json.getDouble("restore_delay_s", config.restoreDelay));
  config.batchMargin = max(0.0, json.getDouble("batch_margin", config.batchMargin));
  if (auto limit = json.optDouble("battery_discharge_limit"))
    config.batteryDischargeLimit = max(0.0, *limit);
  config.batterySyncFraction = max(0.0, json.getDouble("battery_sync_fraction", config.batterySyncFraction));
  if (auto classes = json.opt("classes")) {
    if (!classes->isNull())
      config.classes = jsonToStringList(*classes);
  }
  if (config.classes.empty())
    throw PowerGridException("sb2 power grid config has an empty class list");
  config.defaultClass = json.getString("default_class", config.defaultClass);
  if (config.classIndex(config.defaultClass) == NPos)
    throw PowerGridException::format("sb2 power grid default_class '{}' is not in classes", config.defaultClass);
  for (auto const& p : json.getObject("class_by_object", {})) {
    if (config.classIndex(p.second.toString()) == NPos)
      throw PowerGridException::format("sb2 power grid class_by_object.{} names unknown class '{}'", p.first, p.second.toString());
    config.classByObject[p.first] = p.second.toString();
  }
  for (auto const& p : json.getObject("class_by_colony_tag", {})) {
    if (config.classIndex(p.second.toString()) == NPos)
      throw PowerGridException::format("sb2 power grid class_by_colony_tag.{} names unknown class '{}'", p.first, p.second.toString());
    config.classByColonyTag[p.first] = p.second.toString();
  }
  config.eventLogSize = json.getUInt("event_log_size", config.eventLogSize);
  return config;
}

size_t PowerGridConfig::classIndex(String const& name) const {
  return classes.indexOf(name);
}

PowerGrid::PowerGrid(PowerGridConfig config) : m_config(std::move(config)) {}

PowerGridConfig const& PowerGrid::config() const {
  return m_config;
}

bool PowerGrid::enabled() const {
  return m_config.enabled;
}

size_t PowerGrid::classFor(PowerNodeRegistration const& registration) const {
  if (registration.classOverride) {
    size_t index = m_config.classIndex(*registration.classOverride);
    if (index != NPos)
      return index;
  }
  if (auto cls = m_config.classByObject.ptr(registration.objectName))
    return m_config.classIndex(*cls);
  for (auto const& tag : registration.colonyTags) {
    if (auto cls = m_config.classByColonyTag.ptr(tag))
      return m_config.classIndex(*cls);
  }
  return m_config.classIndex(m_config.defaultClass);
}

void PowerGrid::addNode(EntityId entityId, PowerNodeRegistration const& registration, double now) {
  // Re-registration (FU objects call power.init() again after a reload)
  // keeps the learned demand and shed state but takes the new parameters.
  Node fresh;
  Node& n = m_nodes.contains(entityId) ? m_nodes[entityId] : (m_nodes[entityId] = fresh);
  bool existed = n.id == entityId;
  n.id = entityId;
  n.type = registration.type;
  n.objectName = registration.objectName;
  n.conductive = registration.conductive;
  n.classIndex = classFor(registration);
  n.order = registration.order;
  n.chargeOrder = registration.chargeOrder;
  n.requiredPower = max(0.0, registration.requiredPower);
  if (!existed) {
    n.registeredAt = now;
    n.capacity = max(0.0, registration.capacity);
    n.stored = max(0.0, registration.stored);
    n.lastSynced = n.stored;
  } else if (n.type == PowerNodeType::Battery) {
    n.capacity = max(0.0, registration.capacity);
  }

  if (n.type == PowerNodeType::Unknown && !m_warnedUnknown.contains(n.objectName)) {
    m_warnedUnknown.add(n.objectName);
    Logger::warn("[SB2] grid: object '{}' has an unknown powertype, it joins networks but stays outside the balance", n.objectName);
  }
  m_dirty = true;
}

void PowerGrid::removeNode(EntityId entityId) {
  if (auto n = m_nodes.ptr(entityId)) {
    if (n->hasPosition) {
      auto it = m_positions.find(n->position);
      if (it != m_positions.end() && it->second == entityId)
        m_positions.erase(it);
    }
    m_nodes.remove(entityId);
    // Network indexes of other nodes still point at valid networks; the
    // removed node simply disappears from the next rebuild.
    for (auto& network : m_networks) {
      network.outputs.remove(entityId);
      network.batteries.remove(entityId);
      network.inputs.remove(entityId);
      network.others.remove(entityId);
    }
    m_dirty = true;
  }
}

bool PowerGrid::hasNode(EntityId entityId) const {
  return m_nodes.contains(entityId);
}

List<EntityId> PowerGrid::nodeIds() const {
  return m_nodes.keys();
}

Maybe<PowerNodeType> PowerGrid::nodeType(EntityId entityId) const {
  if (auto n = node(entityId))
    return n->type;
  return {};
}

Maybe<EntityId> PowerGrid::nodeAt(Vec2I const& position) const {
  return m_positions.maybe(position);
}

void PowerGrid::setTopology(List<PowerNodeTopology> topology) {
  for (auto& t : topology) {
    auto n = node(t.entityId);
    if (!n)
      continue;
    if (n->hasPosition && n->position != t.position) {
      auto it = m_positions.find(n->position);
      if (it != m_positions.end() && it->second == n->id)
        m_positions.erase(it);
    }
    n->position = t.position;
    n->hasPosition = true;
    m_positions[t.position] = n->id;
    sort(t.links, [](Vec2I const& a, Vec2I const& b) { return a[0] != b[0] ? a[0] < b[0] : a[1] < b[1]; });
    n->links = std::move(t.links);
    n->missingNeighbor = t.missingNeighbor;
  }

  uint64_t signature = topologySignature();
  if (signature != m_signature) {
    m_signature = signature;
    m_dirty = true;
  }
}

void PowerGrid::setConductive(EntityId entityId, bool conductive) {
  if (auto n = node(entityId)) {
    if (n->conductive != conductive) {
      n->conductive = conductive;
      m_dirty = true;
    }
  }
}

void PowerGrid::setSupply(EntityId entityId, double watts) {
  if (auto n = node(entityId))
    n->supply = max(0.0, watts);
}

bool PowerGrid::request(EntityId entityId, double joules) {
  auto n = node(entityId);
  if (!n)
    return false;
  if (joules <= 0.0)
    return true;

  if (n->type == PowerNodeType::Input) {
    n->requested += joules;
    n->maxRequest = max(n->maxRequest, joules);
    if (!n->powered)
      return false;
  }

  auto network = primaryNetwork(*n);
  if (!network)
    return false;

  double fromBudget = n->type == PowerNodeType::Input ? min(n->budget, joules) : 0.0;
  double fromPool = joules - fromBudget;
  if (fromPool > network->pool + PowerEpsilon)
    return false;

  n->budget -= fromBudget;
  network->pool = max(0.0, network->pool - fromPool);
  network->consumed += joules;
  return true;
}

double PowerGrid::energy(EntityId entityId, bool excludeBatteries) const {
  auto n = node(entityId);
  if (!n)
    return 0.0;
  auto network = primaryNetwork(*n);
  if (!network)
    return 0.0;

  double value = network->pool;
  if (n->type == PowerNodeType::Input) {
    if (!n->powered)
      return 0.0;
    value += n->budget;
  }
  if (excludeBatteries)
    value = min(value, max(0.0, network->supplyEnergy - network->consumed));
  return max(0.0, value);
}

double PowerGrid::nodeEnergy(EntityId entityId) const {
  auto n = node(entityId);
  if (!n)
    return 0.0;
  if (n->type == PowerNodeType::Battery)
    return n->stored;
  if (n->type == PowerNodeType::Output)
    return n->supply * m_lastInterval;
  if (n->type == PowerNodeType::Input)
    return n->powered ? n->budget : 0.0;
  return 0.0;
}

Maybe<double> PowerGrid::batteryStored(EntityId entityId) const {
  if (auto n = node(entityId)) {
    if (n->type == PowerNodeType::Battery)
      return n->stored;
  }
  return {};
}

void PowerGrid::setBatteryStored(EntityId entityId, double joules) {
  if (auto n = node(entityId)) {
    n->stored = max(0.0, joules);
    n->lastSynced = n->stored;
  }
}

void PowerGrid::setBatteryCapacity(EntityId entityId, double joules) {
  if (auto n = node(entityId))
    n->capacity = max(0.0, joules);
}

void PowerGrid::addBatteryEnergy(EntityId entityId, double joules) {
  if (auto n = node(entityId)) {
    // FU receivePower / remove do not clamp to capacity; keep that.
    n->stored = max(0.0, n->stored + joules);
    n->lastSynced = n->stored;
  }
}

List<pair<EntityId, double>> PowerGrid::takeBatterySyncs() {
  List<pair<EntityId, double>> syncs;
  for (auto& p : m_nodes) {
    auto& n = p.second;
    if (n.type != PowerNodeType::Battery)
      continue;
    double threshold = m_config.batterySyncFraction * n.capacity;
    double delta = std::fabs(n.stored - n.lastSynced);
    bool edge = (n.stored <= PowerEpsilon) != (n.lastSynced <= PowerEpsilon)
      || (n.capacity > 0 && ((n.stored >= n.capacity - PowerEpsilon) != (n.lastSynced >= n.capacity - PowerEpsilon)));
    if (delta > PowerEpsilon && (delta >= threshold || edge)) {
      n.lastSynced = n.stored;
      syncs.append({n.id, n.stored});
    }
  }
  sort(syncs, [](auto const& a, auto const& b) { return a.first < b.first; });
  return syncs;
}

bool PowerGrid::setClass(EntityId entityId, String const& className, int order) {
  auto n = node(entityId);
  if (!n)
    return false;
  size_t index = m_config.classIndex(className);
  if (index == NPos)
    return false;
  n->classIndex = index;
  n->order = order;
  m_dirty = true; // re-sorts the allocation order
  return true;
}

Maybe<pair<String, int>> PowerGrid::nodeClass(EntityId entityId) const {
  if (auto n = node(entityId))
    return make_pair(m_config.classes.at(n->classIndex), n->order);
  return {};
}

void PowerGrid::countFuel(EntityId entityId, String const& itemName, uint64_t count) {
  auto n = node(entityId);
  if (!n || n->type != PowerNodeType::Output || count == 0)
    return;
  n->fuel[itemName] += count;
  m_fuel[itemName] += count;
}

StringMap<uint64_t> PowerGrid::fuelConsumed(bool reset) {
  auto result = m_fuel;
  if (reset)
    m_fuel.clear();
  return result;
}

PowerGrid::Node* PowerGrid::node(EntityId entityId) {
  return m_nodes.ptr(entityId);
}

PowerGrid::Node const* PowerGrid::node(EntityId entityId) const {
  return m_nodes.ptr(entityId);
}

PowerGrid::Network* PowerGrid::primaryNetwork(Node const& n) {
  if (n.networks.empty() || n.networks[0] >= m_networks.size())
    return nullptr;
  return &m_networks[n.networks[0]];
}

PowerGrid::Network const* PowerGrid::primaryNetwork(Node const& n) const {
  if (n.networks.empty() || n.networks[0] >= m_networks.size())
    return nullptr;
  return &m_networks[n.networks[0]];
}

uint64_t PowerGrid::topologySignature() const {
  // Order independent: XOR of per-node hashes.
  uint64_t signature = m_nodes.size();
  for (auto const& p : m_nodes) {
    auto const& n = p.second;
    size_t h = hashOf(n.id, (int)n.type, n.conductive, n.missingNeighbor, n.position[0], n.position[1], n.hasPosition);
    for (auto const& link : n.links)
      hashCombine(h, hashOf(link[0], link[1]));
    signature ^= (uint64_t)h * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull;
  }
  return signature;
}

double PowerGrid::demandWatts(Node const& n) const {
  double joules = 0.0;
  double seconds = 0.0;
  for (auto const& s : n.history) {
    joules += s.joules;
    seconds += s.seconds;
  }
  double observed = seconds > PowerEpsilon ? joules / seconds : 0.0;
  if (n.history.empty())
    observed = n.requiredPower;
  // A shed consumer that stopped asking keeps its last known demand,
  // otherwise a machine that checks getTotalEnergy() before consume() would
  // never come back.  One that keeps retrying (most FU machines) is judged
  // by what it asks for now.
  if (!n.powered && observed <= PowerEpsilon)
    return n.lastDemand;
  return observed;
}

void PowerGrid::rebuildNetworks() {
  ++m_rebuilds;
  for (auto& p : m_nodes)
    p.second.networks.clear();
  m_networks.clear();

  // Deterministic node order: by position, then entity id.
  List<Node*> order;
  for (auto& p : m_nodes)
    order.append(&p.second);
  sort(order, [](Node const* a, Node const* b) {
      if (a->position[0] != b->position[0])
        return a->position[0] < b->position[0];
      if (a->position[1] != b->position[1])
        return a->position[1] < b->position[1];
      return a->id < b->id;
    });

  // Union-find over joining nodes.  As in FU fupower.lua: batteries are
  // leaves (their wires are not followed), a node whose isPower() is falsy
  // (switched-off conduit) is skipped entirely, non-power objects are not in
  // m_nodes and therefore never join anything.
  HashMap<EntityId, size_t> indexOf;
  for (size_t i = 0; i < order.size(); ++i)
    indexOf[order[i]->id] = i;
  List<size_t> parent(order.size());
  for (size_t i = 0; i < parent.size(); ++i)
    parent[i] = i;
  function<size_t(size_t)> find = [&](size_t i) {
    while (parent[i] != i) {
      parent[i] = parent[parent[i]];
      i = parent[i];
    }
    return i;
  };
  auto unite = [&](size_t a, size_t b) {
    a = find(a);
    b = find(b);
    if (a != b)
      parent[max(a, b)] = min(a, b);
  };
  auto joins = [](Node const* n) {
    return n->conductive && n->type != PowerNodeType::Battery;
  };

  for (size_t i = 0; i < order.size(); ++i) {
    Node* n = order[i];
    if (!joins(n))
      continue;
    for (auto const& link : n->links) {
      auto other = m_positions.maybe(link);
      if (!other)
        continue;
      auto j = indexOf.maybe(*other);
      if (!j || !joins(order[*j]))
        continue;
      unite(i, *j);
    }
  }

  // Components of joining nodes (and isolated non-joining non-batteries)
  HashMap<size_t, size_t> rootToNetwork;
  for (size_t i = 0; i < order.size(); ++i) {
    Node* n = order[i];
    if (n->type == PowerNodeType::Battery)
      continue;
    size_t root = find(i);
    auto it = rootToNetwork.find(root);
    size_t netIndex;
    if (it == rootToNetwork.end()) {
      netIndex = m_networks.size();
      Network network;
      network.id = n->position; // first member in order = smallest position
      m_networks.append(std::move(network));
      rootToNetwork[root] = netIndex;
    } else {
      netIndex = it->second;
    }
    n->networks.append(netIndex);
  }

  // Batteries attach to every network of their joining neighbours (a
  // battery wired between two networks feeds both, as in FU).  Links are
  // followed in both directions: a wire from a consumer into a battery
  // counts as well.
  HashMap<EntityId, List<size_t>> batteryNetworks;
  auto attach = [&](Node* battery, size_t netIndex) {
    auto& list = batteryNetworks[battery->id];
    if (!list.contains(netIndex))
      list.append(netIndex);
  };
  for (size_t i = 0; i < order.size(); ++i) {
    Node* n = order[i];
    for (auto const& link : n->links) {
      auto other = m_positions.maybe(link);
      if (!other)
        continue;
      auto j = indexOf.maybe(*other);
      if (!j)
        continue;
      Node* o = order[*j];
      if (n->type == PowerNodeType::Battery && joins(o))
        attach(n, o->networks.at(0));
      else if (o->type == PowerNodeType::Battery && joins(n))
        attach(o, n->networks.at(0));
    }
  }
  for (size_t i = 0; i < order.size(); ++i) {
    Node* n = order[i];
    if (n->type != PowerNodeType::Battery)
      continue;
    if (auto list = batteryNetworks.ptr(n->id)) {
      sort(*list);
      n->networks = *list;
    } else {
      Network network;
      network.id = n->position;
      n->networks.append(m_networks.size());
      m_networks.append(std::move(network));
    }
  }

  // Members per network, in deterministic order
  for (size_t i = 0; i < order.size(); ++i) {
    Node* n = order[i];
    for (size_t netIndex : n->networks) {
      auto& network = m_networks[netIndex];
      if (n->missingNeighbor)
        network.partial = true;
      switch (n->type) {
        case PowerNodeType::Output: network.outputs.append(n->id); break;
        case PowerNodeType::Battery: network.batteries.append(n->id); break;
        case PowerNodeType::Input: network.inputs.append(n->id); break;
        default: network.others.append(n->id); break;
      }
    }
  }

  m_signature = topologySignature();
  m_dirty = false;
}

void PowerGrid::settle(Network& network, double elapsed) {
  // Energy that really flowed in the past interval: generation minus what
  // the consumers took.  A surplus charges the batteries, a deficit was
  // covered by them.  Unused allocation is not lost: it is simply not
  // consumed.  Generation beyond battery space is wasted, as in FU.
  double net = network.supply * elapsed - network.consumed;

  List<Node*> batteries;
  for (auto id : network.batteries) {
    if (auto n = node(id))
      batteries.append(n);
  }

  if (net > PowerEpsilon) {
    // Charge: lower chargeOrder first, inside a group even water filling.
    sort(batteries, [](Node const* a, Node const* b) {
        return a->chargeOrder != b->chargeOrder ? a->chargeOrder < b->chargeOrder : a->id < b->id;
      });
    size_t start = 0;
    while (start < batteries.size() && net > PowerEpsilon) {
      size_t end = start;
      while (end < batteries.size() && batteries[end]->chargeOrder == batteries[start]->chargeOrder)
        ++end;
      for (int pass = 0; pass < 8 && net > PowerEpsilon; ++pass) {
        size_t withSpace = 0;
        for (size_t i = start; i < end; ++i) {
          if (batteries[i]->stored < batteries[i]->capacity - PowerEpsilon)
            ++withSpace;
        }
        if (withSpace == 0)
          break;
        double share = net / withSpace;
        for (size_t i = start; i < end; ++i) {
          Node* b = batteries[i];
          double space = b->capacity - b->stored;
          if (space <= PowerEpsilon)
            continue;
          double add = min(share, space);
          b->stored += add;
          net -= add;
        }
      }
      start = end;
    }
  } else if (net < -PowerEpsilon) {
    // Discharge proportionally to the stored energy.
    double deficit = -net;
    double total = 0.0;
    for (auto b : batteries)
      total += b->stored;
    if (total > PowerEpsilon) {
      double fraction = min(1.0, deficit / total);
      for (auto b : batteries)
        b->stored = max(0.0, b->stored - b->stored * fraction);
    }
  }

  network.consumed = 0.0;
}

void PowerGrid::allocate(Network& network, double now, double interval) {
  network.interval = interval;
  network.supply = 0.0;
  for (auto id : network.outputs) {
    if (auto n = node(id))
      network.supply += n->supply;
  }
  network.supplyEnergy = network.supply * interval;

  network.batteryEnergy = 0.0;
  for (auto id : network.batteries) {
    if (auto n = node(id)) {
      double out = n->stored;
      if (m_config.batteryDischargeLimit)
        out = min(out, *m_config.batteryDischargeLimit * n->capacity * interval);
      network.batteryEnergy += out;
    }
  }
  network.available = network.supplyEnergy + network.batteryEnergy;
  network.consumed = 0.0;

  // Allocation order: class (life first), manual order, entity id.
  sort(network.inputs, [this](EntityId a, EntityId b) {
      auto na = node(a);
      auto nb = node(b);
      if (na->classIndex != nb->classIndex)
        return na->classIndex < nb->classIndex;
      if (na->order != nb->order)
        return na->order < nb->order;
      return a < b;
    });

  auto& history = m_history[network.id];
  bool graceful = network.partial && history.lastFullSolve >= 0.0 && now - history.lastFullSolve <= m_config.partialGrace;

  double remaining = network.available;
  network.demand = 0.0;
  network.granted = 0.0;
  network.deficit = 0.0;
  Maybe<size_t> restoredClass;

  for (auto id : network.inputs) {
    Node& c = *node(id);
    double demand = demandWatts(c);
    c.lastDemand = demand;
    network.demand += demand;
    double need = demand * interval * (1.0 + m_config.batchMargin);
    if (demand > PowerEpsilon)
      need = max(need, c.maxRequest);
    c.need = need;

    if (network.partial) {
      // Not fully loaded: keep the last allocation for the grace period.
      c.budget = graceful && c.powered ? c.lastGrant : 0.0;
      if (!graceful)
        c.powered = c.need <= PowerEpsilon;
      continue;
    }

    if (need <= PowerEpsilon) {
      c.powered = true;
      c.eligibleSince.reset();
      c.budget = 0.0;
      c.lastGrant = 0.0;
      c.shedDeficit = 0.0;
      continue;
    }

    bool grant = false;
    if (c.history.empty() && c.powered) {
      // A new consumer is never shed on its isn_requiredPower seed alone
      // (FU machines start immediately): it reserves what is left, up to
      // the seed, and is judged by its real demand from the next interval.
      need = min(need, max(0.0, remaining));
      c.need = need;
      grant = true;
    } else if (c.powered) {
      if (need <= remaining + PowerEpsilon) {
        grant = true;
      } else {
        // Shedding is immediate.
        c.powered = false;
        c.eligibleSince.reset();
        c.shedDeficit = (need - remaining) / interval;
      }
    } else {
      // Hysteresis: come back only with a margin that lasted restoreDelay,
      // and only one class per solve (staged restore).
      if (need * (1.0 + m_config.restoreMargin) <= remaining + PowerEpsilon) {
        if (!c.eligibleSince)
          c.eligibleSince = now;
        bool ready = now - *c.eligibleSince >= m_config.restoreDelay - PowerEpsilon;
        if (ready && (!restoredClass || *restoredClass == c.classIndex)) {
          grant = true;
          c.powered = true;
          c.eligibleSince.reset();
          restoredClass = c.classIndex;
        }
      } else {
        c.eligibleSince.reset();
        c.shedDeficit = (need - remaining) / interval;
      }
    }

    if (grant) {
      c.budget = need;
      c.lastGrant = need;
      c.shedDeficit = 0.0;
      remaining -= need;
      network.granted += need;
    } else {
      c.budget = 0.0;
      c.lastGrant = 0.0;
      network.deficit += demand;
    }
  }

  network.pool = network.partial ? (graceful ? max(0.0, remaining) : 0.0) : max(0.0, remaining);
  if (!network.partial)
    history.lastFullSolve = now;
}

void PowerGrid::classify(Network& network) {
  if (network.partial) {
    network.state = PowerNetworkState::Partial;
    return;
  }
  size_t shed = 0;
  size_t poweredWithNeed = 0;
  double needTotal = 0.0;
  for (auto id : network.inputs) {
    auto const& c = *node(id);
    if (c.need <= PowerEpsilon)
      continue;
    if (c.powered) {
      ++poweredWithNeed;
      needTotal += c.need;
    } else {
      ++shed;
    }
  }
  if (shed > 0)
    network.state = poweredWithNeed == 0 ? PowerNetworkState::Blackout : PowerNetworkState::Brownout;
  else if (needTotal > network.supplyEnergy + PowerEpsilon)
    network.state = PowerNetworkState::OnBattery;
  else
    network.state = PowerNetworkState::Ok;
}

void PowerGrid::recordState(Network const& network, double now) {
  auto& history = m_history[network.id];
  history.seen = true;
  if (history.since < 0.0)
    history.since = now;
  if (history.state && *history.state == network.state)
    return;
  size_t shed = 0;
  for (auto id : network.inputs) {
    if (!node(id)->powered)
      ++shed;
  }
  if (history.state || network.state != PowerNetworkState::Ok) {
    history.events.append({now, network.state, network.deficit, shed});
    while (history.events.size() > m_config.eventLogSize)
      history.events.takeFirst();
  }
  history.state = network.state;
}

void PowerGrid::solve(double now, double elapsed) {
  m_now = now;
  elapsed = max(0.0, elapsed);

  // 1. Settle the interval that just ended, on the networks it ran on.
  for (auto& network : m_networks) {
    if (elapsed > PowerEpsilon) {
      // Long run averages: the state classified for this interval and the
      // energy the consumers really took during it.
      if (auto history = m_history.ptr(network.id)) {
        history->drawJoules += network.consumed;
        history->drawSeconds += elapsed;
        if (network.state != PowerNetworkState::Partial) {
          history->trackedSeconds += elapsed;
          if (network.state == PowerNetworkState::Ok || network.state == PowerNetworkState::OnBattery)
            history->upSeconds += elapsed;
        }
      }
    }
    settle(network, elapsed);
  }

  // 2. Close the demand sample of every consumer.
  for (auto& p : m_nodes) {
    auto& n = p.second;
    if (n.type != PowerNodeType::Input)
      continue;
    // A consumer registered during this interval keeps an empty history
    // (demand = isn_requiredPower) until it has lived one full interval.
    bool fullInterval = n.registeredAt <= now - elapsed + PowerEpsilon;
    if (elapsed > PowerEpsilon && (fullInterval || !n.history.empty() || n.requested > 0.0)) {
      n.history.append({n.requested, elapsed, n.maxRequest});
      double seconds = 0.0;
      for (auto const& s : n.history)
        seconds += s.seconds;
      while (n.history.size() > 1 && seconds - n.history.first().seconds >= m_config.demandWindow) {
        seconds -= n.history.first().seconds;
        n.history.takeFirst();
      }
      n.maxRequest = 0.0;
      for (auto const& s : n.history)
        n.maxRequest = max(n.maxRequest, s.maxRequest);
    }
    n.requested = 0.0;
  }

  // 3. Topology
  if (m_dirty)
    rebuildNetworks();

  // 4. Allocate the next interval.  Its length is assumed equal to the
  // one that just ended (the step frequency is fixed by fidelity).
  double interval = elapsed > PowerEpsilon ? elapsed : m_lastInterval;
  m_lastInterval = interval;
  for (auto& p : m_history)
    p.second.seen = false;
  for (auto& network : m_networks) {
    allocate(network, now, interval);
    classify(network);
    recordState(network, now);
  }
  // Forget the history of networks that no longer exist.
  eraseWhere(m_history, [](auto const& p) { return !p.second.seen; });
}

double PowerGrid::now() const {
  return m_now;
}

bool PowerGrid::isPowered(EntityId entityId) const {
  if (auto n = node(entityId))
    return n->type != PowerNodeType::Input || n->powered;
  return false;
}

Maybe<PowerNetworkState> PowerGrid::networkState(EntityId entityId) const {
  if (auto n = node(entityId)) {
    if (auto network = primaryNetwork(*n))
      return network->state;
  }
  return {};
}

size_t PowerGrid::networkCount() const {
  return m_networks.size();
}

size_t PowerGrid::topologyRebuilds() const {
  return m_rebuilds;
}

Json PowerGrid::nodeSummary(Node const& n) const {
  JsonObject summary{
    {"entityId", n.id},
    {"object", n.objectName},
    {"type", PowerNodeTypeNames.getRight(n.type)},
    {"position", jsonFromVec2I(n.position)}
  };
  if (n.type == PowerNodeType::Input) {
    summary["class"] = m_config.classes.at(n.classIndex);
    summary["order"] = n.order;
    summary["demand"] = n.lastDemand;
    summary["powered"] = n.powered;
    if (!n.powered)
      summary["missing"] = n.shedDeficit;
  } else if (n.type == PowerNodeType::Output) {
    summary["supply"] = n.supply;
    JsonObject fuel;
    for (auto const& f : n.fuel)
      fuel[f.first] = f.second;
    summary["fuel"] = std::move(fuel);
  } else if (n.type == PowerNodeType::Battery) {
    summary["stored"] = n.stored;
    summary["capacity"] = n.capacity;
    summary["chargeOrder"] = n.chargeOrder;
  } else {
    summary["conductive"] = n.conductive;
  }
  return summary;
}

Json PowerGrid::networkInfo(EntityId entityId) const {
  auto n = node(entityId);
  if (!n)
    return Json();
  auto network = primaryNetwork(*n);
  if (!network)
    return Json();

  double stored = 0.0;
  double capacity = 0.0;
  JsonArray batteries;
  for (auto id : network->batteries) {
    auto const& b = *node(id);
    stored += b.stored;
    capacity += b.capacity;
    batteries.append(nodeSummary(b));
  }

  JsonArray generators;
  StringMap<uint64_t> fuel;
  StringMap<double> fuelRate;
  for (auto id : network->outputs) {
    auto const& g = *node(id);
    generators.append(nodeSummary(g));
    // Each generator counts fuel from its registration on: its burn rate is
    // its count over that time (only after a minute, earlier it is noise).
    double lived = m_now - g.registeredAt;
    for (auto const& f : g.fuel) {
      fuel[f.first] += f.second;
      if (lived >= 60.0)
        fuelRate[f.first] += (double)f.second * 60.0 / lived;
    }
  }
  JsonObject fuelJson;
  for (auto const& f : fuel)
    fuelJson[f.first] = f.second;
  JsonObject fuelRateJson;
  for (auto const& f : fuelRate)
    fuelRateJson[f.first] = f.second;

  // "What goes first": reverse allocation order.  A consumer stays on while
  // the deficit is below the demand of everything shed before it.
  JsonArray consumers;
  double before = 0.0;
  for (auto it = network->inputs.rbegin(); it != network->inputs.rend(); ++it) {
    auto const& c = *node(*it);
    auto summary = nodeSummary(c).toObject();
    summary["shedAfterDeficit"] = before;
    before += c.lastDemand;
    consumers.append(std::move(summary));
  }

  JsonArray others;
  for (auto id : network->others)
    others.append(nodeSummary(*node(id)));

  JsonArray events;
  Json since, averageDraw, uptime;
  double trackedSeconds = 0.0;
  if (auto history = m_history.ptr(network->id)) {
    if (history->since >= 0.0)
      since = history->since;
    if (history->drawSeconds > PowerEpsilon)
      averageDraw = history->drawJoules / history->drawSeconds;
    trackedSeconds = history->trackedSeconds;
    if (history->trackedSeconds > PowerEpsilon)
      uptime = history->upSeconds / history->trackedSeconds;
    for (auto const& e : history->events)
      events.append(JsonObject{
          {"time", e.time},
          {"state", PowerNetworkStateNames.getRight(e.state)},
          {"deficit", e.deficit},
          {"shed", e.shed}
        });
  }

  Json runway;
  double drain = network->demand - network->supply;
  if (drain > PowerEpsilon && stored > PowerEpsilon)
    runway = stored / drain;

  return JsonObject{
    {"now", m_now},
    {"network", jsonFromVec2I(network->id)},
    {"state", PowerNetworkStateNames.getRight(network->state)},
    {"partial", network->partial},
    {"since", since},
    {"averageDraw", averageDraw},
    {"uptime", uptime},
    {"trackedSeconds", trackedSeconds},
    {"fuelPerMinute", std::move(fuelRateJson)},
    {"interval", network->interval},
    {"supply", network->supply},
    {"demand", network->demand},
    {"allocated", network->interval > PowerEpsilon ? network->granted / network->interval : 0.0},
    {"deficit", network->deficit},
    {"batteryStored", stored},
    {"batteryCapacity", capacity},
    {"batteryRunwaySeconds", runway},
    {"generators", std::move(generators)},
    {"batteries", std::move(batteries)},
    {"consumers", std::move(consumers)},
    {"others", std::move(others)},
    {"events", std::move(events)},
    {"fuel", std::move(fuelJson)},
    {"classes", jsonFromStringList(m_config.classes)}
  };
}

Json PowerGrid::networks() const {
  JsonArray list;
  for (auto const& network : m_networks) {
    double stored = 0.0;
    for (auto id : network.batteries)
      stored += node(id)->stored;
    list.append(JsonObject{
        {"network", jsonFromVec2I(network.id)},
        {"state", PowerNetworkStateNames.getRight(network.state)},
        {"supply", network.supply},
        {"demand", network.demand},
        {"batteryStored", stored},
        {"nodes", network.outputs.size() + network.batteries.size() + network.inputs.size() + network.others.size()},
        {"anyNode", !network.outputs.empty() ? network.outputs[0]
                    : !network.inputs.empty() ? network.inputs[0]
                    : !network.batteries.empty() ? network.batteries[0]
                    : !network.others.empty() ? network.others[0] : NullEntityId}
      });
  }
  return list;
}

Json PowerGrid::stats() const {
  return JsonObject{
    {"enabled", m_config.enabled},
    {"now", m_now},
    {"nodes", m_nodes.size()},
    {"networks", m_networks.size()},
    {"topologyRebuilds", m_rebuilds}
  };
}

}
