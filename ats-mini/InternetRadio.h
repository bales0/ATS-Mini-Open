#pragma once

#ifdef ATS_UNIVERSAL

#include <cstdint>
#include <string_view>

namespace ats::localfm { struct PlaylistStation; }

namespace internetRadio {

constexpr unsigned stationCount = 250;
constexpr unsigned stationGroupCount = 8;
struct Station {
  char name[65]{};
  char url[513]{};
};
enum class Save { Ok, Busy, Invalid, Full, StorageError, Changed };
struct StationList {
  std::uint8_t ids[stationCount]{};
  std::uint8_t groups[stationCount]{};
  unsigned count = 0;
  unsigned revision = 0;
};
bool readStation(unsigned slot, Station& station);
StationList stationList();
unsigned snapshotStations(Station (&stations)[stationCount]);
unsigned stationRevision();
Save saveStation(unsigned slot, std::string_view name, std::string_view url, unsigned expected = UINT32_MAX);
Save renameStation(unsigned slot, std::string_view name, unsigned expected = UINT32_MAX);
Save arrangeStation(unsigned slot, unsigned group, int move = 0, unsigned expected = UINT32_MAX);
Save saveCatalogStation(const Station &station, const char *uuid);
Save savePlaylistStations(const ats::localfm::PlaylistStation *stations, unsigned count);
Save deleteStation(unsigned slot, unsigned expected = UINT32_MAX);
void start(unsigned slot, unsigned seconds);
void stop();
bool busy();
const char* description(bool czech = false);
std::uint32_t secondsDecoded();
unsigned bitrate();
unsigned peakBufferMs();
unsigned bufferMs();
unsigned minimumBufferMs();
unsigned maxReadMs();
struct Timing {
  unsigned dnsUs, connectUs, headersUs, decodeUs, feedUs, stopMs, restoreMs, stackFree;
  int httpStatus;
  const char *phase, *kind, *retryReasonEn, *retryReasonCs;
};
Timing timing();
unsigned starvationCount();
unsigned dmaUnderrunCount();
bool requestStationLogo();
unsigned hlsQuality();
Save setHlsQuality(unsigned quality);
unsigned reconnectAttempts();
int httpStatus();
void copyStationName(char* name, unsigned size);
void copySelectedName(char* name, unsigned size);
void copyStreamTitle(char* title, unsigned size);
#ifdef ATS_LOCAL_FM_LAB
std::uint32_t fixedPlaybackChannel();
Save setPlaybackChannel(std::uint32_t hz);
unsigned playbackChoiceCount();
std::uint32_t playbackChoice(unsigned index);
std::uint32_t playbackChannel();
void setPlaybackScreenVisible(bool visible);
void startPlayback(unsigned slot);
bool refreshPresetUrl(unsigned slot, unsigned expected = UINT32_MAX);
bool queueCatalogPlayback(const Station &station, const char *uuid);
void cancelCatalogPlayback();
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
unsigned localFmDeviationKhz();
bool setLocalFmDeviationKhz(unsigned khz);
// Read on the receiver task, alongside tuning and audio controls.
LabAudioStatus labAudioStatus();
struct LabTuning { std::uint32_t requested, confirmed, measuredAt; bool tone; };
LabTuning labTuning();
bool searchingPlaybackChannel();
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
