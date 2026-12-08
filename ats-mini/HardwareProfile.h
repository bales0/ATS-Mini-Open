#pragma once

#if defined(ATS_ADC1_MOD) && defined(LILYGO_SI473X)
#error ADC1_MOD pin routing is only supported on the ATS-Mini V4/V4B.
#endif

#if defined(ATS_UNIVERSAL) && !defined(ATS_ADC1_MOD)
#error ATS_UNIVERSAL requires ATS_ADC1_MOD to include the audio engine.
#endif

#ifdef ATS_UNIVERSAL
bool usesAdc1Audio();
void loadHardwareProfile();
bool saveHardwareProfile(bool modified);
#elif defined(ATS_ADC1_MOD)
inline constexpr bool usesAdc1Audio() { return true; }
#else
inline constexpr bool usesAdc1Audio() { return false; }
#endif
