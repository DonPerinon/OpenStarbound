#pragma once

// sb2: F19 native fluid networks (docs/power-grid-pipes.md section 6 in the
// sb2 mod repo).
//
// Pipes, tanks and ports are objects that register as nodes, either without
// a script (object parameter `sb2_fluid`) or from Lua (`fluidGrid.register`).
// Nodes that touch each other (4-neighbourhood of their occupied tiles) form
// a network.  A network holds one fluid, its volume is the sum of the node
// volumes and its pressure is content / volume (no per-segment gradients).
// Object scripts move fluid in and out with push / pull, limited by the
// free space, the content and the throughput of the weakest pipe tier.
//
// This class is pure bookkeeping (no World access) so it can be unit tested.
// The WorldServer registers nodes on object init, removes them on uninit,
// and calls update() once per `fluidUpdate` step.  The network graph is
// rebuilt only when a node was added, removed or switched (dirty flag), never
// periodically.

#include "StarJson.hpp"
#include "StarVector.hpp"
#include "StarGameTypes.hpp"
#include "StarBiMap.hpp"

namespace Star {

STAR_CLASS(FluidGrid);
STAR_EXCEPTION(FluidGridException, StarException);

enum class FluidNodeType : uint8_t {
  Pipe,  // scriptless segment, small volume, tier sets the throughput
  Tank,  // storage, volume = capacity
  Port   // device connection (pump, drain, container port), no volume
};
extern EnumMap<FluidNodeType> const FluidNodeTypeNames;

enum class FluidNodeState : uint8_t {
  Connected,  // member of a network
  Pending,    // registered, network built at the next update
  Isolated,   // switched off (valve closed), member of no network
  OverLimit   // network or world limit reached: placed but not connected
};
extern EnumMap<FluidNodeState> const FluidNodeStateNames;

struct FluidGridConfig {
  // Defaults: grid disabled, nothing changes for vanilla / FU.
  bool enabled = false;
  List<double> tierRates = {20.0, 80.0, 300.0}; // units per second, tier 1..n
  double directRate = 300.0;  // network without pipes (tank next to a port)
  double pipeVolume = 1.0;
  size_t maxPipesPerNetwork = 512;
  size_t maxNetworksPerWorld = 64;
  double syncFraction = 0.01; // write tank content back after this change (of capacity)

  // Reads `/configs/sb2_fluid.config` style JSON.  Missing keys keep the
  // defaults.  Throws FluidGridException on an unknown schema_version or
  // unusable values (no silent failures).
  static FluidGridConfig fromJson(Json const& json);

  double tierRate(int tier) const;
};

struct FluidNodeRegistration {
  FluidNodeType type = FluidNodeType::Pipe;
  String objectName;
  int tier = 1;              // pipes
  Maybe<double> rate;        // pipes: explicit throughput instead of the tier table
  double capacity = 0.0;     // tanks
  bool conductive = true;    // false = closed valve, joins no network
  bool persist = true;       // write content back while running (tanks)
  // Restored content (object parameter `sb2_fluid_state`)
  String fluid;
  double content = 0.0;
  // Occupied tiles in world coordinates (already x-wrapped)
  List<Vec2I> spaces;
};

struct FluidNodeSync {
  EntityId entityId;
  String fluid;
  double content;
};

class FluidGrid {
public:
  FluidGrid(FluidGridConfig config = {});

  FluidGridConfig const& config() const;
  bool enabled() const;

  // World geometry: width for x wrapping of the adjacency (0 = no wrap) and
  // a check whether a tile is loaded (for the `partial` flag).  Without the
  // check every tile counts as loaded.
  void setWrapWidth(unsigned width);
  void setLoadedCheck(function<bool(Vec2I const&)> loaded);

  // Node lifetime.  Adding an existing node re-registers it and keeps its
  // current content (clamped to the new volume).
  void addNode(EntityId entityId, FluidNodeRegistration const& registration);
  // Removes the node and returns what it held (its share of the network).
  // The network keeps the rest.
  Maybe<pair<String, double>> removeNode(EntityId entityId);
  bool hasNode(EntityId entityId) const;
  List<EntityId> nodeIds() const;
  Maybe<EntityId> nodeAt(Vec2I const& tile) const;
  void setConductive(EntityId entityId, bool conductive);

  // Live calls from object scripts, O(1).  push returns the accepted amount,
  // pull the fluid and the amount taken.  A refusal (0) leaves a readable
  // reason in lastRefusal().
  double push(EntityId entityId, String const& fluid, double amount);
  pair<String, double> pull(EntityId entityId, double amount, Maybe<String> const& fluid = {});
  // Reason code a push of `fluid` would be refused with right now, none if
  // it would be accepted (at least partly).
  Maybe<String> pushRefusal(EntityId entityId, String const& fluid) const;
  Json lastRefusal(EntityId entityId) const;

  // The node's own share: fluid, amount, volume.
  Maybe<pair<String, double>> nodeContent(EntityId entityId) const;
  Maybe<FluidNodeState> nodeState(EntityId entityId) const;

  // Balance step: rebuild if dirty, refresh throughput budgets and flow
  // rates, clear empty networks, collect tank write-backs.
  void update(double elapsed);
  // Persisting nodes whose content moved by >= syncFraction of their volume
  // (or changed fluid) since the last write back.
  List<FluidNodeSync> takeSyncs();
  // Marks the node's current content as written (after an explicit write
  // on uninit / destroy) so no duplicate sync follows.
  void markSynced(EntityId entityId);

  // Queries for monitors and world scripts
  Json networkInfo(EntityId entityId) const;
  Json networks() const;
  Json stats() const;
  size_t networkCount() const;
  size_t rebuilds() const;

private:
  struct Node {
    EntityId id = NullEntityId;
    FluidNodeType type = FluidNodeType::Pipe;
    String objectName;
    int tier = 1;
    double rate = 0.0;
    double volume = 0.0;
    bool conductive = true;
    bool persist = true;
    List<Vec2I> spaces;
    Vec2I position;

    // Materialized content: valid while the node is in no network, and
    // right after a rebuild.  Inside a network the share is derived from
    // the network (equal pressure everywhere).
    String fluid;
    double content = 0.0;

    size_t network = NPos;
    FluidNodeState state = FluidNodeState::Pending;
    Json conflict;     // {at, fluid, other}: a neighbour holds another fluid and was not joined
    String limit;      // OverLimit: "pipes_per_network" or "networks_per_world"
    // Last refused push / pull; the Json is built only when asked for, a
    // refusal costs no allocation beyond the strings.
    bool refused = false;
    String refusalReason;
    String refusalFluid;
    String refusalNetworkFluid;

    String syncedFluid;
    double syncedContent = 0.0;
  };

  struct Network {
    Vec2I id;
    List<EntityId> nodes;
    List<EntityId> persisting; // nodes written back while running (tanks)
    size_t pipes = 0;
    size_t tanks = 0;
    size_t ports = 0;
    double volume = 0.0;
    double content = 0.0;
    String fluid;
    double rate = 0.0;     // units per second through the network
    Maybe<int> minTier;
    double inBudget = 0.0;
    double outBudget = 0.0;
    double inMoved = 0.0;
    double outMoved = 0.0;
    double inRate = 0.0;
    double outRate = 0.0;
    bool partial = false;
    List<Vec2I> unloadedEdges;
    JsonArray conflicts;
    bool changed = false;
  };

  Node* node(EntityId entityId);
  Node const* node(EntityId entityId) const;
  Network* network(Node const& n);
  Network const* network(Node const& n) const;

  double share(Node const& n) const;
  String shareFluid(Node const& n) const;
  Vec2I wrap(Vec2I tile) const;
  void materialize();
  void rebuild();
  void setRefusal(Node& n, String const& reason, String const& fluid, String const& networkFluid);
  Json refusalJson(Node const& n) const;
  Maybe<String> notConnectedReason(Node const& n) const;
  Json networkSummary(Network const& network) const;
  String networkState(Network const& network) const;

  FluidGridConfig m_config;
  HashMap<EntityId, Node> m_nodes;
  HashMap<Vec2I, EntityId> m_tiles;
  List<Network> m_networks;
  unsigned m_wrapWidth = 0;
  function<bool(Vec2I const&)> m_loaded;
  bool m_dirty = true;
  bool m_hasConflicts = false;
  size_t m_rebuilds = 0;
  double m_lastInterval = 0.5;
};

}
