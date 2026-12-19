#include "DxIonosonde.h"

#include <cassert>
#include <fstream>
#include <iterator>
#include <string>

int main(int argc, char **argv)
{
  constexpr uint32_t now = 1767225600; // 2026-01-01 00:00 UTC
  const std::string first = R"({"station":{"code":"AA001","latitude":"51.5","longitude":"359.8"},"time":"2025-12-31T23:44:00","cs":95,"fof2":5,"mufd":14})";
  const std::string updated = R"({"station":{"code":"AA001","latitude":51.5,"longitude":-0.2},"time":"2026-01-01T00:00:00Z","cs":80,"fof2":6,"mufd":16})";
  const std::string missing = R"({"station":{"code":"BB001","latitude":0,"longitude":0},"time":"2026-01-01T00:00:00","cs":0,"fof2":null,"mufd":null})";
  const std::string stale = R"({"station":{"code":"CC001","latitude":0,"longitude":0},"time":"2025-12-31T22:59:59","cs":90,"fof2":5,"mufd":14})";
  const std::string invalid = R"({"station":{"code":"DD001","latitude":0,"longitude":0},"time":"2025-12-32T00:00:00","cs":90,"fof2":5,"mufd":14})";
  auto read = [](const std::string &body, dx::IonosondeData &snapshot, uint32_t utc) {
    dx::IonosondeReader parser(snapshot, utc);
    for(size_t i = 0; i < body.size(); ++i)
      if(!parser.write(body.data() + i, 1)) return false;
    return parser.finish();
  };
  dx::IonosondeData snapshot{};
  assert(read("[" + first + "," + updated + "," + missing + "," + stale + "," + invalid + "]\r\n", snapshot, now));
  assert(snapshot.count == 1 && snapshot.stations[0].fof2 == 6);
  assert(snapshot.stations[0].location.longitude == -200000);
  snapshot = {};
  assert(!read("[" + first + ",]", snapshot, now));
  snapshot = {};
  assert(!read("[" + first, snapshot, now));
  snapshot = {};
  assert(!read("[{}]", snapshot, now));
  snapshot = {};
  assert(!read("[{\"station\":\"" + std::string(2200, 'a') + "\"}]", snapshot, now));
  snapshot = {};
  assert(!read("[" + first + "] []", snapshot, now));
  if(argc == 3)
  {
    std::ifstream file(argv[1], std::ios::binary);
    assert(file);
    const std::string body{std::istreambuf_iterator<char>(file), {}};
    snapshot = {};
    assert(read(body, snapshot, std::stoul(argv[2])));
  }
}
