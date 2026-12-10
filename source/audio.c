#include "audio.h"
#include <3ds.h>
#include <math.h>
#include <string.h>

#define AUDIO_RATE    22050
#define BUF_SAMPLES   1024
#define MAX_SFX       8

typedef enum { SFX_NONE, SFX_TONE, SFX_NOISE } SfxType;

typedef struct
{
	SfxType type;
	float   t, dur;
	float   f0, f1;     // fréquence début -> fin
	float   amp, pan;   // pan: -1 gauche .. +1 droite
	float   delay;      // délai avant déclenchement (sec)
	float   ph;
} Sfx;

static bool       audioOk = false;
static s16*       audioBuf = NULL;
static ndspWaveBuf wbuf[2];
static int        nextBuf = 0;
static Sfx        sfx[MAX_SFX];

// État du synthé d'ambiance (vagues + accords + mélodie)
static u32   noiseRng = 0x12345678u;
static float lpL = 0.0f, lpR = 0.0f;
static float musicT = 0.0f;
static float padPh[4] = { 0 };
static float melPh = 0.0f, melFreq = 523.25f, melEnv = 0.0f, melPan = 0.0f;
static int   lastStep = -1;
static float waveVol = 0.10f;
static bool  curNight = false;

static float nrand(void)
{
	noiseRng = noiseRng * 1664525u + 1013904223u;
	return ((s32)(noiseRng >> 8) * (1.0f / 8388608.0f)) - 1.0f;
}

static void addSfx(SfxType type, float f0, float f1, float dur, float amp, float pan, float delay)
{
	if (!audioOk) return;
	for (int i = 0; i < MAX_SFX; i++)
	{
		if (sfx[i].type == SFX_NONE)
		{
			sfx[i] = (Sfx){ type, 0.0f, dur, f0, f1, amp, pan, delay, 0.0f };
			return;
		}
	}
}

void audioPlayJump(void)
{
	addSfx(SFX_TONE, 240.0f, 520.0f, 0.14f, 0.22f, 0.0f, 0.0f);
}

void audioPlayCrystal(bool lunar)
{
	if (lunar)
	{
		// Carillon lunaire mystique (La - Mi - Si - Do#)
		addSfx(SFX_TONE,  880.0f,  880.0f, 0.35f, 0.24f, -0.35f, 0.00f);
		addSfx(SFX_TONE, 1318.5f, 1318.5f, 0.40f, 0.22f,  0.35f, 0.07f);
		addSfx(SFX_TONE, 1975.5f, 1975.5f, 0.55f, 0.20f,  0.00f, 0.14f);
	}
	else
	{
		// Carillon solaire brillant (Do - Mi - Sol - Do aigu)
		addSfx(SFX_TONE,  784.0f,  784.0f, 0.28f, 0.22f, -0.30f, 0.00f);
		addSfx(SFX_TONE, 1046.5f, 1046.5f, 0.32f, 0.22f,  0.30f, 0.06f);
		addSfx(SFX_TONE, 1568.0f, 1568.0f, 0.45f, 0.20f,  0.00f, 0.12f);
	}
}

void audioPlaySplash(void)
{
	addSfx(SFX_NOISE, 600.0f, 180.0f, 0.24f, 0.28f, 0.0f, 0.0f);
	addSfx(SFX_TONE,  180.0f,  95.0f, 0.16f, 0.18f, 0.0f, 0.02f);
}

void audioPlayWin(void)
{
	static const float notes[5] = { 523.25f, 659.25f, 783.99f, 1046.5f, 1318.5f };
	for (int i = 0; i < 5; i++)
		addSfx(SFX_TONE, notes[i], notes[i], 0.45f, 0.24f, (i - 2) * 0.2f, i * 0.10f);
}

static void fillBuffer(s16* out, int nsamples)
{
	// Accords jour (Cmaj7, Am7, Fmaj7, G6) et nuit (Am9, Fmaj7, Dm7, Em7)
	static const float dayChords[4][4] = {
		{ 130.81f, 196.00f, 246.94f, 329.63f },
		{ 110.00f, 164.81f, 220.00f, 261.63f },
		{  87.31f, 130.81f, 174.61f, 220.00f },
		{  98.00f, 146.83f, 196.00f, 246.94f },
	};
	static const float nightChords[4][4] = {
		{ 110.00f, 164.81f, 246.94f, 261.63f },
		{  87.31f, 130.81f, 174.61f, 220.00f },
		{  73.42f, 130.81f, 174.61f, 220.00f },
		{  82.41f, 123.47f, 164.81f, 196.00f },
	};
	static const float dayMel[8]   = { 523.25f, 659.25f, 783.99f, 659.25f, 587.33f, 523.25f, 440.00f, 587.33f };
	static const float nightMel[8] = { 440.00f, 523.25f, 659.25f, 587.33f, 493.88f, 440.00f, 392.00f, 493.88f };

	const float invRate = 1.0f / (float)AUDIO_RATE;
	const float twoPi   = 6.2831853f;

	for (int i = 0; i < nsamples; i++)
	{
		musicT += invRate;
		int bar  = ((int)(musicT * 0.25f)) & 3;    // 1 accord toutes les 4s
		int step = (int)(musicT * 1.5f);           // 1 note d'arpège toutes les 0.66s
		if (step != lastStep)
		{
			lastStep = step;
			// Notes douces avec quelques silences pour rester aérien
			if ((step % 3) != 2)
			{
				const float* m = curNight ? nightMel : dayMel;
				melFreq = m[(step * 3 + bar) & 7];
				melEnv  = 0.14f;
				melPan  = ((step & 1) ? 0.35f : -0.35f);
			}
		}

		// 1. Pad harmonique doux (4 voix sinusoïdales)
		const float* ch = curNight ? nightChords[bar] : dayChords[bar];
		float pad = 0.0f;
		for (int v = 0; v < 4; v++)
		{
			padPh[v] += ch[v] * invRate;
			if (padPh[v] >= 1.0f) padPh[v] -= 1.0f;
			pad += sinf(padPh[v] * twoPi);
		}
		pad *= 0.032f;

		// 2. Arpège / kalimba doux
		melPh += melFreq * invRate;
		if (melPh >= 1.0f) melPh -= 1.0f;
		float mel = (sinf(melPh * twoPi) + 0.25f * sinf(melPh * twoPi * 2.0f)) * melEnv;
		melEnv *= 0.99978f;

		// 3. Ressac de l'océan (bruit filtré passe-bas modulé lentement)
		float swell = 0.55f + 0.45f * sinf(musicT * 0.85f);
		float alpha = 0.04f + 0.06f * swell;
		lpL += alpha * (nrand() - lpL);
		lpR += alpha * (nrand() - lpR);
		float wv = waveVol * swell;

		float L = pad + mel * (1.0f - melPan) + lpL * wv;
		float R = pad + mel * (1.0f + melPan) + lpR * wv;

		// 4. Effets sonores actifs
		for (int s = 0; s < MAX_SFX; s++)
		{
			Sfx* E = &sfx[s];
			if (E->type == SFX_NONE) continue;
			if (E->delay > 0.0f) { E->delay -= invRate; continue; }
			E->t += invRate;
			if (E->t >= E->dur) { E->type = SFX_NONE; continue; }
			float u = E->t / E->dur;
			float env = (1.0f - u) * (1.0f - u) * E->amp;
			float val = 0.0f;
			if (E->type == SFX_TONE)
			{
				float f = E->f0 + (E->f1 - E->f0) * u;
				E->ph += f * invRate;
				if (E->ph >= 1.0f) E->ph -= 1.0f;
				val = (sinf(E->ph * twoPi) + 0.3f * sinf(E->ph * twoPi * 2.0f)) * env;
			}
			else
			{
				val = nrand() * env;
			}
			L += val * (1.0f - E->pan);
			R += val * (1.0f + E->pan);
		}

		if (L >  1.0f) L =  1.0f; else if (L < -1.0f) L = -1.0f;
		if (R >  1.0f) R =  1.0f; else if (R < -1.0f) R = -1.0f;
		out[i * 2 + 0] = (s16)(L * 28000.0f);
		out[i * 2 + 1] = (s16)(R * 28000.0f);
	}
	DSP_FlushDataCache(out, (u32)(nsamples * 4));
}

void audioInit(void)
{
	if (R_FAILED(ndspInit()))
	{
		audioOk = false;
		return;
	}
	audioBuf = (s16*)linearAlloc(BUF_SAMPLES * 2 * sizeof(s16) * 2);
	if (!audioBuf)
	{
		ndspExit();
		audioOk = false;
		return;
	}
	audioOk = true;
	memset(sfx, 0, sizeof(sfx));
	ndspSetOutputMode(NDSP_OUTPUT_STEREO);
	ndspChnReset(0);
	ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
	ndspChnSetRate(0, AUDIO_RATE);
	ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
	float mix[12] = { 0 };
	mix[0] = 1.0f; mix[1] = 1.0f;
	ndspChnSetMix(0, mix);

	memset(wbuf, 0, sizeof(wbuf));
	for (int b = 0; b < 2; b++)
	{
		wbuf[b].data_vaddr = &audioBuf[b * BUF_SAMPLES * 2];
		wbuf[b].nsamples   = BUF_SAMPLES;
		fillBuffer((s16*)wbuf[b].data_vaddr, BUF_SAMPLES);
		ndspChnWaveBufAdd(0, &wbuf[b]);
	}
	nextBuf = 0;
}

void audioUpdate(bool inBoat, bool isNight, float boatSpd)
{
	if (!audioOk) return;
	curNight = isNight;
	waveVol = inBoat ? (0.15f + 0.04f * boatSpd) : 0.08f;

	if (wbuf[nextBuf].status == NDSP_WBUF_DONE)
	{
		fillBuffer((s16*)wbuf[nextBuf].data_vaddr, BUF_SAMPLES);
		ndspChnWaveBufAdd(0, &wbuf[nextBuf]);
		nextBuf ^= 1;
	}
}

void audioExit(void)
{
	if (!audioOk) return;
	ndspChnReset(0);
	ndspExit();
	if (audioBuf) { linearFree(audioBuf); audioBuf = NULL; }
	audioOk = false;
}

bool audioIsAvailable(void) { return audioOk; }
