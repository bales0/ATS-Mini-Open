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
struct LabAudioStatus {
  bool measured, muted;
  unsigned rssi, snr;
};
void startLab(unsigned slot, bool tone);
std::uint32_t labChannel();
std::uint32_t labChannel(bool oirt);
bool setLabChannel(std::uint32_t hz, bool oirt);
bool labOirt();
bool setLabBand(bool oirt);
// Read on the receiver task, alongside tuning and audio controls.
LabAudioStatus labAudioStatus();
struct LabTuning { std::uint32_t requested, confirmed, measuredAt; bool tone; };
LabTuning labTuning();
bool labRestoreFailed();
void retryLabRestore();
bool takeLabFlash(bool receiver);
void releaseLabFlash(bool receiver);
class FlashWriteGuard {
  bool held = takeLabFlash(false);
public:
  FlashWriteGuard() = default;
  FlashWriteGuard(const FlashWriteGuard&) = delete;
  ~FlashWriteGuard() { if(held) releaseLabFlash(false); }
  explicit operator bool() const { return held; }
};
bool ownsRadio();
void tickLab();
bool stopForPower();
#ifdef ATS_LOCAL_FM_DIAG
void noteLabPreferenceWrite();
#endif
#endif

} // namespace internetRadio

#endif
