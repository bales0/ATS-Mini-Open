#ifdef ATS_UNIVERSAL

#include "HardwareProfile.h"
#include "Storage.h"

namespace {
constexpr char ProfileNamespace[] = "hwprofile";
constexpr char WiringKey[] = "wiring1";
constexpr uint8_t Stock = 0;
constexpr uint8_t Adc1Mod = 1;
bool modifiedWiring = false;
}

bool usesAdc1Audio() { return modifiedWiring; }

void loadHardwareProfile() {
  Preferences profile;
  modifiedWiring = profile.begin(ProfileNamespace, true, STORAGE_PARTITION) &&
                   profile.getUChar(WiringKey, Stock) == Adc1Mod;
}

bool saveHardwareProfile(bool modified) {
  Preferences profile;
  // Only the next boot reads the new wiring.
  return profile.begin(ProfileNamespace, false, STORAGE_PARTITION) &&
         profile.putUChar(WiringKey, modified ? Adc1Mod : Stock) == sizeof(uint8_t);
}

#endif
