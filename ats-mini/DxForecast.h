#pragma once

#include "DxFormat.h"

#include <tuple>

namespace dx {

struct RouteRecord {
  Location rx, tx;
  uint32_t hz, basicMufHz, operationalMufHz;
  uint16_t year, reliability;
  uint8_t month, hour, path, required;
  char target[24];

  auto key() const
  {
    return std::tuple(rx.latitude, rx.longitude, tx.latitude, tx.longitude, path, year, month, hour, hz);
  }

  bool valid() const
  {
    const auto *end = static_cast<const char *>(memchr(target, 0, sizeof(target)));
    if(!rx.valid() || !tx.valid() || (rx.latitude == tx.latitude && rx.longitude == tx.longitude) ||
       hz < 2000000 || hz > 30000000 || basicMufHz > 100000000 || operationalMufHz > 100000000 ||
       year < 1900 || year > 2099 || reliability > 10000 || month < 1 || month > 12 ||
       hour > 23 || path > 1 || required > 100 || !end || end == target) return false;
    for(auto *p = target; p < end; ++p)
      if(*p < 32 || *p > 126) return false;
    return true;
  }
};

struct RouteHeader {
  char magic[4];
  uint32_t count, checksum, reserved;
};
static_assert(sizeof(RouteHeader) == 16 && sizeof(RouteRecord) == 60);
constexpr auto RouteLimit = sizeof(RouteHeader) + 1024 * sizeof(RouteRecord);

} // namespace dx
