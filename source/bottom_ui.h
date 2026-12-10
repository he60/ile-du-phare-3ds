#pragma once
#include <stdbool.h>

typedef struct
{
	float px, pz, camYaw;
	float boatX, boatZ;
	bool  inBoat, nearBoat, canLand;
	bool  isNight, paused, dayOnly, wideMode, firstPerson, is3D;
	float tod, sat, playTimer;
	int   crystalsGot, crystalsTotal;
	bool  gameWon;
	int   fps;
	float cpu, gpu, cmd;
	const float* crystalPos;   // 3 floats par cristal (x, z, nightOnly: 0/1)
	const bool*  crystalGot;
} BottomState;

typedef float (*GroundFn)(float x, float z);

void bottomInit(GroundFn gfn, float waterY);
void bottomDraw(const BottomState* st);
