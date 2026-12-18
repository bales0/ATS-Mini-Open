#pragma once

#include <cstddef>

namespace dx {
inline constexpr const char *routeUpload = "/dx-routes.tmp";
std::size_t routeUploadLimit();
bool installHfRoutes();
constexpr std::size_t HfRouteUrlSize = 240;
void hfRouteUrl(char (&url)[HfRouteUrlSize]);
bool setHfRouteUrl(const char *url);
void openConditions(bool weather);
void refreshConditions();
void rotateConditions(int amount);
void adjustConditions(int amount);
void cancelConditions();
unsigned hfAutoMinutes();
bool setHfAuto(unsigned minutes);
unsigned weatherAutoMinutes();
bool setWeatherAuto(unsigned minutes);
bool conditionsTick(bool visible);
void drawConditions();
bool conditionsBusy();
}
