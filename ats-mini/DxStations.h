#pragma once

#include "DxFormat.h"

namespace dx {

const char *databasePath(Kind kind);
const char *uploadPath(Kind kind);
const char *pendingPath(Kind kind);
const char *databaseStatus(Kind kind);
bool setHome(Location position);
Location home();

void openInfo();
void rotateInfo(int amount);
void toggleRadar();
bool tick(bool visible);
void drawInfo(int x, int y, int width);
void radarGrid(int x, int y, int radius);
void radarPoint(Direction path, int x, int y, int radius, double scale, bool selected);
bool selectedTransmitter(char *id, std::size_t capacity, Direction &path);
bool channelName(std::uint32_t hz, Kind kind, char (&name)[maxTextSize]);

} // namespace dx
