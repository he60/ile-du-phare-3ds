#include "audio.h"
#include <3ds.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define TSF_IMPLEMENTATION
#include "tsf.h"
#define TML_IMPLEMENTATION
#include "tml.h"

#define AUDIO_RATE    16000
#define BUF_SAMPLES   768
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
static volatile bool audioQuit = false;
static Thread      audioThr = NULL;
static LightLock   sfxLock;
static s16*        audioBuf = NULL;
static ndspWaveBuf wbuf[NB_WBUF];
static Sfx         sfx[MAX_SFX];

// TinySoundFont + lecteur MIDI (4 pistes packées dans romfs:/music/)
static tsf*         g_tsf = NULL;
static tml_message* midiHead[4] = { NULL, NULL, NULL, NULL };
static tml_message* curMsg = NULL;
static double       midiMsec = 0.0;

static MusicTrack          curTrack = TRACK_MAIN_ISLAND;
static volatile MusicTrack targetTrack = TRACK_MAIN_ISLAND;
static float               trackGain = 1.0f;
static volatile int        curIslandId = 0;
static volatile float      waveVol = 0.07f;

static u32   noiseRng = 0x12345678u;
static float lpL = 0.0f, lpR = 0.0f;
static float seqT = 0.0f;

static float nrand(void)
{
	noiseRng = noiseRng * 1664525u + 1013904223u;
	return ((s32)(noiseRng >> 8) * (1.0f / 8388608.0f)) - 1.0f;
}

static void addSfx(SfxType type, float f0, float f1, float dur, float amp, float pan, float delay)
{
	if (!audioOk) return;
	LightLock_Lock(&sfxLock);
	for (int i = 0; i < MAX_SFX; i++)
	{
		if (sfx[i].type == SFX_NONE)
		{
			sfx[i] = (Sfx){ type, 0.0f, dur, f0, f1, amp, pan, delay, 0.0f };
			break;
		}
	}
	LightLock_Unlock(&sfxLock);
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

void audioPlayAttack(void)
{
	addSfx(SFX_NOISE, 900.0f, 300.0f, 0.10f, 0.18f, 0.0f, 0.0f);
	addSfx(SFX_TONE,  660.0f, 320.0f, 0.14f, 0.22f, 0.0f, 0.0f);
}

void audioPlayHit(void)
{
	addSfx(SFX_NOISE, 400.0f, 120.0f, 0.12f, 0.28f, 0.0f, 0.0f);
	addSfx(SFX_TONE,  440.0f, 880.0f, 0.12f, 0.22f, 0.0f, 0.02f);
}

void audioPlayHurt(void)
{
	addSfx(SFX_TONE, 240.0f, 95.0f, 0.25f, 0.28f, 0.0f, 0.0f);
	addSfx(SFX_NOISE, 300.0f, 100.0f, 0.18f, 0.22f, 0.0f, 0.0f);
}

static void resetMidiTrack(MusicTrack trk)
{
	if (!g_tsf) return;
	tsf_note_off_all(g_tsf);
	tsf_channel_set_bank(g_tsf, 9, 128); // Canal 9 = percussions GM
	curTrack = trk;
	curMsg   = midiHead[trk];
	midiMsec = 0.0;
}

static void renderMidiBlock(s16* out, int nsamples)
{
	static const int isleShift[5] = { 0, 2, -2, 3, -1 };
	int transpose = (curTrack == TRACK_ISLET) ? isleShift[curIslandId % 5] : 0;

	if (!g_tsf || !midiHead[curTrack])
	{
		memset(out, 0, (size_t)nsamples * 4);
		return;
	}

	// Rendu par tranches de 64 samples pour une précision rythmique MIDI parfaite
	int rem = nsamples;
	s16* dst = out;
	while (rem > 0)
	{
		int chunk = rem > 64 ? 64 : rem;
		midiMsec += chunk * (1000.0 / (double)AUDIO_RATE);

		while (curMsg && midiMsec >= curMsg->time)
		{
			switch (curMsg->type)
			{
				case TML_PROGRAM_CHANGE:
					tsf_channel_set_presetnumber(g_tsf, curMsg->channel, curMsg->program, (curMsg->channel == 9));
					break;
				case TML_NOTE_ON:
				{
					int key = curMsg->key + ((curMsg->channel == 9) ? 0 : transpose);
					if (key >= 0 && key <= 127)
						tsf_channel_note_on(g_tsf, curMsg->channel, key, curMsg->velocity / 127.0f);
					break;
				}
				case TML_NOTE_OFF:
				{
					int key = curMsg->key + ((curMsg->channel == 9) ? 0 : transpose);
					if (key >= 0 && key <= 127)
						tsf_channel_note_off(g_tsf, curMsg->channel, key);
					break;
				}
				case TML_PITCH_BEND:
					tsf_channel_set_pitchwheel(g_tsf, curMsg->channel, curMsg->pitch_bend);
					break;
				case TML_CONTROL_CHANGE:
					tsf_channel_midi_control(g_tsf, curMsg->channel, curMsg->control, curMsg->control_value);
					break;
				default:
					break;
			}
			curMsg = curMsg->next;
		}
		// Boucle parfaite en fin de fichier MIDI
		if (!curMsg)
		{
			tsf_note_off_all(g_tsf);
			curMsg   = midiHead[curTrack];
			midiMsec = 0.0;
		}

		tsf_render_short(g_tsf, dst, chunk, 0);
		dst += chunk * 2;
		rem -= chunk;
	}
}

static void fillBuffer(s16* out, int nsamples)
{
	static s16 midiBuf[BUF_SAMPLES * 2];
	renderMidiBlock(midiBuf, nsamples);

	const float invRate = 1.0f / (float)AUDIO_RATE;
	const float twoPi   = 6.2831853f;

	// Copie thread-safe des paramètres volatils
	MusicTrack tgt = targetTrack;
	float wvol = waveVol;

	LightLock_Lock(&sfxLock);
	for (int i = 0; i < nsamples; i++)
	{
		seqT += invRate;

		// Fondu croisé doux lors d'un changement de zone (île <-> barque <-> îlot <-> nuit)
		if (curTrack != tgt)
		{
			trackGain -= invRate * 2.5f;
			if (trackGain <= 0.0f)
			{
				trackGain = 0.0f;
				resetMidiTrack(tgt);
			}
		}
		else if (trackGain < 1.0f)
		{
			trackGain += invRate * 2.0f;
			if (trackGain > 1.0f) trackGain = 1.0f;
		}

		// 1. Musique MIDI + SoundFont
		float L = (midiBuf[i * 2 + 0] * (1.0f / 32768.0f)) * trackGain * 0.85f;
		float R = (midiBuf[i * 2 + 1] * (1.0f / 32768.0f)) * trackGain * 0.85f;

		// 2. Ressac de l'océan
		float swell = 0.55f + 0.45f * sinf(seqT * 0.85f);
		float alpha = 0.05f + 0.07f * swell;
		lpL += alpha * (nrand() - lpL);
		lpR += alpha * (nrand() - lpR);
		float wv = wvol * swell;
		L += lpL * wv;
		R += lpR * wv;

		// 3. Effets sonores (SFX)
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
		out[i * 2 + 0] = (s16)(L * 30000.0f);
		out[i * 2 + 1] = (s16)(R * 30000.0f);
	}
	LightLock_Unlock(&sfxLock);
	DSP_FlushDataCache(out, (u32)(nsamples * 4));
}

static tml_message* loadMidi(const char* name)
{
	char path[96];
	// Priorité optionnelle à la carte SD si tu veux tester tes propres MIDI sans recompiler
	snprintf(path, sizeof(path), "sdmc:/3ds/music/%s", name);
	tml_message* m = tml_load_filename(path);
	if (m) return m;
	snprintf(path, sizeof(path), "romfs:/music/%s", name);
	return tml_load_filename(path);
}

static void audioThreadFunc(void* arg)
{
	(void)arg;
	while (!audioQuit)
	{
		bool filled = false;
		for (int b = 0; b < NB_WBUF; b++)
		{
			if (wbuf[b].status == NDSP_WBUF_DONE || wbuf[b].status == NDSP_WBUF_FREE)
			{
				fillBuffer((s16*)wbuf[b].data_vaddr, BUF_SAMPLES);
				ndspChnWaveBufAdd(0, &wbuf[b]);
				filled = true;
			}
		}
		if (!filled) svcSleepThread(5 * 1000 * 1000ULL); // 5 ms
	}
}

void audioInit(void)
{
	if (R_FAILED(ndspInit())) { audioOk = false; return; }
	audioBuf = (s16*)linearAlloc(BUF_SAMPLES * 2 * sizeof(s16) * NB_WBUF);
	if (!audioBuf) { ndspExit(); audioOk = false; return; }

	LightLock_Init(&sfxLock);
	APT_SetAppCpuTimeLimit(30); // débloque jusqu'à 30% du Core 1 (SysCore) pour l'audio

	// Chargement de la SoundFont GM (SD en priorité, sinon romfs packé dans le .3dsx)
	g_tsf = tsf_load_filename("sdmc:/3ds/music/soundfont.sf2");
	if (!g_tsf) g_tsf = tsf_load_filename("romfs:/soundfont.sf2");
	if (g_tsf)
	{
		tsf_set_output(g_tsf, TSF_STEREO_INTERLEAVED, AUDIO_RATE, -2.0f);
		tsf_set_max_voices(g_tsf, 14);
		tsf_channel_set_bank(g_tsf, 9, 128);
	}

	midiHead[TRACK_MAIN_ISLAND] = loadMidi("island.mid");
	midiHead[TRACK_SEA]         = loadMidi("sea.mid");
	midiHead[TRACK_ISLET]       = loadMidi("islet.mid");
	midiHead[TRACK_NIGHT]       = loadMidi("night.mid");
	resetMidiTrack(TRACK_MAIN_ISLAND);

	audioOk = true;
	audioQuit = false;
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
	for (int b = 0; b < NB_WBUF; b++)
	{
		wbuf[b].data_vaddr = &audioBuf[b * BUF_SAMPLES * 2];
		wbuf[b].nsamples   = BUF_SAMPLES;
		fillBuffer((s16*)wbuf[b].data_vaddr, BUF_SAMPLES);
		ndspChnWaveBufAdd(0, &wbuf[b]);
	}

	// Lance le mixage MIDI sur le Core 1 (zéro blocage sur le rendu 60 FPS du Core 0)
	audioThr = threadCreate(audioThreadFunc, NULL, 32 * 1024, 0x30, 1, false);
	if (!audioThr)
		audioThr = threadCreate(audioThreadFunc, NULL, 32 * 1024, 0x30, -2, false);
}

void audioUpdate(MusicTrack track, int islandId, bool inBoat, float boatSpd)
{
	if (!audioOk) return;
	targetTrack = track;
	curIslandId = islandId;
	waveVol = inBoat ? (0.12f + 0.03f * boatSpd) : 0.06f;
}

void audioExit(void)
{
	if (audioThr)
	{
		audioQuit = true;
		threadJoin(audioThr, U64_MAX);
		threadFree(audioThr);
		audioThr = NULL;
	}
	if (audioOk)
	{
		ndspChnReset(0);
		ndspExit();
		if (audioBuf) { linearFree(audioBuf); audioBuf = NULL; }
		audioOk = false;
	}
	for (int i = 0; i < 4; i++)
	{
		if (midiHead[i]) { tml_free(midiHead[i]); midiHead[i] = NULL; }
	}
	if (g_tsf) { tsf_close(g_tsf); g_tsf = NULL; }
}

bool audioIsAvailable(void) { return audioOk; }
