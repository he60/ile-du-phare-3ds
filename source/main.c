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

#define ILE_SEGMENTS 16
#define RINGS        4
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
    return 1.0f * (0.85f + 0.15f * sinf(i * 2.3f));
}

// Hauteur du terrain au point (x,z). R = rayon du bord dans cette direction.
// (1 - t²) fait redescendre le terrain à 0 sur le bord ; le sin*cos ajoute des bosses.
static float hgt(float x, float z, float R)
{
    float t2 = (x * x + z * z) / (R * R);
    if (t2 > 1.0f) t2 = 1.0f;
    return (1.0f - t2) * (0.25f + 0.12f * sinf(3.0f * x) * cosf(2.0f * z));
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
static int uLoc_lightVec, uLoc_lightHalfVec, uLoc_lightClr, uLoc_material;
static C3D_Mtx projection;
static C3D_Mtx material =
{
	{
	{ { 0.0f, 0.45f, 0.30f, 0.25f } }, // Ambient (ordre à l'envers : a, b, g, r)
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

static C3D_Tex sky_tex;

// Couleur du dégradé : t = 0 à l'horizon, t = 1 au zénith
static u32 sky_color(float t)
{
	// 3 couleurs repères : horizon orange, milieu rose, haut bleu nuit
	const float c0[3] = { 240, 150,  90 };
	const float c1[3] = { 200, 110, 130 };
	const float c2[3] = {  40,  40, 100 };
	float c[3];
	for (int k = 0; k < 3; k++)
	{
		if (t < 0.45f) { float s = t / 0.45f;            c[k] = c0[k] + (c1[k] - c0[k]) * s; }
		else           { float s = (t - 0.45f) / 0.55f;  c[k] = c1[k] + (c2[k] - c1[k]) * s; }
	}
	return ((u32)c[0] << 24) | ((u32)c[1] << 16) | ((u32)c[2] << 8) | 0xFF;
}

// Texture 8x64 : une colonne de 64 couleurs, de l'horizon (ligne 0) au zénith (ligne 63)
static bool makeSkyTexture(C3D_Tex* tex)
{
	if (!C3D_TexInit(tex, 8, 64, GPU_RGBA8))
		return false;

	u32* pixels = (u32*)tex->data;
	for (int y = 0; y < 64; y++)
	{
		u32 col = sky_color(y / 63.0f);
		for (int x = 0; x < 8; x++)
		{
			int lx = x & 7, ly = y & 7;   // position dans la tuile 8x8
			int idx = 0;
			for (int b = 0; b < 3; b++)
				idx |= (((lx >> b) & 1) << (2 * b)) | (((ly >> b) & 1) << (2 * b + 1));
			pixels[(y / 8) * 64 + idx] = col;   // une tuile = 64 pixels
		}
	}
	GSPGPU_FlushDataCache(tex->data, tex->size);
	return true;
}

// ---------- Dôme de ciel + soleil ----------
#define DOME_SEG   24
#define DOME_RINGS 8
#define DOME_VERTS (DOME_SEG * DOME_RINGS * 6)
#define DOME_R     100.0f
#define SUN_VERTS  6

static vertex dome[DOME_VERTS];
static vertex sun[SUN_VERTS];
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

	// Soleil : carré face à la caméra, dans la direction (0.45, 0.10, -1)
	float dx = 0.45f, dy = 0.10f, dz = -1.0f;
	float l = sqrtf(dx*dx + dy*dy + dz*dz);
	float R = 90.0f, S = 14.0f;
	float cx = dx/l*R, cy = dy/l*R, cz = dz/l*R;
	const float q[6][4] = { {-1,-1,0,1}, {1,-1,1,1}, {1,1,1,0}, {-1,-1,0,1}, {1,1,1,0}, {-1,1,0,0} };
	for (int i = 0; i < 6; i++)
	{
		sun[i].position[0] = cx + q[i][0] * S;
		sun[i].position[1] = cy + q[i][1] * S;
		sun[i].position[2] = cz;
		sun[i].texcoord[0] = q[i][2];
		sun[i].texcoord[1] = q[i][3];
		sun[i].normal[0] = 0; sun[i].normal[1] = 0; sun[i].normal[2] = 1;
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
			u32 r = 255, g = (u32)(200 + 55 * core), b = (u32)(110 + 140 * core);
			u32 col = (r << 24) | (g << 16) | (b << 8) | (u32)(a * 255);
			int lx = x & 7, ly = y & 7, idx = 0;
			for (int bit = 0; bit < 3; bit++)
				idx |= (((lx >> bit) & 1) << (2 * bit)) | (((ly >> bit) & 1) << (2 * bit + 1));
			pixels[((y / 8) * 4 + (x / 8)) * 64 + idx] = col;
		}
	GSPGPU_FlushDataCache(tex->data, tex->size);
	return true;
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
	uLoc_material     = shaderInstanceGetUniformLocation(program.vertexShader, "material");

	// Configure attributes for use with the vertex shader
	C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
	AttrInfo_Init(attrInfo);
	AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3); // v0=position
	AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2); // v1=texcoord
	AttrInfo_AddLoader(attrInfo, 2, GPU_FLOAT, 3); // v2=normal

	// Compute the projection matrix
	Mtx_PerspTilt(&projection, C3D_AngleFromDegrees(80.0f), C3D_AspectRatioTop, 0.1f, 500.0f, false);

	// Create the VBO (vertex buffer object)
	build_island();
	build_trees();
	build_sky();
	size_t szSky = sizeof(dome) + sizeof(sun);
	vbo_data = linearAlloc(sizeof(ile) + sizeof(tree) + szSky);
	memcpy(vbo_data, ile, sizeof(ile));
	memcpy((char*)vbo_data + sizeof(ile), tree, sizeof(tree));
	memcpy((char*)vbo_data + sizeof(ile) + sizeof(tree), dome, sizeof(dome));
	memcpy((char*)vbo_data + sizeof(ile) + sizeof(tree) + sizeof(dome), sun, sizeof(sun));

	// Configure buffers
	C3D_BufInfo* bufInfo = C3D_GetBufInfo();
	BufInfo_Init(bufInfo);
	BufInfo_Add(bufInfo, vbo_data, sizeof(vertex), 3, 0x210);

		if (!makeTexture(&kitten_tex))
		svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&kitten_tex, GPU_NEAREST, GPU_NEAREST);
	C3D_TexBind(0, &kitten_tex);
		if (!makeSkyTexture(&sky_tex))
		svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&sky_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&sky_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	if (!makeSunTexture(&sun_tex))
		svcBreak(USERBREAK_PANIC);
	C3D_TexSetFilter(&sun_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&sun_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	// Configure the first fragment shading substage to blend the texture color with
	// the vertex color (calculated by the vertex shader using a lighting algorithm)
	// See https://www.opengl.org/sdk/docs/man2/xhtml/glTexEnv.xml for more insight
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
}

static void sceneRender(void)
{
	// --- Ciel : dôme + soleil, sans éclairage, dessinés en premier ---
	{
		C3D_Mtx skyMv;
		Mtx_Identity(&skyMv);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_projection, &projection);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView,  &skyMv);

		C3D_TexEnv* senv = C3D_GetTexEnv(0);
		C3D_TexEnvFunc(senv, C3D_Both, GPU_REPLACE);

		C3D_TexBind(0, &sky_tex);
		C3D_DrawArrays(GPU_TRIANGLES, ILE_VERTS + TREE_VERTS, DOME_VERTS);

		// Soleil : mélange additif
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
		C3D_TexBind(0, &sun_tex);
		C3D_DrawArrays(GPU_TRIANGLES, ILE_VERTS + TREE_VERTS + DOME_VERTS, SUN_VERTS);
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);

		// Réglages normaux pour l'île et les arbres
		C3D_TexBind(0, &kitten_tex);
		C3D_TexEnvFunc(senv, C3D_Both, GPU_MODULATE);
	}
	// Calculate the modelView matrix
	C3D_Mtx modelView;
	Mtx_Identity(&modelView);
	Mtx_Translate(&modelView, 0.0, -0.3, -4.0, true);
Mtx_RotateX(&modelView, 0.5f, true);
Mtx_RotateY(&modelView, angleY, true);

	// Rotate the cube each frame
	angleX += dt * 1.047f;
	angleY += dt * 0.5236f;

	// Update the uniforms
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_projection, &projection);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_modelView,  &modelView);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uLoc_material,   &material);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightVec,     0.6f, -0.5f, -0.6f, 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightHalfVec, 0.3f, -0.2f, -0.9f, 0.0f);
	C3D_FVUnifSet(GPU_VERTEX_SHADER, uLoc_lightClr,     1.0f,  0.6f,  0.3f, 1.0f);

	// Draw the VBO
	C3D_DrawArrays(GPU_TRIANGLES, 0, ILE_VERTS);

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

		// Render the scene
		C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
			C3D_RenderTargetClear(target, C3D_CLEAR_ALL, CLEAR_COLOR, 0);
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


