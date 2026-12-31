#include "StarWorldEnvironment.hpp"
#include "StarJsonExtra.hpp"
#include "StarCasting.hpp"

namespace Star {

WorldEnvironmentConfig WorldEnvironmentConfig::fromJson(Json const& json) {
  WorldEnvironmentConfig config;
  if (json.isNull())
    return config;
  if (!json.isType(Json::Type::Object))
    throw WorldEnvironmentException("sb2_environment.config must be an object");

  auto version = json.getInt("schema_version", 1);
  if (version != 1)
    throw WorldEnvironmentException::format("sb2_environment.config: unknown schema_version {}", version);

  config.enabled = json.getBool("enabled", config.enabled);
  config.mirrorToCelestial = json.getBool("mirror_to_celestial", config.mirrorToCelestial);
  config.mirrorPlanetType = json.getBool("mirror_planet_type", config.mirrorPlanetType);
  auto maxEffects = json.getInt("max_effects", (int64_t)config.maxEffects);
  if (maxEffects < 0 || maxEffects > 1024)
    throw WorldEnvironmentException::format("sb2_environment.config: max_effects must be in [0, 1024], got {}", maxEffects);
  config.maxEffects = (size_t)maxEffects;
  config.celestialFlagPrefix = json.getString("celestial_flag_prefix", config.celestialFlagPrefix);
  if (config.celestialFlagPrefix.empty())
    throw WorldEnvironmentException("sb2_environment.config: celestial_flag_prefix must not be empty");
  return config;
}

WorldEnvironmentFields WorldEnvironmentFields::capture(VisitableWorldParameters const& parameters, Maybe<String> weatherBiome) {
  WorldEnvironmentFields fields;
  fields.environmentStatusEffects = parameters.environmentStatusEffects;
  fields.airless = parameters.airless;
  fields.weatherPool = parameters.weatherPool;
  fields.weatherBiome = std::move(weatherBiome);
  return fields;
}

void WorldEnvironmentFields::applyTo(VisitableWorldParameters& parameters) const {
  parameters.environmentStatusEffects = environmentStatusEffects;
  parameters.airless = airless;
  parameters.weatherPool = weatherPool;
}

Json WorldEnvironmentFields::toJson() const {
  return JsonObject{
    {"environmentStatusEffects", jsonFromStringList(environmentStatusEffects)},
    {"airless", airless},
    {"weatherPool", jsonFromWeightedPool<String>(weatherPool)},
    {"weatherBiome", jsonFromMaybe(weatherBiome)}
  };
}

WorldEnvironmentFields WorldEnvironmentFields::fromJson(Json const& json) {
  WorldEnvironmentFields fields;
  fields.environmentStatusEffects = jsonToStringList(json.get("environmentStatusEffects", JsonArray()));
  fields.airless = json.getBool("airless", false);
  fields.weatherPool = jsonToWeightedPool<String>(json.getArray("weatherPool", JsonArray()));
  fields.weatherBiome = json.optString("weatherBiome");
  return fields;
}

bool WorldEnvironmentState::modified() const {
  if (original)
    return true;
  for (auto const& flag : celestialFlags) {
    if (!flag.second.isNull())
      return true;
  }
  return false;
}

Json WorldEnvironmentState::toJson() const {
  JsonObject result{
    {"version", WorldEnvironment::StateVersion},
    {"celestialFlags", celestialFlags}
  };
  if (original)
    result["original"] = original->toJson();
  if (weatherBiome)
    result["weatherBiome"] = *weatherBiome;
  return result;
}

WorldEnvironmentState WorldEnvironmentState::fromJson(Json const& json) {
  WorldEnvironmentState state;
  if (json.isNull())
    return state;
  auto version = json.getInt("version", 0);
  if (version != WorldEnvironment::StateVersion)
    throw WorldEnvironmentException::format("world metadata sb2Environment has unknown version {}", version);
  if (auto original = json.opt("original"); original && !original->isNull())
    state.original = WorldEnvironmentFields::fromJson(*original);
  state.weatherBiome = json.optString("weatherBiome");
  state.celestialFlags = json.getObject("celestialFlags", JsonObject());
  return state;
}

VisitableWorldParametersPtr WorldEnvironment::clone(VisitableWorldParametersConstPtr const& parameters) {
  if (!parameters)
    return {};
  if (auto p = as<TerrestrialWorldParameters>(parameters))
    return make_shared<TerrestrialWorldParameters>(*p);
  if (auto p = as<AsteroidsWorldParameters>(parameters))
    return make_shared<AsteroidsWorldParameters>(*p);
  if (auto p = as<FloatingDungeonWorldParameters>(parameters))
    return make_shared<FloatingDungeonWorldParameters>(*p);
  throw WorldEnvironmentException("unknown world parameters type");
}

Maybe<String> WorldEnvironment::checkEffects(StringList& effects, size_t maxEffects, function<bool(String const&)> const& known) {
  StringList cleaned;
  StringSet seen;
  for (auto const& effect : effects) {
    if (effect.empty())
      return String("empty status effect name");
    if (!known(effect))
      return String(strf("unknown status effect '{}'", effect));
    if (seen.add(effect))
      cleaned.append(effect);
  }
  if (cleaned.size() > maxEffects)
    return String(strf("too many status effects ({}, limit {})", cleaned.size(), maxEffects));
  effects = std::move(cleaned);
  return {};
}

static JsonObject visibleFlags(JsonObject const& flags) {
  JsonObject result;
  for (auto const& flag : flags) {
    if (!flag.second.isNull())
      result[flag.first] = flag.second;
  }
  return result;
}

Json WorldEnvironment::describe(VisitableWorldParameters const& parameters, WorldEnvironmentState const& state, bool enabled) {
  JsonObject result{
    {"type", WorldParametersTypeNames.getRight(parameters.type())},
    {"typeName", parameters.typeName},
    {"threatLevel", parameters.threatLevel},
    {"environmentStatusEffects", jsonFromStringList(parameters.environmentStatusEffects)},
    {"airless", parameters.airless},
    {"breathable", !parameters.airless},
    {"weatherPool", jsonFromWeightedPool<String>(parameters.weatherPool)},
    {"terraformed", parameters.terraformed},
    {"modified", state.modified()},
    {"celestialFlags", visibleFlags(state.celestialFlags)},
    {"enabled", enabled}
  };
  if (auto terrestrial = dynamic_cast<TerrestrialWorldParameters const*>(&parameters))
    result["primaryBiome"] = terrestrial->primaryBiome;
  if (state.weatherBiome)
    result["weatherBiome"] = *state.weatherBiome;
  if (state.original)
    result["original"] = state.original->toJson();
  return result;
}

Json WorldEnvironment::mirrorData(VisitableWorldParameters const& parameters, WorldEnvironmentState const& state) {
  JsonObject result{
    {"type", WorldParametersTypeNames.getRight(parameters.type())},
    {"typeName", parameters.typeName},
    {"environmentStatusEffects", jsonFromStringList(parameters.environmentStatusEffects)},
    {"airless", parameters.airless},
    {"weatherPool", jsonFromWeightedPool<String>(parameters.weatherPool)},
    {"celestialFlags", state.celestialFlags}
  };
  if (auto terrestrial = dynamic_cast<TerrestrialWorldParameters const*>(&parameters))
    result["primaryBiome"] = terrestrial->primaryBiome;
  // A removed flag stays in celestialFlags as null so the mirror removes it
  // from the celestial entry too.
  return result;
}

bool WorldEnvironment::applyMirror(CelestialParameters& celestial, Json const& mirror) {
  auto visitable = celestial.visitableParameters();
  if (!visitable)
    return false;
  if (WorldParametersTypeNames.getRight(visitable->type()) != mirror.getString("type"))
    return false;

  auto updated = clone(visitable);
  updated->environmentStatusEffects = jsonToStringList(mirror.get("environmentStatusEffects", JsonArray()));
  updated->airless = mirror.getBool("airless", updated->airless);
  if (auto pool = mirror.optArray("weatherPool"))
    updated->weatherPool = jsonToWeightedPool<String>(*pool);
  if (auto terrestrial = as<TerrestrialWorldParameters>(updated)) {
    if (auto primaryBiome = mirror.optString("primaryBiome"))
      terrestrial->primaryBiome = *primaryBiome;
  }
  celestial.setVisitableParameters(updated);

  for (auto const& flag : mirror.getObject("celestialFlags", JsonObject()))
    celestial.setParameter(flag.first, flag.second);
  return true;
}

}
