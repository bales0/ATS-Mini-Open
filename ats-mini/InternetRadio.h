#pragma once

#ifdef ATS_UNIVERSAL

#include <cstdint>
#include <string_view>

namespace internetRadio {

constexpr unsigned stationCount = 3;
enum class Save { Ok, Busy, Invalid, StorageError };
Save setUrl(unsigned slot, std::string_view url);
void start(unsigned slot, unsigned seconds);
void stop();
bool busy();
const char* description(bool czech = false);
std::uint32_t secondsDecoded();
unsigned bitrate();
unsigned peakBufferMs();
unsigned reconnectAttempts();
int httpStatus();
void copyStationName(char* name, unsigned size);
void copyStreamTitle(char* title, unsigned size);
#ifdef ATS_LOCAL_FM_LAB
void startLab(unsigned slot, bool tone);
std::uint32_t labChannel();
bool ownsRadio();
void tickLab();
bool stopForPower();
#endif

} // namespace internetRadio

#endif
