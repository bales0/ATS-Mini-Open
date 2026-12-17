#pragma once

namespace dx {
void openConditions(bool weather);
void refreshConditions();
void rotateConditions(int amount);
void adjustConditions(int amount);
void cancelConditions();
unsigned hfAutoMinutes();
bool setHfAuto(unsigned minutes);
bool conditionsTick(bool visible);
void drawConditions();
bool conditionsBusy();
}
