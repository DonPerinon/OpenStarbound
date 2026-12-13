#include "StarDamageBarEntity.hpp"

namespace Star {

EnumMap<DamageBarType> const DamageBarTypeNames{
  {DamageBarType::Default, "Default"},
  {DamageBarType::None, "None"},
  {DamageBarType::Special, "Special"}
};

char const* const DamageBarStatusProperty = "damageBar";

DamageBarType damageBarFromStatusProperty(Json const& value, DamageBarType fallback) {
  if (!value.isType(Json::Type::String))
    return fallback;
  return DamageBarTypeNames.maybeLeft(value.toString()).value(fallback);
}

}
