#pragma once

#include "StarPortraitEntity.hpp"
#include "StarJson.hpp"

namespace Star {

STAR_CLASS(DamageBarEntity);

enum class DamageBarType : uint8_t {
  Default,
  None,
  Special
};
extern EnumMap<DamageBarType> const DamageBarTypeNames;

// sb2 fork (F11): NPCs read their damage bar from this status property
// ("Default", "None" or "Special"). It is networked and saved with the status
// controller, so no protocol or save format change is needed.
extern char const* const DamageBarStatusProperty;

// Damage bar named by a status property value; null, non-string or unknown
// names give the fallback.
DamageBarType damageBarFromStatusProperty(Json const& value, DamageBarType fallback);

class DamageBarEntity : public virtual PortraitEntity {
public:
  virtual float health() const = 0;
  virtual float maxHealth() const = 0;
  virtual DamageBarType damageBar() const = 0;
};

}
