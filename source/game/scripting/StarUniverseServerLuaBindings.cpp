#include "StarUniverseServerLuaBindings.hpp"
#include "StarJsonExtra.hpp"
#include "StarLuaGameConverters.hpp"
#include "StarUniverseServer.hpp"
#include "StarExportWriter.hpp"
#include "StarWorldBackup.hpp"
#include "StarRoot.hpp"
#include "StarLogging.hpp"

namespace Star {

LuaCallbacks LuaBindings::makeUniverseServerCallbacks(UniverseServer* universe) {
  LuaCallbacks callbacks;

  callbacks.registerCallbackWithSignature<Maybe<String>, ConnectionId>("uuidForClient", bind(UniverseServerCallbacks::uuidForClient, universe, _1));
  callbacks.registerCallbackWithSignature<List<ConnectionId>>("clientIds", bind(UniverseServerCallbacks::clientIds, universe));
  callbacks.registerCallbackWithSignature<size_t>("numberOfClients", bind(UniverseServerCallbacks::numberOfClients, universe));
  callbacks.registerCallbackWithSignature<bool, ConnectionId>("isConnectedClient", bind(UniverseServerCallbacks::isConnectedClient, universe, _1));
  callbacks.registerCallbackWithSignature<String, ConnectionId>("clientNick", bind(UniverseServerCallbacks::clientNick, universe, _1));
  callbacks.registerCallbackWithSignature<Maybe<ConnectionId>, String>("findNick", bind(UniverseServerCallbacks::findNick, universe, _1));
  callbacks.registerCallbackWithSignature<String, ConnectionId>("clientAccount", bind(UniverseServerCallbacks::clientAccount, universe, _1));
  callbacks.registerCallbackWithSignature<void, String>("adminBroadcast", bind(UniverseServerCallbacks::adminBroadcast, universe, _1));
  callbacks.registerCallbackWithSignature<void, ConnectionId, String>("adminWhisper", bind(UniverseServerCallbacks::adminWhisper, universe, _1, _2));
  callbacks.registerCallbackWithSignature<bool, ConnectionId>("isAdmin", bind(UniverseServerCallbacks::isAdmin, universe, _1));
  callbacks.registerCallbackWithSignature<bool, ConnectionId>("isPvp", bind(UniverseServerCallbacks::isPvp, universe, _1));
  callbacks.registerCallbackWithSignature<void, ConnectionId, bool>("setPvp", bind(UniverseServerCallbacks::setPvp, universe, _1, _2));
  callbacks.registerCallbackWithSignature<bool, String>("isWorldActive", bind(UniverseServerCallbacks::isWorldActive, universe, _1));
  callbacks.registerCallbackWithSignature<StringList>("activeWorlds", bind(UniverseServerCallbacks::activeWorlds, universe));
  callbacks.registerCallbackWithSignature<RpcPromise<Json>, String, String, LuaVariadic<Json>>("sendWorldMessage", bind(UniverseServerCallbacks::sendWorldMessage, universe, _1, _2, _3));
  callbacks.registerCallbackWithSignature<bool, ConnectionId, String, Json>("sendPacket", bind(UniverseServerCallbacks::sendPacket, universe, _1, _2, _3));
  callbacks.registerCallbackWithSignature<String, ConnectionId>("clientWorld", bind(UniverseServerCallbacks::clientWorld, universe, _1));
  callbacks.registerCallbackWithSignature<void, ConnectionId, Maybe<String>>("disconnectClient", bind(UniverseServerCallbacks::disconnectClient, universe, _1, _2));
  callbacks.registerCallbackWithSignature<void, ConnectionId, Maybe<String>, bool, bool, Maybe<int>>("banClient", bind(UniverseServerCallbacks::banClient, universe, _1, _2, _3, _4, _5));
  callbacks.registerCallback("warpClient", [universe](ConnectionId clientId, String action, Maybe<bool> deploy) {
    universe->clientWarpPlayer(clientId, parseWarpAction(action), deploy.value(false));
  });

  callbacks.registerCallback("setServerAccount", [universe](String const& account, String const& password, Maybe<bool> admin) {
    auto config = Root::singleton().configuration();
    auto serverUsers = config->get("serverUsers").toObject();
    serverUsers[account] = JsonObject{{"password", password}, {"admin", admin.value(false)}};
    config->set("serverUsers", serverUsers);
  });

  callbacks.registerCallback("removeServerAccount", [universe](String const& account) {
    auto config = Root::singleton().configuration();
    auto serverUsers = config->get("serverUsers").toObject();
    serverUsers.erase(account);
    config->set("serverUsers", serverUsers);
  });

  callbacks.registerCallback("getServerAccounts", [universe]() -> Json {
    auto config = Root::singleton().configuration();
    auto serverUsers = config->get("serverUsers");
    JsonObject result;
    for (auto& p : serverUsers.iterateObject())
      result[p.first] = JsonObject{{"admin", p.second.getBool("admin", false)}};
    return result;
  });

  
  callbacks.registerCallback("clientOpenProtocolVersion", [universe](ConnectionId clientId) {
    return universe->clientConnectionVersion(clientId);
  });
  
  callbacks.registerCallback("createCustomWorld", [universe](String name, Json templateData) {
    universe->createCustomWorld(CustomWorldId(name), make_shared<WorldTemplate>(templateData));
  });
  callbacks.registerCallback("createCustomWorldFromConfig", [universe](String name, Json worldConfig) {
    uint64_t worldSeed;
    if (worldConfig.contains("seed"))
      worldSeed = worldConfig.getUInt("seed");
    else
      worldSeed = Random::randu64();

    String worldType = worldConfig.getString("type");

    VisitableWorldParametersPtr worldParameters;
    if (worldType.equalsIgnoreCase("Terrestrial"))
      worldParameters = generateTerrestrialWorldParameters(worldConfig.getString("planetType"), worldConfig.getString("planetSize"), worldSeed);
    else if (worldType.equalsIgnoreCase("Asteroids"))
      worldParameters = generateAsteroidsWorldParameters(worldSeed);
    else if (worldType.equalsIgnoreCase("FloatingDungeon"))
      worldParameters = generateFloatingDungeonWorldParameters(worldConfig.getString("dungeonWorld"));
    else
      throw StarException(strf("Unknown world type: '{}'\n", worldType));

    if (worldConfig.contains("level"))
      worldParameters->threatLevel = worldConfig.getFloat("level");

    if (worldConfig.contains("beamUpRule"))
      worldParameters->beamUpRule = BeamUpRuleNames.getLeft(worldConfig.getString("beamUpRule"));
    worldParameters->disableDeathDrops = worldConfig.getBool("disableDeathDrops", false);

    SkyParameters skyParameters = SkyParameters(worldConfig.get("skyParameters", Json()));
    auto worldTemplate = make_shared<WorldTemplate>(worldParameters, skyParameters, worldSeed);
    Json worldProperties = worldConfig.get("worldProperties", JsonObject{});
    universe->createCustomWorld(CustomWorldId(name), worldTemplate);
  });
  
  callbacks.registerCallback("sendOwnUniverseMessage", [universe](String const& message, LuaVariadic<Json> args) -> RpcPromise<Json> {
    return universe->sendUniverseMessage(ServerConnectionId,message,JsonArray::from(std::move(args)));
  });
  callbacks.registerCallback("sendUniverseMessage", [universe](ConnectionId const& connection, String const& message, LuaVariadic<Json> args) -> RpcPromise<Json> {
    return universe->sendUniverseMessage(connection,message,JsonArray::from(std::move(args)));
  });

  // Fire-and-forget messages to OpenStarbound clients, delivered to their universe
  // client script contexts and to the main player's message handlers.
  callbacks.registerCallback("broadcast", [universe](String const& message, LuaVariadic<Json> args) -> size_t {
    return universe->broadcastUniverseMessage(message, JsonArray::from(std::move(args)));
  });
  callbacks.registerCallback("sendToClient", [universe](ConnectionId clientId, String const& message, LuaVariadic<Json> args) -> bool {
    return universe->sendUniverseMessageToClient(clientId, message, JsonArray::from(std::move(args)));
  });
  callbacks.registerCallback("clientSupportsBroadcast", [universe](ConnectionId clientId) -> bool {
    return universe->clientSupportsUniverseBroadcast(clientId);
  });

  callbacks.registerCallback("connectionId", [universe]() {
    return ServerConnectionId;
  });

  // sb2 F9: plain text export into <storage>/sb2_exports/<name>.txt (name reduced to [a-z0-9_-], 2 MiB limit).
  // Returns the full path, or nil and an error message; never throws into Lua.
  callbacks.registerCallback("writeExport", [](String const& name, String const& text) -> LuaTupleReturn<Maybe<String>, Maybe<String>> {
    try {
      String directory = Root::singleton().toStoragePath(ExportWriter::DirectoryName);
      String path = ExportWriter::write(directory, name, text);
      Logger::info("UniverseServer: wrote export {} ({} bytes)", path, text.utf8Size());
      return LuaTupleReturn<Maybe<String>, Maybe<String>>{Maybe<String>(path), Maybe<String>()};
    } catch (ExportWriterException const& e) {
      Logger::warn("UniverseServer: export refused: {}", e.what());
      return LuaTupleReturn<Maybe<String>, Maybe<String>>{Maybe<String>(), Maybe<String>(String(e.what()))};
    }
  });

  // sb2 F66: world file backups in <storage>/sb2_backups
  // (doc/lua/openstarbound/worldbackup.md).  Never throw into Lua.
  typedef LuaTupleReturn<Maybe<String>, Maybe<String>> BackupResult;
  callbacks.registerCallback("backupWorld", [universe](String const& worldId, String const& tag) -> LuaTupleReturn<Maybe<uint64_t>, Maybe<String>> {
    try {
      return LuaTupleReturn<Maybe<uint64_t>, Maybe<String>>(universe->sb2BackupWorld(parseWorldId(worldId), tag), Maybe<String>());
    } catch (std::exception const& e) {
      Logger::warn("WorldBackup: universe.backupWorld('{}', '{}') refused: {}", worldId, tag, WorldBackup::errorText(e));
      return LuaTupleReturn<Maybe<uint64_t>, Maybe<String>>(Maybe<uint64_t>(), WorldBackup::errorText(e));
    }
  });
  callbacks.registerCallback("backupStatus", [](uint64_t handle) -> BackupResult {
    auto status = WorldBackup::statusForLua(handle);
    return BackupResult(status.first, status.second);
  });
  callbacks.registerCallback("listWorldBackups", [universe](Maybe<String> const& worldId) -> Json {
    Maybe<String> key;
    if (worldId) {
      Maybe<String> file;
      try {
        file = universe->sb2WorldStorageFile(parseWorldId(*worldId));
      } catch (std::exception const& e) {
        Logger::warn("WorldBackup: universe.listWorldBackups('{}'): {}", *worldId, WorldBackup::errorText(e));
      }
      if (!file)
        return JsonArray();
      key = WorldBackup::worldKey(*file);
    }
    JsonArray result;
    for (auto const& entry : WorldBackup::list(WorldBackup::defaultDirectory(), key))
      result.append(entry.toJson());
    return result;
  });
  callbacks.registerCallback("restoreWorldBackup", [universe](String const& worldId, String const& path) -> LuaTupleReturn<Maybe<bool>, Maybe<String>> {
    try {
      String preRestore = universe->sb2RestoreWorldBackup(parseWorldId(worldId), path);
      return LuaTupleReturn<Maybe<bool>, Maybe<String>>(true, preRestore);
    } catch (std::exception const& e) {
      Logger::warn("WorldBackup: universe.restoreWorldBackup('{}', '{}') refused: {}", worldId, path, WorldBackup::errorText(e));
      return LuaTupleReturn<Maybe<bool>, Maybe<String>>(Maybe<bool>(), WorldBackup::errorText(e));
    }
  });
  callbacks.registerCallback("deleteWorldBackup", [](String const& path) -> LuaTupleReturn<Maybe<bool>, Maybe<String>> {
    try {
      WorldBackup::remove(WorldBackup::defaultDirectory(), path);
      return LuaTupleReturn<Maybe<bool>, Maybe<String>>(true, Maybe<String>());
    } catch (std::exception const& e) {
      Logger::warn("WorldBackup: universe.deleteWorldBackup('{}') refused: {}", path, WorldBackup::errorText(e));
      return LuaTupleReturn<Maybe<bool>, Maybe<String>>(Maybe<bool>(), WorldBackup::errorText(e));
    }
  });

  return callbacks;
}

// Gets a list of client ids
//
// @return A list of numerical client IDs.
Maybe<String> LuaBindings::UniverseServerCallbacks::uuidForClient(UniverseServer* universe, ConnectionId arg1) {
  return universe->uuidForClient(arg1).apply([](Uuid const& str) { return str.hex(); });
}

// Gets a list of client ids
//
// @return A list of numerical client IDs.
List<ConnectionId> LuaBindings::UniverseServerCallbacks::clientIds(UniverseServer* universe) {
  return universe->clientIds();
}

// Gets the number of logged in clients
//
// @return An integer containing the number of logged in clients
size_t LuaBindings::UniverseServerCallbacks::numberOfClients(UniverseServer* universe) {
  return universe->numberOfClients();
}

// Returns whether or not the provided client ID is currently connected
//
// @param clientId the client ID in question
// @return A bool that is true if the client is connected and false otherwise
bool LuaBindings::UniverseServerCallbacks::isConnectedClient(UniverseServer* universe, ConnectionId arg1) {
  return universe->isConnectedClient(arg1);
}

// Returns the nickname for the given client ID
//
// @param clientId the client ID in question
// @return A string containing the nickname of the given client
String LuaBindings::UniverseServerCallbacks::clientNick(UniverseServer* universe, ConnectionId arg1) {
  return universe->clientNick(arg1);
}

// Returns the client ID for the given nick
//
// @param nick the nickname of the client to search for
// @return An integer containing the clientID of the nick in question
Maybe<ConnectionId> LuaBindings::UniverseServerCallbacks::findNick(UniverseServer* universe, String const& arg1) {
  return universe->findNick(arg1);
}

// Sends a message to all logged in clients
//
// @param message the message to broadcast
// @return nil
void LuaBindings::UniverseServerCallbacks::adminBroadcast(UniverseServer* universe, String const& arg1) {
  universe->adminBroadcast(arg1);
}

String LuaBindings::UniverseServerCallbacks::clientAccount(UniverseServer* universe, ConnectionId arg1) {
  return universe->clientAccount(arg1);
}


// Sends a message to a specific client
//
// @param clientId the client id to whisper
// @param message the message to whisper
// @return nil
void LuaBindings::UniverseServerCallbacks::adminWhisper(UniverseServer* universe, ConnectionId arg1, String const& arg2) {
  ConnectionId client = arg1;
  String message = arg2;
  universe->adminWhisper(client, message);
}

// Returns whether or not a specific client is flagged as an admin
//
// @param clientId the client id to check
// @return a boolean containing true if the client is an admin, false otherwise
bool LuaBindings::UniverseServerCallbacks::isAdmin(UniverseServer* universe, ConnectionId arg1) {
  return universe->isAdmin(arg1);
}

// Set (or unset) the admin status of a specific user
//
// @param clientId the client id to modify
// @param setAdminTo set admin status to this bool, defaults to true
// @return nil
void LuaBindings::UniverseServerCallbacks::setAdmin(UniverseServer* universe, ConnectionId arg1, Maybe<bool> arg2) {
  ConnectionId client = arg1;
  bool setAdminTo = arg2.value(true);
  universe->setAdmin(client, setAdminTo);
}

// Returns whether or not a specific client is flagged as pvp
//
// @param clientId the client id to check
// @return a boolean containing true if the client is flagged as pvp, false
// otherwise
bool LuaBindings::UniverseServerCallbacks::isPvp(UniverseServer* universe, ConnectionId arg1) {
  return universe->isPvp(arg1);
}

// Set (or unset) the pvp status of a specific user
//
// @param clientId the client id to check
// @param setPvp set pvp status to this bool, defaults to true
// @return nil
void LuaBindings::UniverseServerCallbacks::setPvp(UniverseServer* universe, ConnectionId arg1, Maybe<bool> arg2) {
  ConnectionId client = arg1;
  bool setPvpTo = arg2.value(true);
  universe->setPvp(client, setPvpTo);
}

bool LuaBindings::UniverseServerCallbacks::isWorldActive(UniverseServer* universe, String const& worldId) {
  return universe->isWorldActive(parseWorldId(worldId));
}

StringList LuaBindings::UniverseServerCallbacks::activeWorlds(UniverseServer* universe) {
  return universe->activeWorlds().transformed(printWorldId);
}

RpcPromise<Json> LuaBindings::UniverseServerCallbacks::sendWorldMessage(UniverseServer* universe, String const& worldId, String const& message, LuaVariadic<Json> args) {
  return universe->sendWorldMessage(parseWorldId(worldId), message, JsonArray::from(std::move(args)));
}

bool LuaBindings::UniverseServerCallbacks::sendPacket(UniverseServer* universe, ConnectionId clientId, String const& packetTypeName, Json const& args) {
  auto packetType = PacketTypeNames.getLeft(packetTypeName);
  auto packet = createPacket(packetType, args);
  return universe->sendPacket(clientId, packet);
}

String LuaBindings::UniverseServerCallbacks::clientWorld(UniverseServer* universe, ConnectionId clientId) {
  return printWorldId(universe->clientWorld(clientId));
}

void LuaBindings::UniverseServerCallbacks::disconnectClient(UniverseServer* universe, ConnectionId clientId, Maybe<String> const& reason) {
  return universe->disconnectClient(clientId, reason.value());
}

void LuaBindings::UniverseServerCallbacks::banClient(UniverseServer* universe, ConnectionId clientId, Maybe<String> const& reason, bool banIp, bool banUuid, Maybe<int> timeout) {
  return universe->banUser(clientId, reason.value(), make_pair(banIp, banUuid), timeout);
}

}
