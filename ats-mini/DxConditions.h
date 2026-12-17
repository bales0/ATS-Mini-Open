#pragma once

namespace dx {
void openConditions(bool weather);
void refreshConditions();
bool conditionsTick(bool visible);
void drawConditions(int x, int y, int width);
bool conditionsBusy();
}
