#pragma once
#ifdef ATS_UNIVERSAL
#include "InternetRadio.h"
#include <memory>

namespace radioCatalog {
constexpr unsigned pageSize = 20;
constexpr unsigned unknownTotal = UINT32_MAX;
enum class Filter { Popular, Name, Country, Tag, Language, All, Countries, Tags, Languages };
enum class Surface { Receiver, Web };
enum class State { Idle, Loading, Ready, Offline, Clock, Memory, Http, Limited, Invalid, AudioBusy };
inline bool category(Filter filter) { return filter >= Filter::Countries; }
inline bool canRefine(Filter filter) { return filter >= Filter::Country && filter <= Filter::Language; }
struct Entry {
  internetRadio::Station station;
  char uuid[37]{}, country[3]{}, codec[13]{};
  unsigned bitrate = 0;
  unsigned stationCount = 0;
  unsigned position = 0;
  bool hls = false;
};
struct Status {
  State state{};
  unsigned generation = 0, count = 0, offset = 0;
  bool more = false;
  Filter filter = Filter::Popular;
  unsigned before = 0, after = 0;
  bool nextCached = false, nextPending = false;
  unsigned total = unknownTotal;
};
bool search(Filter filter, std::string_view value, unsigned offset, Surface surface = Surface::Receiver);
bool searchWithin(unsigned generation, std::string_view name, Surface surface = Surface::Receiver);
bool page(bool next, Surface surface = Surface::Receiver);
bool refresh(Surface surface = Surface::Receiver);
void cancel(Surface surface = Surface::Receiver);
Status status(Surface surface = Surface::Receiver);
struct NetworkStats { unsigned duringPlayback, deferred, maxConnectMs; };
NetworkStats networkStats();
bool read(unsigned generation, unsigned index, Entry &entry, Surface surface = Surface::Receiver);
bool readAdjacent(unsigned generation, int index, Entry &entry);
unsigned requestStationUrl(const char *uuid);
bool stationUrlResult(unsigned generation, char (&url)[513]);
void reportPlay(const internetRadio::Station &station, const char *uuid);
void playbackEnded();
unsigned recentCount();
bool readRecent(unsigned index, Entry &entry);
void clearRecent();
void serviceHistory();
enum class LogoState { Idle, Loading, Ready, Missing, Unsupported, Memory, Unavailable };
void clearLogo();
void requestPlayingLogo(const char *uuid);
LogoState logoStatus();
struct Logo {
  std::shared_ptr<const uint8_t> bytes;
  size_t size = 0;
  const char *type = nullptr;
};
Logo readLogo();
}
#endif
