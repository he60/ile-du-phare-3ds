#include "bottom_ui.h"
#include <3ds.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAP_W 168
#define MAP_H 168
#define MAP_X 144
#define MAP_Y 8

static u8 mapIsle[MAP_W * MAP_H * 3];
static u8 mapArch[MAP_W * MAP_H * 3];
static u8 backbuf[320 * 240 * 3];   // tampon hors-écran : zéro clignotement sur 3DS

// Mini police bitmap 5x7 (ASCII 32..95 : espace, chiffres, ponctuation, majuscules)
static const u8 font5x7[64][5] = {
	{0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
	{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
	{0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
	{0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
	{0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
	{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
	{0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
	{0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
	{0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
	{0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
	{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
	{0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
	{0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
	{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
	{0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
	{0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},
};

static inline void putpx(u8* fb, int x, int y, u8 r, u8 g, u8 b)
{
	if ((unsigned)x >= 320 || (unsigned)y >= 240) return;
	int idx = (x * 240 + (239 - y)) * 3;
	fb[idx + 0] = b; fb[idx + 1] = g; fb[idx + 2] = r;
}

static void fillRect(u8* fb, int x, int y, int w, int h, u8 r, u8 g, u8 b)
{
	for (int xx = x; xx < x + w; xx++)
		for (int yy = y; yy < y + h; yy++)
			putpx(fb, xx, yy, r, g, b);
}

static void drawBox(u8* fb, int x, int y, int w, int h, u8 r, u8 g, u8 b)
{
	for (int xx = x; xx < x + w; xx++) { putpx(fb, xx, y, r, g, b); putpx(fb, xx, y + h - 1, r, g, b); }
	for (int yy = y; yy < y + h; yy++) { putpx(fb, x, yy, r, g, b); putpx(fb, x + w - 1, yy, r, g, b); }
}

static void drawDisk(u8* fb, int cx, int cy, int rad, u8 r, u8 g, u8 b)
{
	for (int dy = -rad; dy <= rad; dy++)
		for (int dx = -rad; dx <= rad; dx++)
			if (dx * dx + dy * dy <= rad * rad)
				putpx(fb, cx + dx, cy + dy, r, g, b);
}

static void drawLine(u8* fb, int x0, int y0, int x1, int y1, u8 r, u8 g, u8 b)
{
	int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
	int dy = -(y1 > y0 ? y1 - y0 : y0 - y1), sy = y0 < y1 ? 1 : -1;
	int err = dx + dy;
	while (1)
	{
		putpx(fb, x0, y0, r, g, b);
		if (x0 == x1 && y0 == y1) break;
		int e2 = 2 * err;
		if (e2 >= dy) { err += dy; x0 += sx; }
		if (e2 <= dx) { err += dx; y0 += sy; }
	}
}

static void drawText(u8* fb, int x, int y, const char* s, u8 r, u8 g, u8 b)
{
	for (; *s; s++, x += 6)
	{
		char c = *s;
		if (c >= 'a' && c <= 'z') c -= 32;
		if (c < 32 || c > 95) continue;
		const u8* glyph = font5x7[c - 32];
		for (int col = 0; col < 5; col++)
		{
			u8 bits = glyph[col];
			for (int row = 0; row < 7; row++)
				if (bits & (1 << row)) putpx(fb, x + col, y + row, r, g, b);
		}
	}
}

static void drawText2x(u8* fb, int x, int y, const char* s, u8 r, u8 g, u8 b)
{
	for (; *s; s++, x += 12)
	{
		char c = *s;
		if (c >= 'a' && c <= 'z') c -= 32;
		if (c < 32 || c > 95) continue;
		const u8* glyph = font5x7[c - 32];
		for (int col = 0; col < 5; col++)
		{
			u8 bits = glyph[col];
			for (int row = 0; row < 7; row++)
				if (bits & (1 << row)) fillRect(fb, x + col * 2, y + row * 2, 2, 2, r, g, b);
		}
	}
}

static void bakeMap(u8* dst, GroundFn gfn, float waterY, float range)
{
	for (int y = 0; y < MAP_H; y++)
	{
		float wz = ((float)y / (MAP_H - 1) * 2.0f - 1.0f) * range;
		for (int x = 0; x < MAP_W; x++)
		{
			float wx = ((float)x / (MAP_W - 1) * 2.0f - 1.0f) * range;
			float h  = gfn(wx, wz);
			u8 r, g, b;
			if (h <= waterY)
			{
				// Dégradé océan : turquoise près des côtes, bleu profond au large
				float shallow = (h > -0.20f) ? (h + 0.20f) / (waterY + 0.20f) : 0.0f;
				if (shallow < 0.0f) shallow = 0.0f;
				if (shallow > 1.0f) shallow = 1.0f;
				r = (u8)(16 + 38 * shallow);
				g = (u8)(58 + 92 * shallow);
				b = (u8)(108 + 72 * shallow);
				// Grille maritime subtile
				if ((x % 28 == 0) || (y % 28 == 0)) { r += 8; g += 10; b += 12; }
			}
			else
			{
				// Ombrage relief simple (pente NO -> SE)
				float e = range * 0.015f;
				float sh = 0.85f + 0.45f * (h - gfn(wx - e, wz - e)) / (e + 0.01f);
				if (sh < 0.65f) sh = 0.65f;
				if (sh > 1.20f) sh = 1.20f;
				if (h < waterY + 0.055f)      { r = 228; g = 206; b = 138; } // plage sable
				else if (h < 0.30f)           { r =  92; g = 178; b =  68; } // herbe
				else if (h < 0.85f)           { r =  64; g = 146; b =  54; } // colline
				else                          { r = 132; g = 118; b = 104; } // sommet rocheux
				int ri = (int)(r * sh), gi = (int)(g * sh), bi = (int)(b * sh);
				r = ri > 255 ? 255 : (u8)ri;
				g = gi > 255 ? 255 : (u8)gi;
				b = bi > 255 ? 255 : (u8)bi;
			}
			int idx = (y * MAP_W + x) * 3;
			dst[idx + 0] = r; dst[idx + 1] = g; dst[idx + 2] = b;
		}
	}
}

void bottomInit(GroundFn gfn, float waterY)
{
	gfxSetDoubleBuffering(GFX_BOTTOM, false);
	bakeMap(mapIsle, gfn, waterY, 3.6f);
	bakeMap(mapArch, gfn, waterY, 25.0f);
}

static void drawHeart(u8* fb, int x, int y, bool full)
{
	static const u8 h[7] = { 0x36, 0x7F, 0x7F, 0x7F, 0x3E, 0x1C, 0x08 };
	u8 r = full ? 240 : 55, g = full ? 45 : 40, b = full ? 65 : 55;
	for (int row = 0; row < 7; row++)
		for (int col = 0; col < 7; col++)
			if (h[row] & (1 << col)) putpx(fb, x + col, y + row, r, g, b);
}

static void drawButton(u8* fb, int x, int y, int w, int h, const char* label, bool active)
{
	u8 bgR = active ? 46 : 26, bgG = active ? 110 : 38, bgB = active ? 148 : 58;
	u8 bdR = active ? 110 : 70, bdG = active ? 200 : 100, bdB = active ? 245 : 135;
	fillRect(fb, x, y, w, h, bgR, bgG, bgB);
	drawBox(fb, x, y, w, h, bdR, bdG, bdB);
	int len = (int)strlen(label);
	drawText(fb, x + (w - len * 6) / 2, y + (h - 7) / 2, label, 240, 248, 255);
}

void bottomDraw(const BottomState* st)
{
	u8* hwfb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
	if (!hwfb) return;
	u8* fb = backbuf;

	// 1. Fond sombre bleu-nuit
	fillRect(fb, 0, 0, 320, 240, 14, 20, 32);

	// Écran titre si le jeu n'a pas encore démarré
	if (st->inTitle)
	{
		drawBox(fb, 10, 10, 300, 220, 80, 140, 195);
		drawBox(fb, 14, 14, 292, 212, 42, 72, 110);
		drawText2x(fb, 58, 34, "L'ILE DU PHARE 3D", 255, 226, 110);
		drawText(fb, 68, 58, "AVENTURE MARITIME SUR ARCHIPEL", 140, 215, 255);
		fillRect(fb, 40, 74, 240, 1, 55, 95, 135);
		drawText(fb, 40, 86, "LE GRAND PHARE S'EST ETEINT...", 220, 232, 245);
		drawText(fb, 40, 99, "EXPLORE LES 5 ILES EN BARQUE,", 200, 220, 240);
		drawText(fb, 40, 112, "TROUVE LES 15 CRISTAUX ET", 200, 220, 240);
		drawText(fb, 40, 125, "RALLUME LA LUMIERE !", 255, 230, 120);
		if (st->bestTime > 0.5f)
		{
			char bt[40];
			snprintf(bt, sizeof(bt), "MEILLEUR TEMPS : %02d:%02d", (int)st->bestTime / 60, (int)st->bestTime % 60);
			drawText(fb, 92, 146, bt, 120, 255, 150);
		}
		drawButton(fb, 84, 168, 152, 44, "JOUER  (A / TOUCHER)", true);
		memcpy(hwfb, backbuf, sizeof(backbuf));
		gfxFlushBuffers();
		return;
	}

	// Page Réglages Graphiques (RTX / Perfs en temps réel)
	if (st->inGfxMenu)
	{
		char sbuf[48];
		fillRect(fb, 6, 6, 308, 22, 20, 32, 52);
		drawBox(fb, 6, 6, 308, 22, 80, 140, 195);
		drawText(fb, 12, 13, "REGLAGES GFX", 255, 226, 110);
		snprintf(sbuf, sizeof(sbuf), "FPS:%2d CPU:%2.0f%% GPU:%3.0f%%", st->fps, st->cpu, st->gpu);
		u8 gr = st->gpu > 100.0f ? 255 : (st->gpu > 85.0f ? 255 : 130);
		u8 gg = st->gpu > 100.0f ? 100 : (st->gpu > 85.0f ? 220 : 245);
		u8 gb = st->gpu > 100.0f ? 100 : 140;
		drawText(fb, 112, 13, sbuf, gr, gg, gb);

		const char* labels[8] = {
			st->gfxFragLight   ? "FRAG LIGHT : ON"  : "FRAG LIGHT : OFF",
			st->gfxPointLights ? "LUMIERE DYN: ON"  : "LUMIERE DYN: OFF",
			st->gfxAO          ? "AMBIENT OCC: ON"  : "AMBIENT OCC: OFF",
			st->gfxRimLight    ? "RIM LIGHT  : ON"  : "RIM LIGHT  : OFF",
			st->gfxWaterRefl   ? "REFLETS EAU: ON"  : "REFLETS EAU: OFF",
			st->gfxWaterRtx    ? "EAU RTX    : ON"  : "EAU RTX    : OFF",
			st->gfxShadows     ? "OMBRES SOL : ON"  : "OMBRES SOL : OFF",
			st->gfxBloom       ? "BLOOM/HALO : ON"  : "BLOOM/HALO : OFF",
		};
		const bool vals[8] = {
			st->gfxFragLight, st->gfxPointLights, st->gfxAO, st->gfxRimLight,
			st->gfxWaterRefl, st->gfxWaterRtx, st->gfxShadows, st->gfxBloom
		};
		for (int i = 0; i < 8; i++)
		{
			int col = i & 1, row = i >> 1;
			int bx = 8 + col * 154;
			int by = 34 + row * 36;
			drawButton(fb, bx, by, 148, 30, labels[i], vals[i]);
		}

		// Presets + Retour en bas
		drawButton(fb,   8, 186, 96, 44, "PERF 60",   false);
		drawButton(fb, 112, 186, 96, 44, "ULTRA RTX", true);
		drawButton(fb, 216, 186, 96, 44, "RETOUR",    false);

		memcpy(hwfb, backbuf, sizeof(backbuf));
		gfxFlushBuffers();
		return;
	}

	// 2. Carte visuelle à droite (zoom île ou vue archipel)
	bool archipel = st->inBoat || (st->px * st->px + st->pz * st->pz > 4.0f * 4.0f);
	float range = archipel ? 25.0f : 3.6f;
	const u8* src = archipel ? mapArch : mapIsle;

	drawBox(fb, MAP_X - 2, MAP_Y - 2, MAP_W + 4, MAP_H + 4, 80, 130, 175);
	for (int y = 0; y < MAP_H; y++)
	{
		for (int x = 0; x < MAP_W; x++)
		{
			const u8* p = &src[(y * MAP_W + x) * 3];
			putpx(fb, MAP_X + x, MAP_Y + y, p[0], p[1], p[2]);
		}
	}

	// Indicateur Nord (N)
	drawText(fb, MAP_X + MAP_W / 2 - 2, MAP_Y + 3, "N", 255, 240, 160);

	// Cristaux sur la carte
	for (int i = 0; i < st->crystalsTotal; i++)
	{
		if (st->crystalGot[i]) continue;
		bool nightOnly = st->crystalPos[i * 3 + 2] > 0.5f;
		if (nightOnly && !st->isNight) continue;
		float cx = st->crystalPos[i * 3 + 0], cz = st->crystalPos[i * 3 + 1];
		int mx = MAP_X + (int)((cx / range + 1.0f) * 0.5f * (MAP_W - 1));
		int my = MAP_Y + (int)((cz / range + 1.0f) * 0.5f * (MAP_H - 1));
		if (mx < MAP_X + 3 || mx >= MAP_X + MAP_W - 3 || my < MAP_Y + 3 || my >= MAP_Y + MAP_H - 3) continue;
		drawDisk(fb, mx, my, 3, 255, 255, 255);
		if (nightOnly) drawDisk(fb, mx, my, 2, 210, 110, 255);
		else           drawDisk(fb, mx, my, 2,  50, 235, 255);
	}

	// Barque sur la carte (si on n'est pas dedans)
	if (!st->inBoat)
	{
		int bx = MAP_X + (int)((st->boatX / range + 1.0f) * 0.5f * (MAP_W - 1));
		int by = MAP_Y + (int)((st->boatZ / range + 1.0f) * 0.5f * (MAP_H - 1));
		if (bx >= MAP_X + 3 && bx < MAP_X + MAP_W - 3 && by >= MAP_Y + 3 && by < MAP_Y + MAP_H - 3)
		{
			fillRect(fb, bx - 3, by - 2, 7, 5, 130, 82, 48);
			fillRect(fb, bx - 1, by - 4, 3, 3, 245, 245, 255);
		}
	}

	// Joueur + flèche de direction (camYaw)
	int px = MAP_X + (int)((st->px / range + 1.0f) * 0.5f * (MAP_W - 1));
	int py = MAP_Y + (int)((st->pz / range + 1.0f) * 0.5f * (MAP_H - 1));
	float fx = sinf(st->camYaw), fz = -cosf(st->camYaw);
	drawLine(fb, px, py, px + (int)(fx * 9.0f), py + (int)(fz * 9.0f), 255, 240, 80);
	drawDisk(fb, px, py, 3, 255, 255, 255);
	drawDisk(fb, px, py, 2, 235, 65, 55);

	// 3. Panneau d'infos à gauche (x = 8..136, y = 8..176)
	fillRect(fb, 8, 8, 128, 168, 20, 28, 44);
	drawBox(fb, 8, 8, 128, 168, 55, 80, 115);

	char buf[40];
	// Score cristaux + barre de progression
	snprintf(buf, sizeof(buf), "CRISTAUX %2d/%d", st->crystalsGot, st->crystalsTotal);
	drawText(fb, 14, 16, buf, 90, 235, 255);
	fillRect(fb, 14, 27, 116, 8, 12, 18, 28);
	int pw = (st->crystalsTotal > 0) ? (116 * st->crystalsGot / st->crystalsTotal) : 0;
	if (pw > 0) fillRect(fb, 14, 27, pw, 8, st->gameWon ? 90 : 50, st->gameWon ? 240 : 210, st->gameWon ? 110 : 255);
	drawBox(fb, 14, 27, 116, 8, 70, 110, 145);

	if (st->gameWon)
		drawText(fb, 14, 40, "ARCHIPEL TERMINE!", 120, 255, 130);
	else
	{
		// Cœurs de vie à gauche + chrono à droite
		for (int i = 0; i < st->maxHp; i++)
			drawHeart(fb, 14 + i * 10, 40, i < st->hp);
		snprintf(buf, sizeof(buf), "%02d:%02d", (int)st->playTimer / 60, (int)st->playTimer % 60);
		drawText(fb, 94, 40, buf, 220, 230, 245);
	}

	// Heure + icône soleil / lune
	snprintf(buf, sizeof(buf), "HEURE  %02d:%02d%s", (int)(st->tod * 24.0f), (int)(st->tod * 1440.0f) % 60, st->paused ? " P" : "");
	drawText(fb, 14, 54, buf, 255, 220, 130);
	if (st->isNight) drawDisk(fb, 122, 57, 5, 160, 190, 255);
	else             drawDisk(fb, 122, 57, 5, 255, 210,  70);

	// Mode + Saturation
	snprintf(buf, sizeof(buf), "%s | %s", st->wideMode ? "WIDE" : (st->is3D ? "3D" : "2D"), st->firstPerson ? "1RE P" : "3E P");
	drawText(fb, 14, 68, buf, 180, 210, 240);
	snprintf(buf, sizeof(buf), "SAT %.2f  %s", st->sat, archipel ? "MER" : "ILE");
	drawText(fb, 14, 80, buf, 150, 180, 210);

	// Stats Perf
	fillRect(fb, 14, 94, 116, 1, 45, 65, 95);
	snprintf(buf, sizeof(buf), "FPS %2d  CPU %4.1f%%", st->fps, st->cpu);
	drawText(fb, 14, 100, buf, 185, 235, 185);
	snprintf(buf, sizeof(buf), "GPU %4.1f%% CMD %2.0f%%", st->gpu, st->cmd);
	drawText(fb, 14, 112, buf, st->gpu > 95.0f ? 255 : 185, st->gpu > 95.0f ? 120 : 235, 140);

	// Bandeau d'action contextuelle (Boss / PNJ / Phare / barque / débarquement / objectif)
	fillRect(fb, 14, 126, 116, 1, 45, 65, 95);
	if (st->bossHp > 0 && st->bossMaxHp > 0)
	{
		drawText(fb, 14, 130, "BOSS DU PHARE", 255, 110, 110);
		fillRect(fb, 14, 140, 116, 8, 25, 12, 18);
		int bw = 116 * st->bossHp / st->bossMaxHp;
		if (bw > 0) fillRect(fb, 14, 140, bw, 8, 225, 45, 75);
		drawBox(fb, 14, 140, 116, 8, 255, 130, 130);
		drawText(fb, 14, 152, "R: FRAPPER  L: SAUT", 230, 200, 160);
	}
	else if (st->nearNpc)
	{
		fillRect(fb, 14, 132, 116, 18, 45, 110, 150);
		drawText(fb, 18, 138, "L: PARLER GARDIEN", 255, 255, 255);
	}
	else if (st->nearLh)
	{
		fillRect(fb, 14, 132, 116, 18, 175, 125, 30);
		drawText(fb, 18, 138, "L: RALLUMER PHARE", 255, 255, 255);
	}
	else if (st->nearBoat)
	{
		fillRect(fb, 14, 132, 116, 18, 45, 120, 70);
		drawText(fb, 20, 138, "L: MONTER BARQUE", 255, 255, 255);
	}
	else if (st->canLand)
	{
		fillRect(fb, 14, 132, 116, 18, 45, 120, 70);
		drawText(fb, 26, 138, "L: DEBARQUER!", 255, 255, 255);
	}
	else if (st->inBoat)
	{
		drawText(fb, 14, 134, "PAD: NAVIGUER", 160, 220, 255);
		drawText(fb, 14, 145, "R: PLEIN VENT", 160, 220, 255);
	}
	else
	{
		drawText(fb, 14, 132, "L: SAUT / PLANE", 170, 195, 220);
		drawText(fb, 14, 143, "R: ATTAQUE / COUR", 170, 195, 220);
		drawText(fb, 14, 154, "ABXY: CAMERA", 170, 195, 220);
	}
	if (st->questHint)
		drawText(fb, 14, 165, st->questHint, 255, 225, 125);

	// 4. Boîte de dialogue (si active) OU les 4 boutons tactiles en bas
	if (st->hasDialog)
	{
		fillRect(fb, 8, 180, 304, 54, 18, 30, 52);
		drawBox(fb, 8, 180, 304, 54, 240, 205, 100);
		if (st->dlgLine1) drawText(fb, 16, 188, st->dlgLine1, 255, 240, 175);
		if (st->dlgLine2) drawText(fb, 16, 201, st->dlgLine2, 235, 242, 252);
		if (st->dlgLine3) drawText(fb, 16, 214, st->dlgLine3, 170, 215, 255);
	}
	else
	{
		drawButton(fb,   7, 186, 58, 44, st->paused      ? "PLAY"  : "PAUSE", st->paused);
		drawButton(fb,  69, 186, 58, 44, st->dayOnly     ? "JOUR"  : "24H",   st->dayOnly);
		drawButton(fb, 131, 186, 58, 44, st->wideMode    ? "3D/2D" : "WIDE",  st->wideMode);
		drawButton(fb, 193, 186, 58, 44, st->firstPerson ? "3E P." : "1RE P.", st->firstPerson);
		drawButton(fb, 255, 186, 58, 44, "GFX",   false);
	}

	memcpy(hwfb, backbuf, sizeof(backbuf));
	gfxFlushBuffers();
}
