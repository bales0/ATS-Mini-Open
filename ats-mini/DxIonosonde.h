#pragma once

#include "DxFormat.h"

namespace dx {
constexpr unsigned SoundingLimit = 144;
constexpr uint32_t SoundingAge = 3600;
constexpr unsigned SoundingQuality = 70;
constexpr uint32_t IonosondeVersion = 0x494f4e31;

struct Sounding {
  Location location;
  uint32_t utc;
  float fof2, muf3000;
  uint8_t quality;
  char code[7];
};

struct IonosondeData {
  uint32_t version = IonosondeVersion, fetched{}, count{}, checksum{};
  Sounding stations[SoundingLimit]{};
};

class IonosondeReader {
public:
  IonosondeReader(IonosondeData &data, uint32_t now) : data(data), now(now) {}
  bool write(const char *bytes, size_t count);
  bool finish() const { return state == State::End && data.count; }

private:
  enum class State { Start, First, Object, Separator, Next, End, Error };
  bool readObject();
  IonosondeData &data;
  uint32_t now;
  State state = State::Start;
  unsigned used{}, depth{};
  char item[2048]{}, brackets[8]{};
  bool quoted{}, escaped{};
};
}
