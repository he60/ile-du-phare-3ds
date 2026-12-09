#include <3ds.h>
#include <citro3d.h>
#include <tex3ds.h>
#include <string.h>
#include "vshader_shbin.h"
#include <stdio.h>

#define CLEAR_COLOR 0xE8925AFF

#define DISPLAY_TRANSFER_FLAGS \
	(GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
	GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
	GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

typedef struct { float position[3]; float texcoord[2]; float normal[3]; } vertex;
#include <math.h>

#define ILE_SEGMENTS 24
#define RINGS        6
#define ILE_VERTS    (ILE_SEGMENTS * 3 * 2 * RINGS)

static vertex ile[ILE_VERTS];

static void set_vertex(vertex* v, float x, float y, float z,
                       float nx, float ny, float nz)
{
    v->position[0] = x;  v->position[1] = y;  v->position[2] = z;

    // Faces vers le haut -> moitié verte (u=0.25), les autres -> moitié roche (u=0.75)
    v->texcoord[0] = (ny > 0.5f) ? 0.125f : 0.75f;
    v->texcoord[1] = 0.5f;

    v->normal[0] = nx;   v->normal[1] = ny;   v->normal[2] = nz;
}

// Rayon du bord à l'angle numéro i (varie un peu pour un contour irrégulier)
static float rayon(int i)
{
    float a = i * 2.0f * M_PI / ILE_SEGMENTS;   // contour irrégulier mais lisse
    return 0.85f + 0.10f * sinf(3.0f * a + 1.0f) + 0.05f * sinf(5.0f * a);
}

// Hauteur du terrain au point (x,z). R = rayon du bord dans cette direction.
// (1 - t²) fait redescendre le terrain à 0 sur le bord ; le sin*cos ajoute des bosses.
static float hgt(float x, float z, float R)
{
    float t2 = (x * x + z * z) / (R * R);
    if (t2 > 1.0f) t2 = 1.0f;
    return (1.0f - t2) * (0.30f + 0.22f * sinf(3.0f * x + 0.5f) * cosf(2.5f * z));
}

// Point du dessus : angle numéro i, anneau numéro k (0 = centre, RINGS = bord)
static void top_vertex(vertex* v, int i, int k)
{
    float a = i * 2.0f * M_PI / ILE_SEGMENTS;
    float R = rayon(i);
    float r = R * (float)k / RINGS;
    float x = cosf(a) * r, z = sinf(a) * r;
    float y = hgt(x, z, R);

    // Normale = pente du terrain, mesurée en comparant les hauteurs voisines
    float e  = 0.02f;
    float dx = (hgt(x + e, z, R) - hgt(x - e, z, R)) / (2.0f * e);
    float dz = (hgt(x, z + e, R) - hgt(x, z - e, R)) / (2.0f * e);
    float len = sqrtf(dx * dx + 1.0f + dz * dz);

    set_vertex(v, x, y, z, -dx / len, 1.0f / len, -dz / len);
}

static void build_island(void)
{
    const float profondeur = -1.2f;  // pointe du rocher
    int n = 0;

    for (int i = 0; i < ILE_SEGMENTS; i++)
    {
        int j = (i + 1) % ILE_SEGMENTS;

        // Centre : un éventail de triangles
        top_vertex(&ile[n++], i, 0);
        top_vertex(&ile[n++], i, 1);
        top_vertex(&ile[n++], j, 1);

        // Anneaux : chaque case = 2 triangles
        for (int k = 1; k < RINGS; k++)
        {
            top_vertex(&ile[n++], i, k);
            top_vertex(&ile[n++], i, k + 1);
            top_vertex(&ile[n++], j, k + 1);

            top_vertex(&ile[n++], i, k);
            top_vertex(&ile[n++], j, k + 1);
            top_vertex(&ile[n++], j, k);
        }

        // Dessous : pointe + 2 points du bord
        vertex a, b;
        top_vertex(&a, i, RINGS);
        top_vertex(&b, j, RINGS);
        float cx = (a.position[0] + b.position[0]) * 0.5f;
        float cz = (a.position[2] + b.position[2]) * 0.5f;
        float len = sqrtf(cx * cx + 0.16f + cz * cz);
        float nx = cx / len, ny = -0.4f / len, nz = cz / len;

        set_vertex(&ile[n++], 0.0f, profondeur, 0.0f, nx, ny, nz);
        set_vertex(&ile[n++], b.position[0], 0.0f, b.position[2], nx, ny, nz);
        set_vertex(&ile[n++], a.position[0], 0.0f, a.position[2], nx, ny, nz);
    }
}
#define TREE_SIDES 6
#define TREE_VERTS (24 + 2 * TREE_SIDES * 3)
#define NB_TREES   5

static vertex tree[TREE_VERTS];

static const float tree_pos[NB_TREES][2] =
{
    { 0.35f, 0.20f }, { -0.40f, 0.30f }, { 0.10f, -0.50f },
    { -0.25f, -0.35f }, { 0.50f, -0.20f },
};

static void tv(vertex* v, float x, float y, float z,
               float nx, float ny, float nz, float u)
{
    v->position[0] = x;  v->position[1] = y;  v->position[2] = z;
    v->texcoord[0] = u;  v->texcoord[1] = 0.5f;
    v->normal[0] = nx;   v->normal[1] = ny;   v->normal[2] = nz;
}

// Tronc : prisme à 4 côtés (marron)
static int add_trunk(int n)
{
    const float r = 0.035f, h = 0.12f;
    for (int i = 0; i < 4; i++)
    {
        float a0 = i * M_PI / 2.0f, a1 = (i + 1) * M_PI / 2.0f;
        float am = (a0 + a1) * 0.5f;
        float nx = cosf(am), nz = sinf(am);
        float x0 = cosf(a0) * r, z0 = sinf(a0) * r;
        float x1 = cosf(a1) * r, z1 = sinf(a1) * r;
        tv(&tree[n++], x0, 0, z0, nx, 0, nz, 0.75f);
        tv(&tree[n++], x1, 0, z1, nx, 0, nz, 0.75f);
        tv(&tree[n++], x1, h, z1, nx, 0, nz, 0.75f);
        tv(&tree[n++], x0, 0, z0, nx, 0, nz, 0.75f);
        tv(&tree[n++], x1, h, z1, nx, 0, nz, 0.75f);
        tv(&tree[n++], x0, h, z0, nx, 0, nz, 0.75f);
    }
    return n;
}

// Cône de feuillage (vert foncé)
static int add_cone(int n, float r, float y0, float y1)
{
    float H = y1 - y0;
    float len = sqrtf(H * H + r * r);
    for (int i = 0; i < TREE_SIDES; i++)
    {
        float a0 = i * 2.0f * M_PI / TREE_SIDES;
        float a1 = (i + 1) * 2.0f * M_PI / TREE_SIDES;
        float am = (a0 + a1) * 0.5f;
        float nx = cosf(am) * H / len, ny = r / len, nz = sinf(am) * H / len;
        tv(&tree[n++], cosf(a0) * r, y0, sinf(a0) * r, nx, ny, nz, 0.375f);
        tv(&tree[n++], cosf(a1) * r, y0, sinf(a1) * r, nx, ny, nz, 0.375f);
        tv(&tree[n++], 0.0f,         y1, 0.0f,         nx, ny, nz, 0.375f);
    }
    return n;
}

static void build_trees(void)
{
    int n = add_trunk(0);
    n = add_cone(n, 0.15f, 0.08f, 0.30f);
    n = add_cone(n, 0.11f, 0.22f, 0.45f);
}

// Hauteur du sol de l'île au point (x,z), pour poser les arbres dessus
static float ground(float x, float z)
{
    float a = atan2f(z, x);
    if (a < 0) a += 2.0f * M_PI;
    float f = a * ILE_SEGMENTS / (2.0f * M_PI);
    int i = (int)f;
    float t = f - i;
    float R = rayon(i % ILE_SEGMENTS) * (1.0f - t) + rayon((i + 1) % ILE_SEGMENTS) * t;
    return hgt(x, z, R);
}

static DVLB_s* vshader_dvlb;
static shaderProgram_s program;
static int uLoc_projection, uLoc_modelView;
static int uLoc_lightVec, uLoc_lightHalfVec, uLoc_lightClr, uLoc_ambClr, uLoc_material;
static C3D_Mtx projection;
static C3D_Mtx material =
{
	{
	{ { 0.0f, 1.0f, 1.0f, 1.0f } },    // Ambient (la couleur vient de ambClr)
	{ { 0.0f, 0.90f, 0.90f, 0.90f } }, // Diffuse
	{ { 0.0f, 0.05f, 0.05f, 0.05f } }, // Specular (quasi nul : herbe et roche ne brillent pas)
	{ { 1.0f, 0.0f, 0.0f, 0.0f } },   // Emission
	}
};

static void* vbo_data;
static C3D_Tex kitten_tex;
static float angleX = 0.0, angleY = 0.0;
static float dt = 1.0f / 60.0f;   // durée de la dernière frame (secondes)

// Texture 8x8 : gauche = herbe, droite = roche
static bool makeTexture(C3D_Tex* tex)
{
	if (!C3D_TexInit(tex, 8, 8, GPU_RGBA8))
		return false;

	u32* pixels = (u32*)tex->data;
	for (int y = 0; y < 8; y++)
	{
		for (int x = 0; x < 8; x++)
		{
			// Le GPU range les pixels en "Z-order" : on entrelace les bits de x et y
			int idx = 0;
			for (int b = 0; b < 3; b++)
				idx |= (((x >> b) & 1) << (2 * b)) | (((y >> b) & 1) << (2 * b + 1));

			// Format 0xRRGGBBAA
			pixels[idx] = (x < 2) ? 0x5AA83CFF    // vert herbe
			            : (x < 4) ? 0x2E7A3AFF    // vert foncé (feuillage)
			                      : 0x6B5A4AFF;   // marron roche / tronc
		}
	}
	GSPGPU_FlushDataCache(tex->data, tex->size);
	return true;
}

// ---------- Ciel : palette dépendant de l'heure ----------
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

static float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

static void sample_sky(float tod)
{
	int i = 0;
	while (i < NB_KEYS - 2 && tod >= sky_keys[i + 1].t) i++;
	float s = (tod - sky_keys[i].t) / (sky_keys[i + 1].t - sky_keys[i].t);
	s = clamp01(s);
	s = s * s * (3.0f - 2.0f * s);   // smoothstep
	for (int k = 0; k < 15; k++)
		cur[k] = sky_keys[i].c[k] + (sky_keys[i + 1].c[k] - sky_keys[i].c[k]) * s;
	clearColor = ((u32)cur[0] << 24) | ((u32)cur[1] << 16) | ((u32)cur[2] << 8) | 0xFF;
}

// Couleur du dégradé : t = 0 à l'horizon, t = 1 au zénith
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

static u8 morton8[64];   // index Z-order d'un pixel (x,y) dans une tuile 8x8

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
#define DOME_SEG   24
#define DOME_RINGS 8
#define DOME_VERTS (DOME_SEG * DOME_RINGS * 6)
#define DOME_R     100.0f
#define SUN_VERTS  6
#define NB_STARS   140
#define STAR_VERTS (NB_STARS * 6)

static vertex dome[DOME_VERTS];
static vertex sun[SUN_VERTS];      // carré centré sur l'origine, déplacé par une matrice
static vertex stars[STAR_VERTS];
static vertex shq[6];              // carré horizontal (plan XZ) pour les ombres des arbres
static C3D_Tex sun_tex;

// Point du dôme : angle i, anneau k (0 = un peu sous l'horizon, DOME_RINGS = zénith)
static void dome_vertex(vertex* v, int i, int k)
{
	const float lat0 = -0.15f, lat1 = 1.5707963f;   // radians
	float lat = lat0 + (lat1 - lat0) * (float)k / DOME_RINGS;
	float a = i * 2.0f * M_PI / DOME_SEG;
	float x = cosf(lat) * cosf(a), y = sinf(lat), z = cosf(lat) * sinf(a);
	float e = y > 0 ? y : 0;
	v->position[0] = x * DOME_R; v->position[1] = y * DOME_R; v->position[2] = z * DOME_R;
	v->texcoord[0] = 0.5f;
	v->texcoord[1] = 1.0f - powf(e, 0.55f);   // v=1 : horizon, v=0 : zénith (texture à l'envers)
	v->normal[0] = -x; v->normal[1] = -y; v->normal[2] = -z;
}

static u32 rng_state = 12345;
static float frand(void)
{
	rng_state = rng_state * 1664525u + 1013904223u;
	return (rng_state >> 8) / 16777216.0f;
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

	// Soleil / lune : carré centré sur l'origine (u,v de 0 à 1)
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

	// Carré d'ombre : plan XZ, de -1 à 1
	for (int i = 0; i < 6; i++)
	{
		shq[i].position[0] = q[i][0];
		shq[i].position[1] = 0.0f;
		shq[i].position[2] = q[i][1];
		shq[i].texcoord[0] = q[i][2];
		shq[i].texcoord[1] = q[i][3];
		shq[i].normal[0] = 0; shq[i].normal[1] = 1; shq[i].normal[2] = 0;
	}

	// Étoiles : petits carrés sur le dôme, au-dessus de l'horizon
	n = 0;
	for (int s = 0; s < NB_STARS; s++)
	{
		float a = frand() * 2.0f * M_PI;
		float y = 0.04f + 0.96f * frand();
		float r = sqrtf(1.0f - y * y);
		float dx = r * cosf(a), dy = y, dz = r * sinf(a);
		// base du plan perpendiculaire à la direction
		float rx = -dz, rz = dx;                 // right = cross(up, d), normalisé
		float rl = sqrtf(rx * rx + rz * rz);
		rx /= rl; rz /= rl;
		float ux = dy * rz, uy = dz * rx - dx * rz, uz = -dy * rx;   // up2 = cross(d, right)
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

// Texture 32x32 : disque lumineux avec halo (alpha qui décroît du centre vers le bord)
static bool makeSunTexture(C3D_Tex* tex)
{
	if (!C3D_TexInit(tex, 32, 32, GPU_RGBA8))
		return false;
	u32* pixels = (u32*)tex->data;
	for (int y = 0; y < 32; y++)
		for (int x = 0; x < 32; x++)
		{
			float dx = (x - 15.5f) / 16.0f, dy = (y - 15.5f) / 16.0f;
			float d = sqrtf(dx*dx + dy*dy);
			float core = d < 0.30f ? 1.0f : 0.0f;
			float halo = d < 1.0f ? (1.0f - d) * (1.0f - d) * 0.7f : 0.0f;
			float a = core > halo ? core : halo;
			u32 col = (255u << 24) | (255u << 16) | (255u << 8) | (u32)(a * 255);   // blanc : la couleur vient du TexEnv
			pixels[((y / 8) * 4 + (x / 8)) * 64 + morton8[(y & 7) * 8 + (x & 7)]] = col;
		}
	GSPGPU_FlushDataCache(tex->data, tex->size);
	return true;
}

// ---------- Temps ----------
#define DAY_LENGTH 120.0f      // secondes pour un jour complet
static float tod = 0.75f;      // heure du jour (0..1), on démarre au coucher du soleil
static bool  paused = false;
static float sunElev = 0.0f;   // hauteur du soleil, -1..1
static float sunPos[3], moonPos[3];   // positions (vue) du soleil et de la lune
static float starYaw = 0.0f;


static u32 abgr(float r, float g, float b, float a)
{
	return ((u32)(clamp01(a) * 255) << 24) | ((u32)(clamp01(b) * 255) << 16) |
	       ((u32)(clamp01(g) * 255) << 8)  |  (u32)(clamp01(r) * 255);
}

static void normalize3(float* v)
{
	float l = sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
	v[0] /= l; v[1] /= l; v[2] /= l;
}

// Met à jour palette, positions du soleil/lune, texture du ciel
static void sceneUpdate(float speed)
{
	if (!paused)
	{
		tod += dt * speed / DAY_LENGTH;
		tod -= floorf(tod);
	}
	sample_sky(tod);
	updateSkyTexture(&sky_tex);

	float phi = 2.0f * M_PI * (tod - 0.25f);
	float c = cosf(phi), s = sinf(phi);
	sunElev = s;
	const float R = 90.0f;
	// projection sur le plan z = -R, pour que le disque garde une taille constante
	sunPos[0]  =  c * 0.8f / 0.8f * R;  sunPos[1]  =  s * 0.6f / 0.8f * R;  sunPos[2]  = -R;
	moonPos[0] = -c * 0.8f / 0.8f * R;  moonPos[1] = -s * 0.6f / 0.8f * R;  moonPos[2] = -R;
	starYaw = tod * 2.0f * M_PI * 0.5f;
}

static void sceneInit(void)
{
	// Load the vertex shader, create a shader program and bind it
	vshader_dvlb = DVLB_ParseFile((u32*)vshader_shbin, vshader_shbin_size);
	shaderProgramInit(&program);
	shaderProgramSetVsh(&program, &vshader_dvlb->DVLE[0]);
	C3D_BindProgram(&program);

	// Get the location of the uniforms
	uLoc_projection   = shaderInstanceGetUniformLocation(program.vertexShader, "projection");
	uLoc_modelView    = shaderInstanceGetUniformLocation(program.vertexShader, "modelView");
	uLoc_lightVec     = shaderInstanceGetUniformLocation(program.vertexShader, "lightVec");
	uLoc_lightHalfVec = shaderInstanceGetUniformLocation(program.vertexShader, "lightHalfVec");
	uLoc_lightClr     = shaderInstanceGetUniformLocation(program.vertexShader, "lightClr");
	uLoc_ambClr       = shaderInstanceGetUniformLocation(program.vertexShader, "ambClr");
	uLoc_material     = shaderInstanceGetUniformLocation(program.vertexShader, "material");

	// Configure attributes for use with the vertex shader
	C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
	AttrInfo_Init(attrInfo);
	AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3); // v0=position
	AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2); // v1=texcoord
	AttrInfo_AddLoader(attrInfo, 2, GPU_FLOAT, 3); // v2=normal

	// Compute the projection matrix
	Mtx_PerspTilt(&projection, C3D_AngleFromDegrees(80.0f), C3D_AspectRatioTop, 0.1f, 500.0f, false);

	// Create the VBO : île | arbres | dôme | soleil/lune | étoiles
	build_island();
	build_trees();
	build_sky();
	size_t szTotal = sizeof(ile) + sizeof(tree) + sizeof(dome) + sizeof(sun) + sizeof(stars) + sizeof(shq);
	vbo_data = linearAlloc(szTotal);
	char* p = (char*)vbo_data;
	memcpy(p, ile, sizeof(ile));     p += sizeof(ile);
	memcpy(p, tree, sizeof(tree));   p += sizeof(tree);
	memcpy(p, dome, sizeof(dome));   p += sizeof(dome);
	memcpy(p, sun, sizeof(sun));     p += sizeof(sun);
	memcpy(p, stars, sizeof(stars)); p += sizeof(stars);
	memcpy(p, shq, sizeof(shq));

	// Configure buffers
	C3D_BufInfo* bufInfo = C3D_GetBufInfo();
	BufInfo_Init(bufInfo);
	BufInfo_Add(bufInfo, vbo_data, sizeof(vertex), 3, 0x210);

	initMorton();
	if (!makeTexture(&kitten_tex))
		svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&kitten_tex, GPU_NEAREST, GPU_NEAREST);
	C3D_TexBind(0, &kitten_tex);

	sample_sky(tod);
	if (!makeSkyTexture(&sky_tex))
		svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&sky_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&sky_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	if (!makeSunTexture(&sun_tex))
		svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&sun_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&sun_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	// First fragment shading substage: texture color * vertex color (lighting)
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
}

// Dessine un disque (soleil / lune) à la position pos, avec une teinte et une échelle
static void drawGlow(const float* pos, float scale, u32 tint, int firstVert, int count)
{
	C3D_Mtx m;
	Mtx_Identity(&m);
	Mtx_Translate(&m, pos[0], pos[1], pos[2], true);
	Mtx_Scale(&m, scale, scale, 1.0f);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &m);
	C3D_TexEnvColor(C3D_GetTexEnv(0), tint);
	C3D_DrawArrays(GPU_TRIANGLES, firstVert, count);
}

static void sceneRender(void)
{
	const int FIRST_DOME = ILE_VERTS + TREE_VERTS;
	const int FIRST_SUN  = FIRST_DOME + DOME_VERTS;
	const int FIRST_STAR = FIRST_SUN + SUN_VERTS;
	const int FIRST_SHADOW = FIRST_STAR + STAR_VERTS;

	// --- Ciel : dessiné en premier, sans éclairage ---
	{
		C3D_Mtx skyMv;
		Mtx_Identity(&skyMv);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_projection, &projection);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView,  &skyMv);

		C3D_TexEnv* senv = C3D_GetTexEnv(0);
		C3D_TexEnvSrc(senv, C3D_Both, GPU_TEXTURE0, 0, 0);
		C3D_TexEnvFunc(senv, C3D_Both, GPU_REPLACE);
		C3D_TexBind(0, &sky_tex);
		C3D_DrawArrays(GPU_TRIANGLES, FIRST_DOME, DOME_VERTS);

		// Étoiles, soleil, lune : mélange additif, sans test de profondeur,
		// couleur = texture blanche * constante du TexEnv
		C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
		C3D_TexEnvSrc(senv, C3D_Both, GPU_TEXTURE0, GPU_CONSTANT, 0);
		C3D_TexEnvFunc(senv, C3D_Both, GPU_MODULATE);
		C3D_TexBind(0, &sun_tex);

		float night = clamp01(-sunElev * 4.0f);
		if (night > 0.0f)
		{
			C3D_Mtx st;
			Mtx_Identity(&st);
			Mtx_RotateY(&st, starYaw, true);
			C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &st);
			C3D_TexEnvColor(senv, abgr(0.9f, 0.95f, 1.0f, night));
			C3D_DrawArrays(GPU_TRIANGLES, FIRST_STAR, STAR_VERTS);
		}

		float sunFade = clamp01((sunElev + 0.15f) * 8.0f);
		if (sunFade > 0.0f)
		{
			float e = clamp01(sunElev * 3.0f);   // 0 = horizon (orange, gros), 1 = haut (jaune)
			drawGlow(sunPos, 1.0f + 0.5f * (1.0f - e),
			         abgr(1.0f, 0.45f + 0.5f * e, 0.2f + 0.65f * e, sunFade), FIRST_SUN, SUN_VERTS);
		}

		float moonElev = -sunElev;
		float moonFade = clamp01((moonElev + 0.15f) * 8.0f);
		if (moonFade > 0.0f)
			drawGlow(moonPos, 0.7f, abgr(0.75f, 0.82f, 1.0f, moonFade), FIRST_SUN, SUN_VERTS);

		// Réglages normaux pour l'île et les arbres
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
		C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
		C3D_TexBind(0, &kitten_tex);
		C3D_TexEnvSrc(senv, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
		C3D_TexEnvFunc(senv, C3D_Both, GPU_MODULATE);
	}

	// Calculate the modelView matrix
	C3D_Mtx modelView;
	Mtx_Identity(&modelView);
	Mtx_Translate(&modelView, 0.0, -0.3, -4.0, true);
	Mtx_RotateX(&modelView, 0.5f, true);
	Mtx_RotateY(&modelView, angleY, true);

	angleX += dt * 1.047f;
	angleY += dt * 0.5236f;

	// Lumière : mélange soleil / lune, direction VERS la source (repère vue).
	// On la ramène un peu vers la caméra (z > 0) pour que la face visible de l'île soit éclairée.
	float phi = 2.0f * M_PI * (tod - 0.25f);
	float ws = clamp01((sunElev + 0.12f) / 0.24f);
	ws = ws * ws * (3.0f - 2.0f * ws);      // bascule rapide soleil -> lune autour de l'horizon
	float wm = 1.0f - ws;
	float L[3] = {
		ws * 0.8f * cosf(phi) + wm * -0.8f * cosf(phi),
		ws * sunElev          + wm * -sunElev,
		0.45f
	};
	if (L[1] < 0.30f) L[1] = 0.30f;   // la lumière vient toujours un peu d'en haut (jamais de face pile)
	normalize3(L);
	float H[3] = { L[0], L[1], L[2] + 1.0f };   // vecteur "half" = L + V (V = vers la caméra)
	normalize3(H);

	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_projection, &projection);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView,  &modelView);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_material,   &material);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightVec,     -L[0], -L[1], -L[2], 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightHalfVec, -H[0], -H[1], -H[2], 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightClr,     cur[12], cur[13], cur[14], 1.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_ambClr,       fmaxf(cur[9], 0.14f), fmaxf(cur[10], 0.14f), fmaxf(cur[11], 0.18f), 1.0f);

	// Draw the island
	C3D_DrawArrays(GPU_TRIANGLES, 0, ILE_VERTS);

	// Direction de la lumière dans le repère de l'île (inverse de la rotation = transposée)
	C3D_Mtx rot;
	Mtx_Identity(&rot);
	Mtx_RotateX(&rot, 0.5f, true);
	Mtx_RotateY(&rot, angleY, true);
	float Lm[3] = {
		rot.r[0].x * L[0] + rot.r[1].x * L[1] + rot.r[2].x * L[2],
		rot.r[0].y * L[0] + rot.r[1].y * L[1] + rot.r[2].y * L[2],
		rot.r[0].z * L[0] + rot.r[1].z * L[1] + rot.r[2].z * L[2],
	};
	// Ombre portée au sol : opposée à la lumière, longueur = hauteur d'arbre * tan(angle)
	float sdx = -Lm[0], sdz = -Lm[2];
	float sl = sqrtf(sdx * sdx + sdz * sdz);
	float shLen = 0.38f * sl / (Lm[1] > 0.15f ? Lm[1] : 0.15f);
	if (shLen > 0.7f) shLen = 0.7f;
	if (sl > 0.0001f) { sdx /= sl; sdz /= sl; }
	float bright = fmaxf(cur[12], fmaxf(cur[13], cur[14]));

	// Ombres des arbres : disques flous noirs étirés, mélangés, sans écriture de profondeur
	{
		C3D_TexEnv* henv = C3D_GetTexEnv(0);
		C3D_TexEnvSrc(henv, C3D_Both, GPU_TEXTURE0, GPU_CONSTANT, 0);
		C3D_TexEnvColor(henv, abgr(0.0f, 0.0f, 0.0f, 0.55f * clamp01(bright * 1.2f)));
		C3D_TexBind(0, &sun_tex);
		C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);
		for (int t = 0; t < NB_TREES; t++)
		{
			float x = tree_pos[t][0], z = tree_pos[t][1];
			float cx = x + sdx * shLen * 0.5f, cz = z + sdz * shLen * 0.5f;
			C3D_Mtx sm;
			Mtx_Copy(&sm, &modelView);
			Mtx_Translate(&sm, cx, ground(cx, cz) + 0.03f, cz, true);
			Mtx_RotateY(&sm, atan2f(-sdz, sdx), true);
			Mtx_Scale(&sm, (shLen * 0.5f + 0.10f) * 1.7f, 1.0f, 0.20f);
			C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &sm);
			C3D_DrawArrays(GPU_TRIANGLES, FIRST_SHADOW, 6);
		}
		C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
		C3D_TexBind(0, &kitten_tex);
		C3D_TexEnvSrc(henv, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	}

	// Arbres : un dessin par arbre, avec un léger balancement
	for (int t = 0; t < NB_TREES; t++)
	{
		float x = tree_pos[t][0], z = tree_pos[t][1];
		C3D_Mtx tm;
		Mtx_Copy(&tm, &modelView);
		Mtx_Translate(&tm, x, ground(x, z) - 0.02f, z, true);
		Mtx_RotateZ(&tm, 0.06f * sinf(angleX * 4.0f + x * 5.0f), true);
		Mtx_RotateX(&tm, 0.04f * sinf(angleX * 3.0f + z * 5.0f), true);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView, &tm);
		C3D_DrawArrays(GPU_TRIANGLES, ILE_VERTS, TREE_VERTS);
	}
}


static void sceneExit(void)
{
	// Free the texture
	C3D_TexDelete(&kitten_tex);
	C3D_TexDelete(&sky_tex);C3D_TexDelete(&sun_tex);

	// Free the VBO
	linearFree(vbo_data);

	// Free the shader program
	shaderProgramFree(&program);
	DVLB_Free(vshader_dvlb);
}

int main()
{
	// Initialize graphics
	osSetSpeedupEnable(true);   // New 3DS : CPU 804 MHz + cache L2 (sans effet sur Old 3DS)
	gfxInitDefault();
	C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);

	// Initialize the render target
	C3D_RenderTarget* target = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
	C3D_RenderTargetSetOutput(target, GFX_TOP, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);

	// Initialize the scene
	sceneInit();
C3D_CullFace(GPU_CULL_NONE);
PrintConsole bottomScreen;
consoleInit(GFX_BOTTOM, &bottomScreen);

	// Main loop
	while (aptMainLoop())
	{
		u64 now = osGetTime();
		static u64 last = 0, lastPrint = 0; static int frames = 0;
		if (last) { dt = (now - last) / 1000.0f; if (dt > 0.1f) dt = 0.1f; }
		last = now; frames++;
		hidScanInput();

		// Respond to user input
		u32 kDown = hidKeysDown();
		if (kDown & KEY_START)
			break; // break in order to return to hbmenu
		if (kDown & KEY_A)
			paused = !paused;
		float speed = (hidKeysHeld() & KEY_R) ? 10.0f : ((hidKeysHeld() & KEY_L) ? -10.0f : 1.0f);

		// Render the scene
		C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
			sceneUpdate(speed);   // après FrameBegin : le GPU a fini la frame précédente, on peut réécrire la texture du ciel
			C3D_RenderTargetClear(target, C3D_CLEAR_ALL, clearColor, 0);
			C3D_FrameDrawOn(target);
			sceneRender();
		C3D_FrameEnd(0);
		if (now - lastPrint >= 1000)
		{
			consoleSelect(&bottomScreen);
			printf("\x1b[1;1HFPS:    %d\x1b[K", frames);
			printf("\x1b[2;1HCPU:    %6.2f%%\x1b[K", C3D_GetProcessingTime() * 6.0f);
			printf("\x1b[3;1HGPU:    %6.2f%%\x1b[K", C3D_GetDrawingTime() * 6.0f);
			printf("\x1b[4;1HCmdBuf: %6.2f%%\x1b[K", C3D_GetCmdBufUsage() * 100.0f);
			printf("\x1b[6;1HHeure:  %02d:%02d%s\x1b[K", (int)(tod * 24.0f), (int)(tod * 1440.0f) % 60, paused ? " (pause)" : "");
			printf("\x1b[8;1HA: pause   R: x10   L: retour   START: quitter");
			frames = 0; lastPrint = now;
		}
	}

	// Deinitialize the scene
	sceneExit();

	// Deinitialize graphics
	C3D_Fini();
	gfxExit();
	return 0;
}





