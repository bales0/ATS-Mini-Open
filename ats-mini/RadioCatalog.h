#pragma once
#ifdef ATS_UNIVERSAL
#include "InternetRadio.h"
#include <memory>

namespace radioCatalog {
constexpr unsigned pageSize = 20;
enum class Filter { Popular, Name, Country, Tag, Language };
enum class State { Idle, Loading, Ready, Offline, Clock, Memory, Http, Limited, Invalid };
struct Entry {
  internetRadio::Station station;
  char uuid[37]{}, country[3]{}, codec[13]{};
  unsigned bitrate = 0;
  bool hls = false;
};
struct Status {
  State state{};
  unsigned generation = 0, count = 0, offset = 0;
  bool more = false;
};
bool search(Filter filter, std::string_view value, unsigned offset);
bool page(bool next);
void cancel();
Status status();
bool read(unsigned generation, unsigned index, Entry &entry);
void reportPlay(const internetRadio::Station &station, const char *uuid);
unsigned recentCount();
bool readRecent(unsigned index, Entry &entry);
void clearRecent();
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
