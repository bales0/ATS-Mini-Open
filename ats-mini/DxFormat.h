#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dx {

constexpr std::size_t headerSize = 64;
constexpr std::size_t maxRecordSize = 52;
constexpr std::size_t maxTextSize = 96;
constexpr std::int32_t unknownCoordinate = INT32_MIN;
constexpr std::uint32_t unknownErp = UINT32_MAX;

enum class Kind : std::uint8_t { Fm = 1, Shortwave = 2, Cty = 3 };

struct Location {
  std::int32_t latitude = unknownCoordinate;
  std::int32_t longitude = unknownCoordinate;

  bool valid() const
  {
    return latitude >= -90000000 && latitude <= 90000000 &&
           longitude >= -180000000 && longitude <= 180000000;
  }
};

struct Direction {
  double kilometres;
  double azimuth;
};

constexpr double EarthRadiusKm = 6371.0088;
constexpr double Pi = 3.14159265358979323846;

inline Direction direction(Location from, Location to)
{
  constexpr double radians = 0.017453292519943295;
  if(!from.valid() || !to.valid()) return {NAN, NAN};
  const double a = from.latitude * radians / 1e6;
  const double b = to.latitude * radians / 1e6;
  const double delta = std::remainder((double(to.longitude) - from.longitude) * radians / 1e6,
                                      360 * radians);
  const double east = std::sin(delta) * std::cos(b);
  const double north = std::cos(a) * std::sin(b) - std::sin(a) * std::cos(b) * std::cos(delta);
  const double cross = std::hypot(east, north);
  const double dot = std::sin(a) * std::sin(b) + std::cos(a) * std::cos(b) * std::cos(delta);
  const double km = EarthRadiusKm * std::atan2(cross, dot);
  return {km, cross < 1e-12 ? NAN : std::fmod(std::atan2(east, north) / radians + 360, 360)};
}

inline Location destination(Location origin, double azimuth, double kilometres)
{
  if(!origin.valid() || !std::isfinite(azimuth) || !std::isfinite(kilometres)) return {};
  constexpr double rad = Pi / 180;
  const double a = origin.latitude * rad / 1e6, b = azimuth * rad, distance = kilometres / EarthRadiusKm;
  const double north = std::sin(distance) * std::cos(b), east = std::sin(distance) * std::sin(b);
  const double x = std::cos(distance) * std::cos(a) - north * std::sin(a);
  const double z = std::cos(distance) * std::sin(a) + north * std::cos(a);
  const double lat = std::atan2(z, std::hypot(x, east));
  const double difference = std::atan2(east, x);
  return {std::int32_t(std::lround(lat * 1e6 / rad)),
          std::int32_t(std::lround(std::remainder(origin.longitude + difference * 1e6 / rad, 360e6)))};
}

struct MapExtent { double longitude, latitude, scale; };

inline MapExtent fitMap(const Location *points, unsigned count, Location anchor)
{
  if(!anchor.valid())
    for(unsigned i = 0; i < count && !anchor.valid(); ++i) anchor = points[i];
  if(!anchor.valid()) return {0, 0, 1};
  double west = 0, east = 0, south = anchor.latitude / 1e6, north = south;
  for(unsigned i = 0; i < count; ++i)
  {
    if(!points[i].valid()) continue;
    const double lon = std::remainder((double(points[i].longitude) - anchor.longitude) / 1e6, 360.);
    west = std::fmin(west, lon);
    east = std::fmax(east, lon);
    south = std::fmin(south, points[i].latitude / 1e6);
    north = std::fmax(north, points[i].latitude / 1e6);
  }
  const double scale = std::fmax(1., std::fmin(12., std::fmin(300 / std::fmax(1., east - west),
                                                           150 / std::fmax(1., north - south))));
  if(scale == 1) return {0, 0, 1};
  return {std::remainder(anchor.longitude / 1e6 + (west + east) / 2, 360.), (south + north) / 2, scale};
}

inline bool locator(const char *text, Location &point)
{
  const auto length = std::strlen(text);
  if(length != 4 && length != 6 && length != 8) return false;
  auto letter = [](char c) { return c >= 'a' && c <= 'z' ? c - 'a' : c - 'A'; };
  double lon = -180, lat = -90, width = 20, height = 10;
  for(std::size_t i = 0; i < length; i += 2)
  {
    const bool letters = i % 4 == 0;
    const int limit = i == 0 ? 18 : letters ? 24 : 10;
    const int x = letters ? letter(text[i]) : text[i] - '0';
    const int y = letters ? letter(text[i + 1]) : text[i + 1] - '0';
    if(x < 0 || x >= limit || y < 0 || y >= limit) return false;
    if(i) { width /= limit; height /= limit; }
    lon += x * width;
    lat += y * height;
  }
  point = {std::int32_t(std::lround((lat + height / 2) * 1e6)),
           std::int32_t(std::lround((lon + width / 2) * 1e6))};
  return true;
}

inline bool onAir(unsigned start, unsigned end, unsigned days, unsigned weekday, unsigned minute)
{
  if(weekday > 6 || minute >= 1440 || start >= 1440 || end > 1440) return false;
  if(start == end) return days & (1u << weekday);
  if(start < end) return minute >= start && minute < end && (days & (1u << weekday));
  if(minute >= start) return days & (1u << weekday);
  return minute < end && (days & (1u << ((weekday + 6) % 7)));
}

inline std::uint32_t sidebandFrequency(std::uint32_t dial, int sideband, float audioHz)
{
  if(!dial || (sideband != -1 && sideband != 1) || !std::isfinite(audioHz) ||
     audioHz < 0 || audioHz > 12000) return 0;
  const auto rf = std::int64_t(dial) + sideband * std::lround(audioHz);
  return rf > 0 && rf <= UINT32_MAX ? std::uint32_t(rf) : 0;
}

inline std::uint16_t u16(const std::uint8_t *p)
{
  return std::uint16_t(p[0]) | std::uint16_t(p[1]) << 8;
}

inline std::uint32_t u32(const std::uint8_t *p)
{
  return u16(p) | std::uint32_t(u16(p + 2)) << 16;
}

inline std::int32_t i32(const std::uint8_t *p)
{
  const auto value = u32(p);
  return value <= INT32_MAX ? std::int32_t(value) : -1 - std::int32_t(UINT32_MAX - value);
}

struct Header {
  std::uint32_t count, strings, checksum, source, validFrom, validUntil;
  std::uint16_t recordSize;
  char coverage[32];
};

inline bool dateValid(std::uint32_t date)
{
  const unsigned year = date / 10000, month = date / 100 % 100, day = date % 100;
  if(year < 1900 || year > 9999 || month < 1 || month > 12 || day < 1) return false;
  constexpr unsigned monthDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  return day <= monthDays[month - 1] + (month == 2 && leap);
}

inline bool parseHeader(const std::uint8_t *data, std::size_t fileSize, Kind kind, Header &header)
{
  if(fileSize < headerSize || std::memcmp(data, "ATDX", 4) ||
     (data[4] != 1 && !(kind == Kind::Shortwave && data[4] == 2)) ||
     data[5] != static_cast<std::uint8_t>(kind)) return false;
  const auto size = u16(data + 6);
  const auto count = u32(data + 8);
  const auto strings = u32(data + 12);
  if(size != (kind == Kind::Fm ? 40 : data[4] == 2 ? 52 : 44) || !count ||
     count > (fileSize - headerSize) / size || strings != headerSize + std::size_t(count) * size ||
     strings >= fileSize || !data[32] || !std::memchr(data + 32, 0, 32)) return false;
  header = {count, strings, u32(data + 16), u32(data + 20), u32(data + 24), u32(data + 28),
            size, {}};
  std::memcpy(header.coverage, data + 32, sizeof(header.coverage));
  return dateValid(header.source) && (!header.validFrom || dateValid(header.validFrom)) &&
         (!header.validUntil || dateValid(header.validUntil)) &&
         (!header.validFrom || !header.validUntil || header.validFrom <= header.validUntil);
}

struct Record {
  std::uint32_t hz;
  Location point;
  std::uint32_t erp, validFrom, validUntil;
  std::uint16_t pi, start, end;
  std::uint8_t days;
  std::uint32_t text[6]; // Name, site, country, transmitter ID, polarization/language, target.
};

inline bool parseRecord(const std::uint8_t *data, Kind kind, std::size_t stringSize, Record &record,
                        std::size_t size = 0)
{
  record = {};
  record.hz = u32(data);
  record.point = {i32(data + 4), i32(data + 8)};
  if(!record.point.valid() &&
     (record.point.latitude != unknownCoordinate || record.point.longitude != unknownCoordinate)) return false;
  unsigned textOffset, textCount;
  if(kind == Kind::Fm)
  {
    if(record.hz < 60000000 || record.hz > 110000000 || u16(data + 18)) return false;
    record.erp = u32(data + 12);
    record.pi = u16(data + 16);
    textOffset = 20;
    textCount = 5;
  }
  else if(kind == Kind::Shortwave)
  {
    if(record.hz < 100000 || record.hz >= 60000000) return false;
    record.erp = unknownErp;
    record.start = u16(data + 12);
    record.end = u16(data + 14);
    record.days = data[16];
    if(record.start >= 1440 || record.end > 1440 || !record.days ||
       record.days > 127 || data[17] || u16(data + 18)) return false;
    textOffset = 20;
    textCount = 6;
    if(size == 52)
    {
      record.validFrom = u32(data + 44);
      record.validUntil = u32(data + 48);
      if((record.validFrom && !dateValid(record.validFrom)) ||
         (record.validUntil && !dateValid(record.validUntil)) ||
         (record.validUntil && record.validFrom > record.validUntil)) return false;
    }
  }
  else
  {
    record.start = u16(data + 12); // CQ zone
    record.end = u16(data + 14);   // ITU zone
    if(record.hz || !record.point.valid() || record.start < 1 || record.start > 40 ||
       record.end < 1 || record.end > 90 || u32(data + 16) || u32(data + 36) || u32(data + 40)) return false;
    textOffset = 20;
    textCount = 4;
  }
  for(unsigned i = 0; i < textCount; ++i)
  {
    record.text[i] = u32(data + textOffset + 4 * i);
    if(record.text[i] >= stringSize) return false;
  }
  return record.text[0] && record.text[3] && (kind != Kind::Cty || (record.text[1] && record.text[2]));
}

inline bool dateInRange(unsigned date, unsigned first, unsigned last)
{
  return (!first || date >= first) && (!last || date <= last);
}

inline bool scheduled(const Header &header, const Record &record, unsigned weekday,
                      unsigned minute, unsigned date, unsigned yesterday)
{
  const unsigned startDate = record.start > record.end && minute < record.end ? yesterday : date;
  return startDate && dateInRange(startDate, header.validFrom, header.validUntil) &&
         dateInRange(startDate, record.validFrom, record.validUntil) &&
         onAir(record.start, record.end, record.days, weekday, minute);
}

template<typename Match>
inline bool resolveCallsign(const char *call, Match find)
{
  char key[24];
  const auto length = strlen(call);
  if(length < 3 || length >= sizeof(key) - 1) return false;
  key[0] = '=';
  for(size_t i = 0; i <= length; ++i)
  {
    const auto c = call[i];
    key[i + 1] = c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
  }
  if(strspn(key + 1, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/") != length) return false;
  if(find(key)) return true;
  char *base = key + 1;
  char *slash = strchr(base, '/');
  if(slash)
  {
    auto suffix = slash + 1;
    if(strchr(suffix, '/') || !strcmp(suffix, "MM") || !strcmp(suffix, "AM")) return false;
    if(!strcmp(suffix, "P") || !strcmp(suffix, "M") || !strcmp(suffix, "QRP"))
    {
      *slash = 0;
      if(find(key)) return true;
    }
    else
    {
      if(find(base)) return true;
      *slash = 0;
      const bool leftCall = strlen(base) >= 4 && strpbrk(base, "0123456789");
      const bool rightCall = strlen(suffix) >= 4 && strpbrk(suffix, "0123456789");
      if(leftCall == rightCall) return false;
      const char *portable = leftCall ? suffix : base;
      if(!*portable || strspn(portable, "0123456789") == strlen(portable)) return false;
      return find(portable);
    }
  }
  for(auto end = base + strlen(base); end > base; *--end = 0)
    if(find(base)) return true;
  return false;
}

inline std::uint32_t crc32(std::uint32_t crc, const std::uint8_t *bytes, std::size_t length)
{
  constexpr std::uint32_t polynomial[] = {
    0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
    0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c
  };
  crc = ~crc;
  while(length--)
  {
    crc ^= *bytes++;
    crc = polynomial[crc & 15] ^ (crc >> 4);
    crc = polynomial[crc & 15] ^ (crc >> 4);
  }
  return ~crc;
}

} // namespace dx
