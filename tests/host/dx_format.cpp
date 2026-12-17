#include "DxFormat.h"

#include <cassert>
#include <fstream>
#include <iterator>
#include <vector>

static void checkDatabase(const char *path, dx::Kind kind)
{
  std::ifstream input(path, std::ios::binary);
  std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
  assert(bytes.size() >= dx::headerSize);
  dx::Header header{};
  assert(dx::parseHeader(bytes.data(), bytes.size(), kind, header));
  assert(!dx::parseHeader(bytes.data(), header.strings, kind, header));
  std::memset(bytes.data() + 16, 0, 4);
  assert(dx::crc32(0, bytes.data(), bytes.size()) == header.checksum);
  bytes.back() ^= 1;
  assert(dx::crc32(0, bytes.data(), bytes.size()) != header.checksum);
  bytes.back() ^= 1;
  std::uint32_t previous = 0;
  unsigned sameFrequency = 0, samePi = 0;
  for(std::uint32_t i = 0; i < header.count; ++i)
  {
    dx::Record record{};
    const auto *raw = bytes.data() + dx::headerSize + i * header.recordSize;
    assert(dx::parseRecord(raw, kind, bytes.size() - header.strings, record));
    assert(record.hz >= previous);
    if(kind == dx::Kind::Fm && record.hz == 99100000) {
      ++sameFrequency;
      if(record.pi == 0xab01) ++samePi;
    }
    for(auto offset : record.text)
      assert(std::memchr(bytes.data() + header.strings + offset, 0,
                        bytes.size() - header.strings - offset));
    previous = record.hz;
  }
  if(kind == dx::Kind::Fm) {
    assert(sameFrequency == 3 && samePi == 2 && previous == 99200000);
  } else assert(previous == 6000500);
  auto *raw = bytes.data() + dx::headerSize;
  std::memset(raw + 20, 0xff, 4);
  dx::Record record{};
  assert(!dx::parseRecord(raw, kind, bytes.size() - header.strings, record));
  bytes[4] = 2;
  assert(!dx::parseHeader(bytes.data(), bytes.size(), kind, header));
}

int main(int argc, char **argv)
{
  assert(argc == 3);
  checkDatabase(argv[1], dx::Kind::Fm);
  checkDatabase(argv[2], dx::Kind::Shortwave);
  dx::Location point;
  assert(dx::locator("JN79", point));
  assert(point.latitude == 49500000 && point.longitude == 15000000);
  assert(dx::locator("jn79aa50", point));
  assert(!dx::locator("SS00", point));
  assert(!dx::locator("JN79zz", point));
  const auto across = dx::direction({0, 179000000}, {0, -179000000});
  assert(std::abs(across.azimuth - 90) < 0.01 && std::abs(across.kilometres - 222.39) < 0.01);
  assert(std::isnan(dx::direction(point, point).azimuth));
  assert(std::isnan(dx::direction({}, point).kilometres));
  assert(dx::onAir(23 * 60, 60, 1 << 4, 4, 23 * 60));
  assert(dx::onAir(23 * 60, 60, 1 << 4, 5, 59));
  assert(!dx::onAir(23 * 60, 60, 1 << 4, 5, 60));
  assert(!dx::onAir(23 * 60, 60, 1 << 4, 4, 59));
  assert(dx::onAir(0, 1440, 0x7f, 6, 1439));
  assert(dx::onAir(1380, 60, 1 << 6, 0, 0));
  assert(dx::dateValid(20240229) && !dx::dateValid(20250229));
  assert(dx::sidebandFrequency(14074000, 1, 1500.2f) == 14075500);
  assert(dx::sidebandFrequency(7074000, -1, 1500.7f) == 7072499);
  assert(!dx::sidebandFrequency(7074000, 0, 1500));
  assert(!dx::sidebandFrequency(7074000, -1, NAN));
}
