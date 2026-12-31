#include "StarFluidGrid.hpp"
#include "StarJsonExtra.hpp"
#include "StarLogging.hpp"

// sb2: F19 native fluid networks, see StarFluidGrid.hpp

namespace Star {

EnumMap<FluidNodeType> const FluidNodeTypeNames{
  {FluidNodeType::Pipe, "pipe"},
  {FluidNodeType::Tank, "tank"},
  {FluidNodeType::Port, "port"}
};

EnumMap<FluidNodeState> const FluidNodeStateNames{
  {FluidNodeState::Connected, "connected"},
  {FluidNodeState::Pending, "pending"},
  {FluidNodeState::Isolated, "isolated"},
  {FluidNodeState::OverLimit, "over_limit"}
};

static double const FluidEpsilon = 1e-6;

static bool tileLess(Vec2I const& a, Vec2I const& b) {
  if (a[0] != b[0])
    return a[0] < b[0];
  return a[1] < b[1];
}

FluidGridConfig FluidGridConfig::fromJson(Json const& json) {
  FluidGridConfig config;
  if (json.isNull())
    return config;
  if (!json.isType(Json::Type::Object))
    throw FluidGridException("sb2 fluid grid config is not an object");

  auto schema = json.optInt("schema_version").value(1);
  if (schema != 1)
    throw FluidGridException::format("sb2 fluid grid config has unknown schema_version {}, fluid grid disabled", schema);

  config.enabled = json.getBool("enabled", config.enabled);
  if (auto tiers = json.opt("tier_rates")) {
    if (!tiers->isNull()) {
      config.tierRates.clear();
      for (auto const& rate : tiers->iterateArray()) {
        double r = rate.toDouble();
        if (!(r > 0.0))
          throw FluidGridException::format("sb2 fluid grid tier_rates must be positive, got {}", r);
        config.tierRates.append(r);
      }
    }
  }
  if (config.tierRates.empty())
    throw FluidGridException("sb2 fluid grid config has an empty tier_rates list");
  config.directRate = json.getDouble("direct_rate", config.directRate);
  if (!(config.directRate > 0.0))
    throw FluidGridException("sb2 fluid grid direct_rate must be positive");
  config.pipeVolume = json.getDouble("pipe_volume", config.pipeVolume);
  if (config.pipeVolume < 0.0)
    throw FluidGridException("sb2 fluid grid pipe_volume must not be negative");
  config.maxPipesPerNetwork = json.getUInt("max_pipes_per_network", config.maxPipesPerNetwork);
  config.maxNetworksPerWorld = json.getUInt("max_networks_per_world", config.maxNetworksPerWorld);
  if (config.maxPipesPerNetwork == 0 || config.maxNetworksPerWorld == 0)
    throw FluidGridException("sb2 fluid grid limits must be at least 1");
  config.syncFraction = max(0.0, json.getDouble("sync_fraction", config.syncFraction));
  return config;
}

double FluidGridConfig::tierRate(int tier) const {
  size_t index = (size_t)clamp<int>(tier, 1, (int)tierRates.size()) - 1;
  return tierRates.at(index);
}

FluidGrid::FluidGrid(FluidGridConfig config) : m_config(std::move(config)) {}

FluidGridConfig const& FluidGrid::config() const {
  return m_config;
}

bool FluidGrid::enabled() const {
  return m_config.enabled;
}

void FluidGrid::setWrapWidth(unsigned width) {
  m_wrapWidth = width;
}

void FluidGrid::setLoadedCheck(function<bool(Vec2I const&)> loaded) {
  m_loaded = std::move(loaded);
}

Vec2I FluidGrid::wrap(Vec2I tile) const {
  if (m_wrapWidth > 0)
    tile[0] = pmod<int>(tile[0], (int)m_wrapWidth);
  return tile;
}

FluidGrid::Node* FluidGrid::node(EntityId entityId) {
  return m_nodes.ptr(entityId);
}

FluidGrid::Node const* FluidGrid::node(EntityId entityId) const {
  return m_nodes.ptr(entityId);
}

FluidGrid::Network* FluidGrid::network(Node const& n) {
  return n.network < m_networks.size() ? &m_networks[n.network] : nullptr;
}

FluidGrid::Network const* FluidGrid::network(Node const& n) const {
  return n.network < m_networks.size() ? &m_networks[n.network] : nullptr;
}

double FluidGrid::share(Node const& n) const {
  if (auto net = network(n)) {
    if (net->volume <= FluidEpsilon || n.volume <= 0.0)
      return 0.0;
    return net->content * n.volume / net->volume;
  }
  return n.content;
}

String FluidGrid::shareFluid(Node const& n) const {
  if (auto net = network(n))
    return net->content > FluidEpsilon && n.volume > 0.0 ? net->fluid : String();
  return n.content > FluidEpsilon ? n.fluid : String();
}

void FluidGrid::addNode(EntityId entityId, FluidNodeRegistration const& registration) {
  if (registration.spaces.empty())
    throw FluidGridException::format("sb2 fluid node {} ('{}') has no occupied tiles", entityId, registration.objectName);

  // Re-registration keeps what the node holds now.
  Maybe<pair<String, double>> previous = removeNode(entityId);

  Node n;
  n.id = entityId;
  n.type = registration.type;
  n.objectName = registration.objectName;
  n.tier = registration.tier;
  n.conductive = registration.conductive;
  n.persist = registration.persist;
  if (n.type == FluidNodeType::Pipe) {
    n.volume = m_config.pipeVolume;
    n.rate = registration.rate ? max(0.0, *registration.rate) : m_config.tierRate(registration.tier);
  } else if (n.type == FluidNodeType::Tank) {
    n.volume = max(0.0, registration.capacity);
  }

  for (auto const& space : registration.spaces)
    n.spaces.append(wrap(space));
  n.position = n.spaces.first();
  for (auto const& space : n.spaces) {
    if (tileLess(space, n.position))
      n.position = space;
  }

  String fluid = previous ? previous->first : registration.fluid;
  double content = previous ? previous->second : registration.content;
  content = clamp(content, 0.0, n.volume);
  if (content > FluidEpsilon && !fluid.empty()) {
    n.fluid = fluid;
    n.content = content;
  }
  n.syncedFluid = n.fluid;
  n.syncedContent = n.content;
  n.state = n.conductive ? FluidNodeState::Pending : FluidNodeState::Isolated;

  for (auto const& space : n.spaces)
    m_tiles[space] = entityId;
  m_nodes[entityId] = std::move(n);
  m_dirty = true;
}

Maybe<pair<String, double>> FluidGrid::removeNode(EntityId entityId) {
  auto n = node(entityId);
  if (!n)
    return {};

  double content = share(*n);
  String fluid = shareFluid(*n);

  if (auto net = network(*n)) {
    net->content = max(0.0, net->content - content);
    net->volume = max(0.0, net->volume - n->volume);
    if (net->volume <= FluidEpsilon)
      net->content = 0.0;
    net->nodes.remove(entityId);
    net->persisting.remove(entityId);
    if (n->type == FluidNodeType::Pipe)
      --net->pipes;
    else if (n->type == FluidNodeType::Tank)
      --net->tanks;
    else
      --net->ports;
    net->changed = true;
  }

  for (auto const& space : n->spaces) {
    if (auto mapped = m_tiles.ptr(space)) {
      if (*mapped == entityId)
        m_tiles.remove(space);
    }
  }
  m_nodes.remove(entityId);
  m_dirty = true;
  return make_pair(fluid, content);
}

bool FluidGrid::hasNode(EntityId entityId) const {
  return m_nodes.contains(entityId);
}

List<EntityId> FluidGrid::nodeIds() const {
  return m_nodes.keys();
}

Maybe<EntityId> FluidGrid::nodeAt(Vec2I const& tile) const {
  return m_tiles.maybe(wrap(tile));
}

void FluidGrid::setConductive(EntityId entityId, bool conductive) {
  if (auto n = node(entityId)) {
    if (n->conductive != conductive) {
      n->conductive = conductive;
      m_dirty = true;
    }
  }
}

void FluidGrid::setRefusal(Node& n, String const& reason, String const& fluid, String const& networkFluid) {
  n.refused = true;
  n.refusalReason = reason;
  n.refusalFluid = fluid;
  n.refusalNetworkFluid = networkFluid;
}

Json FluidGrid::refusalJson(Node const& n) const {
  if (!n.refused)
    return Json();
  JsonObject result{{"reason", n.refusalReason}};
  if (!n.refusalFluid.empty())
    result["fluid"] = n.refusalFluid;
  if (!n.refusalNetworkFluid.empty())
    result["networkFluid"] = n.refusalNetworkFluid;
  return result;
}

Maybe<String> FluidGrid::notConnectedReason(Node const& n) const {
  if (network(n))
    return {};
  if (n.state == FluidNodeState::Isolated)
    return String("isolated");
  if (n.state == FluidNodeState::OverLimit)
    return String("over_limit");
  return String("pending");
}

Maybe<String> FluidGrid::pushRefusal(EntityId entityId, String const& fluid) const {
  auto n = node(entityId);
  if (!n)
    return String("not_registered");
  if (auto reason = notConnectedReason(*n))
    return reason;
  auto net = network(*n);
  if (fluid.empty())
    return String("no_fluid");
  if (net->content > FluidEpsilon && net->fluid != fluid)
    return String("fluid_mismatch");
  if (net->volume <= FluidEpsilon)
    return String("no_storage");
  if (net->volume - net->content <= FluidEpsilon)
    return String("full");
  if (net->inBudget <= FluidEpsilon)
    return String("throughput");
  return {};
}

double FluidGrid::push(EntityId entityId, String const& fluid, double amount) {
  auto n = node(entityId);
  if (!n || !(amount > 0.0))
    return 0.0;
  if (auto reason = pushRefusal(entityId, fluid)) {
    auto net = network(*n);
    setRefusal(*n, *reason, fluid, net && net->content > FluidEpsilon ? net->fluid : String());
    return 0.0;
  }
  auto net = network(*n);
  double accepted = min(amount, min(net->volume - net->content, net->inBudget));
  net->content = min(net->volume, net->content + accepted);
  net->fluid = fluid;
  net->inBudget -= accepted;
  net->inMoved += accepted;
  net->changed = true;
  n->refused = false;
  return accepted;
}

pair<String, double> FluidGrid::pull(EntityId entityId, double amount, Maybe<String> const& fluid) {
  auto n = node(entityId);
  if (!n || !(amount > 0.0))
    return {String(), 0.0};
  auto net = network(*n);
  Maybe<String> reason = notConnectedReason(*n);
  if (!reason) {
    if (net->content <= FluidEpsilon)
      reason = String("empty");
    else if (fluid && !fluid->empty() && *fluid != net->fluid)
      reason = String("fluid_mismatch");
    else if (net->outBudget <= FluidEpsilon)
      reason = String("throughput");
  }
  if (reason) {
    setRefusal(*n, *reason, fluid.value(), net && net->content > FluidEpsilon ? net->fluid : String());
    return {String(), 0.0};
  }

  double taken = min(amount, min(net->content, net->outBudget));
  String taken_fluid = net->fluid;
  net->content -= taken;
  if (net->content <= FluidEpsilon)
    net->content = 0.0;
  net->outBudget -= taken;
  net->outMoved += taken;
  net->changed = true;
  n->refused = false;
  return {taken_fluid, taken};
}

Json FluidGrid::lastRefusal(EntityId entityId) const {
  if (auto n = node(entityId))
    return refusalJson(*n);
  return Json();
}

Maybe<pair<String, double>> FluidGrid::nodeContent(EntityId entityId) const {
  if (auto n = node(entityId))
    return make_pair(shareFluid(*n), share(*n));
  return {};
}

Maybe<FluidNodeState> FluidGrid::nodeState(EntityId entityId) const {
  if (auto n = node(entityId))
    return n->state;
  return {};
}

void FluidGrid::materialize() {
  for (auto& p : m_nodes) {
    auto& n = p.second;
    if (network(n)) {
      n.content = share(n);
      n.fluid = shareFluid(n);
      if (n.content <= FluidEpsilon) {
        n.content = 0.0;
        n.fluid = String();
      }
    }
  }
}

void FluidGrid::rebuild() {
  ++m_rebuilds;
  materialize();
  m_networks.clear();
  m_hasConflicts = false;

  List<Node*> order;
  for (auto& p : m_nodes) {
    auto& n = p.second;
    n.network = NPos;
    n.conflict = Json();
    n.limit = String();
    n.state = n.conductive ? FluidNodeState::Pending : FluidNodeState::Isolated;
    if (n.conductive)
      order.append(&n);
  }
  // Deterministic: by position, then entity id.  The seed of a network is
  // its smallest node, so the network id is stable while the seed stays.
  sort(order, [](Node const* a, Node const* b) {
      if (a->position != b->position)
        return tileLess(a->position, b->position);
      return a->id < b->id;
    });

  static Vec2I const Directions[4] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};

  for (auto seed : order) {
    if (seed->state != FluidNodeState::Pending)
      continue;

    size_t index = m_networks.size();
    Network net;
    net.id = seed->position;
    String fluid = seed->content > FluidEpsilon ? seed->fluid : String();
    HashSet<Vec2I> unloaded;

    List<Node*> members;
    Deque<Node*> queue;
    auto join = [&](Node* n) {
      n->state = FluidNodeState::Connected;
      n->network = index;
      if (n->type == FluidNodeType::Pipe)
        ++net.pipes;
      members.append(n);
      queue.append(n);
    };
    join(seed);

    while (!queue.empty()) {
      Node* n = queue.takeFirst();
      for (auto const& space : n->spaces) {
        for (auto const& dir : Directions) {
          Vec2I tile = wrap(space + dir);
          auto other = m_tiles.ptr(tile);
          if (!other) {
            if (m_loaded && !m_loaded(tile))
              unloaded.add(tile);
            continue;
          }
          if (*other == n->id)
            continue;
          Node& o = m_nodes.get(*other);
          if (o.state != FluidNodeState::Pending)
            continue; // already in a network, isolated or over the limit

          String otherFluid = o.content > FluidEpsilon ? o.fluid : String();
          if (!otherFluid.empty() && !fluid.empty() && otherFluid != fluid) {
            // One fluid per network: the neighbour stays out and both sides
            // say why ("pipe holds water, tank holds methane").
            Json conflict = JsonObject{{"at", jsonFromVec2I(o.position)}, {"fluid", fluid}, {"other", otherFluid}};
            n->conflict = conflict;
            o.conflict = JsonObject{{"at", jsonFromVec2I(n->position)}, {"fluid", otherFluid}, {"other", fluid}};
            net.conflicts.append(conflict);
            m_hasConflicts = true;
            continue;
          }
          if (o.type == FluidNodeType::Pipe && net.pipes >= m_config.maxPipesPerNetwork) {
            o.state = FluidNodeState::OverLimit;
            o.limit = "pipes_per_network";
            continue;
          }
          if (!otherFluid.empty())
            fluid = otherFluid;
          join(&o);
        }
      }
    }

    if (m_networks.size() >= m_config.maxNetworksPerWorld) {
      for (auto n : members) {
        n->state = FluidNodeState::OverLimit;
        n->limit = "networks_per_world";
        n->network = NPos;
      }
      continue;
    }

    net.fluid = fluid;
    for (auto n : members) {
      net.nodes.append(n->id);
      if (n->persist && n->volume > 0.0)
        net.persisting.append(n->id);
      net.volume += n->volume;
      net.content += n->content;
      if (n->type == FluidNodeType::Tank)
        ++net.tanks;
      else if (n->type == FluidNodeType::Port)
        ++net.ports;
      if (n->type == FluidNodeType::Pipe) {
        net.rate = net.minTier ? min(net.rate, n->rate) : n->rate;
        net.minTier = net.minTier ? min(*net.minTier, n->tier) : n->tier;
      }
    }
    if (!net.minTier)
      net.rate = m_config.directRate;
    net.content = min(net.content, net.volume);
    if (net.content <= FluidEpsilon) {
      net.content = 0.0;
      net.fluid = String();
    }
    net.inBudget = net.outBudget = net.rate * m_lastInterval;
    net.unloadedEdges = unloaded.values();
    net.partial = !net.unloadedEdges.empty();
    net.changed = true; // shares moved: write back
    m_networks.append(std::move(net));
  }
}

void FluidGrid::update(double elapsed) {
  elapsed = max(elapsed, 0.001);
  m_lastInterval = elapsed;
  if (m_dirty) {
    m_dirty = false;
    rebuild();
  }

  for (auto& net : m_networks) {
    net.inRate = net.inMoved / elapsed;
    net.outRate = net.outMoved / elapsed;
    net.inMoved = net.outMoved = 0.0;
    net.inBudget = net.outBudget = net.rate * elapsed;

    if (net.content <= FluidEpsilon) {
      net.content = 0.0;
      if (!net.fluid.empty()) {
        net.fluid = String();
        net.changed = true;
        // An emptied network may now join a neighbour it was blocked from.
        if (m_hasConflicts)
          m_dirty = true;
      }
    }

    if (net.partial && m_loaded) {
      net.unloadedEdges.filter([this](Vec2I const& tile) { return !m_loaded(tile); });
      net.partial = !net.unloadedEdges.empty();
    }
  }
}

List<FluidNodeSync> FluidGrid::takeSyncs() {
  List<FluidNodeSync> syncs;
  for (auto& net : m_networks) {
    if (!net.changed)
      continue;
    net.changed = false;
    for (auto id : net.persisting) {
      auto& n = m_nodes.get(id);
      double content = share(n);
      String fluid = shareFluid(n);
      if (fluid != n.syncedFluid || std::fabs(content - n.syncedContent) >= m_config.syncFraction * n.volume) {
        n.syncedFluid = fluid;
        n.syncedContent = content;
        syncs.append({id, fluid, content});
      }
    }
  }
  return syncs;
}

void FluidGrid::markSynced(EntityId entityId) {
  if (auto n = node(entityId)) {
    n->syncedContent = share(*n);
    n->syncedFluid = shareFluid(*n);
  }
}

String FluidGrid::networkState(Network const& net) const {
  if (net.partial)
    return "partial";
  if (net.content <= FluidEpsilon)
    return "empty";
  if (net.volume - net.content <= FluidEpsilon)
    return "full";
  return "ok";
}

Json FluidGrid::networkSummary(Network const& net) const {
  JsonObject summary{
    {"network", jsonFromVec2I(net.id)},
    {"state", networkState(net)},
    {"fluid", net.fluid.empty() ? Json() : Json(net.fluid)},
    {"content", net.content},
    {"volume", net.volume},
    {"pressure", net.volume > FluidEpsilon ? net.content / net.volume : 0.0},
    {"rate", net.rate},
    {"tier", net.minTier ? Json(*net.minTier) : Json()},
    {"inRate", net.inRate},
    {"outRate", net.outRate},
    {"nodes", net.nodes.size()},
    {"pipes", net.pipes},
    {"tanks", net.tanks},
    {"ports", net.ports},
    {"partial", net.partial},
    {"conflicts", net.conflicts}
  };
  return summary;
}

Json FluidGrid::networkInfo(EntityId entityId) const {
  auto n = node(entityId);
  if (!n)
    return Json();
  JsonObject nodeJson{
    {"entityId", n->id},
    {"object", n->objectName},
    {"type", FluidNodeTypeNames.getRight(n->type)},
    {"state", FluidNodeStateNames.getRight(n->state)},
    {"position", jsonFromVec2I(n->position)},
    {"volume", n->volume},
    {"content", share(*n)},
    {"fluid", shareFluid(*n).empty() ? Json() : Json(shareFluid(*n))}
  };
  if (n->type == FluidNodeType::Pipe) {
    nodeJson["tier"] = n->tier;
    nodeJson["rate"] = n->rate;
  }
  if (!n->conflict.isNull())
    nodeJson["conflict"] = n->conflict;
  if (!n->limit.empty())
    nodeJson["limit"] = n->limit;
  if (n->refused)
    nodeJson["lastRefusal"] = refusalJson(*n);

  if (auto net = network(*n)) {
    auto summary = networkSummary(*net).toObject();
    summary["node"] = std::move(nodeJson);
    return summary;
  }
  return JsonObject{{"network", Json()}, {"state", FluidNodeStateNames.getRight(n->state)}, {"node", std::move(nodeJson)}};
}

Json FluidGrid::networks() const {
  JsonArray result;
  for (auto const& net : m_networks)
    result.append(networkSummary(net));
  return result;
}

Json FluidGrid::stats() const {
  size_t pending = 0, isolated = 0, overLimit = 0;
  for (auto const& p : m_nodes) {
    if (p.second.state == FluidNodeState::Pending)
      ++pending;
    else if (p.second.state == FluidNodeState::Isolated)
      ++isolated;
    else if (p.second.state == FluidNodeState::OverLimit)
      ++overLimit;
  }
  return JsonObject{
    {"enabled", m_config.enabled},
    {"nodes", m_nodes.size()},
    {"networks", m_networks.size()},
    {"rebuilds", m_rebuilds},
    {"pending", pending},
    {"isolated", isolated},
    {"overLimit", overLimit},
    {"conflicts", m_hasConflicts}
  };
}

size_t FluidGrid::networkCount() const {
  return m_networks.size();
}

size_t FluidGrid::rebuilds() const {
  return m_rebuilds;
}

}
