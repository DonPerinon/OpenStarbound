#pragma once

// sb2: F17 native power grid (docs/power-grid-pipes.md in the sb2 mod repo).
//
// The grid replaces the per-object Lua flood fill of Frackin' Universe
// `/scripts/fupower.lua` with one graph per world.  FU objects keep calling
// the same `power.*` Lua functions; a shim appended to `fupower.lua` by the
// sb2 mod forwards them to the `powerGrid` Lua table, which talks to this
// class.  Without the shim (or with `enabled: false`) nothing registers and
// the FU code runs unchanged.
//
// This class is pure bookkeeping (no World access) so it can be unit tested:
// the WorldServer feeds it the topology (wire links between registered
// nodes) and calls solve() once per `powerGridUpdate` step.

#include "StarJson.hpp"
#include "StarVector.hpp"
#include "StarGameTypes.hpp"
#include "StarBiMap.hpp"

namespace Star {

STAR_CLASS(PowerGrid);
STAR_EXCEPTION(PowerGridException, StarException);

enum class PowerNodeType : uint8_t {
  Output,   // generator, `power.setPower(W)`
  Battery,  // storage, leaf node: does not join networks (as in FU)
  Input,    // consumer, `power.consume(J)`
  Relay,    // conduit / switch, joins networks while conductive
  Probe,    // monitor / sensor that joins networks without balance role
  Unknown   // powertype the engine does not know: joins, no balance role
};
extern EnumMap<PowerNodeType> const PowerNodeTypeNames;

enum class PowerNetworkState : uint8_t {
  Ok,         // every demand covered by generation
  OnBattery,  // every demand covered, batteries draining
  Brownout,   // some consumers shed
  Blackout,   // consumers with demand exist, none of them powered
  Partial     // network not fully loaded, previous allocation for a grace time
};
extern EnumMap<PowerNetworkState> const PowerNetworkStateNames;

struct PowerGridConfig {
  // Defaults are the vanilla/FU behaviour: grid disabled.
  bool enabled = false;
  double demandWindow = 5.0;     // seconds of request history for demand
  double partialGrace = 10.0;    // seconds a partial network keeps its last allocation
  double restoreMargin = 0.10;   // spare needed before a shed consumer returns
  double restoreDelay = 3.0;     // seconds the spare must last
  double batchMargin = 0.10;     // reserve on top of the average demand
  Maybe<double> batteryDischargeLimit; // fraction of capacity per second, none = unlimited (FU)
  double batterySyncFraction = 0.01;   // write the working copy back after this change
  StringList classes = {"life", "defense", "production", "farming", "comfort"};
  StringMap<String> classByObject;
  StringMap<String> classByColonyTag;
  String defaultClass = "production";
  size_t eventLogSize = 5;

  // Reads `/configs/sb2_grid.config` style JSON.  Missing keys keep the
  // defaults.  Throws PowerGridException on an unknown schema_version or an
  // unusable class list (no silent failures).
  static PowerGridConfig fromJson(Json const& json);

  size_t classIndex(String const& name) const;
};

struct PowerNodeRegistration {
  PowerNodeType type = PowerNodeType::Unknown;
  String objectName;
  double requiredPower = 0.0; // FU `isn_requiredPower`, demand seed for new consumers
  double capacity = 0.0;
  double stored = 0.0;
  bool conductive = true;     // FU `isPower()` truthy
  StringList colonyTags;
  Maybe<String> classOverride; // object parameter `sb2_grid.class`
  int order = 0;               // object parameter `sb2_grid.order`
  int chargeOrder = 0;         // batteries: lower charges first
};

struct PowerNodeTopology {
  EntityId entityId = NullEntityId;
  Vec2I position;
  // Positions the node's input and output wires point to (WireConnection
  // entityLocation).  Links to positions without a registered node are
  // ignored, as FU ignores non-power objects.
  List<Vec2I> links;
  // A wire points to a position where no wire entity is loaded.
  bool missingNeighbor = false;
};

class PowerGrid {
public:
  PowerGrid(PowerGridConfig config = {});

  PowerGridConfig const& config() const;
  bool enabled() const;

  // Node lifetime
  void addNode(EntityId entityId, PowerNodeRegistration const& registration, double now = 0.0);
  void removeNode(EntityId entityId);
  bool hasNode(EntityId entityId) const;
  List<EntityId> nodeIds() const;
  Maybe<PowerNodeType> nodeType(EntityId entityId) const;
  Maybe<EntityId> nodeAt(Vec2I const& position) const;

  // Topology for the next solve().  The graph is rebuilt only when the
  // topology signature (nodes, links, conductivity) changed.
  void setTopology(List<PowerNodeTopology> topology);
  void setConductive(EntityId entityId, bool conductive);

  // Live calls from the node scripts, O(1)
  void setSupply(EntityId entityId, double watts);
  bool request(EntityId entityId, double joules);
  double energy(EntityId entityId, bool excludeBatteries) const;
  double nodeEnergy(EntityId entityId) const;

  // Batteries (working copy of FU `storage.storedenergy`)
  Maybe<double> batteryStored(EntityId entityId) const;
  void setBatteryStored(EntityId entityId, double joules);
  void setBatteryCapacity(EntityId entityId, double joules);
  void addBatteryEnergy(EntityId entityId, double joules);
  // Batteries whose working copy moved by >= batterySyncFraction since the
  // last write back; the caller writes them into the object storage.
  List<pair<EntityId, double>> takeBatterySyncs();

  // Priorities
  bool setClass(EntityId entityId, String const& className, int order);
  Maybe<pair<String, int>> nodeClass(EntityId entityId) const;

  // Fuel consumed by generators, per item (F17 counter, G3 economy)
  void countFuel(EntityId entityId, String const& itemName, uint64_t count);
  StringMap<uint64_t> fuelConsumed(bool reset);

  // Settles the past interval (batteries) and allocates the next one.
  // `now` is the world time in seconds, `elapsed` the time since the
  // previous solve.
  void solve(double now, double elapsed);

  // Queries for monitors and world scripts
  // Grid time in seconds: the `now` of the last solve(), the clock of the
  // event log entries.
  double now() const;
  Json networkInfo(EntityId entityId) const;
  Json networks() const;
  Json stats() const;
  bool isPowered(EntityId entityId) const;
  Maybe<PowerNetworkState> networkState(EntityId entityId) const;
  size_t networkCount() const;
  size_t topologyRebuilds() const;

private:
  struct DemandSample {
    double joules;
    double seconds;
    double maxRequest;
  };

  struct Node {
    EntityId id = NullEntityId;
    PowerNodeType type = PowerNodeType::Unknown;
    String objectName;
    Vec2I position;
    bool hasPosition = false;
    bool conductive = true;
    List<Vec2I> links;
    bool missingNeighbor = false;

    size_t classIndex = 0;
    int order = 0;
    int chargeOrder = 0;
    double requiredPower = 0.0;
    double registeredAt = 0.0;

    // Output
    double supply = 0.0;

    // Input
    Deque<DemandSample> history;
    double requested = 0.0;
    double maxRequest = 0.0;
    double lastDemand = 0.0;
    double need = 0.0;
    bool powered = true;
    Maybe<double> eligibleSince;
    double budget = 0.0;
    double lastGrant = 0.0;
    double shedDeficit = 0.0;

    // Battery
    double capacity = 0.0;
    double stored = 0.0;
    double lastSynced = 0.0;

    // Generator fuel
    StringMap<uint64_t> fuel;

    // Indexes into m_networks (batteries may sit in several)
    List<size_t> networks;
  };

  struct Network {
    Vec2I id;
    List<EntityId> outputs;
    List<EntityId> batteries;
    List<EntityId> inputs; // in allocation order
    List<EntityId> others;
    bool partial = false;

    double interval = 1.0;
    double supply = 0.0;       // W at allocation time
    double supplyEnergy = 0.0; // J for the interval
    double batteryEnergy = 0.0;
    double available = 0.0;
    double pool = 0.0;
    double consumed = 0.0;
    double demand = 0.0;       // W, sum over consumers
    double granted = 0.0;      // J
    double deficit = 0.0;      // W missing for shed consumers
    PowerNetworkState state = PowerNetworkState::Ok;
  };

  struct NetworkEvent {
    double time;
    PowerNetworkState state;
    double deficit;
    size_t shed;
  };

  struct NetworkHistory {
    Maybe<PowerNetworkState> state;
    double lastFullSolve = -1.0;
    Deque<NetworkEvent> events;
    bool seen = false;
    // sb2: long run averages for networkInfo, accumulated in solve() from
    // values the solver already has (no extra per tick work).
    double since = -1.0;          // grid time this network id was first seen
    double drawJoules = 0.0;      // energy consumers really took
    double drawSeconds = 0.0;     // settled time
    double upSeconds = 0.0;       // settled time in ok / onBattery
    double trackedSeconds = 0.0;  // settled time not partial
  };

  Node* node(EntityId entityId);
  Node const* node(EntityId entityId) const;
  Network* primaryNetwork(Node const& node);
  Network const* primaryNetwork(Node const& node) const;

  size_t classFor(PowerNodeRegistration const& registration) const;
  double demandWatts(Node const& node) const;
  uint64_t topologySignature() const;
  void rebuildNetworks();
  void settle(Network& network, double elapsed);
  void allocate(Network& network, double now, double interval);
  void classify(Network& network);
  void recordState(Network const& network, double now);
  Json nodeSummary(Node const& node) const;

  PowerGridConfig m_config;
  HashMap<EntityId, Node> m_nodes;
  HashMap<Vec2I, EntityId> m_positions;
  List<Network> m_networks;
  HashMap<Vec2I, NetworkHistory> m_history;
  bool m_dirty = true;
  uint64_t m_signature = 0;
  size_t m_rebuilds = 0;
  double m_lastInterval = 1.0;
  double m_now = 0.0;
  StringMap<uint64_t> m_fuel;
  StringSet m_warnedUnknown;
};

}
