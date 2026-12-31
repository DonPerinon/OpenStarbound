#pragma once

// sb2: F47 runtime change of a world's environment (hazard status effects,
// airless, weather pool) with a reversible snapshot of the original and a
// mirror into the celestial database.  Design: docs/terraforming.md
// sections 3, 8 and 18 in the sb2 mod repository, engine row F47.
//
// This header holds the pure parts (config, persisted state, edits on a copy
// of the world parameters, the celestial mirror) so they can be tested
// without a running world.  WorldServer owns one WorldEnvironmentState and
// applies the edited copy (WorldServer::editEnvironment).

#include "StarWorldParameters.hpp"
#include "StarCelestialParameters.hpp"

namespace Star {

STAR_EXCEPTION(WorldEnvironmentException, StarException);

// /configs/sb2_environment.config
struct WorldEnvironmentConfig {
  // Master switch.  The fork ships it false: every setter answers
  // "disabled" and nothing changes, so upstream behaviour is unchanged.
  bool enabled = false;
  // Copy the environment into the celestial database (navigation, planet
  // info, celestial.visitableParameters) whenever it changes.
  bool mirrorToCelestial = true;
  // Also mirror effects, airless and primary biome after the vanilla
  // world.setPlanetType (which only mirrors type name and weather).
  bool mirrorPlanetType = true;
  // Upper bound for world.setEnvironmentStatusEffects.
  size_t maxEffects = 32;
  // Celestial flags (world.setCelestialFlag) must start with this prefix so a
  // script cannot overwrite the generator's celestial parameters.
  String celestialFlagPrefix = "sb2_";

  // Throws WorldEnvironmentException on an unknown schema_version or bad
  // values.  A null Json gives the defaults.
  static WorldEnvironmentConfig fromJson(Json const& json);
};

// The editable fields of VisitableWorldParameters.
struct WorldEnvironmentFields {
  StringList environmentStatusEffects;
  bool airless = false;
  WeatherPool weatherPool;
  // Biome whose weather pool is in use after setWeatherFromBiome, none for
  // the world's own pool.
  Maybe<String> weatherBiome;

  static WorldEnvironmentFields capture(VisitableWorldParameters const& parameters, Maybe<String> weatherBiome = {});
  void applyTo(VisitableWorldParameters& parameters) const;

  Json toJson() const;
  static WorldEnvironmentFields fromJson(Json const& json);
};

// Persisted in the world metadata under "sb2Environment".
struct WorldEnvironmentState {
  // Present once the environment was first changed; restored by reset.
  Maybe<WorldEnvironmentFields> original;
  Maybe<String> weatherBiome;
  // Flags mirrored into the celestial json parameters.  A removed flag stays
  // here as null so the mirror removes it from the celestial entry as well.
  JsonObject celestialFlags;

  // Original snapshot present or any non-null celestial flag.
  bool modified() const;

  Json toJson() const;
  // Throws WorldEnvironmentException on an unknown version (no silent
  // corruption: the world refuses to load rather than dropping the snapshot).
  static WorldEnvironmentState fromJson(Json const& json);
};

namespace WorldEnvironment {
  int const StateVersion = 1;

  // Copy of the parameters with the same concrete type.
  VisitableWorldParametersPtr clone(VisitableWorldParametersConstPtr const& parameters);

  // Validates a requested effect list: every name must be a known unique
  // status effect, at most maxEffects names.  Duplicates are dropped (first
  // occurrence kept) from `effects` in place.  Returns the error, if any;
  // on error `effects` is unspecified and must not be applied.
  Maybe<String> checkEffects(StringList& effects, size_t maxEffects, function<bool(String const&)> const& known);

  // Lua view of world.environmentParameters().
  Json describe(VisitableWorldParameters const& parameters, WorldEnvironmentState const& state, bool enabled);

  // Data sent from the world to the universe for the celestial mirror.
  Json mirrorData(VisitableWorldParameters const& parameters, WorldEnvironmentState const& state);

  // Applies mirrorData onto the celestial parameters of the planet.  Returns
  // false (and changes nothing) when the celestial entry has no visitable
  // parameters or a different world type.
  bool applyMirror(CelestialParameters& celestial, Json const& mirror);
}

}
