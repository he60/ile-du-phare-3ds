#pragma once
#include <stdbool.h>

// Thèmes musicaux (façon Wind Waker)
typedef enum
{
	TRACK_MAIN_ISLAND = 0, // Île principale (jour) : paisible et enjoué
	TRACK_SEA,             // En barque sur l'océan : épique et entraînant
	TRACK_ISLET,           // Îlots lointains : mystérieux / exploration
	TRACK_NIGHT,           // Nuit sur les îles : berceuse étoilée
} MusicTrack;

void audioInit(void);
void audioExit(void);
// track = thème actif, islandId = 0..4 pour varier légèrement la tonalité des îlots
void audioUpdate(MusicTrack track, int islandId, bool inBoat, float boatSpd);
bool audioIsAvailable(void);

void audioPlayJump(void);
void audioPlayCrystal(bool lunar);
void audioPlaySplash(void);
void audioPlayWin(void);
void audioPlayAttack(void);
void audioPlayHit(void);
void audioPlayHurt(void);
