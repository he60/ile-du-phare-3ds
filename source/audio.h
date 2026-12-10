#pragma once
#include <stdbool.h>

void audioInit(void);
void audioExit(void);
void audioUpdate(bool inBoat, bool isNight, float boatSpd);
bool audioIsAvailable(void);

void audioPlayJump(void);
void audioPlayCrystal(bool lunar);
void audioPlaySplash(void);
void audioPlayWin(void);
