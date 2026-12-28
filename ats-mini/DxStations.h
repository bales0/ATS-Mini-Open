#pragma once

#include "DxFormat.h"

struct StationSchedule;

namespace dx {

const char *databasePath(Kind kind);
const char *uploadPath(Kind kind);
const char *pendingPath(Kind kind);
const char *databaseStatus(Kind kind);
bool databaseMetadata(Kind kind, Header &header, std::size_t &size);
enum class ScheduleSearch { Exact, Next, Previous, Same, NextSame };
bool indexedSchedule(ScheduleSearch search, std::uint16_t frequency, std::size_t *offset,
                     StationSchedule &entry, bool &active);
bool scheduleAvailable();
struct Entity {
  char name[maxTextSize];
  char code[maxTextSize];
  Location point;
  unsigned cq, itu;
};
bool callsignEntity(const char *call, Entity &entity);
bool setHome(Location position);
Location home();

void openInfo();
void rotateInfo(int amount);
void nextStationView();
bool adjustStationMap(int amount);
bool controlStationMap();
bool stationMapVisible();
void drawStationMap();
struct SolarPosition;
enum class MapPreset { World, Fit, Detail, Europe, Azimuthal };
struct MapView {
  static constexpr uint32_t settleMs = 180;
  MapPreset preset = MapPreset::World;
  int control = 0, zoom = 0, east = 0, north = 0;
  bool borders = true, longPath = false;
  void nextControl();
  void adjust(int amount);
  bool takeSettledRedraw(uint32_t now);
  bool preview(uint32_t now);
  const char *label(bool czech = false) const;
private:
  uint32_t lastMotion = 0;
  bool redrawDetail = false;
};
void drawDxMap(const char *title, Location origin, const Location *points, unsigned count,
               Location selected, MapView &view, bool drawPath = true, int viewportWidth = 0);
void dxMapCaption(const char *caption, const char *details, const char *controls, int viewportWidth = 0);
void radarStations(Location origin, const Location *points, unsigned count, Location selected,
                   int x, int y, int radius, double scale);
void drawWorldMap(const char *title, Location origin, const SolarPosition *sun = nullptr, bool zoom = false);
void worldMarker(Location point, bool selected = false);
void worldCaption(const char *caption, const char *controls);
bool tick(bool visible);
void drawInfo(int x, int y, int width);
void radarGrid(int x, int y, int radius);
void radarPoint(Direction path, int x, int y, int radius, double scale, bool selected);
bool selectedTransmitter(char *id, std::size_t capacity, Direction &path);
bool channelName(std::uint32_t hz, Kind kind, char (&name)[maxTextSize]);

} // namespace dx
