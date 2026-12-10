#include "audio.h"
#include <3ds.h>
#include <math.h>
#include <string.h>

#define AUDIO_RATE    22050
#define BUF_SAMPLES   1536
#define NB_WBUF       3
#define MAX_SFX       8

typedef enum { SFX_NONE, SFX_TONE, SFX_NOISE } SfxType;

typedef struct
{
	SfxType type;
	float   t, dur;
	float   f0, f1;
	float   amp, pan;
	float   delay;
	float   ph;
} Sfx;

static bool        audioOk = false;
static s16*        audioBuf = NULL;
static ndspWaveBuf wbuf[NB_WBUF];
static Sfx         sfx[MAX_SFX];

// État du séquenceur musical
static MusicTrack curTrack = TRACK_MAIN_ISLAND;
static MusicTrack targetTrack = TRACK_MAIN_ISLAND;
static float      trackGain = 1.0f;
static int        curIslandId = 0;
static float      waveVol = 0.08f;

static u32   noiseRng = 0x12345678u;
static float lpL = 0.0f, lpR = 0.0f;
static float seqT = 0.0f, stepAcc = 0.0f;
static int   stepIdx = 0;

// Voix du synthé : flûte/lead, basse, harpe/arpège, pad (3 voix)
static float leadPh = 0.0f, leadFreq = 0.0f, leadEnv = 0.0f, leadAge = 0.0f;
static float bassPh = 0.0f, bassFreq = 0.0f, bassEnv = 0.0f;
static float arpPh  = 0.0f, arpFreq  = 0.0f, arpEnv  = 0.0f, arpPan = 0.0f;
static float padPh[3] = { 0 }, padFreq[3] = { 261.63f, 329.63f, 392.00f };

static float nrand(void)
{
	noiseRng = noiseRng * 1664525u + 1013904223u;
	return ((s32)(noiseRng >> 8) * (1.0f / 8388608.0f)) - 1.0f;
}

// Note MIDI -> Hz (0 = silence, -1 = tenir la note)
static float midiHz(int m)
{
	return 440.0f * powf(2.0f, (m - 69) / 12.0f);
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
	addSfx(SFX_TONE, 250.0f, 540.0f, 0.14f, 0.22f, 0.0f, 0.0f);
}

void audioPlayCrystal(bool lunar)
{
	if (lunar)
	{
		addSfx(SFX_TONE,  880.0f,  880.0f, 0.35f, 0.24f, -0.35f, 0.00f);
		addSfx(SFX_TONE, 1318.5f, 1318.5f, 0.40f, 0.22f,  0.35f, 0.07f);
		addSfx(SFX_TONE, 1975.5f, 1975.5f, 0.55f, 0.20f,  0.00f, 0.14f);
	}
	else
	{
		addSfx(SFX_TONE,  784.0f,  784.0f, 0.28f, 0.22f, -0.30f, 0.00f);
		addSfx(SFX_TONE, 1046.5f, 1046.5f, 0.32f, 0.22f,  0.30f, 0.06f);
		addSfx(SFX_TONE, 1568.0f, 1568.0f, 0.45f, 0.20f,  0.00f, 0.12f);
	}
}

void audioPlaySplash(void)
{
	addSfx(SFX_NOISE, 600.0f, 180.0f, 0.24f, 0.26f, 0.0f, 0.0f);
	addSfx(SFX_TONE,  180.0f,  95.0f, 0.16f, 0.18f, 0.0f, 0.02f);
}

void audioPlayWin(void)
{
	static const float notes[5] = { 523.25f, 659.25f, 783.99f, 1046.5f, 1318.5f };
	for (int i = 0; i < 5; i++)
		addSfx(SFX_TONE, notes[i], notes[i], 0.45f, 0.24f, (i - 2) * 0.2f, i * 0.10f);
}

// ======================= PARTITIONS (32 croches par thème) =======================
// 0 = silence, >0 = note MIDI
typedef struct
{
	float stepDur;       // durée d'une croche (sec)
	s8    lead[32];      // mélodie principale (flûte / ocarina)
	s8    bass[32];      // ligne de basse
	s8    arp[32];       // harpe / guitare pincée
	s8    chords[4][3];  // 4 accords (1 par mesure de 8 croches)
} Song;

static const Song songs[4] =
{
	// 0: TRACK_MAIN_ISLAND — "Île Paisible" (Sol majeur, joyeux et lumineux, ~110 BPM)
	{
		0.27f,
		{ 71, 74, 79,  0, 78, 74, 71,  0,  72, 76, 79,  0, 76, 74, 71,  0,
		  69, 72, 76, 74, 71,  0, 67, 69,  71, 74, 78, 79, 74,  0,  0,  0 },
		{ 43,  0, 50,  0, 43,  0, 50,  0,  48,  0, 55,  0, 48,  0, 55,  0,
		  45,  0, 52,  0, 45,  0, 52,  0,  50,  0, 57,  0, 50, 47, 45,  0 },
		{ 55, 59, 62, 67, 62, 59, 62, 67,  60, 64, 67, 72, 67, 64, 67, 72,
		  57, 60, 64, 69, 64, 60, 64, 69,  57, 62, 66, 69, 66, 62, 66, 62 },
		{ {55,59,62}, {48,52,55}, {57,60,64}, {50,54,57} }
	},
	// 1: TRACK_SEA — "Grand Océan" (épique et entraînant façon Wind Waker, ~136 BPM)
	{
		0.22f,
		{ 67,  0, 72, 74, 76,  0, 79, 76,  74,  0, 72, 74, 76,  0, 72,  0,
		  77,  0, 79, 81, 79,  0, 76, 72,  74, 76, 79,  0, 81, 79, 74,  0 },
		{ 48, 48, 55, 48, 48, 48, 55, 48,  45, 45, 52, 45, 45, 45, 52, 45,
		  41, 41, 48, 41, 41, 41, 48, 41,  43, 43, 50, 43, 43, 47, 50, 55 },
		{ 60, 64, 67, 64, 60, 67, 64, 67,  57, 60, 64, 60, 57, 64, 60, 64,
		  53, 57, 60, 57, 53, 60, 57, 60,  55, 59, 62, 59, 55, 62, 59, 62 },
		{ {48,52,55}, {45,48,52}, {53,57,60}, {55,59,62} }
	},
	// 2: TRACK_ISLET — "Îlot Mystérieux" (Ré dorien, aventure / exploration, ~100 BPM)
	{
		0.30f,
		{ 69,  0, 72, 74, 76,  0, 74, 72,  69,  0, 67,  0, 69,  0,  0,  0,
		  74,  0, 76, 79, 77,  0, 74, 72,  71, 69, 67,  0, 69,  0,  0,  0 },
		{ 50,  0,  0, 50, 57,  0, 50,  0,  48,  0,  0, 48, 55,  0, 48,  0,
		  46,  0,  0, 46, 53,  0, 46,  0,  45,  0, 52,  0, 45,  0, 48,  0 },
		{ 62, 65, 69, 65, 62, 69, 65,  0,  60, 64, 67, 64, 60, 67, 64,  0,
		  58, 62, 65, 62, 58, 65, 62,  0,  57, 61, 64, 61, 57, 64,  0,  0 },
		{ {50,53,57}, {48,52,55}, {46,50,53}, {45,49,52} }
	},
	// 3: TRACK_NIGHT — "Nuit Étoilée" (La mineur doux, lent et apaisant, ~80 BPM)
	{
		0.37f,
		{ 76,  0,  0, 79, 76,  0, 72,  0,  74,  0,  0, 72, 71,  0,  0,  0,
		  72,  0, 76,  0, 79,  0, 81, 79,  76,  0, 74,  0, 72,  0,  0,  0 },
		{ 45,  0,  0,  0, 52,  0,  0,  0,  41,  0,  0,  0, 48,  0,  0,  0,
		  48,  0,  0,  0, 55,  0,  0,  0,  43,  0,  0,  0, 50,  0,  0,  0 },
		{ 57, 64, 69,  0, 64, 60,  0,  0,  53, 60, 65,  0, 60, 57,  0,  0,
		  60, 64, 67,  0, 64, 60,  0,  0,  55, 59, 62,  0, 59, 55,  0,  0 },
		{ {45,52,60}, {41,48,57}, {48,55,64}, {43,50,59} }
	},
};

static void triggerStep(const Song* S, int idx, int transpose)
{
	int mL = S->lead[idx];
	if (mL > 0) { leadFreq = midiHz(mL + transpose); leadEnv = 0.16f; leadAge = 0.0f; }

	int mB = S->bass[idx];
	if (mB > 0) { bassFreq = midiHz(mB + transpose); bassEnv = (curTrack == TRACK_SEA) ? 0.18f : 0.13f; }

	int mA = S->arp[idx];
	if (mA > 0)
	{
		arpFreq = midiHz(mA + transpose);
		arpEnv  = (curTrack == TRACK_NIGHT) ? 0.09f : 0.11f;
		arpPan  = (idx & 1) ? 0.38f : -0.38f;
	}

	int bar = (idx >> 3) & 3;
	for (int v = 0; v < 3; v++)
		padFreq[v] = midiHz(S->chords[bar][v] + transpose);
}

static void fillBuffer(s16* out, int nsamples)
{
	const float invRate = 1.0f / (float)AUDIO_RATE;
	const float twoPi   = 6.2831853f;
	// Légère transposition (-2..+2 demi-tons) selon l'îlot pour différencier chaque île
	static const int isleShift[5] = { 0, 2, -2, 3, -1 };

	for (int i = 0; i < nsamples; i++)
	{
		seqT += invRate;

		// Fondu croisé doux lors d'un changement de thème (île <-> bateau <-> nuit)
		if (curTrack != targetTrack)
		{
			trackGain -= invRate * 2.4f;
			if (trackGain <= 0.0f)
			{
				trackGain = 0.0f;
				curTrack  = targetTrack;
				stepIdx   = 0;
				stepAcc   = 0.0f;
				leadEnv = bassEnv = arpEnv = 0.0f;
			}
		}
		else if (trackGain < 1.0f)
		{
			trackGain += invRate * 1.8f;
			if (trackGain > 1.0f) trackGain = 1.0f;
		}

		const Song* S = &songs[curTrack];
		int transpose = (curTrack == TRACK_ISLET) ? isleShift[curIslandId % 5] : 0;

		stepAcc += invRate;
		if (stepAcc >= S->stepDur)
		{
			stepAcc -= S->stepDur;
			triggerStep(S, stepIdx, transpose);
			stepIdx = (stepIdx + 1) & 31;
		}

		// 1. Flûte / Ocarina (vibrato doux après 0.10s + attaque douce)
		float lead = 0.0f;
		if (leadEnv > 0.0005f)
		{
			leadAge += invRate;
			float vib = (leadAge > 0.10f) ? (1.0f + 0.006f * sinf(leadAge * 34.0f)) : 1.0f;
			leadPh += leadFreq * vib * invRate;
			if (leadPh >= 1.0f) leadPh -= 1.0f;
			float atk = leadAge < 0.025f ? (leadAge / 0.025f) : 1.0f;
			lead = (sinf(leadPh * twoPi) + 0.22f * sinf(leadPh * twoPi * 2.0f)) * leadEnv * atk;
			leadEnv *= (curTrack == TRACK_SEA) ? 0.99982f : 0.99986f;
		}

		// 2. Basse ronde et chaude
		float bass = 0.0f;
		if (bassEnv > 0.0005f)
		{
			bassPh += bassFreq * invRate;
			if (bassPh >= 1.0f) bassPh -= 1.0f;
			bass = (sinf(bassPh * twoPi) + 0.28f * sinf(bassPh * twoPi * 2.0f)) * bassEnv;
			bassEnv *= (curTrack == TRACK_SEA) ? 0.99955f : 0.99975f;
		}

		// 3. Harpe / Guitare pincée (stéréo)
		float arp = 0.0f;
		if (arpEnv > 0.0005f)
		{
			arpPh += arpFreq * invRate;
			if (arpPh >= 1.0f) arpPh -= 1.0f;
			// Onde triangulaire douce + harmonique brillante
			float tri = 4.0f * fabsf(arpPh - 0.5f) - 1.0f;
			arp = (tri * 0.75f + sinf(arpPh * twoPi * 2.0f) * 0.25f) * arpEnv;
			arpEnv *= 0.99962f;
		}

		// 4. Pad cordes doux en arrière-plan
		float pad = 0.0f;
		for (int v = 0; v < 3; v++)
		{
			padPh[v] += padFreq[v] * invRate;
			if (padPh[v] >= 1.0f) padPh[v] -= 1.0f;
			pad += sinf(padPh[v] * twoPi);
		}
		pad *= (curTrack == TRACK_SEA) ? 0.024f : 0.020f;

		// 5. Ressac de l'océan (indépendant du fondu musical)
		float swell = 0.55f + 0.45f * sinf(seqT * 0.85f);
		float alpha = 0.04f + 0.06f * swell;
		lpL += alpha * (nrand() - lpL);
		lpR += alpha * (nrand() - lpR);
		float wv = waveVol * swell;

		float mL = (lead * 0.92f + bass + pad + arp * (1.0f - arpPan)) * trackGain;
		float mR = (lead * 1.08f + bass + pad + arp * (1.0f + arpPan)) * trackGain;
		float L = mL + lpL * wv;
		float R = mR + lpR * wv;

		// 6. Effets sonores (SFX)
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
	if (R_FAILED(ndspInit())) { audioOk = false; return; }
	audioBuf = (s16*)linearAlloc(BUF_SAMPLES * 2 * sizeof(s16) * NB_WBUF);
	if (!audioBuf) { ndspExit(); audioOk = false; return; }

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

	triggerStep(&songs[curTrack], 0, 0);
	stepIdx = 1;

	memset(wbuf, 0, sizeof(wbuf));
	for (int b = 0; b < NB_WBUF; b++)
	{
		wbuf[b].data_vaddr = &audioBuf[b * BUF_SAMPLES * 2];
		wbuf[b].nsamples   = BUF_SAMPLES;
		fillBuffer((s16*)wbuf[b].data_vaddr, BUF_SAMPLES);
		ndspChnWaveBufAdd(0, &wbuf[b]);
	}
}

void audioUpdate(MusicTrack track, int islandId, bool inBoat, float boatSpd)
{
	if (!audioOk) return;
	targetTrack = track;
	curIslandId = islandId;
	waveVol = inBoat ? (0.13f + 0.035f * boatSpd) : 0.07f;

	// Ré-enfile tous les buffers terminés ou libres (récupère automatiquement après switch Wide / menu HOME / veille)
	for (int b = 0; b < NB_WBUF; b++)
	{
		if (wbuf[b].status == NDSP_WBUF_DONE || wbuf[b].status == NDSP_WBUF_FREE)
		{
			fillBuffer((s16*)wbuf[b].data_vaddr, BUF_SAMPLES);
			ndspChnWaveBufAdd(0, &wbuf[b]);
		}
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
