#include <3ds.h>
#include <citro3d.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "vshader_shbin.h"
#include "wshader_shbin.h"
#include "fshader_shbin.h"
#include "audio.h"
#include "bottom_ui.h"

#define DISPLAY_TRANSFER_FLAGS \
	(GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
	GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
	GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

// position, texcoord (u = colonne de la palette), normale, sway (poids du balancement : w*cos(phase), w*sin(phase))
typedef struct { float position[3]; float texcoord[2]; float normal[3]; float sway[2]; } vertex;

// Colonnes de la texture-palette 16x8
enum { C_GRASS, C_GRASS2, C_FOL_D, C_FOL_L, C_ROCK, C_TRUNK, C_SAND, C_SKIN, C_RED, C_WHITE, C_BLUE, C_DEEP, C_ROCK2, C_YELLOW, C_PINK, C_CLOUD };

static float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }
static float smooth01(float x) { x = clamp01(x); return x * x * (3.0f - 2.0f * x); }

// Saturation globale (compense les écrans ternes de la 3DS) : 1.0 = couleurs d'origine
static float sat = 1.35f;

// Sature un triplet (r,g,b) déjà normalisé 0..1 autour de sa luminance
static void sat3(float* c, float s)
{
	float l = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
	for (int i = 0; i < 3; i++) c[i] = clamp01(l + (c[i] - l) * s);
}

static void normalize3(float* v)
{
	float l = sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
	if (l < 1e-6f) return;
	v[0] /= l; v[1] /= l; v[2] /= l;
}

static u32 rng_state = 12345;
static float frand(void)
{
	rng_state = rng_state * 1664525u + 1013904223u;
	return (rng_state >> 8) / 16777216.0f;
}

static void set_uv_tile(vertex* v, int col, float lu, float lv)
{
	// Sur PICA200, v=0 est en bas de la texture (ty=3) et v=1 en haut (ty=0)
	int cx = col & 3, cy = 3 - (col >> 2);
	v->texcoord[0] = (cx + 0.04f + 0.92f * lu) * 0.25f;
	v->texcoord[1] = (cy + 0.04f + 0.92f * lv) * 0.25f;
}

static void set_uv(vertex* v, int col)
{
	set_uv_tile(v, col, 0.5f, 0.5f);
}

// Garantit que le triangle (t[0], t[1], t[2]) est orienté CCW par rapport à sa normale (pour le backface culling)
static void ensure_ccw(vertex* t)
{
	float u[3] = { t[1].position[0]-t[0].position[0], t[1].position[1]-t[0].position[1], t[1].position[2]-t[0].position[2] };
	float v[3] = { t[2].position[0]-t[0].position[0], t[2].position[1]-t[0].position[1], t[2].position[2]-t[0].position[2] };
	float c[3] = { u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0] };
	if (c[0]*t[0].normal[0] + c[1]*t[0].normal[1] + c[2]*t[0].normal[2] < 0.0f)
	{
		vertex tmp = t[1]; t[1] = t[2]; t[2] = tmp;
	}
}

// Triangle plat (normale de face, orientée à l'opposé du point ctr, garanti CCW)
static void flat_tri(vertex* o, const float* p0, const float* p1, const float* p2, int col, const float* ctr)
{
	float u[3] = { p1[0]-p0[0], p1[1]-p0[1], p1[2]-p0[2] };
	float v[3] = { p2[0]-p0[0], p2[1]-p0[1], p2[2]-p0[2] };
	float n[3] = { u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0] };
	normalize3(n);
	float c[3] = { (p0[0]+p1[0]+p2[0])/3 - ctr[0], (p0[1]+p1[1]+p2[1])/3 - ctr[1], (p0[2]+p1[2]+p2[2])/3 - ctr[2] };
	if (n[0]*c[0] + n[1]*c[1] + n[2]*c[2] < 0)
	{
		n[0] = -n[0]; n[1] = -n[1]; n[2] = -n[2];
		const float* sw = p1; p1 = p2; p2 = sw;
	}
	const float* P[3] = { p0, p1, p2 };
	static const float tuv[3][2] = { {0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 1.0f} };
	for (int q = 0; q < 3; q++)
	{
		o[q].position[0] = P[q][0]; o[q].position[1] = P[q][1]; o[q].position[2] = P[q][2];
		set_uv_tile(&o[q], col, tuv[q][0], tuv[q][1]);
		o[q].normal[0] = n[0]; o[q].normal[1] = n[1]; o[q].normal[2] = n[2];
		o[q].sway[0] = 0; o[q].sway[1] = 0;
	}
}

// ======================= TERRAIN =======================
#define ISLE_R          3.2f      // rayon moyen de l'île
#define WATER_Y         0.045f    // niveau de la mer
#define SEABED_Y       -0.45f     // profondeur du fond marin
#define ILE_SEGMENTS    48
#define RINGS           14
#define ILE_TOP_VERTS   (ILE_SEGMENTS * (6 * RINGS - 3))
#define ILE_SHELF_VERTS (ILE_SEGMENTS * 6)
#define ILE_VERTS       (ILE_TOP_VERTS + ILE_SHELF_VERTS)

static vertex ile[ILE_VERTS];
static float  rtab[ILE_SEGMENTS];

// Rayon du bord à l'angle numéro i (contour irrégulier mais lisse)
static float rayon_calc(int i)
{
	float a = i * 2.0f * M_PI / ILE_SEGMENTS;
	return ISLE_R * (0.86f + 0.09f * sinf(3.0f * a + 1.0f) + 0.05f * sinf(5.0f * a) + 0.04f * sinf(9.0f * a + 2.0f));
}
static float rayon(int i) { return rtab[i % ILE_SEGMENTS]; }

// Hauteur du terrain : plateau vallonné qui redescend en plage jusqu'à 0 sur le bord
static float hgt(float x, float z, float R)
{
	float t = sqrtf(x * x + z * z) / R;
	if (t > 1.0f) t = 1.0f;
	float f = 1.0f - smooth01((t - 0.5f) / 0.5f);
	float hills = 0.30f
		+ 0.12f * sinf(1.1f * x + 0.5f) * cosf(0.9f * z)
		+ 0.08f * sinf(2.3f * x + 1.0f) * sinf(2.1f * z - 0.7f)
		+ 0.05f * sinf(4.1f * x) * cosf(3.7f * z);
	return f * hills;
}

static float ground_exact(float x, float z)
{
	float a = atan2f(z, x);
	if (a < 0) a += 2.0f * M_PI;
	float f = a * ILE_SEGMENTS / (2.0f * M_PI);
	int i = (int)f;
	float t = f - i;
	float R = rayon(i) * (1.0f - t) + rayon(i + 1) * t;
	return hgt(x, z, R);
}

// Table de hauteurs (lecture rapide pour joueur, arbres, ombres)
#define HM_CELL 0.05f
#define HM_N    145
#define HM_ORG  (-3.6f)
static float hmap[HM_N * HM_N];

static void build_hmap(void)
{
	for (int j = 0; j < HM_N; j++)
		for (int i = 0; i < HM_N; i++)
			hmap[j * HM_N + i] = ground_exact(HM_ORG + i * HM_CELL, HM_ORG + j * HM_CELL);
}

static float ground(float x, float z)
{
	float fx = (x - HM_ORG) / HM_CELL, fz = (z - HM_ORG) / HM_CELL;
	if (fx < 0 || fz < 0 || fx >= HM_N - 1 || fz >= HM_N - 1) return 0.0f;
	int ix = (int)fx, iz = (int)fz;
	float tx = fx - ix, tz = fz - iz;
	const float* h = &hmap[iz * HM_N + ix];
	float a = h[0] * (1 - tx) + h[1] * tx;
	float b = h[HM_N] * (1 - tx) + h[HM_N + 1] * tx;
	return a * (1 - tz) + b * tz;
}

static float world_ground(float x, float z);
static bool on_pier(float x, float z) { return fabsf(x) < 0.24f && z >= 2.15f && z <= 2.82f; }
static bool walkable(float x, float z) { return on_pier(x, z) || world_ground(x, z) > WATER_Y + 0.005f; }

#define NB_TREES 64
typedef struct { float x, y, z, s, ph; int fol; } TreeInst;
static TreeInst tinst[NB_TREES];
static int n_trees = 0;

static void top_vertex(vertex* v, int i, int k)
{
	float a = i * 2.0f * M_PI / ILE_SEGMENTS;
	float R = rayon(i);
	float r = R * (float)k / RINGS;
	float x = cosf(a) * r, z = sinf(a) * r;
	float y = hgt(x, z, R);
	float e = 0.03f;
	float dx = (hgt(x + e, z, R) - hgt(x - e, z, R)) / (2.0f * e);
	float dz = (hgt(x, z + e, R) - hgt(x, z - e, R)) / (2.0f * e);
	float len = sqrtf(dx * dx + 1.0f + dz * dz);

	// Ambient Occlusion précalculée dans la longueur de la normale (creux et pieds des sapins)
	float ao = 0.78f + 0.22f * clamp01(y / 0.35f);
	for (int t = 0; t < n_trees; t++)
	{
		float ddx = x - tinst[t].x, ddz = z - tinst[t].z;
		float d2 = ddx * ddx + ddz * ddz;
		if (d2 < 0.36f * 0.36f)
			ao *= 0.62f + 0.38f * (sqrtf(d2) / 0.36f);
	}
	if (ao < 0.48f) ao = 0.48f;
	if (ao > 1.00f) ao = 1.00f;

	v->position[0] = x; v->position[1] = y; v->position[2] = z;
	v->normal[0] = (-dx / len) * ao; v->normal[1] = (1.0f / len) * ao; v->normal[2] = (-dz / len) * ao;
	v->sway[0] = 0; v->sway[1] = 0;
}

// Triangle du dessus : une seule couleur par triangle (sable / herbe / roche selon pente et hauteur)
static void top_tri(int* n, int i0, int k0, int i1, int k1, int i2, int k2)
{
	vertex t[3];
	top_vertex(&t[0], i0, k0); top_vertex(&t[1], i1, k1); top_vertex(&t[2], i2, k2);
	float y  = (t[0].position[1] + t[1].position[1] + t[2].position[1]) / 3.0f;
	float ny = (t[0].normal[1] + t[1].normal[1] + t[2].normal[1]) / 3.0f;
	int col = ny < 0.90f ? C_ROCK : (y < 0.09f ? C_SAND : (y > 0.30f ? C_GRASS2 : C_GRASS));
	ensure_ccw(t);
	static const float tuv[3][2] = { {0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 1.0f} };
	for (int q = 0; q < 3; q++) { set_uv_tile(&t[q], col, tuv[q][0], tuv[q][1]); ile[(*n)++] = t[q]; }
}

static void shelf_pos(int i, float* p)
{
	float a = i * 2.0f * M_PI / ILE_SEGMENTS;
	float r = 1.32f * rayon(i);
	p[0] = cosf(a) * r;
	p[1] = SEABED_Y;
	p[2] = sinf(a) * r;
}

static void build_island(void)
{
	int n = 0;
	// 1. Dessus émergé (contigu au début du VBO : utilisé seul pour la réflexion dans l'eau)
	for (int i = 0; i < ILE_SEGMENTS; i++)
	{
		int j = (i + 1) % ILE_SEGMENTS;
		top_tri(&n, i, 0, i, 1, j, 1);
		for (int k = 1; k < RINGS; k++)
		{
			top_tri(&n, i, k, i, k + 1, j, k + 1);
			top_tri(&n, i, k, j, k + 1, j, k);
		}
	}
	// 2. Talus sous-marin : la plage descend en pente douce sous la mer jusqu'au fond
	const float ctr[3] = { 0.0f, -2.0f, 0.0f };
	for (int i = 0; i < ILE_SEGMENTS; i++)
	{
		int j = (i + 1) % ILE_SEGMENTS;
		vertex ra, rb;
		top_vertex(&ra, i, RINGS); top_vertex(&rb, j, RINGS);
		float sa[3], sb[3];
		shelf_pos(i, sa); shelf_pos(j, sb);
		flat_tri(&ile[n], ra.position, rb.position, sb, C_SAND, ctr); n += 3;
		flat_tri(&ile[n], ra.position, sb, sa, C_SAND, ctr);          n += 3;
	}
}

// ======================= ARBRES (statiques, balancement dans le shader) =======================
#define TREE_SIDES 6
#define TREE_VERTS (24 + 2 * TREE_SIDES * 3)
static vertex trees[NB_TREES * TREE_VERTS];

static void tv(vertex* v, const TreeInst* T, float lx, float ly, float lz, float nx, float ny, float nz, int col)
{
	v->position[0] = T->x + lx * T->s;
	v->position[1] = T->y + ly * T->s;
	v->position[2] = T->z + lz * T->s;
	set_uv(v, col);
	v->normal[0] = nx; v->normal[1] = ny; v->normal[2] = nz;
	float w = ly / 0.45f; w = w * w;
	v->sway[0] = w * cosf(T->ph);
	v->sway[1] = w * sinf(T->ph);
}

static int add_trunk(vertex* o, int n, const TreeInst* T)
{
	const float r = 0.035f, h = 0.12f;
	for (int i = 0; i < 4; i++)
	{
		float a0 = i * M_PI / 2.0f, a1 = (i + 1) * M_PI / 2.0f, am = (a0 + a1) * 0.5f;
		float nx = cosf(am), nz = sinf(am);
		float x0 = cosf(a0) * r, z0 = sinf(a0) * r, x1 = cosf(a1) * r, z1 = sinf(a1) * r;
		tv(&o[n], T, x0, 0, z0, nx, 0, nz, C_TRUNK);   set_uv_tile(&o[n],   C_TRUNK, 0.0f, 0.0f);
		tv(&o[n+1], T, x1, 0, z1, nx, 0, nz, C_TRUNK); set_uv_tile(&o[n+1], C_TRUNK, 1.0f, 0.0f);
		tv(&o[n+2], T, x1, h, z1, nx, 0, nz, C_TRUNK); set_uv_tile(&o[n+2], C_TRUNK, 1.0f, 1.0f);
		ensure_ccw(&o[n]);
		for (int q = 0; q < 3; q++)
		{
			float s = (o[n+q].position[1] < T->y + 0.05f * T->s) ? 0.55f : 0.75f;
			o[n+q].normal[0] *= s; o[n+q].normal[1] *= s; o[n+q].normal[2] *= s;
		}
		n += 3;
		tv(&o[n], T, x0, 0, z0, nx, 0, nz, C_TRUNK);   set_uv_tile(&o[n],   C_TRUNK, 0.0f, 0.0f);
		tv(&o[n+1], T, x1, h, z1, nx, 0, nz, C_TRUNK); set_uv_tile(&o[n+1], C_TRUNK, 1.0f, 1.0f);
		tv(&o[n+2], T, x0, h, z0, nx, 0, nz, C_TRUNK); set_uv_tile(&o[n+2], C_TRUNK, 0.0f, 1.0f);
		ensure_ccw(&o[n]);
		for (int q = 0; q < 3; q++)
		{
			float s = (o[n+q].position[1] < T->y + 0.05f * T->s) ? 0.55f : 0.75f;
			o[n+q].normal[0] *= s; o[n+q].normal[1] *= s; o[n+q].normal[2] *= s;
		}
		n += 3;
	}
	return n;
}

static int add_cone(vertex* o, int n, const TreeInst* T, float r, float y0, float y1)
{
	float H = y1 - y0, len = sqrtf(H * H + r * r);
	for (int i = 0; i < TREE_SIDES; i++)
	{
		float a0 = i * 2.0f * M_PI / TREE_SIDES, a1 = (i + 1) * 2.0f * M_PI / TREE_SIDES, am = (a0 + a1) * 0.5f;
		float nx = cosf(am) * H / len, ny = r / len, nz = sinf(am) * H / len;
		tv(&o[n], T, cosf(a0) * r, y0, sinf(a0) * r, nx, ny, nz, T->fol);   set_uv_tile(&o[n],   T->fol, 0.0f, 0.0f);
		tv(&o[n+1], T, cosf(a1) * r, y0, sinf(a1) * r, nx, ny, nz, T->fol); set_uv_tile(&o[n+1], T->fol, 1.0f, 0.0f);
		tv(&o[n+2], T, 0.0f,         y1, 0.0f,         nx, ny, nz, T->fol); set_uv_tile(&o[n+2], T->fol, 0.5f, 1.0f);
		ensure_ccw(&o[n]);
		for (int q = 0; q < 3; q++)
		{
			float s = (o[n+q].position[1] < T->y + (y1 - 0.02f) * T->s) ? 0.62f : 1.0f;
			o[n+q].normal[0] *= s; o[n+q].normal[1] *= s; o[n+q].normal[2] *= s;
		}
		n += 3;
	}
	return n;
}

static bool in_village_zone(float x, float z, float pad)
{
	// Cabane (-0.88, 1.65), Feu de camp (-0.52, 1.48), PNJ Gardien (-0.35, 1.62), Entrée ponton (0.0, 2.20)
	static const float zones[4][3] = {
		{ -0.88f, 1.65f, 0.46f },
		{ -0.52f, 1.48f, 0.36f },
		{ -0.35f, 1.62f, 0.28f },
		{  0.00f, 2.20f, 0.36f },
	};
	for (int i = 0; i < 4; i++)
	{
		float dx = x - zones[i][0], dz = z - zones[i][1], R = zones[i][2] + pad;
		if (dx * dx + dz * dz < R * R) return true;
	}
	return false;
}

static void place_trees(void)
{
	n_trees = 0;
	for (int tries = 0; tries < 6000 && n_trees < NB_TREES; tries++)
	{
		float a = frand() * 2.0f * M_PI, r = sqrtf(frand()) * ISLE_R * 0.85f;
		float x = cosf(a) * r, z = sinf(a) * r, y = ground(x, z);
		if (y < 0.13f) continue;
		if (x * x + z * z < 0.6f * 0.6f) continue;   // le point de départ reste dégagé
		if (in_village_zone(x, z, 0.24f)) continue;  // dégage cabane, feu de camp, PNJ et ponton
		float slope = fabsf(ground(x + 0.1f, z) - y) + fabsf(ground(x, z + 0.1f) - y);
		if (slope > 0.07f) continue;
		bool ok = true;
		for (int k = 0; k < n_trees; k++)
		{
			float dx = tinst[k].x - x, dz = tinst[k].z - z;
			if (dx * dx + dz * dz < 0.30f * 0.30f) { ok = false; break; }
		}
		if (!ok) continue;
		TreeInst* T = &tinst[n_trees++];
		T->x = x; T->y = y - 0.02f; T->z = z;
		T->s = 0.8f + 0.6f * frand();
		T->ph = frand() * 2.0f * M_PI;
		T->fol = frand() < 0.5f ? C_FOL_D : C_FOL_L;
	}
	for (int t = 0; t < n_trees; t++)
	{
		vertex* o = &trees[t * TREE_VERTS];
		int n = add_trunk(o, 0, &tinst[t]);
		n = add_cone(o, n, &tinst[t], 0.15f, 0.08f, 0.30f);
		n = add_cone(o, n, &tinst[t], 0.11f, 0.22f, 0.45f);
	}
}

// ======================= PERSONNAGE =======================
#define PLAYER_MAX 256
static vertex player[PLAYER_MAX];
static int n_player = 0;

// Tronc de cône à 6 côtés (axe Y, origine aux pieds)
static void add_frustum(float y0, float y1, float r0, float r1, int col, bool capTop)
{
	const int S = 6;
	float H = y1 - y0, len = sqrtf(H * H + (r0 - r1) * (r0 - r1));
	const float ctr[3] = { 0, (y0 + y1) * 0.5f, 0 };
	for (int i = 0; i < S; i++)
	{
		float a0 = i * 2.0f * M_PI / S, a1 = (i + 1) * 2.0f * M_PI / S;
		float p00[3] = { cosf(a0) * r0, y0, sinf(a0) * r0 }, p10[3] = { cosf(a1) * r0, y0, sinf(a1) * r0 };
		float p01[3] = { cosf(a0) * r1, y1, sinf(a0) * r1 }, p11[3] = { cosf(a1) * r1, y1, sinf(a1) * r1 };
		(void)len;
		flat_tri(&player[n_player], p00, p10, p11, col, ctr); n_player += 3;
		flat_tri(&player[n_player], p00, p11, p01, col, ctr); n_player += 3;
		if (capTop)
		{
			float c[3] = { 0, y1, 0 };
			flat_tri(&player[n_player], c, p01, p11, col, ctr); n_player += 3;
		}
	}
}

static void build_player(void)
{
	n_player = 0;
	add_frustum(0.00f, 0.05f, 0.035f, 0.035f, C_BLUE, false);   // jambes
	add_frustum(0.05f, 0.13f, 0.055f, 0.040f, C_RED,  true);    // corps
	add_frustum(0.13f, 0.16f, 0.038f, 0.032f, C_SKIN, false);   // tête
	add_frustum(0.16f, 0.24f, 0.045f, 0.000f, C_BLUE, false);   // chapeau
	add_frustum(0.155f, 0.162f, 0.065f, 0.060f, C_WHITE, true); // bord du chapeau
	// nez : petite pyramide vers l'avant (-z)
	const float ctr[3] = { 0, 0.145f, 0 };
	float tip[3] = { 0, 0.143f, -0.060f };
	float b0[3] = { -0.012f, 0.135f, -0.030f }, b1[3] = { 0.012f, 0.135f, -0.030f };
	float b2[3] = { 0.012f, 0.153f, -0.030f }, b3[3] = { -0.012f, 0.153f, -0.030f };
	flat_tri(&player[n_player], tip, b0, b1, C_SKIN, ctr); n_player += 3;
	flat_tri(&player[n_player], tip, b1, b2, C_SKIN, ctr); n_player += 3;
	flat_tri(&player[n_player], tip, b2, b3, C_SKIN, ctr); n_player += 3;
	flat_tri(&player[n_player], tip, b3, b0, C_SKIN, ctr); n_player += 3;
}

// ======================= ATLAS DE TEXTURES 256x256 EN VRAM =======================
static C3D_Tex pal_tex;
static u8 morton8[64];
static u32* pal_staging   = NULL;
static u32* water_staging = NULL;

static void initMorton(void)
{
	for (int y = 0; y < 8; y++)
		for (int x = 0; x < 8; x++)
		{
			int idx = 0;
			for (int b = 0; b < 3; b++)
				idx |= (((x >> b) & 1) << (2 * b)) | (((y >> b) & 1) << (2 * b + 1));
			morton8[y * 8 + x] = idx;
		}
}

// Tuile un buffer linéaire (0xRRGGBBAA) au format PICA200 et l'uploade en VRAM via linear RAM dédiée
static void uploadLinearTex(C3D_Tex* tex, const u32* lin, int w, int h)
{
	u32* dst;
	if (w == 256 && h == 256)
	{
		if (!pal_staging) pal_staging = (u32*)linearAlloc(256 * 256 * 4);
		dst = pal_staging;
	}
	else
	{
		if (!water_staging) water_staging = (u32*)linearAlloc(128 * 128 * 4);
		dst = water_staging;
	}
	int tw = w >> 3;
	for (int y = 0; y < h; y++)
	{
		int ty = (y >> 3) * tw, ly = (y & 7) << 3;
		for (int x = 0; x < w; x++)
			dst[(ty + (x >> 3)) * 64 + morton8[ly + (x & 7)]] = lin[y * w + x];
	}
	GSPGPU_FlushDataCache(dst, (size_t)w * h * 4);
	C3D_TexUpload(tex, dst);
}

// Bruit déterministe rapide pour générer des textures riches (herbe, sable, roche, bois, feuillage)
static float hash2f(int x, int y, int seed)
{
	u32 h = (u32)x * 374761393u + (u32)y * 668265263u + (u32)seed * 1442695041u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
}

static float vnoise(float x, float y, int period, int seed)
{
	int ix = (int)floorf(x), iy = (int)floorf(y);
	float fx = x - ix, fy = y - iy;
	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);
	int x0 = (ix % period + period) % period, x1 = (x0 + 1) % period;
	int y0 = (iy % period + period) % period, y1 = (y0 + 1) % period;
	float a = hash2f(x0, y0, seed), b = hash2f(x1, y0, seed);
	float c = hash2f(x0, y1, seed), d = hash2f(x1, y1, seed);
	return (a + (b - a) * fx) * (1.0f - fy) + (c + (d - c) * fx) * fy;
}

static void fillPalTexture(C3D_Tex* tex);

static bool makeTexture(C3D_Tex* tex)
{
	if (!C3D_TexInitVRAM(tex, 256, 256, GPU_RGBA8))
		return false;
	fillPalTexture(tex);
	return true;
}

// Génère l'atlas 256x256 (grille 4x4 de 16 tuiles 64x64 détaillées)
static void fillPalTexture(C3D_Tex* tex)
{
	static const u32 pal[16] = {
		0x5AA83CFF, 0x4E9A36FF, 0x2E7A3AFF, 0x3E9A48FF, 0x6B5A4AFF, 0x5B4030FF, 0xE0CC8AFF, 0xF0C8A0FF,
		0xC84030FF, 0xEEEEEEFF, 0x3050A0FF, 0x103860FF, 0x8A7E72FF, 0xF8D840FF, 0xF07098FF, 0xF8F8FFFF };
	static u32 buf[256 * 256];

	for (int tile = 0; tile < 16; tile++)
	{
		int tx = (tile & 3) * 64, ty = (tile >> 2) * 64;
		float br = ((pal[tile] >> 24) & 255) / 255.0f;
		float bg = ((pal[tile] >> 16) & 255) / 255.0f;
		float bb = ((pal[tile] >>  8) & 255) / 255.0f;

		for (int ly = 0; ly < 64; ly++)
		{
			for (int lx = 0; lx < 64; lx++)
			{
				float n1 = vnoise(lx * 0.125f, ly * 0.125f, 8, tile + 1);
				float n2 = vnoise(lx * 0.25f,  ly * 0.25f, 16, tile + 31);
				float g  = hash2f(lx, ly, tile + 77);
				float shade = 1.0f;

				if (tile == C_GRASS || tile == C_GRASS2)
				{
					// Herbe : taches naturelles + fins brins verticaux
					float blade = vnoise(lx * 0.50f, ly * 0.15f, 32, tile + 9);
					shade = 0.78f + 0.22f * n1 + 0.18f * blade + 0.06f * (g - 0.5f);
				}
				else if (tile == C_FOL_D || tile == C_FOL_L)
				{
					// Feuillage de sapin : grappes d'aiguilles + ombrage vers le bas
					float needles = vnoise(lx * 0.40f, ly * 0.40f, 24, tile + 5);
					shade = 0.72f + 0.30f * needles + 0.14f * (ly / 63.0f) + 0.08f * (g - 0.5f);
				}
				else if (tile == C_ROCK || tile == C_ROCK2)
				{
					// Roche stratifiée : veines horizontales + fissures + grain minéral
					float strata = 0.5f + 0.5f * sinf(ly * 0.32f + n1 * 4.5f);
					float crack  = (n2 < 0.22f) ? 0.72f : 1.0f;
					shade = (0.76f + 0.26f * strata + 0.10f * (g - 0.5f)) * crack;
				}
				else if (tile == C_TRUNK)
				{
					// Écorce / bois de la barque : fibres verticales + rainures
					float grain = vnoise(lx * 0.45f, ly * 0.08f, 24, 17);
					float seam  = ((lx % 16) == 0) ? 0.76f : 1.0f;
					shade = (0.74f + 0.32f * grain + 0.08f * (g - 0.5f)) * seam;
				}
				else if (tile == C_SAND)
				{
					// Sable fin avec rides de vent douces et grains brillants
					float ripple = 0.5f + 0.5f * sinf(ly * 0.42f + n1 * 3.0f);
					shade = 0.88f + 0.12f * ripple + 0.09f * (g - 0.5f);
				}
				else if (tile == C_RED || tile == C_WHITE)
				{
					// Pierre peinte / toile (phare et voile) : léger relief brique/tissu
					float weave = 0.5f + 0.5f * sinf(lx * 0.5f) * sinf(ly * 0.5f);
					shade = 0.90f + 0.10f * n1 + 0.05f * weave;
				}
				else
				{
					shade = 0.92f + 0.12f * n1 + 0.04f * (g - 0.5f);
				}

				float c[3] = { clamp01(br * shade), clamp01(bg * shade), clamp01(bb * shade) };
				sat3(c, sat);
				buf[(ty + ly) * 256 + (tx + lx)] =
					((u32)(c[0] * 255) << 24) | ((u32)(c[1] * 255) << 16) | ((u32)(c[2] * 255) << 8) | 0xFF;
			}
		}
	}
	uploadLinearTex(tex, buf, 256, 256);
}

// ======================= CIEL : palette selon l'heure =======================
static C3D_Tex sky_tex;

// c[0..2] horizon, c[3..5] milieu, c[6..8] zénith (0-255), c[9..11] ambiant, c[12..14] lumière (0-1)
typedef struct { float t; float c[15]; } SkyKey;

// t : 0 = minuit, 0.25 = lever du soleil, 0.5 = midi, 0.75 = coucher du soleil
static const SkyKey sky_keys[] =
{
	{ 0.00f, { 20, 24, 50,   12, 14, 40,   5,  6, 20,   0.10f,0.12f,0.22f,  0.20f,0.25f,0.45f } },
	{ 0.20f, { 60, 50, 90,   30, 30, 70,  10, 12, 35,   0.12f,0.12f,0.24f,  0.25f,0.28f,0.45f } },
	{ 0.25f, {250,140, 80,  200,110,130,  50, 60,120,   0.30f,0.25f,0.35f,  1.00f,0.55f,0.30f } },
	{ 0.33f, {190,215,240,  120,170,230,  50,110,210,   0.30f,0.38f,0.50f,  1.00f,0.92f,0.80f } },
	{ 0.50f, {170,210,245,  100,165,235,  40,100,205,   0.32f,0.40f,0.55f,  1.00f,0.98f,0.92f } },
	{ 0.67f, {200,210,235,  120,165,225,  50,105,200,   0.30f,0.38f,0.50f,  1.00f,0.90f,0.75f } },
	{ 0.75f, {240,150, 90,  200,110,130,  40, 40,100,   0.30f,0.25f,0.38f,  1.00f,0.50f,0.28f } },
	{ 0.82f, { 90, 60,110,   40, 35, 85,  12, 12, 40,   0.15f,0.14f,0.28f,  0.30f,0.30f,0.50f } },
	{ 1.00f, { 20, 24, 50,   12, 14, 40,   5,  6, 20,   0.10f,0.12f,0.22f,  0.20f,0.25f,0.45f } },
};
#define NB_KEYS ((int)(sizeof(sky_keys) / sizeof(sky_keys[0])))

static float cur[15];          // palette interpolée pour l'heure courante
static u32   clearColor = 0;   // = couleur de l'horizon

static void sample_sky(float tod)
{
	int i = 0;
	while (i < NB_KEYS - 2 && tod >= sky_keys[i + 1].t) i++;
	float s = smooth01((tod - sky_keys[i].t) / (sky_keys[i + 1].t - sky_keys[i].t));
	for (int k = 0; k < 15; k++)
		cur[k] = sky_keys[i].c[k] + (sky_keys[i + 1].c[k] - sky_keys[i].c[k]) * s;
	// Saturation : ciel (0-255) puis ambiance et lumière (0-1)
	for (int k = 0; k < 9; k += 3)
	{
		float c[3] = { cur[k] / 255.0f, cur[k + 1] / 255.0f, cur[k + 2] / 255.0f };
		sat3(c, sat);
		cur[k] = c[0] * 255.0f; cur[k + 1] = c[1] * 255.0f; cur[k + 2] = c[2] * 255.0f;
	}
	sat3(&cur[9], sat);
	sat3(&cur[12], sat);
	clearColor = ((u32)cur[0] << 24) | ((u32)cur[1] << 16) | ((u32)cur[2] << 8) | 0xFF;
}

static u32 sky_color(float t)
{
	float c[3];
	for (int k = 0; k < 3; k++)
	{
		if (t < 0.45f) { float s = t / 0.45f;            c[k] = cur[k] + (cur[3 + k] - cur[k]) * s; }
		else           { float s = (t - 0.45f) / 0.55f;  c[k] = cur[3 + k] + (cur[6 + k] - cur[3 + k]) * s; }
	}
	return ((u32)c[0] << 24) | ((u32)c[1] << 16) | ((u32)c[2] << 8) | 0xFF;
}

// Texture 8x64 : une colonne de 64 couleurs, réécrite à chaque frame selon l'heure
static void updateSkyTexture(C3D_Tex* tex)
{
	u32* pixels = (u32*)tex->data;
	for (int y = 0; y < 64; y++)
	{
		u32 col = sky_color(y / 63.0f);
		for (int x = 0; x < 8; x++)
			pixels[(y / 8) * 64 + morton8[(y & 7) * 8 + x]] = col;
	}
	GSPGPU_FlushDataCache(tex->data, tex->size);
}

static bool makeSkyTexture(C3D_Tex* tex)
{
	if (!C3D_TexInit(tex, 8, 64, GPU_RGBA8))
		return false;
	updateSkyTexture(tex);
	return true;
}

// ---------- Dôme de ciel, soleil / lune, étoiles ----------
#define DOME_SEG   16
#define DOME_RINGS 8
#define DOME_VERTS (DOME_SEG * DOME_RINGS * 6)
#define DOME_R     100.0f
#define SUN_VERTS  6
#define NB_STARS   140
#define STAR_VERTS (NB_STARS * 6)

static vertex dome[DOME_VERTS];
static vertex sun[SUN_VERTS];      // carré centré sur l'origine
static vertex stars[STAR_VERTS];
static C3D_Tex sun_tex, glow_tex;

static void dome_vertex(vertex* v, int i, int k)
{
	const float lat0 = -1.1f, lat1 = 1.5707963f;   // radians
	float lat = lat0 + (lat1 - lat0) * (float)k / DOME_RINGS;
	float a = i * 2.0f * M_PI / DOME_SEG;
	float x = cosf(lat) * cosf(a), y = sinf(lat), z = cosf(lat) * sinf(a);
	float e = y > 0 ? y : 0;
	v->position[0] = x * DOME_R; v->position[1] = y * DOME_R; v->position[2] = z * DOME_R;
	v->texcoord[0] = 0.5f;
	v->texcoord[1] = 1.0f - powf(e, 0.55f);   // v=1 : horizon, v=0 : zénith (texture à l'envers)
	v->normal[0] = -x; v->normal[1] = -y; v->normal[2] = -z;
}

static void build_sky(void)
{
	int n = 0;
	for (int i = 0; i < DOME_SEG; i++)
	{
		int j = (i + 1) % DOME_SEG;
		for (int k = 0; k < DOME_RINGS; k++)
		{
			dome_vertex(&dome[n++], i, k);
			dome_vertex(&dome[n++], i, k + 1);
			dome_vertex(&dome[n++], j, k + 1);
			dome_vertex(&dome[n++], i, k);
			dome_vertex(&dome[n++], j, k + 1);
			dome_vertex(&dome[n++], j, k);
		}
	}

	const float S = 14.0f;
	const float q[6][4] = { {-1,-1,0,1}, {1,-1,1,1}, {1,1,1,0}, {-1,-1,0,1}, {1,1,1,0}, {-1,1,0,0} };
	for (int i = 0; i < 6; i++)
	{
		sun[i].position[0] = q[i][0] * S;
		sun[i].position[1] = q[i][1] * S;
		sun[i].position[2] = 0.0f;
		sun[i].texcoord[0] = q[i][2];
		sun[i].texcoord[1] = q[i][3];
		sun[i].normal[0] = 0; sun[i].normal[1] = 0; sun[i].normal[2] = 1;
	}

	n = 0;
	for (int s = 0; s < NB_STARS; s++)
	{
		float a = frand() * 2.0f * M_PI;
		float y = 0.04f + 0.96f * frand();
		float r = sqrtf(1.0f - y * y);
		float dx = r * cosf(a), dy = y, dz = r * sinf(a);
		float rx = -dz, rz = dx;
		float rl = sqrtf(rx * rx + rz * rz);
		rx /= rl; rz /= rl;
		float ux = dy * rz, uy = dz * rx - dx * rz, uz = -dy * rx;
		float size = 0.35f + 0.5f * frand() * frand();
		for (int c = 0; c < 6; c++)
		{
			float sx = q[c][0] * size, sy = q[c][1] * size;
			vertex* v = &stars[n++];
			v->position[0] = (dx * DOME_R) + rx * sx + ux * sy;
			v->position[1] = (dy * DOME_R) +           uy * sy;
			v->position[2] = (dz * DOME_R) + rz * sx + uz * sy;
			v->texcoord[0] = q[c][2]; v->texcoord[1] = q[c][3];
			v->normal[0] = 0; v->normal[1] = 0; v->normal[2] = 1;
		}
	}
}

// Texture 128x128 en VRAM : soleil rond éblouissant + halo exponentiel + rayons (starburst)
static bool makeSunTexture(C3D_Tex* tex)
{
	if (!C3D_TexInitVRAM(tex, 128, 128, GPU_RGBA8))
		return false;
	static u32 buf[128 * 128];
	for (int y = 0; y < 128; y++)
		for (int x = 0; x < 128; x++)
		{
			float dx = (x - 63.5f) / 64.0f, dy = (y - 63.5f) / 64.0f;
			float d = sqrtf(dx * dx + dy * dy);
			float edge = smooth01((0.96f - d) / 0.24f);
			float core = smooth01((0.20f - d) / 0.055f);
			float halo = expf(-d * d * 10.0f) * 0.90f;
			float ang  = atan2f(dy, dx);
			float r1 = powf(fabsf(cosf(3.0f * ang + 0.3f)), 18.0f);
			float r2 = powf(fabsf(cosf(6.0f * ang - 0.5f)), 24.0f) * 0.45f;
			float rays = (r1 + r2) * expf(-d * 4.2f) * 0.65f;
			float a = clamp01((core + halo * (1.0f - core) + rays) * edge);
			// Cœur blanc pur qui vire au doré chaud sur les rayons/halo
			float g = 0.72f + 0.28f * clamp01(core + halo * 0.5f);
			float b = 0.35f + 0.65f * core;
			buf[y * 128 + x] = (255u << 24) | ((u32)(g * 255) << 16) | ((u32)(b * 255) << 8) | (u32)(a * 255);
		}
	uploadLinearTex(tex, buf, 128, 128);
	return true;
}

// Texture 64x64 en VRAM : disque radial très doux sans bord carré (ombres, lune, étoiles, écume, grand halo)
static bool makeGlowTexture(C3D_Tex* tex)
{
	if (!C3D_TexInitVRAM(tex, 64, 64, GPU_RGBA8))
		return false;
	static u32 buf[64 * 64];
	for (int y = 0; y < 64; y++)
		for (int x = 0; x < 64; x++)
		{
			float dx = (x - 31.5f) / 32.0f, dy = (y - 31.5f) / 32.0f;
			float d = sqrtf(dx * dx + dy * dy);
			float edge = smooth01((0.95f - d) / 0.28f);
			float a = clamp01(expf(-d * d * 5.2f) * edge);
			buf[y * 64 + x] = (255u << 24) | (255u << 16) | (255u << 8) | (u32)(a * 255);
		}
	uploadLinearTex(tex, buf, 64, 64);
	return true;
}

// ======================= MER, FOND MARIN ET ÉCUME =======================
#define SEA_R         95.0f
#define SEA_SEG       32
#define SEA_RINGS     14
#define SEA_VERTS     (SEA_SEG * SEA_RINGS * 6)
#define SEABED_SEG    24
#define SEABED_VERTS  (SEABED_SEG * 3)
#define FOAM_VERTS    (ILE_SEGMENTS * 6)

static vertex sea[SEA_VERTS];
static vertex seabed[SEABED_VERTS];
static vertex foam[FOAM_VERTS];
static C3D_Tex water_tex, water_norm_tex;
static C3D_FogLut fog_lut;

static float water_h(float u, float v)
{
	// Vagues organiques multi-directions (amplitudes douces en 1/f)
	return 0.42f * sinf(1.0f * u + 2.0f * v)
	     + 0.30f * sinf(2.0f * u - 1.0f * v + 1.3f)
	     + 0.20f * cosf(3.0f * u + 2.0f * v - 0.7f)
	     + 0.12f * sinf(4.0f * u - 3.0f * v + 2.1f)
	     + 0.07f * cosf(6.0f * u + 5.0f * v + 0.4f);
}

// Normal map 128x128 en VRAM (rapide sur vraie 3DS, sans mipmaps pour éviter les bandes noires)
static bool makeWaterNormalTexture(C3D_Tex* tex)
{
	if (!C3D_TexInitVRAM(tex, 128, 128, GPU_RGBA8))
		return false;
	static u32 buf[128 * 128];
	const float step = 2.0f * M_PI / 128.0f;
	const float strength = 0.14f;
	for (int y = 0; y < 128; y++)
	{
		float v = y * step;
		for (int x = 0; x < 128; x++)
		{
			float u = x * step;
			float dx = (water_h(u + step, v) - water_h(u - step, v)) / (2.0f * step);
			float dy = (water_h(u, v + step) - water_h(u, v - step)) / (2.0f * step);
			float n[3] = { -dx * strength, -dy * strength, 1.0f };
			normalize3(n);
			u32 r = (u32)((n[0] * 0.5f + 0.5f) * 255.0f);
			u32 g = (u32)((n[1] * 0.5f + 0.5f) * 255.0f);
			u32 b = (u32)((n[2] * 0.5f + 0.5f) * 255.0f);
			buf[y * 128 + x] = (r << 24) | (g << 16) | (b << 8) | 0xFF;
		}
	}
	uploadLinearTex(tex, buf, 128, 128);
	return true;
}

static float water_fresnel(float x, float param)
{
	(void)param;
	// x = dot(N, V) : 0 a l'horizon (70% reflet + 30% bleu mer), 1 a la verticale (82% bleu-vert profond)
	return clamp01(0.30f + 0.52f * powf(clamp01(x), 0.75f));
}

static void fillWaterTexture(C3D_Tex* tex)
{
	static u32 buf[64 * 64];
	for (int y = 0; y < 64; y++)
	{
		float v = y * (2.0f * M_PI / 64.0f);
		for (int x = 0; x < 64; x++)
		{
			float u = x * (2.0f * M_PI / 64.0f);
			float w = 0.5f
				+ 0.20f * sinf(2.0f * u + v) * cosf(u - 2.0f * v)
				+ 0.14f * sinf(3.0f * u - 2.0f * v + 1.2f)
				+ 0.08f * cosf(4.0f * u + 3.0f * v);
			// Teinte bleu-vert océan riche et profonde (les éclats brillants viennent de la normal map)
			float c[3] = {
				0.04f + 0.08f * w,
				0.30f + 0.16f * w,
				0.48f + 0.18f * w
			};
			sat3(c, sat);
			buf[y * 64 + x] = ((u32)(c[0] * 255) << 24) | ((u32)(c[1] * 255) << 16) | ((u32)(c[2] * 255) << 8) | 0xFF;
		}
	}
	uploadLinearTex(tex, buf, 64, 64);
}

static bool makeWaterTexture(C3D_Tex* tex)
{
	if (!C3D_TexInitVRAM(tex, 64, 64, GPU_RGBA8))
		return false;
	fillWaterTexture(tex);
	return true;
}

static void sea_vertex(vertex* v, int i, int k)
{
	float a = i * 2.0f * M_PI / SEA_SEG;
	float t = (float)k / SEA_RINGS;
	float r = 1.8f + (SEA_R - 1.8f) * powf(t, 2.6f);
	float x = cosf(a) * r, z = sinf(a) * r;
	float ph = x * 1.3f + z * 1.0f + 0.6f * sinf(x * 0.45f - z * 0.45f);
	// Normale légèrement inclinée pour faire scintiller les vagues au soleil
	float n[3] = { -0.10f * cosf(ph), 1.0f, -0.08f * cosf(ph) };
	normalize3(n);
	v->position[0] = x; v->position[1] = WATER_Y; v->position[2] = z;
	v->texcoord[0] = x * 0.40f; v->texcoord[1] = z * 0.40f;
	v->normal[0] = n[0]; v->normal[1] = n[1]; v->normal[2] = n[2];
	// Amplitude des vagues amortie très loin pour éviter le scintillement à l'horizon
	float w = 1.0f - 0.6f * t;
	v->sway[0] = w * cosf(ph);
	v->sway[1] = w * sinf(ph);
}

static void build_sea(void)
{
	// 1. Disque plat à WATER_Y (masque stencil léger : 24 triangles au lieu de toute la grille d'eau)
	int n = 0;
	for (int i = 0; i < SEABED_SEG; i++)
	{
		float a0 = i * 2.0f * M_PI / SEABED_SEG, a1 = (i + 1) * 2.0f * M_PI / SEABED_SEG;
		float p[3][3] = {
			{ 0.0f, WATER_Y, 0.0f },
			{ cosf(a0) * SEA_R, WATER_Y, sinf(a0) * SEA_R },
			{ cosf(a1) * SEA_R, WATER_Y, sinf(a1) * SEA_R },
		};
		for (int q = 0; q < 3; q++)
		{
			vertex* v = &seabed[n++];
			v->position[0] = p[q][0]; v->position[1] = p[q][1]; v->position[2] = p[q][2];
			set_uv(v, C_DEEP);
			v->normal[0] = 0; v->normal[1] = 1; v->normal[2] = 0;
			v->sway[0] = 0; v->sway[1] = 0;
		}
	}

	// 2. Surface animée de la mer
	n = 0;
	for (int i = 0; i < SEA_SEG; i++)
	{
		int j = (i + 1) % SEA_SEG;
		for (int k = 0; k < SEA_RINGS; k++)
		{
			sea_vertex(&sea[n++], i, k);
			sea_vertex(&sea[n++], i, k + 1);
			sea_vertex(&sea[n++], j, k + 1);
			sea_vertex(&sea[n++], i, k);
			sea_vertex(&sea[n++], j, k + 1);
			sea_vertex(&sea[n++], j, k);
		}
	}

	// 3. Ruban d'écume qui épouse le contour de l'île (u=0.5, v=0..1 dans sun_tex = bande douce)
	n = 0;
	for (int i = 0; i < ILE_SEGMENTS; i++)
	{
		int j = (i + 1) % ILE_SEGMENTS;
		float a0 = i * 2.0f * M_PI / ILE_SEGMENTS, a1 = j * 2.0f * M_PI / ILE_SEGMENTS;
		float r0 = rayon(i), r1 = rayon(j);
		float r0i = r0 * 0.87f, r0o = r0 * 1.03f;
		float r1i = r1 * 0.87f, r1o = r1 * 1.03f;
		float pts[4][3] = {
			{ cosf(a0) * r0i, WATER_Y + 0.010f, sinf(a0) * r0i },
			{ cosf(a0) * r0o, WATER_Y + 0.010f, sinf(a0) * r0o },
			{ cosf(a1) * r1o, WATER_Y + 0.010f, sinf(a1) * r1o },
			{ cosf(a1) * r1i, WATER_Y + 0.010f, sinf(a1) * r1i },
		};
		float vuv[4] = { 0.0f, 1.0f, 1.0f, 0.0f };
		const int idx[6] = { 0, 1, 2, 0, 2, 3 };
		for (int q = 0; q < 6; q++)
		{
			int id = idx[q];
			vertex* v = &foam[n++];
			v->position[0] = pts[id][0]; v->position[1] = pts[id][1]; v->position[2] = pts[id][2];
			v->texcoord[0] = 0.5f; v->texcoord[1] = vuv[id];
			v->normal[0] = 0; v->normal[1] = 1; v->normal[2] = 0;
			v->sway[0] = 0; v->sway[1] = 0;
		}
	}
}

// ======================= NUAGES, ÎLOTS, DÉCOR ET LUCIOLES =======================
#define NB_CLOUDS   18
#define CLOUD_MAX   (NB_CLOUDS * 5 * 24)
#define NB_ISLETS   5
#define ISLET_MAX   3000
#define PROP_MAX    5600
#define NB_FF       45
#define FF_VERTS    (NB_FF * 6)
#define NB_CRYSTALS 15
#define CRYS_VERTS  24
#define BOAT_MAX    360
#define NB_BIRDS    10
#define BIRD_VERTS  (NB_BIRDS * 12)
#define NB_WAKE     16
#define WAKE_VERTS  (NB_WAKE * 6)
#define LH_MAX      1100
#define BEAM_VERTS  12
#define NB_ENEMIES  8
#define ENEMY_VERTS 72
#define RING_VERTS  6
#define PLAYER_MAX_HP 5

typedef struct { float x, y, z, hx, hz, vx, vz, ph; int hp, maxHp; float hitT, popT; bool alive; } Enemy;
static Enemy  enemies[NB_ENEMIES];
static vertex enemy_mesh[ENEMY_VERTS];
static int    n_enemy_v = 0;
static vertex ring_mesh[RING_VERTS];
static int    playerHp = PLAYER_MAX_HP;
static float  invulnT = 0.0f, atkT = 0.0f, atkCd = 0.0f;
static float  kbX = 0.0f, kbZ = 0.0f;

typedef struct { float cx, cz, rad, alt, spd, ph; } Bird;
typedef struct { float x, z, age, size; } Wake;
static Bird   birds[NB_BIRDS];
static Wake   wake[NB_WAKE];
static int    wakeIdx = 0;
static float  wakeAcc = 0.0f;
static vertex lh_mesh[LH_MAX];
static int    n_lh = 0;
static vertex beam_mesh[BEAM_VERTS];
static float  lhX = 0.0f, lhY = 0.0f, lhZ = 0.0f;
static float  npcX = -0.35f, npcZ = 1.62f, campX = -0.52f, campZ = 1.48f;
static bool   inTitle = true, lhLit = false, nearNpc = false, nearLh = false;
static float  titleYaw = 0.0f, bestTime = 0.0f, dlgTimer = 0.0f;
static const char *dlg1 = NULL, *dlg2 = NULL, *dlg3 = NULL;

// Énigme des 3 braseros sur l'Île des Ruines (îlot 0) -> débloque l'Onde Solaire améliorée (x2 dégâts)
static float  brazierPos[3][2];
static bool   brazierLit[3] = { false, false, false };
static bool   solarBoost = false;

// Courants ascendants (parapente) sur l'Île Volcan (îlot 3)
static float  updraftPos[2][2];

// Boss Final : Gardien d'Ombre Géant au pied du Grand Phare (îlot 1)
static bool   bossAlive = true;
static float  bossX = 0.0f, bossY = 0.0f, bossZ = 0.0f, bossVx = 0.0f, bossVz = 0.0f, bossHitT = 0.0f, bossPopT = 0.0f;
static int    bossHp = 10, bossMaxHp = 10;

static void showDialog(const char* l1, const char* l2, const char* l3)
{
	dlg1 = l1; dlg2 = l2; dlg3 = l3;
	dlgTimer = 7.0f;
}

static void loadBestTime(void)
{
	FILE* f = fopen("sdmc:/3ds/ile_du_phare.sav", "rb");
	if (f) { fread(&bestTime, sizeof(float), 1, f); fclose(f); }
}

static void saveBestTime(float t)
{
	if (bestTime <= 0.5f || t < bestTime)
	{
		bestTime = t;
		FILE* f = fopen("sdmc:/3ds/ile_du_phare.sav", "wb");
		if (f) { fwrite(&bestTime, sizeof(float), 1, f); fclose(f); }
	}
}

static const float islet_pos[NB_ISLETS][4] = {
	{  15.5f, -11.0f, 2.4f, 0.95f },
	{ -17.0f,  -8.5f, 2.9f, 1.35f },
	{  -9.0f,  16.5f, 2.2f, 0.85f },
	{  19.0f,  13.0f, 3.2f, 1.50f },
	{  -2.0f, -22.0f, 2.7f, 1.15f },
};

static float islet_ground(float x, float z)
{
	float best = -1.0f;
	for (int id = 0; id < NB_ISLETS; id++)
	{
		float dx = x - islet_pos[id][0], dz = z - islet_pos[id][1];
		float R = islet_pos[id][2], H = islet_pos[id][3];
		float d2 = dx * dx + dz * dz;
		if (d2 > (R * 1.25f) * (R * 1.25f)) continue;
		float a = atan2f(dz, dx);
		float rEdge = R * (0.88f + 0.12f * sinf(3.0f * a + id));
		float t = sqrtf(d2) / rEdge;
		if (t >= 1.0f) continue;
		float h = H * (1.0f - t);
		if (h > best) best = h;
	}
	return best;
}

static float world_ground(float x, float z)
{
	float g = ground(x, z), ig = islet_ground(x, z);
	return ig > g ? ig : g;
}

typedef struct { float x, y, z, ph; bool nightOnly, got; float popT; } Crystal;
static Crystal crystals[NB_CRYSTALS];
static vertex  crystal_mesh[CRYS_VERTS];
static vertex  boat_mesh[BOAT_MAX];
static int     n_boat = 0;
static int     crystalsGot = 0;
static float   playTimer = 0.0f;
static bool    gameWon = false;

// État de la barque
static float boatX = 0.0f, boatZ = 3.05f, boatYaw = 0.0f, boatSpd = 0.0f;
static bool  inBoat = false, nearBoat = false, canLand = false;
static float landX = 0.0f, landZ = 0.0f;

static vertex clouds[CLOUD_MAX];
static int    n_clouds = 0;
static vertex islets[ISLET_MAX];
static int    n_islets = 0;
static vertex props[PROP_MAX];
static int    n_props = 0;

typedef struct { float x, y, z, ph, spd, rad; } Firefly;
static Firefly fireflies[NB_FF];

// Ajoute un octaèdre (8 triangles = 24 sommets) orienté selon yaw
static void add_octa(vertex* out, int* n, int maxv, float cx, float cy, float cz,
                     float rx, float ry, float rz, float yaw, int col)
{
	if (*n + 24 > maxv) return;
	float c = cosf(yaw), s = sinf(yaw);
	float pts[6][3] = {
		{ cx, cy + ry, cz },
		{ cx, cy - ry, cz },
		{ cx + c * rx, cy, cz + s * rx },
		{ cx - s * rz, cy, cz + c * rz },
		{ cx - c * rx, cy, cz - s * rx },
		{ cx + s * rz, cy, cz - c * rz },
	};
	const float ctr[3] = { cx, cy, cz };
	const int f[8][3] = {
		{0,2,3}, {0,3,4}, {0,4,5}, {0,5,2},
		{1,3,2}, {1,4,3}, {1,5,4}, {1,2,5},
	};
	for (int i = 0; i < 8; i++)
	{
		flat_tri(&out[*n], pts[f[i][0]], pts[f[i][1]], pts[f[i][2]], col, ctr);
		*n += 3;
	}
}

// Ajoute une boîte rectangulaire (6 faces = 36 sommets) orientée selon yaw, avec AO bas/haut
static void add_box(vertex* out, int* n, int maxv, float cx, float cy, float cz,
                    float hx, float hy, float hz, float yaw, int col, float aoBot, float aoTop)
{
	if (*n + 36 > maxv) return;
	float c = cosf(yaw), s = sinf(yaw);
	const float lx[8] = { -hx, hx, hx, -hx, -hx, hx, hx, -hx };
	const float ly[8] = { -hy,-hy,-hy, -hy,  hy, hy, hy,  hy };
	const float lz[8] = { -hz,-hz, hz,  hz, -hz,-hz, hz,  hz };
	float p[8][3];
	for (int i = 0; i < 8; i++)
	{
		p[i][0] = cx + c * lx[i] - s * lz[i];
		p[i][1] = cy + ly[i];
		p[i][2] = cz + s * lx[i] + c * lz[i];
	}
	const float ctr[3] = { cx, cy, cz };
	const int q[6][4] = {
		{0,1,2,3}, {4,7,6,5}, {0,4,5,1},
		{1,5,6,2}, {2,6,7,3}, {3,7,4,0},
	};
	for (int f = 0; f < 6; f++)
	{
		const int tris[2][3] = { {q[f][0], q[f][1], q[f][2]}, {q[f][0], q[f][2], q[f][3]} };
		for (int t = 0; t < 2; t++)
		{
			flat_tri(&out[*n], p[tris[t][0]], p[tris[t][1]], p[tris[t][2]], col, ctr);
			for (int k = 0; k < 3; k++)
			{
				float ao = (out[*n + k].position[1] < cy) ? aoBot : aoTop;
				out[*n + k].normal[0] *= ao; out[*n + k].normal[1] *= ao; out[*n + k].normal[2] *= ao;
			}
			*n += 3;
		}
	}
}

static void build_clouds(void)
{
	n_clouds = 0;
	for (int i = 0; i < NB_CLOUDS; i++)
	{
		float a = (i + 0.5f * frand()) * (2.0f * M_PI / NB_CLOUDS);
		float dist = 28.0f + 42.0f * frand();
		float cx = cosf(a) * dist, cz = sinf(a) * dist;
		float cy = 11.0f + 9.0f * frand();
		float yaw = frand() * 2.0f * M_PI;
		int puffs = 3 + (int)(frand() * 2.9f);
		for (int p = 0; p < puffs; p++)
		{
			float ox = (p - (puffs - 1) * 0.5f) * (2.2f + 0.8f * frand());
			float oz = (frand() - 0.5f) * 2.0f;
			float oy = (frand() - 0.3f) * 0.8f;
			float rx = 2.4f + 1.8f * frand();
			float ry = 0.75f + 0.65f * frand();
			float rz = 1.8f + 1.4f * frand();
			add_octa(clouds, &n_clouds, CLOUD_MAX,
			         cx + cosf(yaw) * ox - sinf(yaw) * oz, cy + oy,
			         cz + sinf(yaw) * ox + cosf(yaw) * oz,
			         rx, ry, rz, yaw, C_CLOUD);
		}
	}
}

static void build_islets(void)
{
	n_islets = 0;
	const int S = 16;
	for (int id = 0; id < NB_ISLETS; id++)
	{
		float cx = islet_pos[id][0], cz = islet_pos[id][1], R = islet_pos[id][2], H = islet_pos[id][3];
		const float ctr[3] = { cx, -1.5f, cz };
		float top[3] = { cx, H, cz };
		for (int i = 0; i < S; i++)
		{
			int j = (i + 1) % S;
			float a0 = i * 2.0f * M_PI / S, a1 = j * 2.0f * M_PI / S;
			float r0 = R * (0.88f + 0.12f * sinf(3.0f * a0 + id));
			float r1 = R * (0.88f + 0.12f * sinf(3.0f * a1 + id));
			float m0[3] = { cx + cosf(a0) * r0 * 0.55f, H * 0.45f, cz + sinf(a0) * r0 * 0.55f };
			float m1[3] = { cx + cosf(a1) * r1 * 0.55f, H * 0.45f, cz + sinf(a1) * r1 * 0.55f };
			float b0[3] = { cx + cosf(a0) * r0,          0.0f,     cz + sinf(a0) * r0 };
			float b1[3] = { cx + cosf(a1) * r1,          0.0f,     cz + sinf(a1) * r1 };
			if (n_islets + 9 <= ISLET_MAX)
			{
				flat_tri(&islets[n_islets], top, m0, m1, (H > 1.2f) ? C_ROCK : C_GRASS2, ctr); n_islets += 3;
				flat_tri(&islets[n_islets], m0, b0, b1, C_GRASS, ctr); n_islets += 3;
				flat_tri(&islets[n_islets], m0, b1, m1, C_SAND,  ctr); n_islets += 3;
			}
		}
		// 4 sapins par îlot
		for (int t = 0; t < 4; t++)
		{
			if (n_islets + TREE_VERTS > ISLET_MAX) break;
			float ta = frand() * 2.0f * M_PI, tr = R * (0.18f + 0.35f * frand());
			float tx = cx + cosf(ta) * tr, tz = cz + sinf(ta) * tr;
			float ty = islet_ground(tx, tz);
			if (ty < WATER_Y + 0.08f) ty = WATER_Y + 0.08f;
			TreeInst T = { tx, ty - 0.02f, tz, 0.9f + 0.6f * frand(), frand() * 6.28f, (t & 1) ? C_FOL_D : C_FOL_L };
			int n = add_trunk(&islets[n_islets], 0, &T);
			n = add_cone(&islets[n_islets], n, &T, 0.15f, 0.08f, 0.30f);
			n = add_cone(&islets[n_islets], n, &T, 0.11f, 0.22f, 0.45f);
			n_islets += n;
		}
	}
}

static void build_props(void)
{
	n_props = 0;
	// 1. Rochers (28)
	for (int i = 0; i < 28; i++)
	{
		float a = frand() * 2.0f * M_PI, r = sqrtf(frand()) * ISLE_R * 0.88f;
		float x = cosf(a) * r, z = sinf(a) * r, y = ground(x, z);
		if (y < WATER_Y + 0.02f || x * x + z * z < 0.45f * 0.45f || in_village_zone(x, z, 0.04f)) continue;
		float s = 0.055f + 0.075f * frand();
		add_octa(props, &n_props, PROP_MAX, x, y + s * 0.25f, z,
		         s * (0.9f + 0.4f * frand()), s * (0.55f + 0.35f * frand()), s * (0.8f + 0.4f * frand()),
		         frand() * 6.28f, (i & 1) ? C_ROCK : C_ROCK2);
	}
	// 2. Buissons (34)
	for (int i = 0; i < 34; i++)
	{
		float a = frand() * 2.0f * M_PI, r = sqrtf(frand()) * ISLE_R * 0.82f;
		float x = cosf(a) * r, z = sinf(a) * r, y = ground(x, z);
		if (y < 0.11f || x * x + z * z < 0.50f * 0.50f || in_village_zone(x, z, 0.04f)) continue;
		float s = 0.06f + 0.05f * frand();
		int col = (i & 1) ? C_FOL_L : C_FOL_D;
		add_octa(props, &n_props, PROP_MAX, x, y + s * 0.45f, z, s, s * 0.75f, s, frand() * 6.28f, col);
		add_octa(props, &n_props, PROP_MAX, x + s * 0.6f, y + s * 0.35f, z + s * 0.3f, s * 0.7f, s * 0.55f, s * 0.7f, frand() * 6.28f, col);
	}
	// 3. Touffes d'herbe & fleurs colorées qui ondulent au vent (95)
	for (int i = 0; i < 95; i++)
	{
		if (n_props + 18 > PROP_MAX) break;
		float a = frand() * 2.0f * M_PI, r = sqrtf(frand()) * ISLE_R * 0.82f;
		float x = cosf(a) * r, z = sinf(a) * r, y = ground(x, z);
		if (y < 0.11f || in_village_zone(x, z, 0.0f)) continue;
		float ph = frand() * 6.28f, swx = 0.9f * cosf(ph), swy = 0.9f * sinf(ph);
		int fcol = (i % 5 == 0) ? C_YELLOW : ((i % 5 == 1) ? C_PINK : ((i % 5 == 2) ? C_WHITE : C_GRASS2));
		// 3 brins croisés (6 triangles = 18 sommets, mais 3 triangles simples = 9 sommets suffit !)
		for (int b = 0; b < 3; b++)
		{
			float ba = b * (M_PI / 3.0f) + ph, w = 0.028f, h = 0.075f + 0.04f * frand();
			float dx = cosf(ba) * w, dz = sinf(ba) * w;
			int col = (b == 0) ? fcol : C_GRASS2;
			vertex* o = &props[n_props];
			float pts[3][3] = {
				{ x - dx, y - 0.01f, z - dz },
				{ x + dx, y - 0.01f, z + dz },
				{ x,      y + h,     z      },
			};
			for (int q = 0; q < 3; q++)
			{
				o[q].position[0] = pts[q][0]; o[q].position[1] = pts[q][1]; o[q].position[2] = pts[q][2];
				set_uv(&o[q], col);
				o[q].normal[0] = 0; o[q].normal[1] = 1; o[q].normal[2] = 0;
				o[q].sway[0] = (q == 2) ? swx : 0.0f;
				o[q].sway[1] = (q == 2) ? swy : 0.0f;
			}
			n_props += 3;
		}
	}
}

static void init_fireflies(void)
{
	for (int i = 0; i < NB_FF; i++)
	{
		float a = frand() * 2.0f * M_PI, r = 0.3f + sqrtf(frand()) * ISLE_R * 0.78f;
		fireflies[i].x   = cosf(a) * r;
		fireflies[i].z   = sinf(a) * r;
		fireflies[i].y   = ground(fireflies[i].x, fireflies[i].z) + 0.14f + 0.28f * frand();
		fireflies[i].ph  = frand() * 6.28f;
		fireflies[i].spd = 0.8f + 1.0f * frand();
		fireflies[i].rad = 0.10f + 0.16f * frand();
	}
}

static void build_boat(void)
{
	n_boat = 0;
	// Coque galbée en bois : fond + flancs gauche/droit + poupe + banc central + proue effilée
	add_box(boat_mesh, &n_boat, BOAT_MAX,  0.00f, 0.035f,  0.02f, 0.11f, 0.020f, 0.24f, 0.0f, C_TRUNK, 0.65f, 0.90f);
	add_box(boat_mesh, &n_boat, BOAT_MAX, -0.11f, 0.068f,  0.02f, 0.018f, 0.032f, 0.24f, 0.0f, C_TRUNK, 0.70f, 1.00f);
	add_box(boat_mesh, &n_boat, BOAT_MAX,  0.11f, 0.068f,  0.02f, 0.018f, 0.032f, 0.24f, 0.0f, C_TRUNK, 0.70f, 1.00f);
	add_box(boat_mesh, &n_boat, BOAT_MAX,  0.00f, 0.068f,  0.25f, 0.12f, 0.032f, 0.018f, 0.0f, C_TRUNK, 0.70f, 1.00f);
	add_box(boat_mesh, &n_boat, BOAT_MAX,  0.00f, 0.072f,  0.04f, 0.095f, 0.014f, 0.08f, 0.0f, C_SAND,  0.80f, 1.00f);
	add_octa(boat_mesh, &n_boat, BOAT_MAX, 0.00f, 0.062f, -0.26f, 0.115f, 0.048f, 0.13f, 0.0f, C_TRUNK);
	// Mât droit fin
	add_box(boat_mesh, &n_boat, BOAT_MAX,  0.00f, 0.315f, -0.04f, 0.013f, 0.26f, 0.013f, 0.0f, C_TRUNK, 0.75f, 1.00f);
	// Voile triangulaire blanche bombée (avant + dos)
	const float ctr[3] = { 0.0f, 0.30f, 0.20f };
	float s0[3] = { 0.0f, 0.56f, -0.04f }, s1[3] = { -0.22f, 0.16f, -0.04f }, s2[3] = { 0.22f, 0.16f, -0.04f };
	float s3[3] = { 0.0f, 0.36f, -0.12f };
	flat_tri(&boat_mesh[n_boat], s0, s1, s3, C_WHITE, ctr); n_boat += 3;
	flat_tri(&boat_mesh[n_boat], s0, s3, s2, C_WHITE, ctr); n_boat += 3;
	flat_tri(&boat_mesh[n_boat], s1, s2, s3, C_WHITE, ctr); n_boat += 3;
	const float ctrB[3] = { 0.0f, 0.30f, -0.22f };
	flat_tri(&boat_mesh[n_boat], s0, s3, s1, C_WHITE, ctrB); n_boat += 3;
	flat_tri(&boat_mesh[n_boat], s0, s2, s3, C_WHITE, ctrB); n_boat += 3;
	flat_tri(&boat_mesh[n_boat], s1, s3, s2, C_WHITE, ctrB); n_boat += 3;
	// Petit fanion rouge au sommet du mât
	add_box(boat_mesh, &n_boat, BOAT_MAX,  0.00f, 0.575f,  0.02f, 0.008f, 0.022f, 0.055f, 0.0f, C_RED, 0.90f, 1.00f);
}

static void init_birds_and_lh(void)
{
	// 10 mouettes : 5 au-dessus de l'île principale, 1 au-dessus de chaque îlot
	for (int i = 0; i < NB_BIRDS; i++)
	{
		if (i < 5)
		{
			birds[i].cx  = (frand() - 0.5f) * 2.0f;
			birds[i].cz  = (frand() - 0.5f) * 2.0f;
			birds[i].rad = 2.2f + 2.4f * frand();
			birds[i].alt = 2.0f + 1.8f * frand();
		}
		else
		{
			int id = i - 5;
			birds[i].cx  = islet_pos[id][0];
			birds[i].cz  = islet_pos[id][1];
			birds[i].rad = islet_pos[id][2] + 1.2f + 1.5f * frand();
			birds[i].alt = islet_pos[id][3] + 1.4f + 1.4f * frand();
		}
		birds[i].spd = (0.35f + 0.25f * frand()) * ((i & 1) ? 1.0f : -1.0f);
		birds[i].ph  = frand() * 6.28f;
	}
	for (int i = 0; i < NB_WAKE; i++) wake[i].age = 99.0f;

	// Phare sur l'îlot 1 (rocheux, bien visible depuis l'île principale et la mer)
	lhX = islet_pos[1][0] + 0.55f;
	lhZ = islet_pos[1][1] + 0.35f;
	lhY = islet_ground(lhX, lhZ) - 0.05f;
	n_lh = 0;
	// Tour rayée rouge/blanc (4 étages octogonaux empilés)
	static const float lh_h[5] = { 0.0f, 0.55f, 1.10f, 1.65f, 2.15f };
	static const float lh_r[5] = { 0.34f, 0.29f, 0.24f, 0.20f, 0.17f };
	static const int   lh_c[4] = { C_WHITE, C_RED, C_WHITE, C_RED };
	const int S = 8;
	for (int s = 0; s < 4; s++)
	{
		float y0 = lhY + lh_h[s], y1 = lhY + lh_h[s + 1];
		float r0 = lh_r[s], r1 = lh_r[s + 1];
		const float ctr[3] = { lhX, (y0 + y1) * 0.5f, lhZ };
		for (int i = 0; i < S; i++)
		{
			float a0 = i * 2.0f * M_PI / S, a1 = (i + 1) * 2.0f * M_PI / S;
			float p00[3] = { lhX + cosf(a0)*r0, y0, lhZ + sinf(a0)*r0 };
			float p10[3] = { lhX + cosf(a1)*r0, y0, lhZ + sinf(a1)*r0 };
			float p01[3] = { lhX + cosf(a0)*r1, y1, lhZ + sinf(a0)*r1 };
			float p11[3] = { lhX + cosf(a1)*r1, y1, lhZ + sinf(a1)*r1 };
			if (n_lh + 6 <= LH_MAX)
			{
				flat_tri(&lh_mesh[n_lh], p00, p10, p11, lh_c[s], ctr); n_lh += 3;
				flat_tri(&lh_mesh[n_lh], p00, p11, p01, lh_c[s], ctr); n_lh += 3;
			}
		}
	}
	// Galerie + lanterne jaune + toit conique rouge
	add_octa(lh_mesh, &n_lh, LH_MAX, lhX, lhY + 2.30f, lhZ, 0.19f, 0.18f, 0.19f, 0.0f, C_YELLOW);
	add_octa(lh_mesh, &n_lh, LH_MAX, lhX, lhY + 2.60f, lhZ, 0.24f, 0.22f, 0.24f, 0.0f, C_RED);

	// Village sur l'île principale : Vrai ponton rectangulaire en planches + Cabane + Feu de camp + PNJ Gardien
	{
		float py0 = WATER_Y + 0.06f;
		float p0[3] = {-0.22f, py0, 2.20f}, p1[3] = {0.22f, py0, 2.20f};
		float p2[3] = { 0.22f, py0, 2.82f}, p3[3] = {-0.22f, py0, 2.82f};
		const float ctrP[3] = { 0.0f, -1.0f, 2.50f };
		flat_tri(&lh_mesh[n_lh], p0, p1, p2, C_TRUNK, ctrP); n_lh += 3;
		flat_tri(&lh_mesh[n_lh], p0, p2, p3, C_TRUNK, ctrP); n_lh += 3;
	}
	// Cabane du Gardien (vrais murs carrés, porte bois, 2 fenêtres lumineuses, cheminée pierre, toit pyramidal propre)
	float hx = -0.88f, hz = 1.65f, hy = ground(hx, hz) - 0.04f, hyaw = 0.35f;
	float ch = cosf(hyaw), sh = sinf(hyaw);
	add_box(lh_mesh, &n_lh, LH_MAX, hx, hy + 0.16f, hz, 0.24f, 0.16f, 0.20f, hyaw, C_WHITE, 0.65f, 0.96f);
	// Porte + 2 fenêtres sur la façade (+Z local)
	add_box(lh_mesh, &n_lh, LH_MAX, hx - sh * 0.20f, hy + 0.11f, hz + ch * 0.20f, 0.055f, 0.11f, 0.018f, hyaw, C_TRUNK, 0.68f, 0.90f);
	add_box(lh_mesh, &n_lh, LH_MAX, hx + ch * 0.13f - sh * 0.20f, hy + 0.20f, hz + sh * 0.13f + ch * 0.20f, 0.045f, 0.045f, 0.018f, hyaw, C_YELLOW, 0.95f, 1.0f);
	add_box(lh_mesh, &n_lh, LH_MAX, hx - ch * 0.13f - sh * 0.20f, hy + 0.20f, hz - sh * 0.13f + ch * 0.20f, 0.045f, 0.045f, 0.018f, hyaw, C_YELLOW, 0.95f, 1.0f);
	// Cheminée en pierre
	add_box(lh_mesh, &n_lh, LH_MAX, hx + ch * 0.15f + sh * 0.10f, hy + 0.39f, hz + sh * 0.15f - ch * 0.10f, 0.055f, 0.12f, 0.055f, hyaw, C_ROCK2, 0.78f, 1.0f);
	// Toit en pente à 4 pans (pyramide carrée orientée selon hyaw)
	{
		float y0 = hy + 0.31f, y1 = hy + 0.54f, rxR = 0.29f, rzR = 0.25f;
		float rc[4][3] = {
			{ hx + ch*(-rxR) - sh*(-rzR), y0, hz + sh*(-rxR) + ch*(-rzR) },
			{ hx + ch*( rxR) - sh*(-rzR), y0, hz + sh*( rxR) + ch*(-rzR) },
			{ hx + ch*( rxR) - sh*( rzR), y0, hz + sh*( rxR) + ch*( rzR) },
			{ hx + ch*(-rxR) - sh*( rzR), y0, hz + sh*(-rxR) + ch*( rzR) },
		};
		float rtop[3] = { hx, y1, hz }, rctr[3] = { hx, y0 - 0.1f, hz };
		for (int i = 0; i < 4; i++)
		{
			flat_tri(&lh_mesh[n_lh], rc[i], rc[(i + 1) & 3], rtop, C_RED, rctr);
			n_lh += 3;
		}
	}
	// Bûches du feu de camp devant la cabane
	float cy = ground(campX, campZ);
	add_box(lh_mesh, &n_lh, LH_MAX, campX, cy + 0.025f, campZ, 0.10f, 0.024f, 0.028f, 0.4f, C_TRUNK, 0.65f, 0.90f);
	add_box(lh_mesh, &n_lh, LH_MAX, campX, cy + 0.025f, campZ, 0.10f, 0.024f, 0.028f, 1.9f, C_TRUNK, 0.65f, 0.90f);
	// PNJ Gardien du Phare (debout devant sa cabane, loin de la barque)
	float ny = ground(npcX, npcZ);
	add_octa(lh_mesh, &n_lh, LH_MAX, npcX, ny + 0.09f, npcZ, 0.065f, 0.10f, 0.065f, 0.0f, C_BLUE);
	add_octa(lh_mesh, &n_lh, LH_MAX, npcX, ny + 0.18f, npcZ, 0.042f, 0.042f, 0.042f, 0.0f, C_SKIN);
	add_octa(lh_mesh, &n_lh, LH_MAX, npcX, ny + 0.23f, npcZ, 0.075f, 0.045f, 0.075f, 0.0f, C_YELLOW);

	// Arche / Ruines antiques (vraies colonnes carrées + linteau) + 3 Braseros carrés sur l'îlot 0 (Nord-Est)
	float rx = islet_pos[0][0], rz = islet_pos[0][1], ry = islet_ground(rx, rz) - 0.05f;
	add_box(lh_mesh, &n_lh, LH_MAX, rx - 0.34f, ry + 0.32f, rz, 0.085f, 0.34f, 0.085f, 0.0f, C_ROCK2, 0.62f, 1.00f);
	add_box(lh_mesh, &n_lh, LH_MAX, rx + 0.34f, ry + 0.32f, rz, 0.085f, 0.34f, 0.085f, 0.0f, C_ROCK2, 0.62f, 1.00f);
	add_box(lh_mesh, &n_lh, LH_MAX, rx,         ry + 0.68f, rz, 0.46f,  0.085f, 0.11f,  0.0f, C_ROCK2, 0.85f, 1.00f);
	for (int b = 0; b < 3; b++)
	{
		float ba = b * (2.0f * M_PI / 3.0f) + 0.5f;
		brazierPos[b][0] = rx + cosf(ba) * 1.15f;
		brazierPos[b][1] = rz + sinf(ba) * 1.15f;
		brazierLit[b] = false;
		float by = islet_ground(brazierPos[b][0], brazierPos[b][1]);
		add_box(lh_mesh, &n_lh, LH_MAX, brazierPos[b][0], by + 0.11f, brazierPos[b][1], 0.085f, 0.12f, 0.085f, ba, C_ROCK, 0.65f, 0.95f);
	}
	solarBoost = false;

	// Courants ascendants (parapente) sur l'Île Volcan (îlot 3)
	updraftPos[0][0] = islet_pos[3][0] - 1.35f; updraftPos[0][1] = islet_pos[3][1] - 0.85f;
	updraftPos[1][0] = islet_pos[3][0] + 1.25f; updraftPos[1][1] = islet_pos[3][1] + 0.95f;

	// Boss Final devant le Grand Phare (îlot 1)
	bossX = islet_pos[1][0] - 0.55f;
	bossZ = islet_pos[1][1] - 0.35f;
	bossY = islet_ground(bossX, bossZ);
	bossHp = bossMaxHp = 10; bossAlive = true; bossVx = bossVz = 0.0f; bossHitT = bossPopT = 0.0f;

	// Faisceau tournant du phare : 2 quads croisés qui s'élargissent sur 14 unités le long de -Z
	const float L = 14.0f, r0 = 0.12f, r1 = 1.65f;
	float b1[4][3] = { {-r0, 0, 0}, {r0, 0, 0}, {r1, 0, -L}, {-r1, 0, -L} };
	float b2[4][3] = { {0, -r0, 0}, {0, r0, 0}, {0, r1, -L}, {0, -r1, -L} };
	const float buv[4][2] = { {0.5f, 0.5f}, {0.5f, 0.5f}, {1.0f, 0.5f}, {0.0f, 0.5f} };
	const int bi[6] = { 0, 1, 2, 0, 2, 3 };
	int bn = 0;
	for (int p = 0; p < 2; p++)
	{
		float (*pts)[3] = (p == 0) ? b1 : b2;
		for (int c = 0; c < 6; c++)
		{
			int id = bi[c];
			vertex* v = &beam_mesh[bn++];
			v->position[0] = pts[id][0]; v->position[1] = pts[id][1]; v->position[2] = pts[id][2];
			v->texcoord[0] = buv[id][0]; v->texcoord[1] = buv[id][1];
			v->normal[0] = 0; v->normal[1] = 1; v->normal[2] = 0;
			v->sway[0] = 0; v->sway[1] = 0;
		}
	}
}

static void init_enemies(void)
{
	// Modèle 3D d'une Ombre Corrompue : corps octaédrique sombre + 2 yeux rouges
	n_enemy_v = 0;
	add_octa(enemy_mesh, &n_enemy_v, ENEMY_VERTS, 0.0f, 0.13f, 0.0f, 0.11f, 0.15f, 0.11f, 0.0f, C_DEEP);
	add_octa(enemy_mesh, &n_enemy_v, ENEMY_VERTS, -0.045f, 0.17f, -0.09f, 0.025f, 0.025f, 0.025f, 0.0f, C_RED);
	add_octa(enemy_mesh, &n_enemy_v, ENEMY_VERTS,  0.045f, 0.17f, -0.09f, 0.025f, 0.025f, 0.025f, 0.0f, C_RED);

	// Anneau d'attaque horizontal (plan XZ, -1..1)
	const float q[6][4] = { {-1,-1,0,1}, {1,-1,1,1}, {1,1,1,0}, {-1,-1,0,1}, {1,1,1,0}, {-1,1,0,0} };
	for (int i = 0; i < 6; i++)
	{
		ring_mesh[i].position[0] = q[i][0]; ring_mesh[i].position[1] = 0.0f; ring_mesh[i].position[2] = q[i][1];
		ring_mesh[i].texcoord[0] = q[i][2]; ring_mesh[i].texcoord[1] = q[i][3];
		ring_mesh[i].normal[0] = 0; ring_mesh[i].normal[1] = 1; ring_mesh[i].normal[2] = 0;
		ring_mesh[i].sway[0] = 0; ring_mesh[i].sway[1] = 0;
	}

	// 8 Ombres : 2 sur l'île principale (loin du village) + 6 sur les îlots
	static const float epos[NB_ENEMIES][3] = {
		{  1.20f, -0.95f, 2 },
		{ -1.35f, -0.60f, 2 },
		{  15.5f, -10.2f, 2 }, // îlot 0 (Ruines)
		{ -16.2f,  -8.2f, 3 }, // îlot 1 (Phare)
		{ -17.4f,  -9.0f, 3 }, // îlot 1 (Phare)
		{  -8.6f,  16.2f, 2 }, // îlot 2
		{  18.5f,  12.6f, 3 }, // îlot 3 (Volcan)
		{  -2.2f, -21.5f, 3 }, // îlot 4
	};
	playerHp = PLAYER_MAX_HP; invulnT = 0.0f; atkT = 0.0f; atkCd = 0.0f; kbX = kbZ = 0.0f;
	for (int i = 0; i < NB_ENEMIES; i++)
	{
		enemies[i].x = enemies[i].hx = epos[i][0];
		enemies[i].z = enemies[i].hz = epos[i][1];
		enemies[i].y = world_ground(epos[i][0], epos[i][1]);
		enemies[i].vx = enemies[i].vz = 0.0f;
		enemies[i].ph = i * 1.3f;
		enemies[i].hp = enemies[i].maxHp = (int)epos[i][2];
		enemies[i].hitT = enemies[i].popT = 0.0f;
		enemies[i].alive = true;
	}
}

static void init_crystals(void)
{
	int n = 0;
	add_octa(crystal_mesh, &n, CRYS_VERTS, 0.0f, 0.0f, 0.0f, 0.075f, 0.155f, 0.075f, 0.0f, C_WHITE);
	// 7 solaires + 3 lunaires sur l'île principale + 5 sur les îlots lointains
	static const float pos[10][4] = {
		{  1.25f,  0.55f, 0.16f, 0 },
		{ -1.40f,  0.90f, 0.16f, 0 },
		{  0.30f, -1.75f, 0.18f, 0 },
		{ -0.85f, -1.30f, 0.34f, 0 }, // en hauteur -> saut !
		{  2.15f, -0.70f, 0.15f, 0 }, // près de la plage
		{ -2.10f, -0.45f, 0.15f, 0 },
		{  0.80f,  1.95f, 0.32f, 0 }, // en hauteur -> saut !
		{  1.55f,  1.35f, 0.20f, 1 }, // lunaire
		{ -1.65f,  1.30f, 0.22f, 1 }, // lunaire
		{  0.00f,  0.95f, 0.35f, 1 }, // lunaire en hauteur
	};
	crystalsGot = 0; playTimer = 0.0f; gameWon = false;
	for (int i = 0; i < 10; i++)
	{
		crystals[i].x = pos[i][0];
		crystals[i].z = pos[i][1];
		crystals[i].y = world_ground(pos[i][0], pos[i][1]) + pos[i][2];
		crystals[i].ph = i * 0.9f;
		crystals[i].nightOnly = pos[i][3] > 0.5f;
		crystals[i].got = false;
		crystals[i].popT = 0.0f;
	}
	// 1 cristal au sommet de chacun des 5 îlots lointains (les 2 derniers sont lunaires !)
	for (int id = 0; id < NB_ISLETS; id++)
	{
		int i = 10 + id;
		crystals[i].x = islet_pos[id][0];
		crystals[i].z = islet_pos[id][1];
		crystals[i].y = islet_pos[id][3] + 0.20f;
		crystals[i].ph = i * 1.1f;
		crystals[i].nightOnly = (id >= 3);
		crystals[i].got = false;
		crystals[i].popT = 0.0f;
	}
}

// ======================= OMBRES (maillage qui épouse le relief) =======================
#define SH_G      3
#define SH_VERTS  (SH_G * SH_G * 6)
#define NB_SHADOWS (NB_TREES + 1)       // la dernière ombre est celle du joueur

// ======================= DISPOSITION DU VBO =======================
#define OFF_ILE     0
#define OFF_TREES   (OFF_ILE + ILE_VERTS)
#define OFF_PLAYER  (OFF_TREES + NB_TREES * TREE_VERTS)
#define OFF_DOME    (OFF_PLAYER + PLAYER_MAX)
#define OFF_SUN     (OFF_DOME + DOME_VERTS)
#define OFF_STARS   (OFF_SUN + SUN_VERTS)
#define OFF_SHADOW  (OFF_STARS + STAR_VERTS)
#define OFF_SEABED  (OFF_SHADOW + NB_SHADOWS * SH_VERTS)
#define OFF_SEA     (OFF_SEABED + SEABED_VERTS)
#define OFF_FOAM    (OFF_SEA + SEA_VERTS)
#define OFF_CLOUDS  (OFF_FOAM + FOAM_VERTS)
#define OFF_ISLETS  (OFF_CLOUDS + CLOUD_MAX)
#define OFF_PROPS   (OFF_ISLETS + ISLET_MAX)
#define OFF_FF      (OFF_PROPS + PROP_MAX)
#define OFF_CRYSTAL (OFF_FF + FF_VERTS)
#define OFF_BOAT    (OFF_CRYSTAL + CRYS_VERTS)
#define OFF_BIRDS   (OFF_BOAT + BOAT_MAX)
#define OFF_WAKE    (OFF_BIRDS + BIRD_VERTS)
#define OFF_LH      (OFF_WAKE + WAKE_VERTS)
#define OFF_BEAM    (OFF_LH + LH_MAX)
#define OFF_ENEMY   (OFF_BEAM + BEAM_VERTS)
#define OFF_RING    (OFF_ENEMY + ENEMY_VERTS)
#define VBO_VERTS   (OFF_RING + RING_VERTS)

static vertex* vbo;

// Remplit l'ombre numéro idx d'un objet de pied (px,pz) et de hauteur h
static void fill_shadow(int idx, float px, float pz, float scale, float h, const float* Lw)
{
	vertex* o = vbo + OFF_SHADOW + idx * SH_VERTS;
	float hl = sqrtf(Lw[0] * Lw[0] + Lw[2] * Lw[2]);
	float Ly = Lw[1] > 0.15f ? Lw[1] : 0.15f;
	float len = h * hl / Ly;
	if (len > 0.8f) len = 0.8f;
	float dx = hl > 1e-4f ? -Lw[0] / hl : 0.0f, dz = hl > 1e-4f ? -Lw[2] / hl : 1.0f;
	float cx = px + dx * len * 0.5f, cz = pz + dz * len * 0.5f;
	float A = (len * 0.5f + 0.10f * scale) * 1.6f, B = 0.20f * scale;

	vertex g[(SH_G + 1) * (SH_G + 1)];
	for (int j = 0; j <= SH_G; j++)
		for (int i = 0; i <= SH_G; i++)
		{
			float gu = -1.0f + 2.0f * i / SH_G, gv = -1.0f + 2.0f * j / SH_G;
			vertex* v = &g[j * (SH_G + 1) + i];
			v->position[0] = cx + dx * A * gu - dz * B * gv;
			v->position[2] = cz + dz * A * gu + dx * B * gv;
			v->position[1] = world_ground(v->position[0], v->position[2]) + 0.035f;
			v->texcoord[0] = (gu + 1.0f) * 0.5f; v->texcoord[1] = (gv + 1.0f) * 0.5f;
			v->normal[0] = 0; v->normal[1] = 1; v->normal[2] = 0;
			v->sway[0] = 0; v->sway[1] = 0;
		}
	int n = 0;
	for (int j = 0; j < SH_G; j++)
		for (int i = 0; i < SH_G; i++)
		{
			const vertex *a = &g[j * (SH_G + 1) + i], *b = a + 1, *c = a + (SH_G + 1), *d = c + 1;
			o[n++] = *a; o[n++] = *c; o[n++] = *d;
			o[n++] = *a; o[n++] = *d; o[n++] = *b;
		}
	GSPGPU_FlushDataCache(o, SH_VERTS * sizeof(vertex));
}

// ======================= SHADER / ÉTAT =======================
static DVLB_s* vshader_dvlb;
static shaderProgram_s program;
static int uLoc_projection, uLoc_modelView;
static int uLoc_lightVec, uLoc_lightHalfVec, uLoc_lightClr, uLoc_ambClr, uLoc_material;
static int uLoc_swayU, uLoc_swayAmp, uLoc_uvOffset;

// Shader monde (Fragment Lighting par pixel + Ambient Occlusion + Lumières ponctuelles)
static DVLB_s* fshader_dvlb;
static shaderProgram_s fProgram;
static int uLoc_fProj, uLoc_fMv, uLoc_fSwayU, uLoc_fSwayAmp;
static C3D_LightEnv   worldLightEnv;
static C3D_Light      sunLight, campLight, atkLight, crysLights[5];
static C3D_LightLut   lut_worldSpec, lut_worldRim;
static C3D_LightLutDA lut_pointAttn;

// Réglages graphiques temps réel (menu tactile GFX)
static bool inGfxMenu      = false;
static bool gfxFragLight   = true;
static bool gfxPointLights = true;
static bool gfxAO          = true;
static bool gfxRimLight    = true;
static bool gfxWaterRefl   = true;
static bool gfxWaterRtx    = true;
static bool gfxShadows     = true;
static bool gfxBloom       = true;

static float world_rim_fresnel(float x, float arg)
{
	(void)arg;
	float f = 1.0f - clamp01(x);
	float f2 = f * f;
	return f2 * f2 * f2 * 0.45f; // exposant 6 : liseré fin uniquement sur les vrais bords rasants
}
static const C3D_Material worldPicaMat =
{
	{ 1.0f, 1.0f, 1.0f },     // ambient
	{ 0.85f, 0.85f, 0.85f },  // diffuse
	{ 0.28f, 0.28f, 0.28f },  // specular0
	{ 0.0f, 0.0f, 0.0f },     // specular1
	{ 0.0f, 0.0f, 0.0f },     // emission
};

// Shader eau (Fragment Lighting + Normal Mapping + Fresnel materiels du PICA200)
static DVLB_s* wshader_dvlb;
static shaderProgram_s wProgram;
static int uLoc_wProj, uLoc_wMv, uLoc_wSwayU, uLoc_wSwayAmp;
static int uLoc_wUvOff0, uLoc_wUvOff1, uLoc_wUvScale, uLoc_wQuat;
static C3D_LightEnv waterLightEnv;
static C3D_Light    waterLight;
static C3D_LightLut lut_waterSpec, lut_waterFresnel;

static C3D_Mtx projection;
static C3D_Mtx material =
{
	{
	{ { 1.0f, 1.0f, 1.0f, 1.0f } },    // Ambient (couleur et alpha viennent de ambClr)
	{ { 0.0f, 0.78f, 0.78f, 0.78f } }, // Diffuse (contraste lumineux)
	{ { 0.0f, 0.05f, 0.05f, 0.05f } }, // Specular (quasi nul)
	{ { 0.0f, 0.0f, 0.0f, 0.0f } },    // Emission
	}
};
static const C3D_Material waterPicaMat =
{
	{ 1.0f, 1.0f, 1.0f }, // ambient
	{ 0.50f, 0.50f, 0.50f }, // diffuse
	{ 1.0f, 1.0f, 1.0f }, // specular0 (reflet du soleil/lune par pixel)
	{ 0.0f, 0.0f, 0.0f }, // specular1
	{ 0.0f, 0.0f, 0.0f }, // emission
};

static float dt = 1.0f / 60.0f;   // durée de la dernière frame (secondes)

// ---------- Temps ----------
#define DAY_LENGTH 120.0f      // secondes pour un jour complet
static float tod = 0.75f;      // heure du jour (0..1)
static bool  paused = false;
static bool  dayOnly = false;  // si vrai : boucle matin -> soir -> matin (skip la nuit)
static float sunElev = 0.0f;   // hauteur du soleil, -1..1
static float sunDir[3], moonDir[3];   // directions monde (normalisées)
static float Lw[3] = { 0, 1, 0 };     // direction VERS la lumière (monde)
static float starYaw = 0.0f, swayT = 0.0f, waterT = 0.0f, cloudYaw = 0.0f;

// ---------- Joueur et caméra ----------
static float px = 0.0f, pz = 0.0f, py = 0.0f, vy = 0.0f, pyaw = 0.0f, walkT = 0.0f;
static bool  onGround = true;
static float camYaw = 0.0f, camPitch = 0.45f;
static bool  firstPerson = false;
#define CAM_DIST  1.7f
static C3D_Mtx camRot, camView;

static void sceneUpdate(float speed)
{
	if (!paused)
	{
		tod += dt * speed / DAY_LENGTH;
		tod -= floorf(tod);
		if (dayOnly)
		{
			if (tod > 0.79f)      tod = 0.22f;
			else if (tod < 0.22f) tod = (speed < 0.0f) ? 0.79f : 0.22f;
		}
	}
	sample_sky(tod);
	updateSkyTexture(&sky_tex);
	swayT += dt * 1.6f;
	waterT += dt * 1.9f;
	cloudYaw += dt * 0.015f;

	float phi = 2.0f * M_PI * (tod - 0.25f);
	float c = cosf(phi), s = sinf(phi);
	sunElev = s;
	sunDir[0]  =  c; sunDir[1]  =  s; sunDir[2]  = -0.9f; normalize3(sunDir);
	moonDir[0] = -c; moonDir[1] = -s; moonDir[2] = -0.9f; normalize3(moonDir);
	starYaw = tod * 2.0f * M_PI * 0.5f;

	// Lumière : bascule rapide soleil -> lune autour de l'horizon
	float ws = smooth01((sunElev + 0.12f) / 0.24f), wm = 1.0f - ws;
	for (int i = 0; i < 3; i++) Lw[i] = ws * sunDir[i] + wm * moonDir[i];
	if (Lw[1] < 0.28f) Lw[1] = 0.28f;   // jamais de lumière rasante pile
	normalize3(Lw);
}

static void gameUpdate(float ix, float iy, float camTurnX, float camTurnY, bool run, bool jumpDown, bool jumpHeld, bool atkDown)
{
	if (dlgTimer > 0.0f) dlgTimer = fmaxf(0.0f, dlgTimer - dt);

	// Mode Écran Titre : caméra panoramique douce autour de l'île
	if (inTitle)
	{
		titleYaw += dt * 0.22f;
		Mtx_Identity(&camRot);
		Mtx_RotateX(&camRot, 0.32f, true);
		Mtx_RotateY(&camRot, titleYaw, true);
		Mtx_Identity(&camView);
		Mtx_Translate(&camView, 0.0f, 0.0f, -5.8f, true);
		Mtx_RotateX(&camView, 0.32f, true);
		Mtx_RotateY(&camView, titleYaw, true);
		Mtx_Translate(&camView, 0.0f, -0.55f, 0.0f, true);
		goto update_dynamic;
	}

	camYaw   += camTurnX * dt;
	camPitch += camTurnY * dt;
	float minP = firstPerson ? -1.10f : 0.04f;
	float maxP = firstPerson ?  1.10f : 1.20f;
	if (camPitch < minP) camPitch = minP;
	if (camPitch > maxP) camPitch = maxP;

	// Caméra : matrice de rotation seule (ciel)
	Mtx_Identity(&camRot);
	Mtx_RotateX(&camRot, camPitch, true);
	Mtx_RotateY(&camRot, camYaw, true);

	// Direction avant / droite horizontale d'après camYaw (stable même en regardant au zénith)
	float fx = sinf(camYaw), fz = -cosf(camYaw);
	float rx = cosf(camYaw), rz =  sinf(camYaw);

	float mx = rx * ix + fx * iy, mz = rz * ix + fz * iy;
	float mag = sqrtf(mx * mx + mz * mz);
	bool moving = mag > 0.05f;
	if (moving && mag > 1.0f) { mx /= mag; mz /= mag; mag = 1.0f; }

	// Proximité du Gardien, du Grand Phare, de la barque, ou d'une plage
	float ndx = px - npcX, ndz = pz - npcZ;
	nearNpc = !inBoat && (ndx * ndx + ndz * ndz < 0.65f * 0.65f);
	float ldx = px - lhX, ldz = pz - lhZ;
	nearLh = !inBoat && !lhLit && !bossAlive && (ldx * ldx + ldz * ldz < 1.05f * 1.05f);
	float bdx = px - boatX, bdz = pz - boatZ;
	nearBoat = !inBoat && !nearNpc && (bdx * bdx + bdz * bdz < 1.08f * 1.08f);
	canLand = false;
	if (inBoat)
	{
		for (int a = 0; a < 12; a++)
		{
			float ang = a * (2.0f * M_PI / 12.0f);
			float tx = boatX + cosf(ang) * 0.65f, tz = boatZ + sinf(ang) * 0.65f;
			if (walkable(tx, tz)) { canLand = true; landX = tx; landZ = tz; break; }
		}
	}

	// Bouton L : parler au Gardien, rallumer le Phare, monter/débarquer de la barque, ou sauter
	if (jumpDown && nearNpc)
	{
		playerHp = PLAYER_MAX_HP; // Le Gardien soigne tes cœurs !
		audioPlayCrystal(false);
		if (lhLit)
			showDialog("GARDIEN : BRAVO ! LE GRAND PHARE BRILLE", "A NOUVEAU SUR TOUT L'ARCHIPEL !", "EXPLORE LIBREMENT OU BAT TON RECORD !");
		else if (crystalsGot >= NB_CRYSTALS)
			showDialog("GARDIEN : TU AS LES 15 CRISTAUX !", "NAVIGUE VERS LE PHARE AU NORD-OUEST", "ET APPUIE SUR L POUR LE RALLUMER !");
		else if (crystalsGot >= 8)
			showDialog("GARDIEN : TU Y ES PRESQUE !", "MAINTIENS L EN L'AIR POUR PLANER", "ET CHERCHE SUR LES 5 ILOTS !");
		else if (crystalsGot >= 1)
			showDialog("GARDIEN : BEAU DEBUT ! N'OUBLIE PAS :", "LES CRISTAUX VIOLETS APPARAISSENT", "LA NUIT (BOUTON 24H EN BAS) !");
		else
			showDialog("GARDIEN : LE GRAND PHARE S'EST ETEINT !", "TROUVE LES 15 CRISTAUX SUR LES ILES.", "PRENDS MA BARQUE SUR LE PONTON !");
		jumpDown = false;
	}
	else if (jumpDown && nearLh)
	{
		if (crystalsGot >= NB_CRYSTALS)
		{
			lhLit = true;
			gameWon = true;
			saveBestTime(playTimer);
			audioPlayWin();
			showDialog("LE GRAND PHARE EST RALLUME !", "FELICITATIONS, TU AS SAUVE L'ARCHIPEL !", "TON MEILLEUR TEMPS EST SAUVEGARDE !");
		}
		else
		{
			audioPlayJump();
			showDialog("LE PHARE EST ETEINT...", "IL FAUT LES 15 CRISTAUX DE L'ARCHIPEL", "POUR RALLUMER LA GEMME SOLAIRE !");
		}
		jumpDown = false;
	}
	else if (jumpDown && nearBoat)
	{
		inBoat = true;
		onGround = true; vy = 0.0f;
		px = boatX; pz = boatZ; py = WATER_Y + 0.08f;
		audioPlaySplash();
		jumpDown = false;
	}
	else if (jumpDown && inBoat && canLand)
	{
		inBoat = false;
		px = landX; pz = landZ; py = world_ground(px, pz);
		vy = 0.0f; onGround = true; boatSpd = 0.0f;
		audioPlaySplash();
		jumpDown = false;
	}

	if (inBoat)
	{
		// Navigation en barque sur l'océan
		float maxSpd = run ? 3.8f : 2.1f;
		if (moving)
		{
			boatSpd += (maxSpd * mag - boatSpd) * clamp01(dt * 4.5f);
			float target = atan2f(-mx, -mz), d = target - boatYaw;
			while (d >  M_PI) d -= 2.0f * M_PI;
			while (d < -M_PI) d += 2.0f * M_PI;
			boatYaw += d * clamp01(dt * 5.0f);
		}
		else
		{
			boatSpd *= fmaxf(0.0f, 1.0f - dt * 3.0f);
		}
		float bfx = -sinf(boatYaw), bfz = -cosf(boatYaw);
		float nx = boatX + bfx * boatSpd * dt, nz = boatZ + bfz * boatSpd * dt;
		// Reste sur la mer (rayon < 32) et ne rentre pas dans les îles
		if (nx * nx + nz * nz < 32.0f * 32.0f)
		{
			if (world_ground(nx, boatZ) <= WATER_Y + 0.02f) boatX = nx;
			if (world_ground(boatX, nz) <= WATER_Y + 0.02f) boatZ = nz;
		}
		px = boatX; pz = boatZ;
		py = WATER_Y + 0.09f + 0.012f * sinf(waterT * 1.6f);
		pyaw = boatYaw;
	}
	else
	{
		// Saut + parapente + courants ascendants (Île Volcan)
		if (jumpDown && onGround) { vy = 1.75f; onGround = false; audioPlayJump(); }
		bool gliding = !onGround && jumpHeld && vy < 0.0f;
		bool inUpdraft = false;
		for (int u = 0; u < 2; u++)
		{
			float udx = px - updraftPos[u][0], udz = pz - updraftPos[u][1];
			if (udx * udx + udz * udz < 0.65f * 0.65f) { inUpdraft = true; break; }
		}
		if (inUpdraft && jumpHeld)
		{
			vy += 7.5f * dt;
			if (vy > 2.2f) vy = 2.2f;
			onGround = false;
			gliding = true;
		}
		else
		{
			vy -= (gliding ? 1.1f : 5.2f) * dt;
			if (gliding && vy < -0.35f) vy = -0.35f;
		}

		if (moving)
		{
			float spd = (gliding ? 1.25f : (run ? 0.95f : 0.48f)) * dt;
			float nx = px + mx * spd, nz = pz + mz * spd;
			if (walkable(nx, pz)) px = nx;
			if (walkable(px, nz)) pz = nz;

			float target = firstPerson ? -camYaw : atan2f(-mx, -mz);
			float d = target - pyaw;
			while (d >  M_PI) d -= 2.0f * M_PI;
			while (d < -M_PI) d += 2.0f * M_PI;
			pyaw += d * clamp01(dt * 12.0f);
			if (onGround) walkT += dt * (run ? 14.0f : 9.0f);
		}

		py += vy * dt;
		float gy = on_pier(px, pz) ? fmaxf(world_ground(px, pz), WATER_Y + 0.06f) : world_ground(px, pz);
		if (py <= gy) { py = gy; vy = 0.0f; onGround = true; }
	}

	// Attaque Onde Solaire (bouton R / ZL / ZR à pied)
	if (invulnT > 0.0f) invulnT = fmaxf(0.0f, invulnT - dt);
	if (atkCd   > 0.0f) atkCd   = fmaxf(0.0f, atkCd - dt);
	if (atkT    > 0.0f) atkT    = fmaxf(0.0f, atkT - dt);
	if (!inBoat && atkDown && atkCd <= 0.0f)
	{
		atkT  = 0.28f;
		atkCd = 0.42f;
		audioPlayAttack();
		float atkR = solarBoost ? 1.25f : 0.95f;
		int   dmg  = solarBoost ? 2 : 1;
		// 1) Frapper les Ombres normales
		for (int i = 0; i < NB_ENEMIES; i++)
		{
			Enemy* E = &enemies[i];
			if (!E->alive) continue;
			float dx = E->x - px, dz = E->z - pz, d2 = dx * dx + dz * dz;
			if (d2 < atkR * atkR)
			{
				E->hp -= dmg;
				E->hitT = 0.25f;
				float d = sqrtf(d2) + 0.01f;
				E->vx = (dx / d) * 2.8f;
				E->vz = (dz / d) * 2.8f;
				audioPlayHit();
				if (E->hp <= 0) { E->alive = false; E->popT = 1.0f; }
			}
		}
		// 2) Allumer les 3 braseros sur l'Île des Ruines
		for (int b = 0; b < 3; b++)
		{
			if (brazierLit[b]) continue;
			float dx = brazierPos[b][0] - px, dz = brazierPos[b][1] - pz;
			if (dx * dx + dz * dz < atkR * atkR)
			{
				brazierLit[b] = true;
				audioPlayCrystal(false);
				if (brazierLit[0] && brazierLit[1] && brazierLit[2] && !solarBoost)
				{
					solarBoost = true;
					audioPlayWin();
					showDialog("ENIGME DES RUINES RESOLUE !", "ONDE SOLAIRE AMELIOREE DEBLOQUEE !", "(DEGATS X2 ET PORTEE AUGMENTEE !)");
				}
			}
		}
		// 3) Frapper le Boss Final du Phare
		if (bossAlive)
		{
			float dx = bossX - px, dz = bossZ - pz, d2 = dx * dx + dz * dz;
			if (d2 < (atkR + 0.25f) * (atkR + 0.25f))
			{
				bossHp -= dmg;
				bossHitT = 0.25f;
				float d = sqrtf(d2) + 0.01f;
				bossVx = (dx / d) * 2.4f; bossVz = (dz / d) * 2.4f;
				audioPlayHit();
				if (bossHp <= 0)
				{
					bossHp = 0; bossAlive = false; bossPopT = 1.0f;
					audioPlayWin();
					showDialog("GARDIEN D'OMBRE VAINCU !", "LE GRAND PHARE EST LIBERE !", "APPUIE SUR L DEVANT LE PHARE !");
				}
			}
		}
	}

	// IA du Boss Final du Grand Phare (îlot 1)
	if (bossHitT > 0.0f) bossHitT = fmaxf(0.0f, bossHitT - dt);
	if (bossPopT > 0.0f) bossPopT = fmaxf(0.0f, bossPopT - dt * 1.6f);
	if (bossAlive)
	{
		float dx = px - bossX, dz = pz - bossZ;
		float dist = sqrtf(dx * dx + dz * dz);
		float tx = islet_pos[1][0] - 0.55f + cosf(waterT * 0.8f) * 0.7f;
		float tz = islet_pos[1][1] - 0.35f + sinf(waterT * 0.7f) * 0.7f;
		float spd = 0.42f;
		if (!inBoat && dist < 3.4f) { tx = px; tz = pz; spd = (bossHp <= 5) ? 0.78f : 0.58f; }
		float mdx = tx - bossX, mdz = tz - bossZ, md = sqrtf(mdx * mdx + mdz * mdz);
		float mvx = (md > 0.05f) ? (mdx / md) * spd : 0.0f;
		float mvz = (md > 0.05f) ? (mdz / md) * spd : 0.0f;
		float nx = bossX + (mvx + bossVx) * dt, nz = bossZ + (mvz + bossVz) * dt;
		if (walkable(nx, bossZ)) bossX = nx;
		if (walkable(bossX, nz)) bossZ = nz;
		bossVx *= fmaxf(0.0f, 1.0f - dt * 5.0f);
		bossVz *= fmaxf(0.0f, 1.0f - dt * 5.0f);
		bossY = world_ground(bossX, bossZ);

		if (!inBoat && invulnT <= 0.0f && dist < 0.42f && fabsf(py - bossY) < 0.45f)
		{
			playerHp--;
			invulnT = 1.3f;
			audioPlayHurt();
			float id = dist + 0.01f;
			kbX = (dx / id) * 3.0f; kbZ = (dz / id) * 3.0f;
			if (playerHp <= 0)
			{
				playerHp = PLAYER_MAX_HP;
				px = 0.0f; pz = 1.2f; py = world_ground(px, pz);
				kbX = kbZ = 0.0f;
				showDialog("VAINCU PAR LE BOSS DU PHARE...", "ALLUME LES 3 BRASEROS DES RUINES (NE)", "POUR DOUBLER LA PUISSANCE DE R !");
			}
		}
	}

	// Recul (knockback) si touché par un ennemi
	if (!inBoat && (fabsf(kbX) > 0.02f || fabsf(kbZ) > 0.02f))
	{
		float nx = px + kbX * dt, nz = pz + kbZ * dt;
		if (walkable(nx, pz)) px = nx;
		if (walkable(px, nz)) pz = nz;
		kbX *= fmaxf(0.0f, 1.0f - dt * 7.0f);
		kbZ *= fmaxf(0.0f, 1.0f - dt * 7.0f);
	}

	// IA des Ombres Corrompues (patrouille + poursuite + dégâts)
	for (int i = 0; i < NB_ENEMIES; i++)
	{
		Enemy* E = &enemies[i];
		if (E->hitT > 0.0f) E->hitT = fmaxf(0.0f, E->hitT - dt);
		if (E->popT > 0.0f) E->popT = fmaxf(0.0f, E->popT - dt * 2.4f);
		if (!E->alive) continue;

		float dx = px - E->x, dz = pz - E->z;
		float dist = sqrtf(dx * dx + dz * dz);
		float tx = E->hx + cosf(waterT * 0.6f + E->ph) * 0.55f;
		float tz = E->hz + sinf(waterT * 0.5f + E->ph) * 0.55f;
		float spd = 0.35f;
		if (!inBoat && dist < 2.2f) { tx = px; tz = pz; spd = 0.52f; } // Poursuite !

		float mdx = tx - E->x, mdz = tz - E->z;
		float md = sqrtf(mdx * mdx + mdz * mdz);
		float mvx = (md > 0.05f) ? (mdx / md) * spd : 0.0f;
		float mvz = (md > 0.05f) ? (mdz / md) * spd : 0.0f;
		float nx = E->x + (mvx + E->vx) * dt, nz = E->z + (mvz + E->vz) * dt;
		if (walkable(nx, E->z)) E->x = nx;
		if (walkable(E->x, nz)) E->z = nz;
		E->vx *= fmaxf(0.0f, 1.0f - dt * 6.0f);
		E->vz *= fmaxf(0.0f, 1.0f - dt * 6.0f);
		E->y = world_ground(E->x, E->z);

		// Contact avec le joueur -> perte d'un cœur + recul
		if (!inBoat && invulnT <= 0.0f && dist < 0.24f && fabsf(py - E->y) < 0.30f)
		{
			playerHp--;
			invulnT = 1.2f;
			audioPlayHurt();
			float id = dist + 0.01f;
			kbX = (dx / id) * 2.4f; kbZ = (dz / id) * 2.4f;
			if (playerHp <= 0)
			{
				playerHp = PLAYER_MAX_HP;
				px = 0.0f; pz = 1.2f; py = world_ground(px, pz);
				kbX = kbZ = 0.0f;
				showDialog("TU T'ES EVANOUI !", "LE GARDIEN T'A RAMENE AU VILLAGE.", "UTILISE R POUR REPEL LES OMBRES !");
			}
		}
	}

	// Collecte des cristaux + chrono
	if (!gameWon) playTimer += dt;
	bool isNight = sunElev < 0.08f;
	for (int i = 0; i < NB_CRYSTALS; i++)
	{
		if (crystals[i].popT > 0.0f) crystals[i].popT = fmaxf(0.0f, crystals[i].popT - dt * 2.2f);
		if (crystals[i].got) continue;
		if (crystals[i].nightOnly && !isNight) continue;
		float dx = px - crystals[i].x, dy = (py + 0.12f) - crystals[i].y, dz = pz - crystals[i].z;
		if (dx * dx + dy * dy + dz * dz < 0.28f * 0.28f)
		{
			crystals[i].got = true;
			crystals[i].popT = 1.0f;
			crystalsGot++;
			if (playerHp < PLAYER_MAX_HP) playerHp++;
			audioPlayCrystal(crystals[i].nightOnly);
			if (crystalsGot >= NB_CRYSTALS && !lhLit)
				showDialog("15/15 CRISTAUX REUNIS !", "VA AU GRAND PHARE (ILOT NORD-OUEST)", "ET APPUIE SUR L POUR LE RALLUMER !");
		}
	}

	float bob = (!inBoat && onGround) ? (0.010f * fabsf(sinf(walkT))) : 0.0f;
	float cdist = inBoat ? 2.35f : CAM_DIST;
	Mtx_Identity(&camView);
	if (!firstPerson)
	{
		Mtx_Translate(&camView, 0.0f, 0.0f, -cdist, true);
		Mtx_RotateX(&camView, camPitch, true);
		Mtx_RotateY(&camView, camYaw, true);
		Mtx_Translate(&camView, -px, -(py + (inBoat ? 0.25f : 0.14f)), -pz, true);
	}
	else
	{
		Mtx_RotateX(&camView, camPitch, true);
		Mtx_RotateY(&camView, camYaw, true);
		Mtx_Translate(&camView, -px, -(py + 0.21f + bob), -pz, true);
	}

update_dynamic:
	// Ombres : 8 arbres par frame (la lumière change lentement), joueur à chaque frame
	static int sh_next = 0;
	static bool first = true;
	int count = first ? n_trees : 8;
	first = false;
	for (int k = 0; k < count && n_trees > 0; k++)
	{
		const TreeInst* T = &tinst[sh_next];
		fill_shadow(sh_next, T->x, T->z, T->s, 0.45f * T->s, Lw);
		sh_next = (sh_next + 1) % n_trees;
	}
	fill_shadow(NB_TREES, px, pz, 0.5f, 0.24f, Lw);

	// Lucioles : mise à jour billboard uniquement le soir / la nuit
	float ffVis = clamp01((0.10f - sunElev) * 6.0f);
	if (ffVis > 0.0f)
	{
		// Vecteurs droite et haut de la caméra dans le monde (lignes 0 et 1 de camRot)
		float rx = camRot.r[0].x, ry = camRot.r[0].y, rz = camRot.r[0].z;
		float ux = camRot.r[1].x, uy = camRot.r[1].y, uz = camRot.r[1].z;
		const float q[6][4] = { {-1,-1,0,1}, {1,-1,1,1}, {1,1,1,0}, {-1,-1,0,1}, {1,1,1,0}, {-1,1,0,0} };
		vertex* o = vbo + OFF_FF;
		int n = 0;
		for (int i = 0; i < NB_FF; i++)
		{
			const Firefly* F = &fireflies[i];
			float t = waterT * F->spd + F->ph;
			float fx = F->x + cosf(t) * F->rad;
			float fz = F->z + sinf(t * 0.8f) * F->rad;
			float fy = F->y + 0.07f * sinf(t * 1.7f);
			// Scintillement individuel
			float pulse = 0.5f + 0.5f * sinf(t * 2.9f + F->ph);
			float sz = (0.018f + 0.028f * pulse) * ffVis;
			for (int c = 0; c < 6; c++)
			{
				float sx = q[c][0] * sz, sy = q[c][1] * sz;
				vertex* v = &o[n++];
				v->position[0] = fx + rx * sx + ux * sy;
				v->position[1] = fy + ry * sx + uy * sy;
				v->position[2] = fz + rz * sx + uz * sy;
				v->texcoord[0] = q[c][2]; v->texcoord[1] = q[c][3];
				v->normal[0] = 0; v->normal[1] = 1; v->normal[2] = 0;
				v->sway[0] = 0; v->sway[1] = 0;
			}
		}
		GSPGPU_FlushDataCache(o, FF_VERTS * sizeof(vertex));
	}

	// Mouettes animées (vol en cercles + battement d'ailes doux)
	{
		vertex* o = vbo + OFF_BIRDS;
		int n = 0;
		for (int i = 0; i < NB_BIRDS; i++)
		{
			const Bird* B = &birds[i];
			float a = waterT * B->spd + B->ph;
			float bx = B->cx + cosf(a) * B->rad;
			float bz = B->cz + sinf(a) * B->rad;
			float by = B->alt + 0.25f * sinf(a * 2.0f + B->ph);
			// Direction tangente du vol (forward) et droite (right)
			float sgn = B->spd > 0.0f ? 1.0f : -1.0f;
			float fx = -sinf(a) * sgn, fz = cosf(a) * sgn;
			float rx = -fz, rz = fx;
			float flap = 0.09f * sinf(waterT * 5.2f + B->ph * 2.0f);
			// 4 triangles : aile gauche, aile droite (dessus + léger corps en V)
			float nose[3] = { bx + fx * 0.14f, by,        bz + fz * 0.14f };
			float tail[3] = { bx - fx * 0.12f, by,        bz - fz * 0.12f };
			float wL[3]   = { bx - rx * 0.28f - fx * 0.02f, by + flap, bz - rz * 0.28f - fz * 0.02f };
			float wR[3]   = { bx + rx * 0.28f - fx * 0.02f, by + flap, bz + rz * 0.28f - fz * 0.02f };
			float mL[3]   = { bx - rx * 0.12f + fx * 0.03f, by + flap * 0.45f, bz - rz * 0.12f + fz * 0.03f };
			float mR[3]   = { bx + rx * 0.12f + fx * 0.03f, by + flap * 0.45f, bz + rz * 0.12f + fz * 0.03f };
			const float* tris[4][3] = {
				{ nose, mL, tail }, { mL, wL, tail },
				{ nose, tail, mR }, { mR, tail, wR },
			};
			for (int t = 0; t < 4; t++)
				for (int q = 0; q < 3; q++)
				{
					vertex* v = &o[n++];
					v->position[0] = tris[t][q][0]; v->position[1] = tris[t][q][1]; v->position[2] = tris[t][q][2];
					set_uv(v, C_WHITE);
					v->normal[0] = 0; v->normal[1] = 1; v->normal[2] = 0;
					v->sway[0] = 0; v->sway[1] = 0;
				}
		}
		GSPGPU_FlushDataCache(o, BIRD_VERTS * sizeof(vertex));
	}

	// Sillage d'écume derrière la barque quand elle avance
	{
		if (inBoat && boatSpd > 0.25f)
		{
			wakeAcc += dt * boatSpd;
			if (wakeAcc >= 0.24f)
			{
				wakeAcc = 0.0f;
				float bfx = -sinf(boatYaw), bfz = -cosf(boatYaw);
				wake[wakeIdx].x    = boatX - bfx * 0.30f;
				wake[wakeIdx].z    = boatZ - bfz * 0.30f;
				wake[wakeIdx].age  = 0.0f;
				wake[wakeIdx].size = 0.14f;
				wakeIdx = (wakeIdx + 1) % NB_WAKE;
			}
		}
		vertex* o = vbo + OFF_WAKE;
		int n = 0;
		const float q[6][4] = { {-1,-1,0,1}, {1,-1,1,1}, {1,1,1,0}, {-1,-1,0,1}, {1,1,1,0}, {-1,1,0,0} };
		for (int i = 0; i < NB_WAKE; i++)
		{
			if (wake[i].age < 2.2f) wake[i].age += dt;
			float life = clamp01(1.0f - wake[i].age / 2.0f);
			float s = (life > 0.0f) ? (wake[i].size + wake[i].age * 0.22f) * life : 0.0f;
			for (int c = 0; c < 6; c++)
			{
				vertex* v = &o[n++];
				v->position[0] = wake[i].x + q[c][0] * s;
				v->position[1] = WATER_Y + 0.014f;
				v->position[2] = wake[i].z + q[c][1] * s;
				v->texcoord[0] = q[c][2]; v->texcoord[1] = q[c][3];
				v->normal[0] = 0; v->normal[1] = 1; v->normal[2] = 0;
				v->sway[0] = 0; v->sway[1] = 0;
			}
		}
		GSPGPU_FlushDataCache(o, WAKE_VERTS * sizeof(vertex));
	}
	(void)moving;
}

// ======================= INIT / RENDU =======================
static void sceneInit(void)
{
	vshader_dvlb = DVLB_ParseFile((u32*)vshader_shbin, vshader_shbin_size);
	shaderProgramInit(&program);
	shaderProgramSetVsh(&program, &vshader_dvlb->DVLE[0]);
	C3D_BindProgram(&program);

	uLoc_projection   = shaderInstanceGetUniformLocation(program.vertexShader, "projection");
	uLoc_modelView    = shaderInstanceGetUniformLocation(program.vertexShader, "modelView");
	uLoc_lightVec     = shaderInstanceGetUniformLocation(program.vertexShader, "lightVec");
	uLoc_lightHalfVec = shaderInstanceGetUniformLocation(program.vertexShader, "lightHalfVec");
	uLoc_lightClr     = shaderInstanceGetUniformLocation(program.vertexShader, "lightClr");
	uLoc_ambClr       = shaderInstanceGetUniformLocation(program.vertexShader, "ambClr");
	uLoc_material     = shaderInstanceGetUniformLocation(program.vertexShader, "material");
	uLoc_swayU        = shaderInstanceGetUniformLocation(program.vertexShader, "swayU");
	uLoc_swayAmp      = shaderInstanceGetUniformLocation(program.vertexShader, "swayAmp");
	uLoc_uvOffset     = shaderInstanceGetUniformLocation(program.vertexShader, "uvOffset");

	// Shader monde (Fragment Lighting par pixel + AO + Lumières ponctuelles)
	fshader_dvlb = DVLB_ParseFile((u32*)fshader_shbin, fshader_shbin_size);
	shaderProgramInit(&fProgram);
	shaderProgramSetVsh(&fProgram, &fshader_dvlb->DVLE[0]);
	uLoc_fProj    = shaderInstanceGetUniformLocation(fProgram.vertexShader, "projection");
	uLoc_fMv      = shaderInstanceGetUniformLocation(fProgram.vertexShader, "modelView");
	uLoc_fSwayU   = shaderInstanceGetUniformLocation(fProgram.vertexShader, "swayU");
	uLoc_fSwayAmp = shaderInstanceGetUniformLocation(fProgram.vertexShader, "swayAmp");

	// Shader eau (Fragment Lighting + Normal Mapping + Fresnel)
	wshader_dvlb = DVLB_ParseFile((u32*)wshader_shbin, wshader_shbin_size);
	shaderProgramInit(&wProgram);
	shaderProgramSetVsh(&wProgram, &wshader_dvlb->DVLE[0]);
	uLoc_wProj    = shaderInstanceGetUniformLocation(wProgram.vertexShader, "projection");
	uLoc_wMv      = shaderInstanceGetUniformLocation(wProgram.vertexShader, "modelView");
	uLoc_wSwayU   = shaderInstanceGetUniformLocation(wProgram.vertexShader, "swayU");
	uLoc_wSwayAmp = shaderInstanceGetUniformLocation(wProgram.vertexShader, "swayAmp");
	uLoc_wUvOff0  = shaderInstanceGetUniformLocation(wProgram.vertexShader, "uvOff0");
	uLoc_wUvOff1  = shaderInstanceGetUniformLocation(wProgram.vertexShader, "uvOff1");
	uLoc_wUvScale = shaderInstanceGetUniformLocation(wProgram.vertexShader, "uvScale");
	uLoc_wQuat    = shaderInstanceGetUniformLocation(wProgram.vertexShader, "waterQuat");

	C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
	AttrInfo_Init(attrInfo);
	AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3); // v0=position
	AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2); // v1=texcoord
	AttrInfo_AddLoader(attrInfo, 2, GPU_FLOAT, 3); // v2=normal
	AttrInfo_AddLoader(attrInfo, 3, GPU_FLOAT, 2); // v3=sway

	Mtx_PerspTilt(&projection, C3D_AngleFromDegrees(80.0f), C3D_AspectRatioTop, 0.1f, 200.0f, false);

	initMorton();
	for (int i = 0; i < ILE_SEGMENTS; i++) rtab[i] = rayon_calc(i);
	build_hmap();
	place_trees();   // avant build_island() pour calculer l'Ambient Occlusion sous chaque arbre
	build_island();
	build_player();
	build_sky();
	build_sea();
	build_clouds();
	build_islets();
	build_props();
	init_fireflies();
	build_boat();
	init_birds_and_lh();
	init_enemies();
	init_crystals();

	vbo = (vertex*)linearAlloc(VBO_VERTS * sizeof(vertex));
	memset(vbo, 0, VBO_VERTS * sizeof(vertex));
	memcpy(vbo + OFF_ILE,    ile,    sizeof(ile));
	memcpy(vbo + OFF_TREES,  trees,  sizeof(trees));
	memcpy(vbo + OFF_PLAYER, player, sizeof(player));
	memcpy(vbo + OFF_DOME,   dome,   sizeof(dome));
	memcpy(vbo + OFF_SUN,    sun,    sizeof(sun));
	memcpy(vbo + OFF_STARS,  stars,  sizeof(stars));
	memcpy(vbo + OFF_SEABED, seabed, sizeof(seabed));
	memcpy(vbo + OFF_SEA,    sea,    sizeof(sea));
	memcpy(vbo + OFF_FOAM,   foam,   sizeof(foam));
	memcpy(vbo + OFF_CLOUDS, clouds, (size_t)n_clouds * sizeof(vertex));
	memcpy(vbo + OFF_ISLETS, islets, (size_t)n_islets * sizeof(vertex));
	memcpy(vbo + OFF_PROPS,  props,  (size_t)n_props  * sizeof(vertex));
	memcpy(vbo + OFF_CRYSTAL, crystal_mesh, sizeof(crystal_mesh));
	memcpy(vbo + OFF_BOAT,    boat_mesh, (size_t)n_boat * sizeof(vertex));
	memcpy(vbo + OFF_LH,      lh_mesh,   (size_t)n_lh   * sizeof(vertex));
	memcpy(vbo + OFF_BEAM,    beam_mesh, sizeof(beam_mesh));
	memcpy(vbo + OFF_ENEMY,   enemy_mesh, (size_t)n_enemy_v * sizeof(vertex));
	memcpy(vbo + OFF_RING,    ring_mesh,  sizeof(ring_mesh));
	GSPGPU_FlushDataCache(vbo, VBO_VERTS * sizeof(vertex));

	C3D_BufInfo* bufInfo = C3D_GetBufInfo();
	BufInfo_Init(bufInfo);
	BufInfo_Add(bufInfo, vbo, sizeof(vertex), 4, 0x3210);

	if (!makeTexture(&pal_tex)) svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&pal_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexBind(0, &pal_tex);

	sample_sky(tod);
	if (!makeSkyTexture(&sky_tex)) svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&sky_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&sky_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	if (!makeSunTexture(&sun_tex)) svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&sun_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&sun_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	if (!makeGlowTexture(&glow_tex)) svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&glow_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&glow_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	if (!makeWaterTexture(&water_tex)) svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&water_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&water_tex, GPU_REPEAT, GPU_REPEAT);

	if (!makeWaterNormalTexture(&water_norm_tex)) svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&water_norm_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&water_norm_tex, GPU_REPEAT, GPU_REPEAT);

	// Environnement d'éclairage matériel par pixel pour l'eau (Normal Map + Phong + Fresnel)
	C3D_LightEnvInit(&waterLightEnv);
	C3D_LightEnvMaterial(&waterLightEnv, &waterPicaMat);
	C3D_LightEnvBumpMode(&waterLightEnv, GPU_BUMP_AS_BUMP);
	C3D_LightEnvBumpSel(&waterLightEnv, 1);
	LightLut_Phong(&lut_waterSpec, 140.0f);
	C3D_LightEnvLut(&waterLightEnv, GPU_LUT_D0, GPU_LUTINPUT_NH, false, &lut_waterSpec);
	LightLut_FromFunc(&lut_waterFresnel, water_fresnel, 0.0f, false);
	C3D_LightEnvLut(&waterLightEnv, GPU_LUT_FR, GPU_LUTINPUT_NV, false, &lut_waterFresnel);
	C3D_LightEnvFresnel(&waterLightEnv, GPU_PRI_ALPHA_FRESNEL);
	C3D_LightInit(&waterLight, &waterLightEnv);

	// Environnement d'éclairage par pixel du monde : Soleil/Lune + Feu de camp + Cristal/Onde Solaire + Rim Fresnel
	C3D_LightEnvInit(&worldLightEnv);
	C3D_LightEnvMaterial(&worldLightEnv, &worldPicaMat);
	LightLut_Phong(&lut_worldSpec, 24.0f);
	C3D_LightEnvLut(&worldLightEnv, GPU_LUT_D0, GPU_LUTINPUT_NH, false, &lut_worldSpec);
	LightLut_FromFunc(&lut_worldRim, world_rim_fresnel, 0.0f, false);
	C3D_LightEnvLut(&worldLightEnv, GPU_LUT_FR, GPU_LUTINPUT_NV, false, &lut_worldRim);
	C3D_LightEnvFresnel(&worldLightEnv, GPU_SEC_ALPHA_FRESNEL);
	LightLutDA_Quadratic(&lut_pointAttn, 0.1f, 3.8f, 0.35f, 0.45f);
	C3D_LightInit(&sunLight,  &worldLightEnv);
	C3D_LightInit(&campLight, &worldLightEnv);
	C3D_LightDistAttn(&campLight, &lut_pointAttn);
	C3D_LightInit(&atkLight,  &worldLightEnv);
	C3D_LightDistAttn(&atkLight,  &lut_pointAttn);
	for (int k = 0; k < 5; k++)
	{
		C3D_LightInit(&crysLights[k], &worldLightEnv);
		C3D_LightDistAttn(&crysLights[k], &lut_pointAttn);
	}

	// Brouillard matériel : fond l'océan dans l'horizon du ciel
	FogLut_Exp(&fog_lut, 0.025f, 1.6f, 0.1f, 200.0f);
	C3D_FogLutBind(&fog_lut);

	// Un seul réglage de TexEnv pour toute la scène : texture * couleur du vertex
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

	// Position de départ
	px = 0.0f; pz = 0.0f; py = ground(px, pz);
}

static void setSimpleTexEnv(void)
{
	C3D_LightEnvBind(NULL);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	C3D_TexEnvInit(C3D_GetTexEnv(1));
	C3D_TexEnvInit(C3D_GetTexEnv(2));
	C3D_TexEnvInit(C3D_GetTexEnv(3));
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
}

static void setWorldLightTexEnv(u32 rimCol)
{
	// Stage 0 : texture * lumière par pixel (diffus + ambiant)
	C3D_TexEnv* e0 = C3D_GetTexEnv(0);
	C3D_TexEnvInit(e0);
	C3D_TexEnvSrc(e0, C3D_RGB, GPU_TEXTURE0, GPU_FRAGMENT_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(e0, C3D_RGB, GPU_MODULATE);
	C3D_TexEnvSrc(e0, C3D_Alpha, GPU_TEXTURE0, 0, 0);
	C3D_TexEnvFunc(e0, C3D_Alpha, GPU_REPLACE);

	// Stage 1 : applique l'Ambient Occlusion précalculée (outclr) si activée
	C3D_TexEnv* e1 = C3D_GetTexEnv(1);
	C3D_TexEnvInit(e1);
	if (gfxAO)
	{
		C3D_TexEnvSrc(e1, C3D_RGB, GPU_PREVIOUS, GPU_PRIMARY_COLOR, 0);
		C3D_TexEnvFunc(e1, C3D_RGB, GPU_MODULATE);
		C3D_TexEnvSrc(e1, C3D_Alpha, GPU_PREVIOUS, 0, 0);
		C3D_TexEnvFunc(e1, C3D_Alpha, GPU_REPLACE);
	}

	// Stage 2 : ajoute le spéculaire par pixel (éclat doré / lune)
	C3D_TexEnv* e2 = C3D_GetTexEnv(2);
	C3D_TexEnvInit(e2);
	C3D_TexEnvSrc(e2, C3D_RGB, GPU_PREVIOUS, GPU_FRAGMENT_SECONDARY_COLOR, 0);
	C3D_TexEnvFunc(e2, C3D_RGB, GPU_ADD);
	C3D_TexEnvSrc(e2, C3D_Alpha, GPU_PREVIOUS, 0, 0);
	C3D_TexEnvFunc(e2, C3D_Alpha, GPU_REPLACE);

	// Stage 3 : Rim Lighting Fresnel matériel sur les silhouettes (doré au coucher, bleuté la nuit)
	C3D_TexEnv* e3 = C3D_GetTexEnv(3);
	C3D_TexEnvInit(e3);
	if (gfxRimLight)
	{
		C3D_TexEnvColor(e3, rimCol);
		C3D_TexEnvSrc(e3, C3D_RGB, GPU_CONSTANT, GPU_FRAGMENT_SECONDARY_COLOR, GPU_PREVIOUS);
		C3D_TexEnvOpRgb(e3, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA, GPU_TEVOP_RGB_SRC_COLOR);
		C3D_TexEnvFunc(e3, C3D_RGB, GPU_MULTIPLY_ADD);
		C3D_TexEnvSrc(e3, C3D_Alpha, GPU_PREVIOUS, 0, 0);
		C3D_TexEnvFunc(e3, C3D_Alpha, GPU_REPLACE);
	}
}

// Dessine un disque (soleil / lune / bloom) dans la direction dir (monde) selon la rotation rot
static void drawGlow(const C3D_Mtx* rot, const float* dir, float scale, float r, float g, float b, float a)
{
	const float R = 90.0f;
	float p[3];
	for (int i = 0; i < 3; i++)
		p[i] = R * (rot->r[i].x * dir[0] + rot->r[i].y * dir[1] + rot->r[i].z * dir[2]);
	C3D_Mtx m;
	Mtx_Identity(&m);
	Mtx_Translate(&m, p[0], p[1], p[2], true);
	Mtx_Scale(&m, scale, scale, 1.0f);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &m);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, r, g, b, a);
	C3D_DrawArrays(GPU_TRIANGLES, OFF_SUN, SUN_VERTS);
}

// Dessine le ciel complet (dôme + étoiles + soleil + bloom additif + lune)
static void drawSky(const C3D_Mtx* rot)
{
	C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightClr, 0.0f, 0.0f, 0.0f, 0.0f);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, rot);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 1.0f, 1.0f, 1.0f, 1.0f);
	C3D_TexBind(0, &sky_tex);
	C3D_DrawArrays(GPU_TRIANGLES, OFF_DOME, DOME_VERTS);

	C3D_TexBind(0, &glow_tex);
	float night = clamp01(-sunElev * 4.0f);
	if (night > 0.0f)
	{
		C3D_Mtx st;
		Mtx_Copy(&st, rot);
		Mtx_RotateY(&st, starYaw, true);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &st);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.9f, 0.95f, 1.0f, night);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_STARS, STAR_VERTS);
	}
	float sunFade = clamp01((sunElev + 0.15f) * 8.0f);
	if (sunFade > 0.0f)
	{
		float e = clamp01(sunElev * 3.0f);
		float s = 1.0f + 0.45f * (1.0f - e);
		// 1) Grand halo atmosphérique doux (additif, sans bord carré)
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
		C3D_TexBind(0, &glow_tex);
		if (gfxBloom)
			drawGlow(rot, sunDir, s * 8.2f, 1.0f, 0.58f + 0.30f * e, 0.16f + 0.38f * e, 0.34f * sunFade);
		drawGlow(rot, sunDir, s * 4.2f, 1.0f, 0.55f + 0.35f * e, 0.18f + 0.45f * e, 0.55f * sunFade);
		// 2) Cœur solaire éblouissant + rayons (starburst 128x128)
		C3D_TexBind(0, &sun_tex);
		drawGlow(rot, sunDir, s * 1.9f, 1.0f, 0.88f + 0.12f * e, 0.65f + 0.35f * e, sunFade);
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
	}
	float moonFade = clamp01((-sunElev + 0.15f) * 8.0f);
	if (moonFade > 0.0f)
	{
		C3D_TexBind(0, &glow_tex);
		drawGlow(rot, moonDir, 0.85f, 0.78f, 0.86f, 1.0f, moonFade);
	}
}

// Dessine les cristaux (solaires cyan + lunaires violets la nuit) avec leur éclat émissif
static void drawCrystals(const C3D_Mtx* view, const float* amb)
{
	bool isNight = sunElev < 0.08f;
	for (int i = 0; i < NB_CRYSTALS; i++)
	{
		const Crystal* C = &crystals[i];
		if (C->got) continue;
		if (C->nightOnly && !isNight) continue;
		C3D_Mtx m;
		Mtx_Copy(&m, view);
		float bob = 0.035f * sinf(waterT * 1.8f + C->ph);
		Mtx_Translate(&m, C->x, C->y + bob, C->z, true);
		Mtx_RotateY(&m, waterT * 1.3f + C->ph, true);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &m);
		if (C->nightOnly)
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.85f, 0.42f, 1.0f, 1.0f);
		else
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.20f, 0.92f, 1.0f, 1.0f);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_CRYSTAL, CRYS_VERTS);
	}
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, amb[0], amb[1], amb[2], 1.0f);
}

// Réglages 3D stéréo (ajustables en direct avec SELECT + D-pad)
static float stereoIod = 0.095f;    // force de la profondeur lointaine
static float stereoScr = 1.25f;     // distance du plan de l'écran (plus grand = plus de profondeur au loin)

static void sceneRender(float iod)
{
	if (iod != 0.0f)
		Mtx_PerspStereoTilt(&projection, C3D_AngleFromDegrees(68.0f), C3D_AspectRatioTop, 0.1f, 200.0f, iod, firstPerson ? (stereoScr * 0.6f) : stereoScr, false);
	else
		Mtx_PerspTilt(&projection, C3D_AngleFromDegrees(68.0f), C3D_AspectRatioTop, 0.1f, 200.0f, false);

	C3D_BindProgram(&program);
	setSimpleTexEnv();
	C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);

	// Uniformes communs (vshader)
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_projection, &projection);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_material,   &material);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_swayU,    sinf(swayT), cosf(swayT), 0.0f, 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_swayAmp,  0.03f, 0.0f, 0.02f, 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_uvOffset, 0.0f, 0.0f, 0.0f, 0.0f);

	// 1. --- Ciel normal (sans culling) ---
	C3D_CullFace(GPU_CULL_NONE);
	drawSky(&camRot);

	// 2. --- Scène principale en Fragment Lighting par pixel + AO + 3 Lumières matérielles ---
	C3D_CullFace(GPU_CULL_BACK_CCW);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
	C3D_TexBind(0, &pal_tex);
	u32 fogCol = ((u32)cur[2] << 16) | ((u32)cur[1] << 8) | (u32)cur[0];
	C3D_FogColor(fogCol);
	C3D_FogGasMode(GPU_FOG, GPU_PLAIN_DENSITY, false);

	float lv[3];
	for (int i = 0; i < 3; i++)
		lv[i] = camRot.r[i].x * Lw[0] + camRot.r[i].y * Lw[1] + camRot.r[i].z * Lw[2];
	float H[3] = { lv[0], lv[1], lv[2] + 1.0f };
	normalize3(H);
	float amb[3] = { fmaxf(cur[9], 0.14f), fmaxf(cur[10], 0.14f), fmaxf(cur[11], 0.18f) };

	// Activation du Fragment Lighting + Lumières ponctuelles + Rim Fresnel sur terrain, arbres, village, joueur et barque
	int worldMvLoc = uLoc_modelView;
	if (gfxFragLight)
	{
		// Couleur du Rim Lighting : fin liseré doré au coucher/lever, ciel doux à midi, discret bleu lunaire la nuit
		float sunset = clamp01(1.0f - fabsf(sunElev - 0.15f) * 3.2f);
		float isDay  = clamp01((sunElev + 0.05f) * 5.0f);
		float rR = isDay * (0.20f * cur[12] + 0.28f * sunset) + (1.0f - isDay) * 0.05f;
		float rG = isDay * (0.18f * cur[13] + 0.12f * sunset) + (1.0f - isDay) * 0.08f;
		float rB = isDay * (0.22f * cur[14] - 0.05f * sunset) + (1.0f - isDay) * 0.16f;
		u8 rr = (u8)(clamp01(rR) * 255.0f);
		u8 rg = (u8)(clamp01(rG) * 255.0f);
		u8 rb = (u8)(clamp01(rB) * 255.0f);
		u32 rimCol = 0xFF000000u | ((u32)rb << 16) | ((u32)rg << 8) | (u32)rr;

		C3D_BindProgram(&fProgram);
		setWorldLightTexEnv(rimCol);
		C3D_LightEnvBind(&worldLightEnv);
		C3D_LightEnvAmbient(&worldLightEnv, amb[0], amb[1], amb[2]);

		// Lumière 0 : Soleil / Lune directionnelle (w = 0)
		C3D_FVec sunV = FVec4_New(lv[0], lv[1], lv[2], 0.0f);
		C3D_LightPosition(&sunLight, &sunV);
		C3D_LightColor(&sunLight, cur[12], cur[13], cur[14]);

		// Lumière 1 : Feu de camp devant la cabane (ponctuelle w = 1, vacillante la nuit)
		float ffVis = clamp01((0.10f - sunElev) * 6.0f);
		if (gfxPointLights && ffVis > 0.01f)
		{
			float cy = ground(campX, campZ) + 0.18f;
			C3D_FVec cpV = FVec4_New(
				camView.r[0].x * campX + camView.r[0].y * cy + camView.r[0].z * campZ + camView.r[0].w,
				camView.r[1].x * campX + camView.r[1].y * cy + camView.r[1].z * campZ + camView.r[1].w,
				camView.r[2].x * campX + camView.r[2].y * cy + camView.r[2].z * campZ + camView.r[2].w, 1.0f);
			C3D_LightEnable(&campLight, true);
			C3D_LightPosition(&campLight, &cpV);
			float fInt = ffVis * (1.25f + 0.25f * sinf(waterT * 9.0f));
			C3D_LightColor(&campLight, fInt, fInt * 0.50f, fInt * 0.12f);
		}
		else
		{
			C3D_LightEnable(&campLight, false);
		}

		// Lumière 2 : Flash d'Onde Solaire OU lanterne du Grand Phare rallumé
		bool aOn = false;
		float alx = 0, aly = 0, alz = 0, alr = 0, alg = 0, alb = 0;
		if (gfxPointLights)
		{
			if (atkT > 0.0f)
			{
				float p = atkT / 0.28f;
				alx = px; aly = py + 0.22f; alz = pz;
				if (solarBoost) { alr = 0.4f * p * 1.5f; alg = 1.0f * p * 1.5f; alb = 1.0f * p * 1.5f; }
				else            { alr = 1.0f * p * 1.5f; alg = 0.8f * p * 1.5f; alb = 0.2f * p * 1.5f; }
				aOn = true;
			}
			else if (lhLit)
			{
				float dx = lhX - px, dz = lhZ - pz, d2 = dx * dx + dz * dz;
				if (d2 < 8.0f * 8.0f)
				{
					float fade = clamp01((8.0f - sqrtf(d2)) / 2.0f);
					alx = lhX; aly = lhY + 2.30f; alz = lhZ;
					alr = 1.40f * fade; alg = 1.18f * fade; alb = 0.55f * fade;
					aOn = true;
				}
			}
		}
		if (aOn)
		{
			C3D_FVec av = FVec4_New(
				camView.r[0].x * alx + camView.r[0].y * aly + camView.r[0].z * alz + camView.r[0].w,
				camView.r[1].x * alx + camView.r[1].y * aly + camView.r[1].z * alz + camView.r[1].w,
				camView.r[2].x * alx + camView.r[2].y * aly + camView.r[2].z * alz + camView.r[2].w, 1.0f);
			C3D_LightEnable(&atkLight, true);
			C3D_LightPosition(&atkLight, &av);
			C3D_LightColor(&atkLight, alr, alg, alb);
		}
		else
		{
			C3D_LightEnable(&atkLight, false);
		}

		// Lumières 3..7 : jusqu'à 5 cristaux visibles simultanément (avec fondu doux selon la distance !)
		int bestIdx[5] = { -1, -1, -1, -1, -1 };
		float bestD2[5] = { 36.0f, 36.0f, 36.0f, 36.0f, 36.0f };
		if (gfxPointLights)
		{
			bool isNight = sunElev < 0.08f;
			for (int i = 0; i < NB_CRYSTALS; i++)
			{
				if (crystals[i].got || (crystals[i].nightOnly && !isNight)) continue;
				float dx = crystals[i].x - px, dz = crystals[i].z - pz, d2 = dx * dx + dz * dz;
				if (d2 >= bestD2[4]) continue;
				int pos = 4;
				while (pos > 0 && d2 < bestD2[pos - 1])
				{
					bestD2[pos]  = bestD2[pos - 1];
					bestIdx[pos] = bestIdx[pos - 1];
					pos--;
				}
				bestD2[pos]  = d2;
				bestIdx[pos] = i;
			}
		}
		for (int k = 0; k < 5; k++)
		{
			int ci = bestIdx[k];
			if (ci >= 0)
			{
				float fade = clamp01((6.0f - sqrtf(bestD2[k])) / 1.8f);
				float lx = crystals[ci].x, ly = crystals[ci].y + 0.08f, lz = crystals[ci].z;
				C3D_FVec crV = FVec4_New(
					camView.r[0].x * lx + camView.r[0].y * ly + camView.r[0].z * lz + camView.r[0].w,
					camView.r[1].x * lx + camView.r[1].y * ly + camView.r[1].z * lz + camView.r[1].w,
					camView.r[2].x * lx + camView.r[2].y * ly + camView.r[2].z * lz + camView.r[2].w, 1.0f);
				C3D_LightEnable(&crysLights[k], true);
				C3D_LightPosition(&crysLights[k], &crV);
				if (crystals[ci].nightOnly)
					C3D_LightColor(&crysLights[k], 0.90f * fade, 0.42f * fade, 1.25f * fade);
				else
					C3D_LightColor(&crysLights[k], 0.25f * fade, 1.05f * fade, 1.25f * fade);
			}
			else
			{
				C3D_LightEnable(&crysLights[k], false);
			}
		}

		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_fProj, &projection);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_fMv,   &camView);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_fSwayU,   sinf(swayT), cosf(swayT), 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_fSwayAmp, 0.03f, 0.0f, 0.02f, 0.0f);
		worldMvLoc = uLoc_fMv;
	}
	else
	{
		// Mode rapide : Vertex Lighting simple (vshader)
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &camView);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightVec,     -lv[0], -lv[1], -lv[2], 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightHalfVec, -H[0],  -H[1],  -H[2],  0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightClr,     cur[12], cur[13], cur[14], 1.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr,       amb[0], amb[1], amb[2], 1.0f);
	}

	// Terrain + Îlots + Phare / Cabane / Ruines
	C3D_DrawArrays(GPU_TRIANGLES, OFF_ILE, ILE_VERTS);
	C3D_DrawArrays(GPU_TRIANGLES, OFF_ISLETS, n_islets);
	C3D_DrawArrays(GPU_TRIANGLES, OFF_LH, n_lh);

	// Arbres + Décor (rochers/buissons/fleurs) + Joueur + Barque
	C3D_DrawArrays(GPU_TRIANGLES, OFF_TREES, n_trees * TREE_VERTS);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_DrawArrays(GPU_TRIANGLES, OFF_PROPS, n_props);
	C3D_CullFace(GPU_CULL_BACK_CCW);
	if (!firstPerson)
	{
		C3D_Mtx m;
		Mtx_Copy(&m, &camView);
		float bob = onGround ? (0.012f * fabsf(sinf(walkT))) : 0.0f;
		Mtx_Translate(&m, px, py + bob, pz, true);
		Mtx_RotateY(&m, pyaw, true);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, worldMvLoc, &m);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_PLAYER, n_player);
	}
	{
		C3D_Mtx bm;
		Mtx_Copy(&bm, &camView);
		float by = WATER_Y + 0.012f * sinf(waterT * 1.6f);
		Mtx_Translate(&bm, boatX, by, boatZ, true);
		Mtx_RotateY(&bm, boatYaw, true);
		Mtx_RotateZ(&bm, 0.05f * sinf(waterT * 1.9f), true);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, worldMvLoc, &bm);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_BOAT, n_boat);
	}

	// Retour au shader simple pour les ombres, nuages, mouettes, cristaux émissifs et ennemis
	C3D_BindProgram(&program);
	setSimpleTexEnv();
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_projection, &projection);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_material,   &material);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_swayU,    sinf(swayT), cosf(swayT), 0.0f, 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_swayAmp,  0.03f, 0.0f, 0.02f, 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_uvOffset, 0.0f, 0.0f, 0.0f, 0.0f);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &camView);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightVec,     -lv[0], -lv[1], -lv[2], 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightHalfVec, -H[0],  -H[1],  -H[2],  0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightClr,     cur[12], cur[13], cur[14], 1.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr,       amb[0], amb[1], amb[2], 1.0f);

	// Mouettes dans le ciel (sans culling pour voir dessus et dessous des ailes)
	C3D_CullFace(GPU_CULL_NONE);
	C3D_DrawArrays(GPU_TRIANGLES, OFF_BIRDS, BIRD_VERTS);
	C3D_CullFace(GPU_CULL_BACK_CCW);

	// Nuages 3D qui dérivent dans le ciel (éclairés par le soleil / coucher de soleil)
	{
		C3D_Mtx cm;
		Mtx_Copy(&cm, &camRot);
		Mtx_RotateY(&cm, cloudYaw, true);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &cm);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr,
		              fmaxf(cur[9] * 1.4f, 0.22f), fmaxf(cur[10] * 1.4f, 0.22f), fmaxf(cur[11] * 1.5f, 0.28f), 1.0f);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_CLOUDS, n_clouds);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &camView);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, amb[0], amb[1], amb[2], 1.0f);
	}

	// Ombres conformes au relief (surface ouverte -> sans culling)
	if (gfxShadows)
	{
		float bright = fmaxf(cur[12], fmaxf(cur[13], cur[14]));
		C3D_CullFace(GPU_CULL_NONE);
		C3D_TexBind(0, &glow_tex);
		C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightClr, 0.0f, 0.0f, 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr,   0.0f, 0.0f, 0.0f, 0.55f * clamp01(bright * 1.2f));
		C3D_DrawArrays(GPU_TRIANGLES, OFF_SHADOW, NB_SHADOWS * SH_VERTS);
		C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
		C3D_CullFace(GPU_CULL_BACK_CCW);
		C3D_TexBind(0, &pal_tex);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightClr, cur[12], cur[13], cur[14], 1.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr,   amb[0], amb[1], amb[2], 1.0f);
	}

	// Cristaux lumineux + Ombres Corrompues (ennemis)
	drawCrystals(&camView, amb);
	for (int i = 0; i < NB_ENEMIES; i++)
	{
		const Enemy* E = &enemies[i];
		if (!E->alive) continue;
		C3D_Mtx em;
		Mtx_Copy(&em, &camView);
		float hop = 0.05f * fabsf(sinf(waterT * 3.0f + E->ph));
		Mtx_Translate(&em, E->x, E->y + hop, E->z, true);
		Mtx_RotateY(&em, atan2f(-(px - E->x), -(pz - E->z)), true);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &em);
		if (E->hitT > 0.0f)
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 1.0f, 1.0f, 1.0f, 1.0f);
		else
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.25f, 0.08f, 0.35f, 1.0f);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_ENEMY, n_enemy_v);
	}
	// Boss Final du Grand Phare (colosse x2.4)
	if (bossAlive)
	{
		C3D_Mtx em;
		Mtx_Copy(&em, &camView);
		float hop = 0.09f * fabsf(sinf(waterT * 2.4f));
		Mtx_Translate(&em, bossX, bossY + hop, bossZ, true);
		Mtx_RotateY(&em, atan2f(-(px - bossX), -(pz - bossZ)), true);
		Mtx_Scale(&em, 2.4f, 2.4f, 2.4f);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &em);
		if (bossHitT > 0.0f)
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 1.0f, 1.0f, 1.0f, 1.0f);
		else
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.45f, 0.05f, 0.25f, 1.0f);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_ENEMY, n_enemy_v);
	}
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, amb[0], amb[1], amb[2], 1.0f);

	// 3 & 4. --- Réflexion planaire (miroir par rapport à y = WATER_Y) si activée ---
	if (gfxWaterRefl)
	{
		C3D_CullFace(GPU_CULL_NONE);
		C3D_DepthTest(true, GPU_GREATER, (GPU_WRITEMASK)0);
		C3D_StencilTest(true, GPU_ALWAYS, 1, 0xFF, 0xFF);
		C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &camView);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_swayAmp, 0.0f, 0.0f, 0.0f, 0.0f);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_SEABED, SEABED_VERTS);

		C3D_StencilTest(true, GPU_EQUAL, 1, 0xFF, 0x00);
		C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);

		C3D_Mtx reflRot, reflView;
		Mtx_Copy(&reflRot, &camRot);
		Mtx_Scale(&reflRot, 1.0f, -1.0f, 1.0f);
		drawSky(&reflRot);

		C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
		C3D_CullFace(GPU_CULL_FRONT_CCW);   // miroir inverse le sens des triangles
		C3D_FogGasMode(GPU_FOG, GPU_PLAIN_DENSITY, false);
		C3D_TexBind(0, &pal_tex);
		Mtx_Copy(&reflView, &camView);
		Mtx_Translate(&reflView, 0.0f, 2.0f * WATER_Y, 0.0f, true);
		Mtx_Scale(&reflView, 1.0f, -1.0f, 1.0f);

		float lvr[3];
		for (int i = 0; i < 3; i++)
			lvr[i] = reflRot.r[i].x * Lw[0] + reflRot.r[i].y * Lw[1] + reflRot.r[i].z * Lw[2];
		float Hr[3] = { lvr[0], lvr[1], lvr[2] + 1.0f };
		normalize3(Hr);

		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &reflView);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_swayAmp,      0.03f, 0.0f, 0.02f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightVec,     -lvr[0], -lvr[1], -lvr[2], 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightHalfVec, -Hr[0],  -Hr[1],  -Hr[2],  0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightClr,     cur[12], cur[13], cur[14], 1.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr,       amb[0], amb[1], amb[2], 1.0f);

		// Île émergée + îlots + phare + mouettes + arbres réfléchis dans l'océan
		C3D_DrawArrays(GPU_TRIANGLES, OFF_ILE, ILE_TOP_VERTS);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_ISLETS, n_islets);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_LH, n_lh);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_TREES, n_trees * TREE_VERTS);
		C3D_CullFace(GPU_CULL_NONE);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_BIRDS, BIRD_VERTS);
		C3D_CullFace(GPU_CULL_FRONT_CCW);
		{
			C3D_Mtx cm;
			Mtx_Copy(&cm, &reflRot);
			Mtx_RotateY(&cm, cloudYaw, true);
			C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &cm);
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr,
			              fmaxf(cur[9] * 1.4f, 0.22f), fmaxf(cur[10] * 1.4f, 0.22f), fmaxf(cur[11] * 1.5f, 0.28f), 1.0f);
			C3D_DrawArrays(GPU_TRIANGLES, OFF_CLOUDS, n_clouds);
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, amb[0], amb[1], amb[2], 1.0f);
		}
		{
			C3D_Mtx m;
			Mtx_Copy(&m, &reflView);
			float bob = 0.012f * fabsf(sinf(walkT));
			Mtx_Translate(&m, px, py + bob, pz, true);
			Mtx_RotateY(&m, pyaw, true);
			C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &m);
			C3D_DrawArrays(GPU_TRIANGLES, OFF_PLAYER, n_player);
		}
		{
			C3D_Mtx bm;
			Mtx_Copy(&bm, &reflView);
			float by = WATER_Y + 0.012f * sinf(waterT * 1.6f);
			Mtx_Translate(&bm, boatX, by, boatZ, true);
			Mtx_RotateY(&bm, boatYaw, true);
			Mtx_RotateZ(&bm, 0.05f * sinf(waterT * 1.9f), true);
			C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &bm);
			C3D_DrawArrays(GPU_TRIANGLES, OFF_BOAT, n_boat);
		}
		drawCrystals(&reflView, amb);
	}

	// 5. --- Surface d'eau : Mode RTX (Normal Map 128x128 + Fresnel + Spéculaire) ou Mode Rapide ---
	if (gfxWaterRtx)
	{
		C3D_CullFace(GPU_CULL_NONE);
		C3D_BindProgram(&wProgram);
		if (gfxWaterRefl)
			C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR); // recouvre exactement stencil == 1
		else
		{
			C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
			C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
		}

		// Quaternion espace tangent de l'eau (N=(0,1,0), T=(1,0,0), B=(0,0,-1)) en repère vue
		C3D_Mtx tbn;
		Mtx_Copy(&tbn, &camRot);
		Mtx_RotateX(&tbn, -M_PI * 0.5f, true);
		C3D_FQuat wq = Quat_FromMtx(&tbn);

		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_wProj, &projection);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_wMv,   &camView);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_wSwayU,    sinf(waterT), cosf(waterT), 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_wSwayAmp,  0.0f, 0.012f, 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_wUvOff0,   waterT * 0.024f,  waterT * 0.016f, 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_wUvOff1,  -waterT * 0.028f,  waterT * 0.022f, 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_wUvScale,  0.80f, 0.80f, 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_wQuat,     wq.x, wq.y, wq.z, wq.w);

		C3D_FVec ldir = FVec4_New(lv[0], lv[1], lv[2], 0.0f);
		C3D_LightPosition(&waterLight, &ldir);
		C3D_LightColor(&waterLight, cur[12], cur[13], cur[14]);
		C3D_LightEnvAmbient(&waterLightEnv, amb[0] * 0.85f, amb[1] * 0.95f, amb[2] * 1.05f);
		C3D_LightEnvBind(&waterLightEnv);

		C3D_TexBind(0, &water_tex);
		C3D_TexBind(1, &water_norm_tex);

		// Premultiplied alpha : (water * FresnelAlpha + Specular) + (1 - FresnelAlpha) * Reflection
		C3D_TexEnv* e0 = C3D_GetTexEnv(0);
		C3D_TexEnvInit(e0);
		C3D_TexEnvSrc(e0, C3D_RGB,   GPU_TEXTURE0, GPU_FRAGMENT_PRIMARY_COLOR, 0);
		C3D_TexEnvFunc(e0, C3D_RGB,  GPU_MODULATE);
		C3D_TexEnvSrc(e0, C3D_Alpha, GPU_FRAGMENT_PRIMARY_COLOR, 0, 0);
		C3D_TexEnvFunc(e0, C3D_Alpha, GPU_REPLACE);

		C3D_TexEnv* e1 = C3D_GetTexEnv(1);
		C3D_TexEnvInit(e1);
		C3D_TexEnvSrc(e1, C3D_RGB,   GPU_PREVIOUS, GPU_PREVIOUS, 0);
		C3D_TexEnvOpRgb(e1, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA, 0);
		C3D_TexEnvFunc(e1, C3D_RGB,  GPU_MODULATE);
		C3D_TexEnvSrc(e1, C3D_Alpha, GPU_PREVIOUS, 0, 0);
		C3D_TexEnvFunc(e1, C3D_Alpha, GPU_REPLACE);

		C3D_TexEnv* e2 = C3D_GetTexEnv(2);
		C3D_TexEnvInit(e2);
		C3D_TexEnvSrc(e2, C3D_RGB,   GPU_PREVIOUS, GPU_FRAGMENT_SECONDARY_COLOR, 0);
		C3D_TexEnvFunc(e2, C3D_RGB,  GPU_ADD);
		C3D_TexEnvSrc(e2, C3D_Alpha, GPU_PREVIOUS, 0, 0);
		C3D_TexEnvFunc(e2, C3D_Alpha, GPU_REPLACE);

		if (gfxWaterRefl)
			C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA);
		else
			C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_SEA, SEA_VERTS);
	}
	else
	{
		// Eau rapide (Vertex Lighting sans normal map)
		C3D_CullFace(GPU_CULL_NONE);
		if (gfxWaterRefl)
			C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
		else
		{
			C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
			C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
		}
		C3D_TexBind(0, &water_tex);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &camView);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_swayU,    sinf(waterT), cosf(waterT), 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_swayAmp,  0.0f, 0.012f, 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_uvOffset, waterT * 0.024f, waterT * 0.016f, 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightVec,     -lv[0], -lv[1], -lv[2], 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightHalfVec, -H[0],  -H[1],  -H[2],  0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightClr,     cur[12], cur[13], cur[14], 1.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr,       amb[0] * 0.85f, amb[1] * 0.95f, amb[2] * 1.05f, gfxWaterRefl ? 0.62f : 1.0f);
		C3D_DrawArrays(GPU_TRIANGLES, OFF_SEA, SEA_VERTS);
	}

	// 6. --- Écume au rivage (retour au shader simple) ---
	C3D_BindProgram(&program);
	setSimpleTexEnv();
	C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
	{
		float bright = fmaxf(cur[12], fmaxf(cur[13], cur[14]));
		C3D_Mtx fm;
		Mtx_Copy(&fm, &camView);
		float sc = 1.0f + 0.014f * sinf(waterT * 1.3f);
		Mtx_Scale(&fm, sc, 1.0f, sc);
		C3D_TexBind(0, &glow_tex);
		C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_projection, &projection);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView,  &fm);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_material,   &material);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_swayAmp,  0.0f, 0.0f, 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_uvOffset, 0.0f, 0.0f, 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightClr, 0.0f, 0.0f, 0.0f, 0.0f);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr,   0.95f, 0.98f, 1.0f, 0.45f * (0.25f + 0.75f * bright));
		C3D_DrawArrays(GPU_TRIANGLES, OFF_FOAM, FOAM_VERTS);

		// Sillage d'écume derrière la barque
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &camView);
		C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.96f, 0.99f, 1.0f, 0.65f * (0.30f + 0.70f * bright));
		C3D_DrawArrays(GPU_TRIANGLES, OFF_WAKE, WAKE_VERTS);

		// Lucioles + feu de camp + phare (s'allume quand la quête est finie ou faiblement la nuit)
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
		float ffVis = clamp01((0.10f - sunElev) * 6.0f);
		if (ffVis > 0.0f)
		{
			C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &camView);
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.78f, 1.0f, 0.32f, 0.95f * ffVis);
			C3D_DrawArrays(GPU_TRIANGLES, OFF_FF, FF_VERTS);

			// Lueur chaude du feu de camp devant la cabane du Gardien
			float cy = ground(campX, campZ) + 0.08f;
			float vx = camView.r[0].x * campX + camView.r[0].y * cy + camView.r[0].z * campZ + camView.r[0].w;
			float vy2 = camView.r[1].x * campX + camView.r[1].y * cy + camView.r[1].z * campZ + camView.r[1].w;
			float vz = camView.r[2].x * campX + camView.r[2].y * cy + camView.r[2].z * campZ + camView.r[2].w;
			if (vz < -0.1f)
			{
				float flick = 0.032f + 0.008f * sinf(waterT * 9.0f);
				C3D_Mtx fm2;
				Mtx_Identity(&fm2);
				Mtx_Translate(&fm2, vx, vy2, vz, true);
				Mtx_Scale(&fm2, flick, flick, 1.0f);
				C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &fm2);
				C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 1.0f, 0.55f, 0.15f, 0.90f * ffVis);
				C3D_DrawArrays(GPU_TRIANGLES, OFF_SUN, SUN_VERTS);
				if (gfxBloom)
				{
					Mtx_Scale(&fm2, 2.4f, 2.4f, 1.0f);
					C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &fm2);
					C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 1.0f, 0.42f, 0.08f, 0.42f * ffVis);
					C3D_DrawArrays(GPU_TRIANGLES, OFF_SUN, SUN_VERTS);
				}
			}
		}
		// Faisceau tournant du Grand Phare : éteint tant qu'il n'est pas rallumé (ou halo faible d'alerte la nuit)
		float lhPower = lhLit ? 1.0f : (0.18f * ffVis);
		if (lhPower > 0.01f)
		{
			if (lhLit)
			{
				C3D_Mtx lhm;
				Mtx_Copy(&lhm, &camView);
				Mtx_Translate(&lhm, lhX, lhY + 2.30f, lhZ, true);
				Mtx_RotateY(&lhm, waterT * 0.65f, true);
				Mtx_RotateX(&lhm, -0.05f, true);
				C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &lhm);
				C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 1.0f, 0.90f, 0.45f, 0.50f);
				C3D_DrawArrays(GPU_TRIANGLES, OFF_BEAM, BEAM_VERTS);
			}
			float vx = camView.r[0].x * lhX + camView.r[0].y * (lhY + 2.30f) + camView.r[0].z * lhZ + camView.r[0].w;
			float vy2 = camView.r[1].x * lhX + camView.r[1].y * (lhY + 2.30f) + camView.r[1].z * lhZ + camView.r[1].w;
			float vz = camView.r[2].x * lhX + camView.r[2].y * (lhY + 2.30f) + camView.r[2].z * lhZ + camView.r[2].w;
			if (vz < -0.1f)
			{
				C3D_Mtx gm;
				Mtx_Identity(&gm);
				Mtx_Translate(&gm, vx, vy2, vz, true);
				float sc = lhLit ? 0.11f : 0.045f;
				Mtx_Scale(&gm, sc, sc, 1.0f);
				C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &gm);
				C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 1.0f, 0.90f, 0.48f, lhPower);
				C3D_DrawArrays(GPU_TRIANGLES, OFF_SUN, SUN_VERTS);
			}
		}
		// Halos autour des cristaux + flash lors de la collecte
		bool isNight = sunElev < 0.08f;
		for (int i = 0; i < NB_CRYSTALS; i++)
		{
			const Crystal* C = &crystals[i];
			bool showHalo = (!C->got && (!C->nightOnly || isNight));
			if (!showHalo && C->popT <= 0.0f) continue;
			float wy = C->y + 0.035f * sinf(waterT * 1.8f + C->ph);
			// Position du cristal en repère vue (billboard face à la caméra)
			float vx = camView.r[0].x * C->x + camView.r[0].y * wy + camView.r[0].z * C->z + camView.r[0].w;
			float vy2 = camView.r[1].x * C->x + camView.r[1].y * wy + camView.r[1].z * C->z + camView.r[1].w;
			float vz = camView.r[2].x * C->x + camView.r[2].y * wy + camView.r[2].z * C->z + camView.r[2].w;
			if (vz > -0.1f) continue;
			float sc = showHalo ? (0.022f + 0.004f * sinf(waterT * 3.0f + C->ph)) : (0.022f + 0.065f * (1.0f - C->popT));
			float al = showHalo ? 0.65f : C->popT;
			C3D_Mtx bm;
			Mtx_Identity(&bm);
			Mtx_Translate(&bm, vx, vy2, vz, true);
			Mtx_Scale(&bm, sc, sc, 1.0f);
			C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &bm);
			if (C->nightOnly)
				C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.85f, 0.45f, 1.0f, al);
			else
				C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.25f, 0.95f, 1.0f, al);
			C3D_DrawArrays(GPU_TRIANGLES, OFF_SUN, SUN_VERTS);
		}
		// Onde Solaire d'attaque (anneau doré / bleu-or si boosté)
		if (atkT > 0.0f)
		{
			float p = 1.0f - (atkT / 0.28f);
			float r = 0.20f + p * (solarBoost ? 1.25f : 0.95f);
			C3D_Mtx rm;
			Mtx_Copy(&rm, &camView);
			Mtx_Translate(&rm, px, py + 0.11f, pz, true);
			Mtx_Scale(&rm, r, 1.0f, r);
			C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &rm);
			if (solarBoost) C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.40f, 0.95f, 1.0f, (1.0f - p) * 0.95f);
			else            C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 1.0f, 0.85f, 0.25f, (1.0f - p) * 0.95f);
			C3D_DrawArrays(GPU_TRIANGLES, OFF_RING, RING_VERTS);
		}
		// Bloom atmosphérique / éblouissement solaire (quand on regarde vers le soleil)
		if (gfxBloom && sunElev > -0.06f)
		{
			float sx = camRot.r[0].x * sunDir[0] + camRot.r[0].y * sunDir[1] + camRot.r[0].z * sunDir[2];
			float sy = camRot.r[1].x * sunDir[0] + camRot.r[1].y * sunDir[1] + camRot.r[1].z * sunDir[2];
			float sz = camRot.r[2].x * sunDir[0] + camRot.r[2].y * sunDir[1] + camRot.r[2].z * sunDir[2];
			float glare = clamp01((-sz - 0.30f) / 0.70f) * clamp01((sunElev + 0.06f) * 8.0f);
			if (glare > 0.01f)
			{
				C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
				C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
				C3D_Mtx gm;
				Mtx_Identity(&gm);
				Mtx_Translate(&gm, sx * 1.4f, sy * 1.4f, -1.2f, true);
				Mtx_Scale(&gm, 0.22f, 0.22f, 1.0f);
				C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &gm);
				C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, cur[12], cur[13] * 0.85f, cur[14] * 0.60f, glare * glare * 0.30f);
				C3D_DrawArrays(GPU_TRIANGLES, OFF_SUN, SUN_VERTS);
			}
		}
		// Flammes des 3 braseros allumés (Île des Ruines) + courants ascendants (Île Volcan)
		for (int b = 0; b < 3; b++)
		{
			if (!brazierLit[b]) continue;
			float bx = brazierPos[b][0], bz = brazierPos[b][1], by = islet_ground(bx, bz) + 0.26f;
			float vx = camView.r[0].x * bx + camView.r[0].y * by + camView.r[0].z * bz + camView.r[0].w;
			float vy2 = camView.r[1].x * bx + camView.r[1].y * by + camView.r[1].z * bz + camView.r[1].w;
			float vz = camView.r[2].x * bx + camView.r[2].y * by + camView.r[2].z * bz + camView.r[2].w;
			if (vz > -0.1f) continue;
			float sc = 0.025f + 0.006f * sinf(waterT * 8.0f + b);
			C3D_Mtx bm; Mtx_Identity(&bm); Mtx_Translate(&bm, vx, vy2, vz, true); Mtx_Scale(&bm, sc, sc, 1.0f);
			C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &bm);
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 1.0f, 0.65f, 0.15f, 0.95f);
			C3D_DrawArrays(GPU_TRIANGLES, OFF_SUN, SUN_VERTS);
		}
		for (int u = 0; u < 2; u++)
		{
			// Anneaux de vent qui montent dans chaque courant ascendant
			for (int k = 0; k < 3; k++)
			{
				float h = fmodf(waterT * 0.9f + k * 0.65f + u * 0.3f, 1.95f);
				float ux = updraftPos[u][0], uz = updraftPos[u][1], uy = islet_ground(ux, uz) + 0.10f + h;
				C3D_Mtx um; Mtx_Copy(&um, &camView);
				Mtx_Translate(&um, ux, uy, uz, true);
				float r = 0.25f + 0.25f * (h / 1.95f);
				Mtx_Scale(&um, r, 1.0f, r);
				C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &um);
				C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 0.85f, 0.96f, 1.0f, (1.0f - h / 1.95f) * 0.55f);
				C3D_DrawArrays(GPU_TRIANGLES, OFF_RING, RING_VERTS);
			}
		}
		// Flash d'explosion des ennemis vaincus
		for (int i = 0; i < NB_ENEMIES; i++)
		{
			if (enemies[i].popT <= 0.0f) continue;
			float vx = camView.r[0].x * enemies[i].x + camView.r[0].y * (enemies[i].y + 0.15f) + camView.r[0].z * enemies[i].z + camView.r[0].w;
			float vy2 = camView.r[1].x * enemies[i].x + camView.r[1].y * (enemies[i].y + 0.15f) + camView.r[1].z * enemies[i].z + camView.r[1].w;
			float vz = camView.r[2].x * enemies[i].x + camView.r[2].y * (enemies[i].y + 0.15f) + camView.r[2].z * enemies[i].z + camView.r[2].w;
			if (vz > -0.1f) continue;
			float sc = 0.025f + 0.085f * (1.0f - enemies[i].popT);
			C3D_Mtx bm; Mtx_Identity(&bm); Mtx_Translate(&bm, vx, vy2, vz, true); Mtx_Scale(&bm, sc, sc, 1.0f);
			C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &bm);
			C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr, 1.0f, 0.35f, 0.85f, enemies[i].popT);
			C3D_DrawArrays(GPU_TRIANGLES, OFF_SUN, SUN_VERTS);
		}
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
		C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
	}
}

static void sceneExit(void)
{
	C3D_TexDelete(&pal_tex);
	C3D_TexDelete(&sky_tex);
	C3D_TexDelete(&sun_tex);
	C3D_TexDelete(&glow_tex);
	C3D_TexDelete(&water_tex);
	C3D_TexDelete(&water_norm_tex);
	linearFree(vbo);
	if (pal_staging)   { linearFree(pal_staging);   pal_staging   = NULL; }
	if (water_staging) { linearFree(water_staging); water_staging = NULL; }
	shaderProgramFree(&fProgram);
	DVLB_Free(fshader_dvlb);
	shaderProgramFree(&wProgram);
	DVLB_Free(wshader_dvlb);
	shaderProgramFree(&program);
	DVLB_Free(vshader_dvlb);
}

int main()
{
	osSetSpeedupEnable(true);   // New 3DS : CPU 804 MHz + cache L2 (sans effet sur Old 3DS)
	romfsInit();
	gfxInitDefault();
	gfxSet3D(true);
	C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);

	bool wideMode = false;
	C3D_RenderTarget* targetLeft  = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
	C3D_RenderTarget* targetRight = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
	C3D_RenderTargetSetOutput(targetLeft,  GFX_TOP, GFX_LEFT,  DISPLAY_TRANSFER_FLAGS);
	C3D_RenderTargetSetOutput(targetRight, GFX_TOP, GFX_RIGHT, DISPLAY_TRANSFER_FLAGS);

	sceneInit();
	loadBestTime();
	audioInit();
	bottomInit(world_ground, WATER_Y);
	C3D_CullFace(GPU_CULL_NONE);

	u64 last = 0, lastFps = 0, lastUi = 0;
	int frames = 0, curFps = 60;
	float curCpu = 0.0f, curGpu = 0.0f, curCmd = 0.0f;
	while (aptMainLoop())
	{
		u64 now = osGetTime();
		if (last) { dt = (now - last) / 1000.0f; if (dt > 0.1f) dt = 0.1f; }
		last = now; frames++;

		hidScanInput();
		u32 kDown = hidKeysDown(), kHeld = hidKeysHeld();
		if (!inTitle && (kDown & KEY_START)) break;

		bool toggleWide = false;
		if (inTitle)
		{
			if (kDown & (KEY_A | KEY_START | KEY_TOUCH))
			{
				inTitle = false;
				audioPlayCrystal(false);
				showDialog("GARDIEN : LE GRAND PHARE S'EST ETEINT !", "TROUVE LES 15 CRISTAUX SUR LES ILES.", "PARLE-MOI PRES DU PONTON (BOUTON L) !");
				lastUi = 0;
			}
		}
		else
		{
			if (kDown & KEY_SELECT)
			{
				firstPerson = !firstPerson;
				camPitch = firstPerson ? 0.05f : 0.45f;
			}
			// Boutons tactiles (Menu GFX ou barre principale / dialogue)
			if (kDown & KEY_TOUCH)
			{
				touchPosition tp;
				hidTouchRead(&tp);
				if (inGfxMenu)
				{
					if (tp.py >= 34 && tp.py < 176)
					{
						int row = (tp.py - 34) / 36;
						int col = (tp.px >= 160) ? 1 : 0;
						int idx = row * 2 + col;
						switch (idx)
						{
							case 0: gfxFragLight   = !gfxFragLight;   break;
							case 1: gfxPointLights = !gfxPointLights; break;
							case 2: gfxAO          = !gfxAO;          break;
							case 3: gfxRimLight    = !gfxRimLight;    break;
							case 4: gfxWaterRefl   = !gfxWaterRefl;   break;
							case 5: gfxWaterRtx    = !gfxWaterRtx;    break;
							case 6: gfxShadows     = !gfxShadows;     break;
							case 7: gfxBloom       = !gfxBloom;       break;
						}
					}
					else if (tp.py >= 180)
					{
						if (tp.px < 108)
						{
							// Preset PERF 60 : fluide à 60 FPS même en 3D sur Old 3DS
							gfxFragLight = true; gfxPointLights = true; gfxAO = true; gfxRimLight = false;
							gfxWaterRefl = false; gfxWaterRtx = true; gfxShadows = true; gfxBloom = false;
						}
						else if (tp.px < 212)
						{
							// Preset ULTRA RTX : tous les effets activés !
							gfxFragLight = true; gfxPointLights = true; gfxAO = true; gfxRimLight = true;
							gfxWaterRefl = true; gfxWaterRtx = true; gfxShadows = true; gfxBloom = true;
						}
						else
						{
							inGfxMenu = false;
						}
					}
					lastUi = 0;
				}
				else if (tp.py >= 180)
				{
					if (dlgTimer > 0.0f) { dlgTimer = 0.0f; }
					else if (tp.px < 67)  paused = !paused;
					else if (tp.px < 129) { dayOnly = !dayOnly; if (dayOnly && (tod < 0.22f || tod > 0.79f)) tod = 0.24f; }
					else if (tp.px < 191) toggleWide = true;
					else if (tp.px < 253) { firstPerson = !firstPerson; camPitch = firstPerson ? 0.05f : 0.45f; }
					else inGfxMenu = true;
					lastUi = 0;
				}
			}
		}

		// Bascule entre 3D stéréoscopique et mode Wide 800x240 (bouton tactile)
		if (toggleWide)
		{
			wideMode = !wideMode;
			C3D_RenderTargetDelete(targetLeft);
			if (targetRight) { C3D_RenderTargetDelete(targetRight); targetRight = NULL; }
			if (wideMode)
			{
				gfxSet3D(false);
				gfxSetWide(true);
				targetLeft = C3D_RenderTargetCreate(240, 800, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
				C3D_RenderTargetSetOutput(targetLeft, GFX_TOP, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);
			}
			else
			{
				gfxSetWide(false);
				gfxSet3D(true);
				targetLeft  = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
				targetRight = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
				C3D_RenderTargetSetOutput(targetLeft,  GFX_TOP, GFX_LEFT,  DISPLAY_TRANSFER_FLAGS);
				C3D_RenderTargetSetOutput(targetRight, GFX_TOP, GFX_RIGHT, DISPLAY_TRANSFER_FLAGS);
			}
		}

		bool satDirty = false;
		if (kHeld & KEY_SELECT)
		{
			// SELECT + D-pad : réglage 3D en direct (Haut/Bas = profondeur, Gauche/Droite = plan écran)
			if (kHeld & KEY_DUP)    stereoIod = fminf(0.30f, stereoIod + 0.06f * dt);
			if (kHeld & KEY_DDOWN)  stereoIod = fmaxf(0.01f, stereoIod - 0.06f * dt);
			if (kHeld & KEY_DRIGHT) stereoScr = fminf(3.00f, stereoScr + 0.80f * dt);
			if (kHeld & KEY_DLEFT)  stereoScr = fmaxf(0.25f, stereoScr - 0.80f * dt);
		}
		else if (kHeld & (KEY_DUP | KEY_DDOWN))
		{
			sat += ((kHeld & KEY_DUP) ? 0.6f : -0.6f) * dt;
			sat = sat < 0.6f ? 0.6f : (sat > 2.2f ? 2.2f : sat);
			satDirty = true;
		}
		float speed = (!(kHeld & KEY_SELECT) && (kHeld & KEY_DRIGHT)) ? 10.0f
		            : ((!(kHeld & KEY_SELECT) && (kHeld & KEY_DLEFT)) ? -10.0f : 1.0f);

		circlePosition cp, cs;
		hidCircleRead(&cp);
		hidCstickRead(&cs);
		float ix = cp.dx / 156.0f, iy = cp.dy / 156.0f;
		if (fabsf(ix) < 0.12f) ix = 0;
		if (fabsf(iy) < 0.12f) iy = 0;

		// Caméra : ABXY (Y/A = gauche/droite, X/B = haut/bas) + C-Stick sur New 3DS
		float csx = cs.dx / 140.0f, csy = cs.dy / 140.0f;
		if (fabsf(csx) < 0.15f) csx = 0;
		if (fabsf(csy) < 0.15f) csy = 0;
		float camTurnX = (((kHeld & KEY_A) ? 1.8f : 0.0f) - ((kHeld & KEY_Y) ? 1.8f : 0.0f)) + csx * 2.2f;
		float camTurnY = (((kHeld & KEY_B) ? 1.5f : 0.0f) - ((kHeld & KEY_X) ? 1.5f : 0.0f)) - csy * 1.8f;

		float slider = wideMode ? 0.0f : osGet3DSliderState();
		float iod = slider * (firstPerson ? (stereoIod * 0.65f) : stereoIod);

		// Choix dynamique du thème musical façon Wind Waker (île principale / îlot / bateau / nuit)
		int curIslet = 0;
		MusicTrack trk;
		if (inBoat)
			trk = TRACK_SEA;
		else if (sunElev < 0.08f)
			trk = TRACK_NIGHT;
		else if (px * px + pz * pz > 4.2f * 4.2f)
		{
			trk = TRACK_ISLET;
			float bestD2 = 1e9f;
			for (int id = 0; id < NB_ISLETS; id++)
			{
				float dx = px - islet_pos[id][0], dz = pz - islet_pos[id][1];
				if (dx * dx + dz * dz < bestD2) { bestD2 = dx * dx + dz * dz; curIslet = id; }
			}
		}
		else
			trk = TRACK_MAIN_ISLAND;
		audioUpdate(trk, curIslet, inBoat, boatSpd);

		C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
			// Après FrameBegin : le GPU a fini la frame précédente, on peut réécrire textures et vertices dynamiques
			if (satDirty) { fillPalTexture(&pal_tex); fillWaterTexture(&water_tex); }
			sceneUpdate(speed);
			gameUpdate(ix, iy, camTurnX, camTurnY, (kHeld & KEY_R) != 0, (kDown & KEY_L) != 0, (kHeld & KEY_L) != 0, (kDown & (KEY_R | KEY_ZL | KEY_ZR)) != 0);

			C3D_RenderTargetClear(targetLeft, C3D_CLEAR_ALL, clearColor, 0);
			C3D_FrameDrawOn(targetLeft);
			sceneRender(-iod);

			if (!wideMode && iod > 0.0f && targetRight)
			{
				C3D_RenderTargetClear(targetRight, C3D_CLEAR_ALL, clearColor, 0);
				C3D_FrameDrawOn(targetRight);
				sceneRender(iod);
			}
		C3D_FrameEnd(0);

		if (now - lastFps >= 1000)
		{
			curFps = frames;
			curCpu = C3D_GetProcessingTime() * 6.0f;
			curGpu = C3D_GetDrawingTime() * 6.0f;
			curCmd = C3D_GetCmdBufUsage() * 100.0f;
			frames = 0;
			lastFps = now;
		}
		if (lastUi == 0 || now - lastUi >= 100)
		{
			float cpos[NB_CRYSTALS * 3];
			bool  cgot[NB_CRYSTALS];
			for (int i = 0; i < NB_CRYSTALS; i++)
			{
				cpos[i * 3 + 0] = crystals[i].x;
				cpos[i * 3 + 1] = crystals[i].z;
				cpos[i * 3 + 2] = crystals[i].nightOnly ? 1.0f : 0.0f;
				cgot[i] = crystals[i].got;
			}
			const char* qhint = lhLit ? "PHARE RALLUME !" :
			                    (crystalsGot >= NB_CRYSTALS ? "VA AU PHARE (NO)" :
			                    (crystalsGot == 0 ? "PARLE AU GARDIEN" : "CHERCHE CRISTAUX"));
			float bDist2 = (px - bossX) * (px - bossX) + (pz - bossZ) * (pz - bossZ);
			int showBossHp = (bossAlive && bDist2 < 4.5f * 4.5f) ? bossHp : 0;
			BottomState bst = {
				px, pz, camYaw, boatX, boatZ,
				inBoat, nearBoat, canLand, nearNpc, nearLh,
				sunElev < 0.08f, paused, dayOnly, wideMode, firstPerson, iod > 0.0f,
				inTitle, lhLit, dlgTimer > 0.0f, inGfxMenu,
				gfxFragLight, gfxPointLights, gfxAO, gfxRimLight,
				gfxWaterRefl, gfxWaterRtx, gfxShadows, gfxBloom,
				dlg1, dlg2, dlg3, qhint,
				tod, sat, playTimer, bestTime,
				crystalsGot, NB_CRYSTALS, playerHp, PLAYER_MAX_HP, showBossHp, bossMaxHp, gameWon,
				curFps, curCpu, curGpu, curCmd,
				cpos, cgot
			};
			bottomDraw(&bst);
			lastUi = now;
		}
	}

	audioExit();
	C3D_RenderTargetDelete(targetLeft);
	if (targetRight) C3D_RenderTargetDelete(targetRight);
	sceneExit();
	C3D_Fini();
	gfxExit();
	romfsExit();
	return 0;
}
