#pragma once

#include "StarWorld.hpp"
#include "StarWorldClientState.hpp"
#include "StarCollisionGenerator.hpp"
#include "StarSpawner.hpp"
#include "StarNetPackets.hpp"
#include "StarCellularLighting.hpp"
#include "StarCellularLiquid.hpp"
#include "StarWeather.hpp"
#include "StarInterpolationTracker.hpp"
#include "StarWorldStructure.hpp"
#include "StarLuaRoot.hpp"
#include "StarLuaComponents.hpp"
#include "StarWorldRenderData.hpp"
#include "StarWarping.hpp"
#include "StarRpcPromise.hpp"
#include "StarEntityDeathEvent.hpp"
#include "StarWorldEnvironment.hpp"
#include "StarWorldConversion.hpp"
#include "StarDungeonSites.hpp"

namespace Star {

STAR_CLASS(Player);
STAR_CLASS(WorldTemplate);
STAR_CLASS(Sky);
STAR_STRUCT(SkyParameters);
STAR_CLASS(DamageManager);
STAR_CLASS(WireProcessor);
STAR_CLASS(PowerGrid);
STAR_CLASS(FluidGrid);
STAR_CLASS(Object);
STAR_CLASS(FieldManager);
STAR_CLASS(EntityMap);
STAR_CLASS(WorldStorage);
STAR_CLASS(FallingBlocksAgent);
STAR_CLASS(DungeonDefinition);
STAR_CLASS(WorldServer);
STAR_CLASS(TileEntity);
STAR_CLASS(UniverseSettings);
STAR_CLASS(UniverseServer);

STAR_EXCEPTION(WorldServerException, StarException);

// Describes the amount of optional processing that a call to update() in
// WorldServer performs for things like liquid simulation, wiring, sector
// generation etc.
enum class WorldServerFidelity {
  Minimum,
  Low,
  Medium,
  High
};
extern EnumMap<WorldServerFidelity> const WorldServerFidelityNames;

class WorldServer : public World {
public:
  typedef LuaMessageHandlingComponent<LuaUpdatableComponent<LuaWorldComponent<LuaStorableComponent<LuaBaseComponent>>>> ScriptComponent;
  typedef shared_ptr<ScriptComponent> ScriptComponentPtr;
  typedef function<void(Json const&)> WorldPropertyListener;

  // Create a new world with the given template, writing new storage file.
  WorldServer(WorldTemplatePtr const& worldTemplate, IODevicePtr storage);
  // Synonym for WorldServer(make_shared<WorldTemplate>(size), storage);
  WorldServer(Vec2U const& size, IODevicePtr storage);
  // Load an existing world from the given storage files
  WorldServer(IODevicePtr const& storage);
  // Load an existing world from the given in-memory chunks
  WorldServer(WorldChunks const& chunks);
  // Load an existing world from an in-memory representation
  ~WorldServer();

  void setWorldId(String worldId);
  String const& worldId() const;

  void setUniverseSettings(UniverseSettingsPtr universeSettings);
  UniverseSettingsPtr universeSettings() const;

  void setPause(bool pause);
  void setReferenceClock(ClockPtr clock);

  void initLua(UniverseServer* universe);

  // Give this world a central structure.  If there is a previous central
  // structure it is removed first.  Returns the structure with transformed
  // coordinates.
  WorldStructure setCentralStructure(WorldStructure centralStructure);
  WorldStructure const& centralStructure() const;
  // If there is an active central structure, it is removed and all unmodified
  // objects and blocks associated with the structure are removed.
  void removeCentralStructure();

  void setPlayerStart(Vec2F const& startPosition, bool respawnInWorld = false);

  bool spawnTargetValid(SpawnTarget const& spawnTarget) const;

  // Returns false if the client id already exists, or the spawn target is
  // invalid.
  bool addClient(ConnectionId clientId, SpawnTarget const& spawnTarget, bool isLocal, bool isAdmin = false, NetCompatibilityRules netRules = {}, ClientSubWorldId subWorldId = MainClientWorldId);

  // Removes client, sends the WorldStopPacket, and returns any pending packets
  // for that client
  List<PacketPtr> removeClient(ConnectionId clientId);

  List<ConnectionId> clientIds() const;
  bool hasClient(ConnectionId clientId) const;
  RectF clientWindow(ConnectionId clientId) const;
  // May return null if a Player is not available or if the client id is not
  // valid.
  PlayerPtr clientPlayer(ConnectionId clientId) const;
  
  ClientSubWorldId clientSubWorld(ConnectionId clientId) const;

  List<EntityId> players() const;

  void handleIncomingPackets(ConnectionId clientId, List<PacketPtr> const& packets);
  List<PacketPtr> getOutgoingPackets(ConnectionId clientId);
  bool sendPacket(ConnectionId clientId, PacketPtr const& packet);

  Maybe<ChainableJsonMessageResponse> receiveMessage(ConnectionId fromConnection, String const& message, JsonArray const& args);

  void startFlyingSky(bool enterHyperspace, bool startInWarp, Json settings = {});
  void stopFlyingSkyAt(SkyParameters const& destination);
  void setOrbitalSky(SkyParameters const& destination);

  // Defaults to Medium
  WorldServerFidelity fidelity() const;
  void setFidelity(WorldServerFidelity fidelity);

  bool shouldExpire();
  void setExpiryTime(float expiryTime);
  float expiryTime();

  void update(float dt);

  // sb2: F17 native power grid.  Null when the grid config failed to load;
  // check enabled() before use.
  PowerGridPtr const& powerGrid() const;
  // Registers the calling object as a grid node.  `config` is the Lua table
  // of powerGrid.register (type, requiredPower, capacity, stored,
  // conductive, chargeOrder); class and order come from the object
  // (`sb2_grid` parameter, sb2_grid.config tables).  Returns false when the
  // grid is disabled or the entity is not an object.
  // sb2: F17 `self` is the registering object when it calls from its own init(),
  // before it is in the entity map; otherwise it is looked up by id.
  bool registerPowerNode(EntityId entityId, Json const& config, Object* self = nullptr);
  // Changes the priority class of a consumer and stores it on the object as
  // parameter `sb2_grid = {v: 1, class, order}`.
  bool setPowerNodeClass(EntityId entityId, String const& className, int order);
  // Called by Object::uninit: writes the battery working copy back into the
  // object script storage and removes the node.
  void removePowerNode(EntityId entityId);

  // sb2: F19 native fluid networks.  Null when the config failed to load;
  // check enabled() before use.
  FluidGridPtr const& fluidGrid() const;
  // Registers `object` as a fluid node.  `config` is the object parameter
  // `sb2_fluid` or the Lua table of fluidGrid.register (type, tier, rate,
  // capacity, conductive, persist, fluid, content).  Saved content comes
  // from the object parameter `sb2_fluid_state = {v: 1, fluid, amount}`.
  // Returns false when disabled or the config is unusable (logged).
  bool registerFluidNode(Object& object, Json const& config);
  // Writes the node's current share into `sb2_fluid_state` (Object::destroy,
  // before the item drop, so a tank with retainObjectParametersInItem keeps it).
  void syncFluidNode(EntityId entityId);
  // Called by Object::uninit: writes the share into the object and removes
  // the node; the network keeps the rest.
  void removeFluidNode(Object& object);
  // sb2: F20 force fields.  Null when the config failed to load.
  FieldManagerPtr const& fieldManager() const;
  // Replaces the field manager (tests and tools; the world normally builds
  // it from /configs/sb2_fields.config).
  void setFieldManager(FieldManagerPtr fieldManager);
  // Called by Object::uninit after its script uninit.
  void removeFieldsOwnedBy(EntityId entityId);
  // Message "sb2_fieldAbsorb" from a client that blocked one of its own
  // projectiles: drains the field of `owner`.
  Json absorbRemoteFieldHit(EntityId owner, JsonArray const& args);
  // World simulation time used for field events (seconds since world load).
  double fieldTime() const;

  // sb2: F64 temporary entity dormancy (docs/station-assault.md 3.7.2 in the
  // sb2 mod, doc/lua/openstarbound/entitydormancy.md).  A dormant npc or
  // monster is not updated (script, AI, movement, status), cannot be hit,
  // is left out of script entity queries unless asked for, refuses
  // interaction and entity messages, and with `hidden` is not sent to
  // clients.  Its state is untouched.  Dormancy is runtime only: it is never
  // written to the world, so a saved or unloaded entity is awake when loaded
  // again.
  struct DormancyOptions {
    // Seconds of world time after which the entity wakes by itself.
    double wakeAfter = 1800.0;
    String tag;
    bool hidden = true;
  };
  struct DormancyResult {
    List<EntityId> ok;
    List<pair<EntityId, String>> skipped;
  };
  static double const DormancyMaxWakeAfter;
  // Throws StarException on invalid options (wakeAfter <= 0 or not a number,
  // tag not a string, hidden not a bool, unknown key).
  static DormancyOptions parseDormancyOptions(Json const& options);
  // Puts to sleep (dormant = true) or wakes the given entities.  Only master
  // npcs and monsters can sleep; everything else is skipped with a reason
  // ("not_found", "not_master", "kind:<type>").  Sleeping an already dormant
  // entity replaces its options; waking an awake entity is ok.  One log line
  // per call.
  DormancyResult setEntitiesDormant(List<EntityId> const& entityIds, bool dormant, DormancyOptions const& options);
  bool hasDormantEntities() const override;
  bool isEntityDormant(EntityId entityId) const override;
  // Dormant entity ids, optionally only those with the given tag.
  List<EntityId> dormantEntities(Maybe<String> const& tag = {}) const;
  // {tag, hidden, wakeIn} of a dormant entity.
  Maybe<Json> dormancyInfo(EntityId entityId) const;

  // sb2: F47 runtime change of the world environment (docs/terraforming.md
  // in the sb2 mod).  Off unless /configs/sb2_environment.config enables it.
  // Setters return the reason when nothing changed (disabled, no visitable
  // parameters, unknown status effect or biome, bad flag name).  Every
  // successful change keeps the original fields (first change only), sends
  // WorldParametersUpdatePacket to the clients and queues the celestial
  // mirror (pullEnvironmentMirror).
  WorldEnvironmentConfig const& environmentConfig() const;
  // Tests and tools; the world normally reads the config in init().
  void setEnvironmentConfig(WorldEnvironmentConfig config);
  WorldEnvironmentState const& environmentState() const;
  // Lua view, null when the world has no visitable parameters (ships).
  Json environmentParameters() const;
  Maybe<String> setEnvironmentStatusEffects(StringList effects);
  Maybe<String> setAirless(bool airless);
  // Weather pool of `biome` (as setPlanetType picks it); none restores the
  // world's original pool.
  Maybe<String> setWeatherFromBiome(Maybe<String> const& biome);
  // Restores effects, airless and weather pool from the original snapshot
  // and forgets it.  Celestial flags are left alone.
  Maybe<String> resetEnvironment();
  // Json parameter of the celestial entry, name must start with
  // celestialFlagPrefix; null removes it.
  Maybe<String> setCelestialFlag(String const& name, Json const& value);
  // Used by the universe server to mirror the environment into the celestial
  // database (like pullNewPlanetType).
  Maybe<Json> pullEnvironmentMirror();

  // sb2: F48 lazy, budgeted conversion of liquids, materials and mods over an
  // area (docs/terraforming.md in the sb2 mod, doc/lua/openstarbound/
  // worldconversion.md).  Off unless /configs/sb2_world_conversion.config
  // enables it; queued jobs of a world are kept either way.
  struct ConversionTickStats {
    size_t sectors = 0;
    size_t tiles = 0;
    size_t changed = 0;
    double micros = 0.0;
  };
  WorldConversionConfig const& conversionConfig() const;
  // Tests and tools; the world normally reads the config in init().
  void setConversionConfig(WorldConversionConfig config);
  WorldConversionState const& conversionState() const;
  // Queues a job; the reason when refused.  The same id with the same spec
  // again is accepted and changes nothing (idempotent re-apply).
  Maybe<String> queueConversion(Json const& spec);
  // One job (null when unknown) or, without an id, every job plus the cost
  // of the last tick.
  Json conversionStatus(Maybe<String> const& id) const;
  // Stops and forgets a job (active, complete or failed).  Tiles already
  // converted stay converted.
  bool cancelConversion(String const& id);
  // A sector was loaded or generated (WorldGenerator); it is converted on
  // the next tick.
  void conversionSectorReady(ServerTileSectorArray::Sector const& sector);

  // sb2: F68 placed dungeons of the world (doc/lua/openstarbound/dungeonsites.md).
  // Sites sorted by dungeon id, Lua shape (DungeonSites::siteToJson).
  Json dungeonSitesJson() const;
  // Site of a dungeon id or of the tile at a position (loaded tiles only).
  Json dungeonSiteJson(DungeonId dungeonId) const;
  Json dungeonSiteAtJson(Vec2I const& position) const;
  DungeonSites const& dungeonSites() const;
  // Records a placed dungeon (world generation, placeDungeon, queued
  // placements with an id).
  void recordDungeonSite(DungeonId dungeonId, String const& name, Vec2I const& anchor, List<RectI> const& boxes, String const& origin);
  // Legacy worlds: a sector finished loading, scan it once per session.
  void dungeonSitesSectorReady(ServerTileSectorArray::Sector const& sector);
  // F21 change: reapplyBiome leaves this tile alone.
  bool conversionKeepsTile(ServerTile const& tile) const;
  // One budgeted pass; update() calls it every tick.
  void updateConversions();
  ConversionTickStats const& lastConversionTick() const;

  ConnectionId connection() const override;
  WorldGeometry geometry() const override;
  uint64_t currentStep() const override;
  MaterialId material(Vec2I const& position, TileLayer layer) const override;
  MaterialHue materialHueShift(Vec2I const& position, TileLayer layer) const override;
  ModId mod(Vec2I const& position, TileLayer layer) const override;
  MaterialHue modHueShift(Vec2I const& position, TileLayer layer) const override;
  MaterialColorVariant colorVariant(Vec2I const& position, TileLayer layer) const override;
  LiquidLevel liquidLevel(Vec2I const& pos) const override;
  LiquidLevel liquidLevel(RectF const& region) const override;

  TileModificationList validTileModifications(TileModificationList const& modificationList, bool allowEntityOverlap) const override;
  TileModificationList applyTileModifications(TileModificationList const& modificationList, bool allowEntityOverlap) override;
  bool replaceTile(Vec2I const& pos, TileModification const& modification, TileDamage const& tileDamage);
  TileModificationList replaceTiles(TileModificationList const& modificationList, TileDamage const& tileDamage, bool applyDamage = false) override;
  bool damageWouldDestroy(Vec2I const& pos, TileLayer layer, TileDamage const& tileDamage) const override;
  EntityPtr entity(EntityId entityId) const override;
  void addEntity(EntityPtr const& entity, EntityId entityId = NullEntityId) override;
  void addEntity(EntityPtr const& entity, ConnectionId connection, EntityId entityId = NullEntityId) override;
  EntityPtr closestEntity(Vec2F const& center, float radius, EntityFilter selector = EntityFilter()) const override;
  void forAllEntities(EntityCallback entityCallback) const override;
  void forEachEntity(RectF const& boundBox, EntityCallback callback) const override;
  void forEachEntityLine(Vec2F const& begin, Vec2F const& end, EntityCallback callback) const override;
  void forEachEntityAtTile(Vec2I const& pos, EntityCallbackOf<TileEntity> entityCallback) const override;
  EntityPtr findEntity(RectF const& boundBox, EntityFilter entityFilter) const override;
  EntityPtr findEntityLine(Vec2F const& begin, Vec2F const& end, EntityFilter entityFilter) const override;
  EntityPtr findEntityAtTile(Vec2I const& pos, EntityFilterOf<TileEntity> entityFilter) const override;
  bool tileIsOccupied(Vec2I const& pos, TileLayer layer, bool includeEphemeral = false, bool checkCollision = false) const override;
  CollisionKind tileCollisionKind(Vec2I const& pos) const override;
  void forEachCollisionBlock(RectI const& region, function<void(CollisionBlock const&)> const& iterator) const override;
  bool isTileConnectable(Vec2I const& pos, TileLayer layer, bool tilesOnly = false) const override;
  bool pointTileCollision(Vec2F const& point, CollisionSet const& collisionSet = DefaultCollisionSet) const override;
  bool lineTileCollision(Vec2F const& begin, Vec2F const& end, CollisionSet const& collisionSet = DefaultCollisionSet) const override;
  Maybe<pair<Vec2F, Vec2I>> lineTileCollisionPoint(Vec2F const& begin, Vec2F const& end, CollisionSet const& collisionSet = DefaultCollisionSet) const override;
  List<Vec2I> collidingTilesAlongLine(Vec2F const& begin, Vec2F const& end, CollisionSet const& collisionSet = DefaultCollisionSet, int maxSize = -1, bool includeEdges = true) const override;
  bool rectTileCollision(RectI const& region, CollisionSet const& collisionSet = DefaultCollisionSet) const override;
  TileDamageResult damageTiles(List<Vec2I> const& pos, TileLayer layer, Vec2F const& sourcePosition, TileDamage const& tileDamage, Maybe<EntityId> sourceEntity = {}) override;
  InteractiveEntityPtr getInteractiveInRange(Vec2F const& targetPosition, Vec2F const& sourcePosition, float maxRange) const override;
  bool canReachEntity(Vec2F const& position, float radius, EntityId targetEntity, bool preferInteractive = true) const override;
  RpcPromise<InteractAction> interact(InteractRequest const& request) override;
  float gravity(Vec2F const& pos) const override;
  float windLevel(Vec2F const& pos) const override;
  float lightLevel(Vec2F const& pos) const override;
  bool breathable(Vec2F const& pos) const override;
  float threatLevel() const override;
  StringList environmentStatusEffects(Vec2F const& pos) const override;
  StringList weatherStatusEffects(Vec2F const& pos) const override;
  bool exposedToWeather(Vec2F const& pos) const override;
  Maybe<String> activeWeather(Vec2F const& pos) const override;
  bool isUnderground(Vec2F const& pos) const override;
  bool disableDeathDrops() const override;
  List<PhysicsForceRegion> forceRegions() const override;
  Json getProperty(String const& propertyName, Json const& def = Json()) const override;
  void setProperty(String const& propertyName, Json const& property) override;
  void timer(float delay, WorldAction worldAction) override;
  double epochTime() const override;
  uint32_t day() const override;
  float dayLength() const override;
  float timeOfDay() const override;
  LuaRootPtr luaRoot() override;
  RpcPromise<Vec2F> findUniqueEntity(String const& uniqueId) override;
  RpcPromise<Json> sendEntityMessage(Variant<EntityId, String> const& entity, String const& message, JsonArray const& args = {}) override;
  bool isTileProtected(Vec2I const& pos) const override;
  
  StringMap<LuaCallbacks> luaThreadCallbacks() const override;
  
  bool connectionHasPermission(ConnectionId connection, WorldPermissionType permission) const override;
  
  void wire(Vec2I const& outputPosition, size_t outputIndex, Vec2I const& inputPosition, size_t inputIndex);

  bool getTileProtection(DungeonId dungeonId) const;
  void setTileProtection(DungeonId dungeonId, bool isProtected);
  // sets a provided list of DungeonIds all at once and returns how many were changed
  size_t setTileProtection(List<DungeonId> const& dungeonIds, bool isProtected);
  // used to globally, temporarily disable protection for certain operations
  void setTileProtectionEnabled(bool enabled);

  void setDungeonGravity(DungeonId dungeonId, Maybe<float> gravity);
  void setDungeonBreathable(DungeonId dungeonId, Maybe<bool> breathable);

  void setDungeonId(RectI const& tileRegion, DungeonId dungeonId);

  // Signal a region to load / generate, returns true if it is now fully loaded
  // and generated
  bool signalRegion(RectI const& region);
  // Immediately generate a given region
  void generateRegion(RectI const& region);
  // Returns true if a region is fully active without signaling it.
  bool regionActive(RectI const& region);

  ScriptComponentPtr scriptContext(String const& contextName);

  List<EntityId> entityIds() const;

  // Queues a microdungeon for placement
  RpcPromise<Vec2I> enqueuePlacement(List<BiomeItemDistribution> distributions, Maybe<DungeonId> id);

  ServerTile const& getServerTile(Vec2I const& position, bool withSignal = false);
  // Gets mutable pointer to server tile and marks it as needing updates to all
  // clients.
  ServerTile* modifyServerTile(Vec2I const& position, bool withSignal = false);

  EntityId loadUniqueEntity(String const& uniqueId);

  WorldTemplatePtr worldTemplate() const;
  void setTemplate(WorldTemplatePtr newTemplate);
  SkyPtr sky() const;
  void modifyLiquid(Vec2I const& pos, LiquidId liquid, float quantity, bool additive = false);
  void setLiquid(Vec2I const& pos, LiquidId liquid, float level, float pressure);
  List<ItemDescriptor> destroyBlock(TileLayer layer, Vec2I const& pos, bool genItems, bool destroyModFirst, bool updateNeighbors = true);
  void removeEntity(EntityId entityId, bool andDie);

  void updateTileEntityTiles(TileEntityPtr const& object, bool removing = false, bool checkBreaks = true);

  bool isVisibleToPlayer(RectF const& region) const;
  void activateLiquidRegion(RectI const& region);
  void activateLiquidLocation(Vec2I const& location);

  // if blocks cascade, we'll need to do a break check across all tile entities
  // when the timer next ticks
  void requestGlobalBreakCheck();

  void setSpawningEnabled(bool spawningEnabled);

  void setPropertyListener(String const& propertyName, WorldPropertyListener listener);

  // Write all active sectors to disk without unloading them
  void sync();
  // sb2: F66. Syncs the world to disk and starts an asynchronous backup of
  // its world file (WorldBackup::start).  Throws WorldBackupException.
  uint64_t sb2StartBackup(String const& tag);
  // Unload all sectors
  void unloadAll(bool force = false);
  // Copy full world to in memory representation
  WorldChunks readChunks();

  bool forceModifyTile(Vec2I const& pos, TileModification const& modification, bool allowEntityOverlap);
  TileModificationList forceApplyTileModifications(TileModificationList const& modificationList, bool allowEntityOverlap);

  DungeonId dungeonId(Vec2I const& pos) const;

  bool isPlayerModified(RectI const& region) const;

  ItemDescriptor collectLiquid(List<Vec2I> const& tilePositions, LiquidId liquidId);

  bool placeDungeon(String const& dungeonName, Vec2I const& position, Maybe<DungeonId> dungeonId = {}, bool forcePlacement = true);

  void addBiomeRegion(Vec2I const& position, String const& biomeName, String const& subBlockSelector, int width);
  void expandBiomeRegion(Vec2I const& position, int newWidth);

  // queue generation of the sectors that will be needed to insert or
  // expand a biome region in order to spread processing over time
  bool pregenerateAddBiome(Vec2I const& position, int width);
  bool pregenerateExpandBiome(Vec2I const& position, int newWidth);

  // set the biome at the given position to be the environment biome for the layer
  void setLayerEnvironmentBiome(Vec2I const& position);

  // for terrestrial worlds only. updates the planet type in the celestial as well as local
  // world parameters along with the primary biome and the weather pool
  void setPlanetType(String const& planetType, String const& primaryBiomeName);

  // Force the current weather to a specific index from the world's weather pool
  void setWeatherIndex(size_t weatherIndex, bool force = false);
  // Force the current weather to a specific weather type by name
  void setWeather(String const& weatherName, bool force = false);
  void setWeather(Vec2F const& position, String const& weatherName, bool force = false);

  // Returns the list of weather names available in this world
  StringList weatherList() const;
  StringList weatherList(Vec2F const& position) const;

  // used to notify the universe server that the celestial planet type has changed
  Maybe<pair<String, String>> pullNewPlanetType();
  
  Maybe<float> sectorTimeToLive(Vec2I const& position) const;
  
  void setConnectionHasPermission(ConnectionId const& connectionId, WorldPermissionType const& permission, bool const& hasPermission);

private:
  // general data for a client, should be the same whether main or subworld.
  struct ClientInfo {
    bool local = false;
    bool admin = false;
    WorldPermissions permissions = {};
  };
  // info for a given WorldClient, can either be their main world or their subworld.
  struct ClientWorldInfo {
    ClientWorldInfo(ConnectionId clientId, InterpolationTracker const trackerInit);

    List<RectI> monitoringRegions(EntityMapPtr const& entityMap) const;

    bool needsDamageNotification(RemoteDamageNotification const& rdn) const;

    ConnectionId clientId;
    ClientSubWorldId subWorldId;
    uint64_t skyNetVersion;
    uint64_t weatherNetVersion;
    Maybe<String> weatherDomain;
    WorldClientState clientState;
    bool pendingForward;
    bool startSent;
    bool started;
    
    shared_ptr<ClientInfo> info; // data that is shared between subworld and main world for clients
    
    bool couldModify;

    List<PacketPtr> outgoingPackets;

    // All slave entities for which the player should be knowledgable about.
    HashMap<EntityId, uint64_t> clientSlavesNetVersion;

    // Batch send tile updates
    HashSet<Vec2I> pendingTileUpdates;
    HashSet<Vec2I> pendingLiquidUpdates;
    HashSet<pair<Vec2I, TileLayer>> pendingTileDamageUpdates;
    HashSet<ServerTileSectorArray::Sector> pendingSectors;
    HashSet<ServerTileSectorArray::Sector> activeSectors;

    InterpolationTracker interpolationTracker;
  };

  struct TileEntitySpaces {
    List<MaterialSpace> materials;
    List<Vec2I> roots;
  };

  typedef function<ServerTile const& (Vec2I)> ServerTileGetter;

  void init(bool firstTime);

  // Returns nothing if the processing defined by the given configuration entry
  // should not run this tick, if it should run this tick, returns the number
  // of ticks since the last run.
  Maybe<unsigned> shouldRunThisStep(String const& timingConfiguration);

  TileModificationList doApplyTileModifications(TileModificationList const& modificationList, bool allowEntityOverlap, bool ignoreTileProtection = false, bool updateNeighbors = true);

  // Queues pending (step based) updates to the given player
  void queueUpdatePackets(ConnectionId clientId, bool sendRemoteUpdates);
  void updateDamage(float dt);
  // sb2 fork (F12): queue / deliver entityDeath(event) to world script contexts.
  void queueEntityDeath(EntityPtr const& entity);
  void dispatchEntityDeaths();

  void updateDamagedBlocks(float dt);

  // Check for any newly broken entities in this rect
  void checkEntityBreaks(RectF const& rect);
  // Push modified tile data to each client.
  void queueTileUpdates(Vec2I const& pos);
  void queueTileDamageUpdates(Vec2I const& pos, TileLayer layer);
  void writeNetTile(Vec2I const& pos, NetTile& netTile) const;

  void dirtyCollision(RectI const& region);
  void freshenCollision(RectI const& region);

  Vec2F findPlayerStart(Maybe<Vec2F> firstTry = {});
  Vec2F findPlayerSpaceStart(float targetX);
  void readMetadata();
  void writeMetadata();
  float gravityFromTile(ServerTile const& tile) const;

  bool isFloatingDungeonWorld() const;

  void setupForceRegions();
  void setupWeatherDomains(bool preserveNonSurface = false);
  ServerWeatherPtr weatherForDomain(Maybe<String> const& domain) const;
  ServerWeatherPtr weatherAt(Vec2F const& position) const;
  ServerWeatherPtr surfaceWeather() const;

  Json m_serverConfig;

  WorldTemplatePtr m_worldTemplate;
  WorldStructure m_centralStructure;
  Vec2F m_playerStart;
  bool m_adjustPlayerStart;
  bool m_respawnInWorld;
  JsonObject m_worldProperties;
  StringMap<WorldPropertyListener> m_worldPropertyListeners;

  Maybe<pair<String, String>> m_newPlanetType;

  UniverseSettingsPtr m_universeSettings;

  EntityMapPtr m_entityMap;
  ServerTileSectorArrayPtr m_tileArray;
  ServerTileGetter m_tileGetterFunction;
  WorldStoragePtr m_worldStorage;
  WorldServerFidelity m_fidelity;
  Json m_fidelityConfig;

  HashSet<Vec2I> m_damagedBlocks;
  DamageManagerPtr m_damageManager;
  WireProcessorPtr m_wireProcessor;
  // sb2: F17
  PowerGridPtr m_powerGrid;
  double m_powerGridElapsed = 0.0;
  void updatePowerGrid(double elapsed);
  // sb2: F19
  FluidGridPtr m_fluidGrid;
  double m_fluidGridElapsed = 0.0;
  void updateFluidGrid(double elapsed);
  void writeFluidState(Object& object, String const& fluid, double amount);
  // sb2: F20
  FieldManagerPtr m_fieldManager;
  void updateFields(float dt, List<EntityId>& toRemove);
  // sb2: F64
  struct DormantEntry {
    // Identity of the entity that was put to sleep (its id may be reused by
    // another entity after it leaves the world).
    weak_ptr<Entity> entity;
    String tag;
    bool hidden = true;
    double wakeAt = 0.0;
  };
  HashMap<EntityId, DormantEntry> m_dormantEntities;
  bool isEntityDormant(EntityPtr const& entity) const;
  bool isEntityHiddenDormant(EntityPtr const& entity) const;
  // Once per tick: forgets entries whose entity left the world and wakes
  // entries whose wakeAfter ran out.
  void updateDormancy();
  // sb2: F47
  WorldEnvironmentConfig m_environmentConfig;
  WorldEnvironmentState m_environmentState;
  bool m_environmentMirrorPending = false;
  Maybe<String> editEnvironment(function<Maybe<String>(VisitableWorldParameters&, WorldEnvironmentState&)> const& edit, bool snapshot = true);
  void applyWorldParameters(VisitableWorldParametersConstPtr const& previous, VisitableWorldParametersPtr updated);
  // sb2: F48
  WorldConversionConfig m_conversionConfig;
  WorldConversionState m_conversionState;
  // Raw metadata until init() has the config and the databases.
  Json m_conversionStateJson;
  Deque<ServerTileSectorArray::Sector> m_conversionQueue;
  HashSet<ServerTileSectorArray::Sector> m_conversionQueued;
  // sb2: F68
  DungeonSites m_dungeonSites;
  HashSet<ServerTileSectorArray::Sector> m_dungeonSitesScanned;
  Maybe<StringList> m_dungeonSiteNameGuesses;
  ConversionTickStats m_conversionLastTick;
  void queueConversionSector(ServerTileSectorArray::Sector const& sector, bool front);
  // Converts one sector for every active job that has not converted it.
  // Returns the tiles visited.
  size_t convertSector(ServerTileSectorArray::Sector const& sector, size_t& changed);
  int conversionSurfaceMinY() const;
  LuaRootPtr m_luaRoot;

  StringMap<ScriptComponentPtr> m_scriptContexts;
  EntityKillTracker m_killTracker;
  List<Json> m_pendingEntityDeaths;

  WorldGeometry m_geometry;
  double m_currentTime;
  uint64_t m_currentStep;
  mutable CellularLightIntensityCalculator m_lightIntensityCalculator;
  SkyPtr m_sky;

  StringMap<ServerWeatherPtr> m_weatherDomains;
  ServerWeatherPtr m_emptyWeather;

  ClockPtr m_referenceClock;

  CollisionGenerator m_collisionGenerator;
  List<CollisionBlock> m_workingCollisionBlocks;

  HashMap<NetCompatibilityRules, HashMap<pair<EntityId, uint64_t>, pair<ByteArray, uint64_t>>> m_netStateCache;
  OrderedHashMap<ConnectionId, shared_ptr<ClientWorldInfo>> m_clientInfo;

  GameTimer m_entityUpdateTimer;
  GameTimer m_tileEntityBreakCheckTimer;

  shared_ptr<LiquidCellEngine<LiquidId>> m_liquidEngine;
  FallingBlocksAgentPtr m_fallingBlocksAgent;
  Spawner m_spawner;

  // Keep track of material spaces and roots registered by tile entities to
  // make sure we can cleanly remove them when they change or when the entity
  // is removed / uninitialized
  HashMap<EntityId, TileEntitySpaces> m_tileEntitySpaces;

  List<pair<float, WorldAction>> m_timers;

  bool m_needsGlobalBreakCheck;

  bool m_generatingDungeon;
  HashMap<DungeonId, float> m_dungeonIdGravity;
  HashMap<DungeonId, bool> m_dungeonIdBreathable;
  StableHashSet<DungeonId> m_protectedDungeonIds;
  bool m_tileProtectionEnabled;

  HashMap<Uuid, pair<ConnectionId, MVariant<ConnectionId, RpcPromiseKeeper<Json>>>> m_entityMessageResponses;
  HashMap<Uuid, pair<ConnectionId, RpcPromise<Json>>> m_entityMessagePromises;

  List<PhysicsForceRegion> m_forceRegions;

  String m_worldId;

  GameTimer m_expiryTimer;
  
  StringMap<LuaCallbacks> m_luaThreadCallbacks;
  JsonObject m_scriptStorage = {};
};

}
