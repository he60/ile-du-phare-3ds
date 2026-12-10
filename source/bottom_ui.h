#pragma once
#include <stdbool.h>

typedef struct
{
	float px, pz, camYaw;
	float boatX, boatZ;
	bool  inBoat, nearBoat, canLand, nearNpc, nearLh;
	bool  isNight, paused, dayOnly, wideMode, firstPerson, is3D;
	bool  inTitle, lhLit, hasDialog, inGfxMenu;
	bool  gfxFragLight, gfxPointLights, gfxAO, gfxRimLight;
	bool  gfxWaterRefl, gfxWaterRtx, gfxShadows, gfxBloom;
	const char* dlgLine1;
	const char* dlgLine2;
	const char* dlgLine3;
	const char* questHint;
	float tod, sat, playTimer, bestTime;
	int   crystalsGot, crystalsTotal, hp, maxHp;
	int   bossHp, bossMaxHp;   // >0 quand le joueur combat le Boss du Phare
	bool  gameWon;
	int   fps;
	float cpu, gpu, cmd;
	const float* crystalPos;   // 3 floats par cristal (x, z, nightOnly: 0/1)
	const bool*  crystalGot;
} BottomState;

typedef float (*GroundFn)(float x, float z);

void bottomInit(GroundFn gfn, float waterY);
void bottomDraw(const BottomState* st);
