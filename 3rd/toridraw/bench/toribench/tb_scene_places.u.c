/*
 * Scenes after real places, made from code like the others: no game files, no
 * captured geometry.
 *
 * What was measured in the game, at 765x503 and its own projection scale, is
 * how much there is to draw, and these are held near it: models that survive
 * the cull, triangles that face the camera, and which share is textured,
 * translucent or flat. The README has the figures. A world of 52 tiles is what
 * the client's draw distance leaves of a map.
 */

#define PLACE_TILES 52
/** The client's scale for a viewport 503 high. */
#define PLACE_SCALE 771
/** The client clears to nearly black; the game has no sky. */
#define PLACE_VOID 0x101216

/* ---- Land -------------------------------------------------------------- */

struct TbSoil
{
    int hue;
    int saturation;
    int light;
    /** -1 for none. */
    int texture;
    /** Lies level at its corners' height, and the land slopes down to it. */
    bool water;
};

/*
 * The ground is drawn as the game draws it.
 *
 * UNDERLAY: each tile has a tint, and what is drawn is the average of the tints
 * around it, so grass turns to earth over several tiles. Light belongs to the
 * corners, so it runs on across tiles.
 *
 * OVERLAY: paths, paving and water have an edge. It is the line where `field`,
 * given at the corners, passes zero; a tile it crosses is cut along it, and both
 * neighbours find the same crossing on the side they share.
 *
 * Built last, when everything that shades it is standing.
 */
struct TbLand
{
    struct TbSoil tint[PLACE_TILES][PLACE_TILES];
    /** 0 for the underlay, else a soil with square edges. */
    uint8_t base[PLACE_TILES][PLACE_TILES];
    uint8_t over[PLACE_TILES][PLACE_TILES];
    float field[PLACE_TILES + 1][PLACE_TILES + 1];
    float shade[PLACE_TILES + 1][PLACE_TILES + 1];
    const struct TbSoil* soil;
    /** Bare rock, where the underlay is steep. */
    struct TbSoil rock;
};

static float
land_hash(int x, int z, int seed)
{
    uint32_t q = (uint32_t)x * 73856093u ^ (uint32_t)z * 19349663u ^ (uint32_t)seed * 83492791u;
    q ^= q >> 13;
    q *= 0x5bd1e995u;
    q ^= q >> 15;
    return (float)(q & 0xFFFF) / 65535.0f;
}

/** Smooth noise, -1..1, with features about `size` tiles across. */
static float
land_noise(float x, float z, float size, int seed)
{
    float const px = x / size + 64, pz = z / size + 64;
    int const ix = (int)px, iz = (int)pz;
    float fx = px - (float)ix, fz = pz - (float)iz;
    fx = fx * fx * (3 - 2 * fx);
    fz = fz * fz * (3 - 2 * fz);
    {
        float const a = land_hash(ix, iz, seed), c = land_hash(ix + 1, iz, seed);
        float const d = land_hash(ix, iz + 1, seed), e = land_hash(ix + 1, iz + 1, seed);
        float const south = a + (c - a) * fx, north = d + (e - d) * fx;
        return 2 * (south + (north - south) * fz) - 1;
    }
}

/** How far a point is from a line of points. */
static float
land_distance(float x, float z, const float (*line)[2], int count)
{
    float nearest = 1e9f;
    for( int i = 0; i + 1 < count; i++ )
    {
        float const ax = line[i][0], az = line[i][1];
        float const bx = line[i + 1][0] - ax, bz = line[i + 1][1] - az;
        float t = ((x - ax) * bx + (z - az) * bz) / (bx * bx + bz * bz);
        float dx, dz, d;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        dx = x - ax - t * bx;
        dz = z - az - t * bz;
        d = sqrtf(dx * dx + dz * dz);
        nearest = d < nearest ? d : nearest;
    }
    return nearest;
}

/** How far inside a rectangle with round corners. */
static float
land_inside(float x, float z, float x0, float z0, float x1, float z1, float round)
{
    float const dx = fabsf(x - (x0 + x1) / 2) - (x1 - x0) / 2 + round;
    float const dz = fabsf(z - (z0 + z1) / 2) - (z1 - z0) / 2 + round;
    float const ox = dx > 0 ? dx : 0, oz = dz > 0 ? dz : 0;
    float const in = dx > dz ? dx : dz;
    return round - sqrtf(ox * ox + oz * oz) - (in < 0 ? in : 0);
}

static void
land_shade(struct TbLand* land, float x, float z, float radius, float amount)
{
    for( int i = 0; i <= PLACE_TILES; i++ )
        for( int k = 0; k <= PLACE_TILES; k++ )
        {
            float const dx = (float)i - x, dz = (float)k - z;
            float const near = 1 - sqrtf(dx * dx + dz * dz) / radius;
            if( near > 0 )
                land->shade[i][k] += amount * near;
        }
}

static struct TbLand*
land_new(struct TbBuilder* b, const struct TbSoil* soil, struct TbSoil rock)
{
    struct TbLand* const land = calloc(1, sizeof(*land));
    assert(land);
    b->scene->tiles = PLACE_TILES;
    b->scene->projection_scale = PLACE_SCALE;
    b->scene->background = PLACE_VOID;
    land->soil = soil;
    land->rock = rock;
    for( int x = 0; x <= PLACE_TILES; x++ )
        for( int z = 0; z <= PLACE_TILES; z++ )
            land->field[x][z] = -9;
    return land;
}

/** Earth and grass in drifts: `a` with patches of `c`. */
static void
land_tint(struct TbLand* land, struct TbSoil a, struct TbSoil c, float size, float bias, int seed)
{
    for( int x = 0; x < PLACE_TILES; x++ )
        for( int z = 0; z < PLACE_TILES; z++ )
        {
            float const v = land_noise((float)x, (float)z, size, seed) +
                            0.5f * land_noise((float)x, (float)z, size * 0.4f, seed + 1);
            land->tint[x][z] = v > bias ? c : a;
            land->tint[x][z].light += (int)(3 * land_noise((float)x, (float)z, 3, seed + 2));
        }
}

struct TbCorner
{
    int vertex;
    float light;
};

static void
land_face(
    struct TbBuilder* b, const struct TbCorner* c, int i, int j, int k, int hue, uint8_t* mark,
    uint8_t is)
{
    (void)b;
    if( c[i].vertex == c[j].vertex || c[j].vertex == c[k].vertex || c[i].vertex == c[k].vertex )
        return;
    mark[0]++;
    mark[mark[0]] = is;
    tb_face(b->mesh, c[i].vertex, c[j].vertex, c[k].vertex, hue, 40);
}

static void
land_tile(
    struct TbBuilder* b, const struct TbLand* land, int x, int z, const struct TbSoil* under,
    float (*light)[PLACE_TILES + 1], float (*gain)[PLACE_TILES + 1])
{
    static const int dx[4] = { 0, 1, 1, 0 }, dz[4] = { 1, 1, 0, 0 };
    struct TbSoil const ground = land->base[x][z] ? land->soil[land->base[x][z]] : *under;
    const struct TbSoil* const over = &land->soil[land->over[x][z]];
    int const base = b->height[x][z];
    float high[4], field[4], glow[4], vertex_light[32];
    bool in[4];
    int inside = 0, faces = 0, level = 0;
    struct TbCorner poly[2][8];
    int count[2] = { 0, 0 };
    struct ToriDraw_Model* m;
    struct TbItem* item;
    uint8_t face_soil[16];
    bool saddle;
    int vertices = 0;

    for( int i = 0; i < 4; i++ )
    {
        int const cx = x + dx[i], cz = z + dz[i];
        high[i] = (float)(b->height[cx][cz] - base);
        field[i] = land->field[cx][cz];
        in[i] = field[i] > 0;
        inside += in[i];
        level += in[i] ? (int)high[i] : 0;
        glow[i] = gain[cx][cz];
    }
    level = inside ? level / inside : 0;
    saddle = inside == 2 && in[0] == in[2];

#define LAND_VERTEX(px, py, pz, l)                                                                 \
    (vertex_light[vertices] = (l), vertices++,                                                     \
     tb_vertex(b->mesh, ((px) - 0.5f) * TILE, (py), ((pz) - 0.5f) * TILE))
    for( int i = 0; i < 4; i++ )
    {
        int const next = (i + 1) & 3, side = in[i];
        struct TbCorner at;
        at.light = glow[i];
        at.vertex = LAND_VERTEX((float)dx[i], high[i], (float)dz[i], glow[i]);
        poly[side][count[side]++] = at;
        if( in[i] != in[next] )
        {
            float t = field[i] / (field[i] - field[next]);
            float y;
            struct TbCorner cut;
            t = t < 0.1f ? 0.1f : t > 0.9f ? 0.9f : t;
            y = over->water ? (in[i] ? high[i] : high[next]) : high[i] + (high[next] - high[i]) * t;
            cut.light = glow[i] + (glow[next] - glow[i]) * t;
            cut.vertex = LAND_VERTEX(
                (float)dx[i] + (float)(dx[next] - dx[i]) * t, y,
                (float)dz[i] + (float)(dz[next] - dz[i]) * t, cut.light);
            poly[0][count[0]++] = cut;
            poly[1][count[1]++] = cut;
        }
    }
    face_soil[0] = 0;
    for( int side = 0; side < 2; side++ )
    {
        const struct TbSoil* const s = side ? over : &ground;
        const struct TbCorner* const c = poly[side];
        int const hue = TB_HUE(s->hue, s->saturation), n = count[side];
        if( n < 3 )
            continue;
        tb_mesh_texture(b->mesh, s->texture);
        if( s->texture >= 0 )
        {
            float y[4];
            int frame[3];
            static const int of[3] = { 0, 1, 3 };
            for( int i = 0; i < 4; i++ )
                y[i] = side && over->water && !in[i] ? (float)level : high[i];
            for( int i = 0; i < 3; i++ )
                frame[i] = LAND_VERTEX((float)dx[of[i]], y[of[i]], (float)dz[of[i]], 1);
            tb_mesh_frame(b->mesh, frame[0], frame[1], frame[2]);
        }
        if( saddle && in[0] != (side == 1) )
        {
            /* The two corners on this side of a saddle do not meet. */
            for( int i = 0; i < n; i++ )
                if( c[i].vertex == 0 || i % 3 == 1 )
                    land_face(
                        b, c, (i + n - 1) % n, i, (i + 1) % n, hue, face_soil, (uint8_t)side);
        }
        else if( n == 4 && fabsf(c[1].light - c[3].light) < fabsf(c[0].light - c[2].light) )
        {
            /* Split a quad along the line it varies least on: a fold there does
             * not show. */
            land_face(b, c, 0, 1, 3, hue, face_soil, (uint8_t)side);
            land_face(b, c, 1, 2, 3, hue, face_soil, (uint8_t)side);
        }
        else
            for( int i = 1; i + 1 < n; i++ )
                land_face(b, c, 0, i, i + 1, hue, face_soil, (uint8_t)side);
    }
#undef LAND_VERTEX
    tb_mesh_texture(b->mesh, -1);
    m = keep(b, tb_mesh_finish(b->mesh, false));
    faces = face_soil[0];
    for( int f = 0; f < faces; f++ )
    {
        int const side = face_soil[1 + f];
        const struct TbSoil* const s = side ? over : &ground;
        hsl16_t* const colour[3] = { m->face_colors_a, m->face_colors_b, m->face_colors_c };
        faceint_t* const corner[3] = { m->face_indices_a, m->face_indices_b, m->face_indices_c };
        for( int k = 0; k < 3; k++ )
        {
            int const v = corner[k][f];
            float l = vertex_light[v];
            if( s->texture >= 0 )
                l = 92 * l;
            else if( side || land->base[x][z] )
                l = (float)s->light * l;
            else
            {
                /* The underlay's own light is blended too, by corner. */
                float const u = (float)m->vertices_x[v] / TILE + 0.5f;
                float const w = (float)m->vertices_z[v] / TILE + 0.5f;
                float const south = light[x][z] * (1 - u) + light[x + 1][z] * u;
                float const north = light[x][z + 1] * (1 - u) + light[x + 1][z + 1] * u;
                l *= south * (1 - w) + north * w;
            }
            l = l < 5 ? 5 : l > 122 ? 122 : l;
            colour[k][f] = (hsl16_t)((colour[k][f] & ~127) | (int)l);
        }
    }
    item = add_item(b, m, TB_ITEM_GROUND);
    item->x = x * TILE + TILE / 2;
    item->z = z * TILE + TILE / 2;
    item->y = base;
    item->tile_x = x;
    item->tile_z = z;
}

static int
land_clamp(int v)
{
    return v < 0 ? 0 : v >= PLACE_TILES ? PLACE_TILES - 1 : v;
}

/** Draws the land and frees it. */
static void
land_finish(struct TbBuilder* b, struct TbLand* land)
{
    static float light[PLACE_TILES + 1][PLACE_TILES + 1], gain[PLACE_TILES + 1][PLACE_TILES + 1];
    struct TbScene* const s = b->scene;
    int const n = PLACE_TILES, corners = n + 1;

    for( int x = 0; x < n; x++ )
        for( int z = 0; z < n; z++ )
        {
            int const h[4] = { b->height[x][z], b->height[x + 1][z], b->height[x][z + 1],
                               b->height[x + 1][z + 1] };
            int low = h[0], high = h[0];
            for( int i = 1; i < 4; i++ )
            {
                low = h[i] < low ? h[i] : low;
                high = h[i] > high ? h[i] : high;
            }
            if( high - low > 74 )
            {
                int const l = land->rock.light + (int)(4 * land_noise((float)x, (float)z, 2, 91));
                land->tint[x][z] = land->rock;
                land->tint[x][z].light = l;
            }
        }
    for( int x = 0; x <= n; x++ )
        for( int z = 0; z <= n; z++ )
        {
            int const x0 = x > 0 ? x - 1 : 0, x1 = x < n ? x + 1 : n;
            int const z0 = z > 0 ? z - 1 : 0, z1 = z < n ? z + 1 : n;
            float const hx = (float)(b->height[x1][z] - b->height[x0][z]) / (float)((x1 - x0) * TILE);
            float const hz = (float)(b->height[x][z1] - b->height[x][z0]) / (float)((z1 - z0) * TILE);
            /* The light the models are lit by, on a slope. */
            float const facing =
                (0.62f - 0.5f * hx - 0.6f * hz) / (0.62f * sqrtf(1 + hx * hx + hz * hz));
            float shade = 0, sum = 0;
            for( int i = -1; i <= 1; i++ )
                for( int k = -1; k <= 1; k++ )
                {
                    int const ax = x + i < 0 ? 0 : x + i > n ? n : x + i;
                    int const az = z + k < 0 ? 0 : z + k > n ? n : z + k;
                    shade += land->shade[ax][az] * (i == 0 && k == 0 ? 2.0f : 1.0f) / 10;
                }
            shade = shade > 0.5f ? 0.5f : shade;
            gain[x][z] = (0.45f + 0.55f * (facing < 0 ? 0 : facing)) * (1 - shade);
            for( int i = -2; i < 2; i++ )
                for( int k = -2; k < 2; k++ )
                    sum += (float)land->tint[land_clamp(x + i)][land_clamp(z + k)].light;
            light[x][z] = sum / 16;
        }
    for( int z = 0; z < n; z++ )
        for( int x = 0; x < n; x++ )
        {
            struct TbSoil blend = land->tint[x][z];
            float across = 0, up = 0, saturation = 0;
            for( int i = -3; i <= 3; i++ )
                for( int k = -3; k <= 3; k++ )
                {
                    const struct TbSoil* const t = &land->tint[land_clamp(x + i)][land_clamp(z + k)];
                    float const turn = (float)t->hue * TAU / 64;
                    across += (float)(t->saturation + 1) * cosf(turn);
                    up += (float)(t->saturation + 1) * sinf(turn);
                    saturation += (float)t->saturation;
                }
            blend.hue = (int)lrintf(atan2f(up, across) * 64 / TAU) & 63;
            blend.saturation = (int)lrintf(saturation / 49);
            blend.texture = -1;
            land_tile(b, land, x, z, &blend, light, gain);
        }
    s->heights = malloc((size_t)(corners * corners * TB_SCENE_LEVELS) * sizeof(*s->heights));
    assert(s->heights);
    for( int level = 0; level < TB_SCENE_LEVELS; level++ )
        for( int z = 0; z < corners; z++ )
            for( int x = 0; x < corners; x++ )
                s->heights[(level * corners + z) * corners + x] =
                    (int16_t)(b->height[x][z] - 240 * level);
    free(land);
}

/* ---- Setting things down ----------------------------------------------- */

/** Move a range of hues, and their light, to another: one model, many liveries. */
static struct ToriDraw_Model*
dye(struct ToriDraw_Model* m, int low, int high, int hue, int saturation, int light)
{
    hsl16_t* const colour[3] = { m->face_colors_a, m->face_colors_b, m->face_colors_c };
    for( int f = 0; f < m->face_count; f++ )
    {
        int const h = m->face_colors_a[f] >> 10;
        if( (m->face_textures && m->face_textures[f] != -1) || h < low || h > high ||
            (m->face_colors_a[f] >> 7 & 7) == 0 )
            continue;
        for( int k = 0; k < 3; k++ )
        {
            int l;
            if( colour[k][f] == TORIDRAWHSL16_FLAT )
                continue;
            l = (colour[k][f] & 127) + light;
            l = l < 2 ? 2 : l > 124 ? 124 : l;
            colour[k][f] = (hsl16_t)(hue << 10 | saturation << 7 | l);
        }
    }
    return m;
}

enum TbTownsfolk
{
    FOLK_MAN,
    FOLK_MAN_GREEN,
    FOLK_MAN_GREY,
    FOLK_MAN_RED,
    FOLK_WOMAN,
    FOLK_WOMAN_GREEN,
    FOLK_WOMAN_RED,
    FOLK_WOMAN_BLUE,
    FOLK_GUARD,
    FOLK_MONK,
    FOLK_KNIGHT,
    FOLK_WIZARD,
    FOLK_COUNT,
};

struct TbPlace
{
    struct TbBuilder* b;
    struct TbLand* land;
    struct TbKit kit;
    struct ToriDraw_Model* folk[FOLK_COUNT];
    struct ToriDraw_Model* grass[3];
    struct ToriDraw_Model* scuffs[3];
};

static void
place_kit(struct TbPlace* p, int grass_hue, int grass_saturation, int bare_hue, int bare_light)
{
    struct TbBuilder* const b = p->b;
    struct TbMesh* const m = b->mesh;
    struct TbKit* const k = &p->kit;
    make_kit(b, k);
    for( int i = 0; i < 6; i++ )
        dye(k->oak[i], 12, 19, grass_hue, grass_saturation, -2);
    for( int i = 0; i < 3; i++ )
        dye(k->pine[i], 12, 22, grass_hue + 2, grass_saturation, -2);
    for( int i = 0; i < 4; i++ )
    {
        dye(k->bush[i], 12, 19, grass_hue, grass_saturation, -1);
        dye(k->fern[i], 12, 19, grass_hue, grass_saturation, -2);
    }
    dye(k->tuft, 12, 19, grass_hue, grass_saturation, -2);
    for( int i = 0; i < 3; i++ )
    {
        p->grass[i] = keep(b, tb_model_grass(m, TB_HUE(grass_hue, grass_saturation), 34 + i * 3));
        p->scuffs[i] = keep(b, tb_model_scuffs(m, bare_hue, bare_light + i * 3));
    }
#define FOLK(id, kind) p->folk[id] = keep(b, tb_model_person(m, kind))
    FOLK(FOLK_MAN, TB_PERSON_FARMHAND);
    dye(FOLK(FOLK_MAN_GREEN, TB_PERSON_FARMHAND), 36, 40, 21, 4, -4);
    dye(FOLK(FOLK_MAN_GREY, TB_PERSON_FARMHAND), 36, 40, 8, 1, 2);
    dye(FOLK(FOLK_MAN_RED, TB_PERSON_FARMHAND), 36, 40, 1, 5, -2);
    FOLK(FOLK_WOMAN, TB_PERSON_TOWNSWOMAN);
    dye(FOLK(FOLK_WOMAN_GREEN, TB_PERSON_TOWNSWOMAN), 48, 52, 20, 3, -2);
    dye(FOLK(FOLK_WOMAN_RED, TB_PERSON_TOWNSWOMAN), 48, 52, 1, 4, 0);
    dye(FOLK(FOLK_WOMAN_BLUE, TB_PERSON_TOWNSWOMAN), 48, 52, 39, 3, 2);
    FOLK(FOLK_GUARD, TB_PERSON_GUARD);
    FOLK(FOLK_MONK, TB_PERSON_MONK);
    FOLK(FOLK_KNIGHT, TB_PERSON_KNIGHT);
    FOLK(FOLK_WIZARD, TB_PERSON_WIZARD);
#undef FOLK
}

/** Set a model down with its shade on the ground. */
static struct TbItem*
stand(struct TbPlace* p, struct ToriDraw_Model* model, float x, float z, int yaw, float shade)
{
    if( shade > 0 )
        land_shade(p->land, x, z, 1.0f + shade, 0.42f);
    return place(p->b, model, x, z, yaw);
}

/** A model that stands on `size` x `size` tiles round its middle. */
static struct TbItem*
stand_wide(
    struct TbPlace* p, struct ToriDraw_Model* model, float x, float z, int yaw, int size, float shade)
{
    struct TbItem* const item = stand(p, model, x, z, yaw, shade);
    item->tile_x = (int)floorf(x - (float)size * 0.5f + 0.5f);
    item->tile_z = (int)floorf(z - (float)size * 0.5f + 0.5f);
    item->size = size;
    assert(item->tile_x >= 0);
    assert(item->tile_z >= 0);
    assert(item->tile_x + size <= PLACE_TILES);
    assert(item->tile_z + size <= PLACE_TILES);
    reserve(p->b, item->tile_x + 1, item->tile_z + 1, size - 2, size - 2);
    return item;
}

static int
facing(float from_x, float from_z, float to_x, float to_z)
{
    return (int)lrintf(atan2f(from_x - to_x, from_z - to_z) * 2048 / TAU) & 2047;
}

static void
person(struct TbPlace* p, enum TbTownsfolk who, float x, float z, float look_x, float look_z)
{
    place_mover(p->b, p->folk[who], x, z, facing(x, z, look_x, look_z));
    land_shade(p->land, x, z, 1.1f, 0.14f);
}

/** People who have stopped to talk. */
static void
company_of(struct TbPlace* p, const enum TbTownsfolk* who, int kinds, float x, float z, int count, int seed)
{
    for( int i = 0; i < count; i++ )
    {
        float const a = ((float)i + 0.3f * (float)(seed % 3)) * TAU / (float)count;
        person(
            p, who[(seed * 5 + i * 3) % kinds], x + 0.72f * cosf(a), z + 0.72f * sinf(a), x, z);
    }
}

static void
company(struct TbPlace* p, float x, float z, int count, int seed)
{
    static const enum TbTownsfolk townsfolk[] = {
        FOLK_MAN,   FOLK_MAN_GREEN,   FOLK_MAN_GREY,  FOLK_MAN_RED,
        FOLK_WOMAN, FOLK_WOMAN_GREEN, FOLK_WOMAN_RED, FOLK_WOMAN_BLUE,
    };
    company_of(p, townsfolk, 8, x, z, count, seed);
}

struct TbBlock
{
    int x, z, width, depth, storeys;
    /** Which of the caller's styles. */
    int style;
};

/** Which wall piece goes `along` tiles down a side of a storey. */
typedef struct ToriDraw_Model* (*TbWallPicker)(void* set, int style, int storey, int along);

/** The four walls of every storey. */
static void
raise_walls(struct TbPlace* p, const struct TbBlock* h, TbWallPicker pick_wall, void* set)
{
    struct TbBuilder* const b = p->b;
    int const y = b->height[h->x + h->width / 2][h->z + h->depth / 2];
    for( int storey = 0; storey < h->storeys; storey++ )
    {
        int const up = y - 240 * storey;
        for( int i = 0; i < h->width; i++ )
        {
            int const x = h->x + i;
            place_wall(b, pick_wall(set, h->style, storey, i), x, h->z, 0, up, storey);
            place_wall(
                b, pick_wall(set, h->style, storey, i + 3), x, h->z + h->depth - 1, 2, up, storey);
        }
        for( int i = 0; i < h->depth; i++ )
        {
            int const z = h->z + i;
            place_wall(b, pick_wall(set, h->style, storey, i + 1), h->x, z, 1, up, storey);
            place_wall(
                b, pick_wall(set, h->style, storey, i + 2), h->x + h->width - 1, z, 3, up, storey);
        }
    }
    for( int i = 0; i <= h->width; i++ )
        for( int k = 0; k <= h->depth; k++ )
            land_shade(p->land, (float)(h->x + i), (float)(h->z + k), 1.7f, 0.2f);
    reserve(b, h->x, h->z, h->width, h->depth);
}

/** Level the ground a building stands on, and ease the land up to it. */
static void
level(struct TbBuilder* b, const struct TbBlock* h, int y)
{
    for( int x = 0; x <= PLACE_TILES; x++ )
        for( int z = 0; z <= PLACE_TILES; z++ )
        {
            float const in = land_inside(
                (float)x, (float)z, (float)h->x - 1, (float)h->z - 1, (float)(h->x + h->width + 1),
                (float)(h->z + h->depth + 1), 0.5f);
            float const t = in > 0 ? 1 : in < -4 ? 0 : 1 + in / 4;
            b->height[x][z] =
                (int)lrintf((float)b->height[x][z] * (1 - t) + (float)y * t);
        }
}

/** Plants on the open underlay; a chance in a hundred for each. */
struct TbPlanting
{
    int tree, bush, fern, tuft, grass, rock;
};

static void
plant(struct TbPlace* p, struct TbPlanting c, int seed)
{
    struct TbBuilder* const b = p->b;
    for( int z = 1; z < PLACE_TILES - 1; z++ )
        for( int x = 1; x < PLACE_TILES - 1; x++ )
        {
            float const px = (float)x + between(b, 0.25f, 0.75f);
            float const pz = (float)z + between(b, 0.25f, 0.75f);
            int const which = pick(b, 12), yaw = pick(b, 2048);
            /* Plants keep company: thick in places, thin in others. */
            float const lush = 1 + 0.9f * land_noise((float)x, (float)z, 6, seed);
            int roll = (int)((float)pick(b, 100) / lush);
            bool clear = false;
            float edge = -9;
            for( int i = 0; i < 2; i++ )
                for( int k = 0; k < 2; k++ )
                    edge = p->land->field[x + i][z + k] > edge ? p->land->field[x + i][z + k] : edge;
            if( p->land->base[x][z] )
                continue;
            if( edge > 0 )
            {
                if( !p->land->soil[p->land->over[x][z]].water && which < 3 && edge > 0.8f )
                    place(b, p->scuffs[which], px, pz, yaw);
                continue;
            }
            if( b->taken[x][z] )
                continue;
            /* No trunk in front of a lens, or in the line of it. */
            for( int i = 0; i < b->scene->camera_count; i++ )
            {
                const struct TbCamera* const at = &b->scene->cameras[i];
                float const turn = (float)at->yaw * TAU / 2048;
                float const dx = px - (float)at->x / TILE, dz = pz - (float)at->z / TILE;
                float const ahead = -dx * sinf(turn) + dz * cosf(turn);
                float const aside = dx * cosf(turn) + dz * sinf(turn);
                clear |= dx * dx + dz * dz < 16 || (ahead > 0 && ahead < 11 && fabsf(aside) < 2.4f);
            }
            if( (roll -= c.tree) < 0 )
            {
                if( !clear )
                {
                    stand(p, which % 3 ? p->kit.oak[which % 6] : p->kit.pine[which / 4], px, pz, yaw, 1.5f);
                    b->taken[x][z] = true;
                }
            }
            else if( (roll -= c.bush) < 0 )
                stand(p, p->kit.bush[which & 3], px, pz, yaw, 0.5f);
            else if( (roll -= c.fern) < 0 )
                place(b, which & 1 ? p->kit.fern[which & 3] : p->kit.flowers[which & 3], px, pz, yaw);
            else if( (roll -= c.rock) < 0 )
                stand(p, p->kit.rock[which % 3], px, pz, yaw, 0.4f);
            else if( (roll -= c.tuft) < 0 )
                place(b, p->kit.tuft, px, pz, yaw);
            else if( (roll -= c.grass) < 0 )
                place(b, p->grass[which % 3], px, pz, yaw);
        }
}

static void
rolling(struct TbBuilder* b, float height, float size, int seed)
{
    for( int x = 0; x <= PLACE_TILES; x++ )
        for( int z = 0; z <= PLACE_TILES; z++ )
            b->height[x][z] = (int)lrintf(
                height * (land_noise((float)x, (float)z, size, seed) +
                          0.35f * land_noise((float)x, (float)z, size * 0.35f, seed + 7)));
}

static const struct TbSoil g_olive = { 11, 4, 37, -1, false };
static const struct TbSoil g_olive_dry = { 9, 4, 36, -1, false };
static const struct TbSoil g_grey_rock = { 7, 1, 40, -1, false };

/* ---- Fortis ------------------------------------------------------------ */

struct TbFortisSet
{
    struct ToriDraw_Model* wall[TB_FORTIS_COUNT];
    struct ToriDraw_Model* roof[2];
    struct ToriDraw_Model* cypress[3];
    struct ToriDraw_Model* wares[4];
    struct ToriDraw_Model* awning[2];
    struct ToriDraw_Model* column;
    struct ToriDraw_Model* rail;
};

static struct ToriDraw_Model*
fortis_wall(void* set, int style, int storey, int along)
{
    struct TbFortisSet* const f = set;
    if( style )
        return f->wall[along % 4 == 2 && storey ? TB_FORTIS_WINDOW : TB_FORTIS_PLASTER];
    if( storey == 0 && along == 3 )
        return f->wall[TB_FORTIS_DOOR];
    return f->wall[along % 3 == 1 ? TB_FORTIS_WINDOW : TB_FORTIS_BRICK];
}

static void
fortis_block(struct TbPlace* p, struct TbFortisSet* f, struct TbBlock h)
{
    int const y = p->b->height[h.x + h.width / 2][h.z + h.depth / 2] - 240 * (h.storeys - 1);
    raise_walls(p, &h, fortis_wall, f);
    for( int i = 0; i < h.width; i++ )
        for( int k = 0; k < h.depth; k++ )
        {
            struct TbItem* const roof = place(
                p->b, f->roof[(i * 3 + k * 5) % 7 == 0], (float)(h.x + i) + 0.5f,
                (float)(h.z + k) + 0.5f, 0);
            roof->y = y;
            roof->level = h.storeys;
        }
}

static void
fortis_set(struct TbBuilder* b, struct TbFortisSet* f)
{
    struct TbMesh* const m = b->mesh;
    for( int i = 0; i < TB_FORTIS_COUNT; i++ )
        f->wall[i] = keep(b, tb_model_fortis_wall(m, (enum TbFortisWall)i));
    for( int i = 0; i < 2; i++ )
    {
        f->roof[i] = keep(b, tb_model_fortis_roof(m, i == 1));
        f->awning[i] = keep(b, tb_model_awning(m, i ? TB_HUE(38, 4) : TB_HUE(0, 5)));
    }
    for( int i = 0; i < 3; i++ )
        f->cypress[i] = keep(b, tb_model_cypress(m, i));
    for( int i = 0; i < 4; i++ )
        f->wares[i] = keep(b, tb_model_wares(m, i));
    f->column = keep(b, tb_model_column(m, 330));
    f->rail = keep(b, tb_model_balustrade(m));
}

enum
{
    FORTIS_MOSAIC = 1,
    FORTIS_KERB,
    FORTIS_CANAL,
};
static const struct TbSoil g_fortis_soil[] = {
    { 0, 0, 0, -1, false },
    [FORTIS_MOSAIC] = { 0, 0, 0, TB_TEXTURE_MOSAIC, false },
    [FORTIS_KERB] = { 5, 1, 58, -1, false },
    [FORTIS_CANAL] = { 0, 0, 0, TB_TEXTURE_RIVER, true },
};

/** The bazaar: awnings and wares in a square of palaces. */
static void
build_fortis(struct TbBuilder* b)
{
    static const struct TbBlock blocks[] = {
        { 3, 3, 10, 8, 2, 0 },   { 17, 2, 8, 8, 2, 0 },  { 29, 2, 8, 8, 2, 1 },
        { 40, 3, 9, 8, 2, 0 },   { 2, 15, 8, 9, 2, 1 },  { 2, 28, 8, 9, 2, 0 },
        { 42, 15, 8, 9, 2, 0 },  { 42, 28, 8, 9, 2, 1 }, { 3, 41, 10, 8, 2, 0 },
        { 17, 42, 8, 8, 2, 0 },  { 29, 42, 8, 8, 2, 0 }, { 40, 41, 9, 8, 2, 0 },
    };
    struct TbPlace place_ = { .b = b }, *const p = &place_;
    struct TbFortisSet f;
    p->land = land_new(b, g_fortis_soil, g_grey_rock);
    land_tint(p->land, g_olive, g_olive_dry, 6, 0.3f, 5);
    for( int x = 0; x <= PLACE_TILES; x++ )
        for( int z = 0; z <= PLACE_TILES; z++ )
        {
            static const float cross[2][2][2] = { { { 26, 0 }, { 26, 52 } }, { { 0, 26 }, { 52, 26 } } };
            float const fx = (float)x, fz = (float)z;
            float field = land_inside(fx, fz, 13.4f, 13.4f, 38.6f, 38.6f, 5);
            for( int i = 0; i < 2; i++ )
            {
                float const road = 1.7f - land_distance(fx, fz, cross[i], 2);
                field = road > field ? road : field;
            }
            /* A garden left in each quarter of the square. */
            for( int i = 0; i < 4; i++ )
            {
                float const gx = fx - (i & 1 ? 34.4f : 17.6f), gz = fz - (i & 2 ? 34.4f : 17.6f);
                float const bed = sqrtf(gx * gx + gz * gz) - 1.9f;
                field = bed < field ? bed : field;
            }
            p->land->field[x][z] = field;
            if( x < PLACE_TILES && z < PLACE_TILES )
                p->land->over[x][z] = FORTIS_MOSAIC;
        }
    add_camera(b, 26, 26, 1872, 128, 1650);
    add_camera(b, 26, 26, 340, 132, 1300);
    add_camera(b, 26, 24, 850, 140, 1650);
    add_camera(b, 27, 27, 1360, 128, 1000);
    add_camera(b, 20, 26, 1536, 150, 1650);
    add_camera(b, 26, 33, 1024, 170, 1650);
    add_camera(b, 31, 22, 200, 200, 1650);
    add_camera(b, 26, 26, 620, 260, 2100);
    place_kit(p, 12, 4, TB_HUE(4, 1), 46);
    fortis_set(b, &f);
    for( int i = 0; i < (int)(sizeof(blocks) / sizeof(blocks[0])); i++ )
        fortis_block(p, &f, blocks[i]);
    /* Two rows of stalls, an aisle between their backs and the fountain. */
    for( int side = -1; side <= 1; side += 2 )
        for( int i = 0; i < 4; i++ )
        {
            float const x = 17.6f + (float)i * 5.6f + (i > 1 ? 0.2f : 0);
            float const z = 26 + (float)side * (i == 0 || i == 3 ? 3.6f : 6.6f);
            int const yaw = side > 0 ? 0 : 1024;
            stand_wide(p, f.awning[(i + (side > 0)) & 1], x, z, yaw, 2, 0.9f);
            place(b, f.wares[(i + (side > 0)) % 4], x, z - (float)side * 0.1f, yaw);
            place(b, f.wares[(i + 2) % 4], x, z + (float)side * 0.8f, yaw);
            person(p, i & 1 ? FOLK_WOMAN_RED : FOLK_MAN_RED, x - 0.3f, z + (float)side * 0.42f, x, z - (float)side * 4);
            person(p, (enum TbTownsfolk)((i * 3 + side + 1) % FOLK_GUARD), x + 0.6f, z - (float)side * 1.5f, x, z);
            stand(p, i & 1 ? p->kit.barrel : p->kit.crate, x + 1.5f, z + (float)side * 0.7f, i * 300, 0.4f);
            stand(p, i & 1 ? p->kit.crate : p->kit.barrel, x + 1.6f, z + (float)side * 1.4f, i * 170, 0.4f);
        }
    for( int i = 0; i < 8; i++ )
    {
        float const x = 14.6f + (float)i * 3.26f;
        stand(p, f.column, x, 12.6f, 0, 0.6f);
        stand(p, f.column, x, 39.4f, 0, 0.6f);
        if( i != 3 && i != 4 )
        {
            stand(p, f.cypress[i % 3], 11.6f, x, i * 200, 1.2f);
            stand(p, f.cypress[(i + 1) % 3], 40.4f, x, i * 200, 1.2f);
            stand(p, p->kit.bush[i & 3], 11.8f, x + 1.5f, i * 90, 0.5f);
            stand(p, p->kit.bush[i & 3], 40.2f, x + 1.5f, i * 90, 0.5f);
        }
    }
    for( int i = 0; i < 4; i++ )
    {
        float const x = i & 1 ? 34.4f : 17.6f, z = i & 2 ? 34.4f : 17.6f;
        stand(p, p->kit.oak[i * 2 % 6], x, z, i * 300, 1.7f);
        for( int k = 0; k < 6; k++ )
        {
            float const a = (float)k * TAU / 6;
            place(b, k & 1 ? p->kit.flowers[i] : p->kit.bush[k % 4], x + 1.15f * cosf(a), z + 1.15f * sinf(a), k * 340);
        }
    }
    stand_wide(p, keep(b, tb_model_fountain(b->mesh)), 26, 26, 0, 2, 1.0f);
    company(p, 22.4f, 24.4f, 3, 1);
    company(p, 29.2f, 28.6f, 3, 2);
    company(p, 30.6f, 23.6f, 2, 3);
    company(p, 21.4f, 28.8f, 2, 4);
    company(p, 26.4f, 16.4f, 3, 5);
    company(p, 25.4f, 35.6f, 2, 6);
    person(p, FOLK_GUARD, 24.2f, 13.8f, 24.2f, 26);
    person(p, FOLK_GUARD, 27.8f, 13.8f, 27.8f, 26);
    person(p, FOLK_GUARD, 24.2f, 38.2f, 24.2f, 26);
    person(p, FOLK_GUARD, 27.8f, 38.2f, 27.8f, 26);
    person(p, FOLK_KNIGHT, 33.4f, 27.0f, 20, 26);
    person(p, FOLK_MONK, 19.6f, 21.0f, 26, 26);
    plant(p, (struct TbPlanting){ 4, 14, 16, 14, 26, 1 }, 3);
    land_finish(b, p->land);
}

/** Streets off it: three storeys, one wall behind another. */
static void
build_fortis2(struct TbBuilder* b)
{
    static const int columns[4] = { 2, 13, 30, 42 }, rows[4] = { 2, 13, 29, 41 };
    struct TbPlace place_ = { .b = b }, *const p = &place_;
    struct TbFortisSet f;
    p->land = land_new(b, g_fortis_soil, g_grey_rock);
    land_tint(p->land, g_olive, g_olive_dry, 5, 0.2f, 15);
    for( int x = 0; x <= PLACE_TILES; x++ )
        for( int z = 0; z <= PLACE_TILES; z++ )
        {
            static const float ways[6][2][2] = {
                { { 26, 0 }, { 26, 52 } },    { { 0, 25 }, { 26, 25 } }, { { 11.5f, 0 }, { 11.5f, 52 } },
                { { 40, 0 }, { 40, 21 } },    { { 0, 39 }, { 52, 39 } }, { { 0, 11.5f }, { 52, 11.5f } },
            };
            float field = -9;
            for( int i = 0; i < 6; i++ )
            {
                float const d = (i == 0 ? 2.3f : i == 1 ? 2.1f : 0.9f) -
                                land_distance((float)x, (float)z, ways[i], 2);
                field = d > field ? d : field;
            }
            p->land->field[x][z] = field;
        }
    for( int x = 0; x < PLACE_TILES; x++ )
        for( int z = 0; z < PLACE_TILES; z++ )
        {
            p->land->over[x][z] = FORTIS_MOSAIC;
            if( x > 28 && z > 22 && z < 28 )
                p->land->base[x][z] = z > 23 && z < 27 ? FORTIS_CANAL : FORTIS_KERB;
        }
    for( int x = 29; x <= PLACE_TILES; x++ )
        for( int z = 24; z <= 27; z++ )
            b->height[x][z] = 44;
    add_camera(b, 26, 24, 0, 128, 1000);
    add_camera(b, 26, 24, 1024, 128, 1000);
    add_camera(b, 25, 24, 1104, 150, 1650);
    add_camera(b, 26, 24, 1536, 128, 1000);
    add_camera(b, 26, 22, 300, 230, 1900);
    add_camera(b, 26, 26, 760, 240, 2000);
    add_camera(b, 27, 24, 1280, 230, 1900);
    add_camera(b, 26, 24, 1800, 270, 2400);
    place_kit(p, 12, 4, TB_HUE(4, 1), 46);
    fortis_set(b, &f);
    for( int i = 0; i < 4; i++ )
        for( int k = 0; k < 4; k++ )
        {
            struct TbBlock const h = { columns[i], rows[k], 8, 8, 2 + ((i + k) & 1), (i * 3 + k) % 4 == 1 };
            fortis_block(p, &f, h);
        }
    for( int i = 0; i < 24; i++ )
    {
        float const along = 2.5f + (float)i * 2;
        /* Not in the middle of a crossing. */
        bool const crossing = (along > 21 && along < 29) || fabsf(along - 11.5f) < 1.4f || fabsf(along - 39) < 1.4f;
        if( !crossing )
        {
            stand(p, f.cypress[i % 3], i & 1 ? 23.0f : 29.0f, along, i * 170, 1.2f);
            stand(p, i & 1 ? p->kit.bush[i & 3] : p->kit.flowers[i & 3], i & 1 ? 29.0f : 23.0f, along, i * 90, 0.4f);
            if( i % 4 == 0 )
                stand(p, f.column, 24.1f, along, 0, 0.6f);
        }
        if( along > 29 )
        {
            place(b, f.rail, along, 23.12f, 0);
            place(b, f.rail, along + 1 < 52 ? along + 1 : along, 23.12f, 0);
            place(b, f.rail, along, 27.9f, 0);
            place(b, f.rail, along + 1 < 52 ? along + 1 : along, 27.9f, 0);
        }
    }
    for( int i = 0; i < 4; i++ )
    {
        static const float at[4] = { 6, 16, 33, 45 };
        float const z = at[i];
        stand_wide(p, f.awning[i & 1], 26.9f, z, 512, 2, 0.9f);
        place(b, f.wares[i % 4], 26.7f, z, 512);
        person(p, i & 1 ? FOLK_WOMAN : FOLK_MAN_GREEN, 27.5f, z, 20, z);
        person(p, (enum TbTownsfolk)((i * 5 + 2) % FOLK_GUARD), 25.5f, z + 0.3f, 28, z);
        stand(p, i & 1 ? p->kit.barrel : p->kit.crate, 27.6f, z + 1.6f, i * 200, 0.4f);
    }
    for( int i = 0; i < 4; i++ )
        stand_wide(p, f.awning[i & 1], 3.5f + (float)i * 6, i & 1 ? 23.6f : 26.6f, 0, 2, 0.8f);
    company(p, 25.2f, 24.4f, 3, 1);
    company(p, 21.2f, 25.2f, 2, 2);
    company(p, 25.0f, 31.0f, 3, 3);
    company(p, 25.6f, 19.6f, 2, 4);
    company(p, 13.6f, 24.8f, 3, 5);
    company(p, 25.4f, 43.4f, 2, 6);
    company(p, 25.2f, 9.0f, 3, 7);
    person(p, FOLK_GUARD, 28.2f, 23.0f, 20, 23);
    person(p, FOLK_GUARD, 28.2f, 27.6f, 20, 27);
    person(p, FOLK_MONK, 24.8f, 14.6f, 25, 30);
    person(p, FOLK_KNIGHT, 25.6f, 36.6f, 26, 20);
    plant(p, (struct TbPlanting){ 2, 16, 18, 16, 26, 1 }, 13);
    land_finish(b, p->land);
}

/* ---- Ardougne ---------------------------------------------------------- */

static struct ToriDraw_Model*
timber_wall(void* set, int style, int storey, int along)
{
    struct TbKit* const k = set;
    if( style && storey == 0 )
        return k->wall[along == 2  ? TB_WALL_STONE_DOOR
                       : along & 1 ? TB_WALL_STONE
                                   : TB_WALL_STONE_WINDOW];
    if( storey == 0 && along == 2 )
        return k->wall[TB_WALL_DOOR];
    return k->wall[along % 3 == 0 ? TB_WALL_WINDOW : along % 3 == 1 ? TB_WALL_BRACE : TB_WALL_BEAM];
}

static void
timber_block(struct TbPlace* p, struct TbBlock h)
{
    struct TbBuilder* const b = p->b;
    int const y = b->height[h.x + h.width / 2][h.z + h.depth / 2] - 240 * (h.storeys - 1);
    struct TbItem* chimney;
    raise_walls(p, &h, timber_wall, &p->kit);
    for( int i = 0; i < h.width; i++ )
        for( int j = 0; j < h.depth; j++ )
        {
            bool const west = i == 0, east = i == h.width - 1;
            struct TbItem* top = place(
                b, keep(b, tb_model_roof(b->mesh, j, h.depth, west, east, !h.style)),
                (float)(h.x + i) + 0.5f, (float)(h.z + j) + 0.5f, 0);
            top->y = y;
            top->level = h.storeys;
            for( int end = 0; end < 2; end++ )
                if( end ? east : west )
                {
                    struct TbItem* const gable = place_wall(
                        b, keep(b, tb_model_gable(b->mesh, j, h.depth, end == 0)), h.x + i, h.z + j,
                        end ? 3 : 1, y, h.storeys);
                    gable->yaw = 0;
                }
        }
    chimney = place(
        b, keep(b, tb_model_chimney(b->mesh)), (float)(h.x + h.width) - 0.6f,
        (float)h.z + (float)h.depth * 0.5f + 0.55f, 0);
    chimney->y = y;
    chimney->level = h.storeys;
}

static void
build_ardougne(struct TbBuilder* b)
{
    static const struct TbSoil soil[] = {
        { 0, 0, 0, -1, false },
        { 7, 0, 27, -1, false },
    };
    static const struct TbBlock blocks[] = {
        { 12, 37, 9, 5, 2, 0 }, { 24, 37, 8, 5, 2, 0 },  { 35, 36, 7, 6, 2, 1 },
        { 5, 26, 5, 8, 2, 0 },  { 5, 14, 5, 8, 2, 1 },   { 42, 25, 5, 8, 2, 0 },
        { 42, 13, 5, 8, 2, 0 }, { 13, 5, 8, 5, 2, 1 },   { 25, 5, 7, 5, 2, 0 },
        { 35, 5, 6, 5, 2, 0 },  { 14, 45, 7, 5, 2, 1 },  { 27, 45, 8, 5, 2, 0 },
    };
    static const float ways[5][3][2] = {
        { { 22.5f, 52 }, { 22.5f, 34 }, { 22.5f, 30 } }, { { 33.5f, 52 }, { 33.5f, 36 }, { 33, 30 } },
        { { 23, 0 }, { 23, 8 }, { 23.5f, 16 } },         { { 0, 24 }, { 6, 23.6f }, { 14, 24 } },
        { { 52, 23 }, { 46, 22.6f }, { 38, 23 } },
    };
    struct TbPlace place_ = { .b = b }, *const p = &place_;
    struct ToriDraw_Model *stall[4], *banner[2], *bench;
    p->land = land_new(b, soil, g_grey_rock);
    rolling(b, 16, 13, 3);
    for( int i = 0; i < (int)(sizeof(blocks) / sizeof(blocks[0])); i++ )
        level(b, &blocks[i], 0);
    level(b, &(struct TbBlock){ 12, 12, 28, 23, 0, 0 }, 0);
    land_tint(p->land, g_olive, (struct TbSoil){ 10, 3, 33, -1, false }, 6, 0.35f, 25);
    for( int x = 0; x <= PLACE_TILES; x++ )
        for( int z = 0; z <= PLACE_TILES; z++ )
        {
            float const rough = 0.45f * land_noise((float)x, (float)z, 2.6f, 27);
            float field = land_inside((float)x, (float)z, 11.8f, 12.2f, 40.2f, 34.8f, 6) + rough;
            for( int i = 0; i < 5; i++ )
            {
                float const d = 1.5f - land_distance((float)x, (float)z, ways[i], 3) + rough * 0.6f;
                field = d > field ? d : field;
            }
            p->land->field[x][z] = field;
            if( x < PLACE_TILES && z < PLACE_TILES )
                p->land->over[x][z] = 1;
        }
    add_camera(b, 26, 23, 1232, 131, 1650);
    add_camera(b, 26, 23, 880, 128, 1000);
    add_camera(b, 26, 22, 0, 135, 1650);
    add_camera(b, 24, 24, 1780, 140, 1650);
    add_camera(b, 28, 24, 512, 140, 1500);
    add_camera(b, 26, 26, 250, 180, 1900);
    add_camera(b, 26, 22, 1536, 128, 1000);
    add_camera(b, 26, 24, 1980, 250, 2300);
    place_kit(p, 12, 4, TB_HUE(7, 0), 36);
    for( int i = 0; i < TB_WALL_COUNT; i++ )
        dye(p->kit.wall[i], 7, 7, 7, 1, 12);
    for( int i = 0; i < 4; i++ )
        stall[i] = keep(b, tb_model_stall(b->mesh, i));
    /* Canvas, not candy stripes, on two of them. */
    dye(dye(stall[1], 40, 44, 7, 2, 24), 8, 8, 7, 2, -16);
    dye(dye(stall[3], 8, 8, 7, 2, -10), 0, 0, 7, 2, 10);
    banner[0] = keep(b, tb_model_wall_banner(b->mesh, TB_HUE(39, 5)));
    banner[1] = keep(b, tb_model_wall_banner(b->mesh, TB_HUE(0, 5)));
    bench = keep(b, tb_model_bench(b->mesh));
    for( int i = 0; i < (int)(sizeof(blocks) / sizeof(blocks[0])); i++ )
    {
        timber_block(p, blocks[i]);
        for( int k = 1; k < blocks[i].width; k += 3 )
        {
            struct TbItem* const flag = place(
                b, banner[i & 1], (float)(blocks[i].x + k) + 0.5f, (float)blocks[i].z - 0.42f, 0);
            flag->z += 54;
            flag->y = b->height[blocks[i].x + 1][blocks[i].z + 1] - 200;
        }
    }
    for( int row = 0; row < 2; row++ )
        for( int i = 0; i < 5; i++ )
        {
            float const x = 16.4f + (float)i * 4.8f, z = row ? 28.4f : 18.4f;
            int const yaw = row ? 0 : 1024;
            float const back = row ? 1.0f : -1.0f;
            stand(p, stall[(i + row * 2) % 4], x, z, yaw, 1.0f);
            person(p, (enum TbTownsfolk)((i * 3 + row) % FOLK_GUARD), x, z + back * 0.7f, x, z - back * 4);
            if( i != 2 )
                person(p, (enum TbTownsfolk)((i * 5 + row + 3) % FOLK_GUARD), x + 0.3f, z - back * 1.2f, x, z);
            stand(p, p->kit.crate, x + 1.3f, z + back * 0.5f, i * 130, 0.4f);
            stand(p, p->kit.barrel, x + 1.3f, z + back * 1.2f, i * 210, 0.4f);
            if( i & 1 )
                stand(p, p->kit.crate, x + 0.7f, z + back * 1.5f, i * 330, 0.4f);
            reserve(b, (int)x, (int)z, 1, 1);
        }
    /* The middle of the square: one more stall, and people crossing. */
    stand(p, stall[0], 31.6f, 23.6f, 512, 1.0f);
    person(p, FOLK_MAN_GREY, 32.4f, 23.6f, 20, 23.6f);
    company(p, 21.0f, 23.4f, 3, 1);
    company(p, 26.4f, 21.4f, 2, 2);
    company(p, 27.6f, 25.6f, 3, 3);
    company(p, 36.6f, 22.0f, 2, 4);
    company(p, 15.0f, 24.6f, 2, 5);
    person(p, FOLK_GUARD, 24.0f, 25.0f, 30, 20);
    person(p, FOLK_GUARD, 24.9f, 25.4f, 30, 20);
    person(p, FOLK_KNIGHT, 33.8f, 26.4f, 22, 20);
    person(p, FOLK_KNIGHT, 18.2f, 20.9f, 30, 24);
    person(p, FOLK_MONK, 29.4f, 32.4f, 22, 26);
    person(p, FOLK_WIZARD, 38.0f, 30.4f, 26, 24);
    person(p, FOLK_GUARD, 22.0f, 34.6f, 23, 24);
    for( int i = 0; i < 7; i++ )
    {
        float const x = 14.4f + (float)i * 3.8f;
        stand(p, p->kit.lamp, x, 13.0f, i * 200, 0.3f);
        stand(p, p->kit.lamp, x, 34.0f, i * 200, 0.3f);
        if( i & 1 )
            stand(p, bench, x + 1.6f, 33.4f, 0, 0.5f);
    }
    plant(p, (struct TbPlanting){ 5, 7, 10, 14, 34, 1 }, 23);
    land_finish(b, p->land);
}

/* ---- The elven city ---------------------------------------------------- */

static struct ToriDraw_Model*
elven_wall(void* set, int style, int storey, int along)
{
    struct ToriDraw_Model** const wall = set;
    (void)style;
    (void)storey;
    return wall[along % 3 == 1];
}

static void
build_elven(struct TbBuilder* b)
{
    static const struct TbSoil soil[] = {
        { 0, 0, 0, -1, false },
        { 43, 1, 90, -1, false },
        { 43, 1, 85, -1, false },
        { 33, 3, 50, -1, true },
    };
    static const int hues[4] = { TB_HUE(47, 3), TB_HUE(34, 4), TB_HUE(8, 5), TB_HUE(55, 3) };
    static const struct TbBlock blocks[] = {
        { 6, 6, 9, 5, 1, 0 },   { 37, 6, 9, 5, 1, 0 },  { 6, 41, 9, 5, 1, 0 },
        { 37, 41, 9, 5, 1, 0 }, { 5, 21, 5, 10, 1, 0 }, { 42, 21, 5, 10, 1, 0 },
        { 20, 4, 12, 4, 1, 0 }, { 20, 44, 12, 4, 1, 0 },
    };
    static const enum TbTownsfolk elves[5] = {
        FOLK_WOMAN_GREEN, FOLK_WOMAN_BLUE, FOLK_WIZARD, FOLK_WOMAN, FOLK_KNIGHT,
    };
    struct TbPlace place_ = { .b = b }, *const p = &place_;
    struct ToriDraw_Model *wall[2], *banner[4], *planter[3], *tower[4], *lilies;
    p->land = land_new(b, soil, g_grey_rock);
    land_tint(
        p->land, (struct TbSoil){ 20, 4, 27, -1, false }, (struct TbSoil){ 25, 3, 30, -1, false }, 7,
        0.2f, 35);
    for( int x = 0; x <= PLACE_TILES; x++ )
        for( int z = 0; z <= PLACE_TILES; z++ )
        {
            float const dx = (float)x - 26, dz = (float)z - 26, r = sqrtf(dx * dx + dz * dz);
            /* A ring of water, and four arms that swirl out of it. */
            float const swirl = atan2f(dz, dx) - r * 0.045f;
            float const arm = fabsf(sinf(2 * swirl)) * r * 0.5f;
            float const ring = 1.5f - fabsf(r - 6.4f);
            float const spoke = r > 6 && r < 20 ? 1.15f - arm : -9;
            float const field = ring > spoke ? ring : spoke;
            p->land->field[x][z] = field;
            b->height[x][z] = field > 0 ? 22 : 0;
        }
    for( int x = 0; x < PLACE_TILES; x++ )
        for( int z = 0; z < PLACE_TILES; z++ )
        {
            float const dx = (float)x - 25.5f, dz = (float)z - 25.5f, r = sqrtf(dx * dx + dz * dz);
            bool const paved = r < 18.6f || fabsf(dx) < 2 || fabsf(dz) < 2;
            /* Slabs two tiles wide, every other one a little darker. */
            p->land->base[x][z] = paved ? 1 + ((x / 2 + z / 2) & 1) : 0;
            p->land->over[x][z] = 3;
        }
    add_camera(b, 26, 20, 1824, 128, 1650);
    add_camera(b, 20, 26, 900, 128, 1650);
    add_camera(b, 26, 30, 300, 128, 1650);
    add_camera(b, 31, 26, 1300, 135, 1000);
    add_camera(b, 26, 19, 40, 128, 1200);
    add_camera(b, 22, 22, 640, 170, 1900);
    add_camera(b, 30, 30, 1700, 200, 1900);
    add_camera(b, 26, 26, 1150, 250, 2400);
    place_kit(p, 13, 4, TB_HUE(44, 1), 64);
    for( int i = 0; i < 6; i++ )
        p->kit.oak[i] = p->kit.pine[i % 3];
    for( int i = 0; i < 2; i++ )
        wall[i] = keep(b, tb_model_elven_wall(b->mesh, i == 1));
    for( int i = 0; i < 4; i++ )
    {
        banner[i] = keep(b, tb_model_elven_banner(b->mesh, hues[i]));
        tower[i] = keep(b, tb_model_elven_tower(b->mesh, hues[i]));
    }
    for( int i = 0; i < 3; i++ )
        planter[i] = keep(b, tb_model_planter(b->mesh, i));
    lilies = keep(b, tb_model_lilies(b->mesh));
    stand_wide(p, keep(b, tb_model_crystal_tree(b->mesh)), 26, 26, 0, 6, 5.0f);
    for( int i = 0; i < (int)(sizeof(blocks) / sizeof(blocks[0])); i++ )
        raise_walls(p, &blocks[i], elven_wall, wall);
    for( int i = 0; i < 12; i++ )
    {
        float const a = ((float)i + 0.5f) * TAU / 12, c = cosf(a), s = sinf(a);
        stand_wide(p, tower[i & 3], 26 + 21.5f * c, 26 + 21.5f * s, i * 170, 3, 2.0f);
    }
    for( int i = 0; i < 24; i++ )
    {
        float const a = (float)i * TAU / 24 + 0.12f, c = cosf(a), s = sinf(a);
        float const x = 26 + 9.6f * c, z = 26 + 9.6f * s, fx = 26 + 15.6f * c, fz = 26 + 15.6f * s;
        float const bx = 26 + 12.8f * c, bz = 26 + 12.8f * s;
#define DRY(px, pz) (p->land->field[(int)lrintf(px)][(int)lrintf(pz)] < -0.2f)
        if( DRY(x, z) )
            stand(p, planter[i % 3], x, z, i * 85, 0.7f);
        if( DRY(fx, fz) )
            stand(p, planter[(i + 1) % 3], fx, fz, i * 85, 0.7f);
        if( DRY(bx, bz) )
            stand(p, banner[i & 3], bx, bz, facing(bx, bz, 26, 26), 0.5f);
        if( i & 1 )
            place(b, lilies, 26 + 6.4f * c, 26 + 6.4f * s, i * 85);
        if( i % 3 == 0 && DRY(26 + 11.2f * c, 26 + 11.2f * s) )
            company_of(p, elves, 5, 26 + 11.2f * c, 26 + 11.2f * s, 2 + i % 2, i);
#undef DRY
    }
    person(p, FOLK_WOMAN_GREEN, 25.0f, 14.6f, 26, 26);
    person(p, FOLK_KNIGHT, 27.4f, 14.4f, 26, 4);
    person(p, FOLK_MONK, 14.4f, 26.4f, 26, 26);
    person(p, FOLK_WIZARD, 37.4f, 25.4f, 26, 26);
    plant(p, (struct TbPlanting){ 20, 8, 14, 12, 24, 1 }, 33);
    land_finish(b, p->land);
}

/* ---- The castle courtyard ---------------------------------------------- */

static struct ToriDraw_Model*
castle_wall(void* set, int style, int storey, int along)
{
    struct ToriDraw_Model** const wall = set;
    (void)storey;
    return wall[along == style ? 1 : 0];
}

static void
build_courtyard(struct TbBuilder* b)
{
    static const struct TbSoil soil[] = {
        { 0, 0, 0, -1, false },
        { 7, 0, 29, -1, false },
        { 0, 0, 0, TB_TEXTURE_COBBLE, false },
    };
    static const struct TbBlock keeps[] = {
        { 32, 14, 12, 24, 1, 13 },
        { 11, 7, 9, 6, 1, 7 },
        { 11, 39, 9, 6, 1, 4 },
    };
    static const float ways[4][5][2] = {
        { { 4, 26 }, { 12, 25.4f }, { 20, 26.6f }, { 27, 26 }, { 33, 26 } },
        { { 15.5f, 12 }, { 16.4f, 16 }, { 19, 20 }, { 20.6f, 23 }, { 20.6f, 26 } },
        { { 15.5f, 40 }, { 16.6f, 36 }, { 18.6f, 32 }, { 20.6f, 29 }, { 20.6f, 26 } },
        { { 28.4f, 6 }, { 28.8f, 14 }, { 29.2f, 26 }, { 28.8f, 38 }, { 28.4f, 46 } },
    };
    struct TbPlace place_ = { .b = b }, *const p = &place_;
    struct ToriDraw_Model *wall[2], *tower[2], *grave[2], *fountain, *bench, *banner, *fence;
    p->land = land_new(b, soil, g_grey_rock);
    rolling(b, 13, 12, 43);
    for( int i = 0; i < 3; i++ )
        level(b, &keeps[i], 0);
    land_tint(p->land, g_olive, (struct TbSoil){ 9, 4, 33, -1, false }, 5, 0.42f, 45);
    for( int x = 0; x <= PLACE_TILES; x++ )
        for( int z = 0; z <= PLACE_TILES; z++ )
        {
            float const dx = (float)x - 20.6f, dz = (float)z - 26, r = sqrtf(dx * dx + dz * dz);
            float const rough = 0.25f * land_noise((float)x, (float)z, 2.4f, 47);
            /* The ways meet round a green. */
            float field = 1.5f - fabsf(r - 4.4f);
            for( int i = 0; i < 4; i++ )
            {
                float const d = (i == 0 ? 1.75f : 1.3f) - land_distance((float)x, (float)z, ways[i], 5);
                if( r > 4.4f || d < field )
                    field = d > field ? d : field;
            }
            p->land->field[x][z] = field + rough;
            if( x < PLACE_TILES && z < PLACE_TILES )
            {
                p->land->over[x][z] = 1;
                if( x >= 32 && x < 44 && z >= 14 && z < 38 )
                    p->land->base[x][z] = 2;
            }
        }
    add_camera(b, 22, 26, 1152, 167, 1650);
    add_camera(b, 22, 26, 1700, 170, 1500);
    add_camera(b, 24, 26, 1184, 140, 1000);
    add_camera(b, 27, 24, 1500, 128, 700);
    add_camera(b, 22, 26, 512, 150, 1500);
    add_camera(b, 20, 22, 120, 150, 1500);
    add_camera(b, 20, 32, 900, 160, 1600);
    add_camera(b, 26, 26, 1350, 260, 2400);
    place_kit(p, 12, 4, TB_HUE(7, 0), 38);
    wall[0] = keep(b, tb_model_battlement(b->mesh, false));
    wall[1] = keep(b, tb_model_battlement(b->mesh, true));
    tower[0] = keep(b, tb_model_tower(b->mesh, false));
    tower[1] = keep(b, tb_model_tower(b->mesh, true));
    fountain = keep(b, tb_model_fountain(b->mesh));
    bench = keep(b, tb_model_bench(b->mesh));
    banner = keep(b, tb_model_wall_banner(b->mesh, TB_HUE(39, 5)));
    fence = keep(b, tb_model_fence(b->mesh));
    for( int i = 0; i < 2; i++ )
        grave[i] = keep(b, tb_model_gravestone(b->mesh, i));
    for( int i = 0; i < 3; i++ )
        raise_walls(p, &keeps[i], castle_wall, wall);
    /* The curtain wall, seen from inside. */
    for( int i = 5; i < 46; i++ )
    {
        place_wall(b, wall[0], i, 47, 0, 0, 0);
        place_wall(b, wall[0], i, 4, 2, 0, 0);
        land_shade(p->land, (float)i, 47, 2, 0.22f);
        land_shade(p->land, (float)i, 5, 2, 0.22f);
        if( i > 5 && (i < 24 || i > 27) )
        {
            place_wall(b, wall[0], 4, i, 3, 0, 0);
            land_shade(p->land, 5, (float)i, 2, 0.22f);
        }
    }
    {
        static const float at[][3] = {
            { 31.0f, 13.0f, 0 }, { 31.0f, 39.0f, 0 }, { 44.9f, 13.0f, 1 }, { 44.9f, 39.0f, 1 },
            { 6.0f, 6.2f, 0 },   { 6.0f, 45.8f, 0 },  { 25.4f, 45.8f, 0 }, { 25.4f, 6.2f, 0 },
            { 5.6f, 22.6f, 1 },  { 5.6f, 29.4f, 1 },
        };
        for( int i = 0; i < 10; i++ )
            stand_wide(p, tower[(int)at[i][2]], at[i][0], at[i][1], i * 77, 3, 2.0f);
    }
    /* Banners and beds along the keep. */
    for( int i = 0; i < 24; i++ )
    {
        float const z = 14.5f + (float)i;
        if( i % 4 == 1 && fabsf(z - 26) > 2 )
        {
            struct TbItem* const flag = place(b, banner, 31.9f, z, 512);
            flag->x += 64;
        }
        if( fabsf(z - 26) > 2 && z > 15.5f && z < 36.5f )
        {
            if( i % 3 == 0 )
                stand(p, p->kit.bush[i & 3], 31.2f, z, i * 111, 0.5f);
            else
                place(b, p->kit.flowers[i & 3], 31.3f, z, i * 111);
        }
    }
    stand_wide(p, fountain, 25, 19, 0, 2, 1.0f);
    stand_wide(p, fountain, 25, 33, 0, 2, 1.0f);
    /* The green: a tree, benches, clipped bushes round it. */
    stand(p, p->kit.oak[2], 20.6f, 26, 0, 1.8f);
    for( int i = 0; i < 8; i++ )
    {
        float const a = ((float)i + 0.5f) * TAU / 8, c = cosf(a), s = sinf(a);
        stand(p, p->kit.bush[i & 3], 20.6f + 2.3f * c, 26 + 2.3f * s, i * 111, 0.5f);
        if( i & 1 )
            stand(p, bench, 20.6f + 6.4f * c, 26 + 6.4f * s, facing(20.6f + c, 26 + s, 20.6f, 26), 0.5f);
    }
    /* The graveyard, inside its fence. */
    for( int i = 0; i < 20; i++ )
        stand(p, grave[i % 3 == 0], 7.6f + (float)(i % 5) * 1.3f, 14.6f + (float)(i / 5) * 1.7f, 0, 0.4f);
    for( int i = 0; i < 7; i++ )
    {
        place(b, fence, 7.2f + (float)i, 13.6f, 0);
        if( i != 3 )
            place(b, fence, 7.2f + (float)i, 21.4f, 0);
        place(b, fence, 13.8f, 14.1f + (float)i, 512);
    }
    reserve(b, 7, 14, 7, 7);
    company(p, 25.6f, 26.2f, 3, 1);
    company(p, 16.4f, 25.8f, 2, 2);
    company(p, 23.0f, 21.4f, 2, 3);
    company(p, 19.0f, 31.6f, 3, 4);
    company(p, 29.0f, 30.4f, 2, 5);
    person(p, FOLK_GUARD, 31.0f, 24.2f, 20, 24);
    person(p, FOLK_GUARD, 31.0f, 27.8f, 20, 28);
    person(p, FOLK_GUARD, 7.6f, 24.2f, 20, 24);
    person(p, FOLK_GUARD, 7.6f, 27.8f, 20, 28);
    person(p, FOLK_MONK, 12.6f, 22.4f, 10, 18);
    person(p, FOLK_WIZARD, 27.6f, 21.6f, 25, 19);
    person(p, FOLK_KNIGHT, 28.6f, 35.0f, 28, 26);
    person(p, FOLK_WOMAN_BLUE, 23.4f, 32.0f, 25, 33);
    plant(p, (struct TbPlanting){ 6, 7, 12, 18, 38, 1 }, 43);
    land_finish(b, p->land);
}

/* ---- The swamp --------------------------------------------------------- */

static void
build_swamp(struct TbBuilder* b)
{
    static const struct TbSoil soil[] = {
        { 0, 0, 0, -1, false },
        { 0, 0, 0, TB_TEXTURE_MARSH, true },
    };
    struct TbPlace place_ = { .b = b }, *const p = &place_;
    struct ToriDraw_Model *tree[4], *roots[3], *lilies, *frog, *rat;
    p->land = land_new(b, soil, (struct TbSoil){ 24, 3, 20, -1, false });
    land_tint(
        p->land, (struct TbSoil){ 22, 5, 24, -1, false }, (struct TbSoil){ 29, 5, 23, -1, false }, 8,
        0.0f, 55);
    for( int x = 0; x <= PLACE_TILES; x++ )
        for( int z = 0; z <= PLACE_TILES; z++ )
        {
            float const fx = (float)x, fz = (float)z;
            float const v = land_noise(fx, fz, 8.5f, 57) + 0.45f * land_noise(fx, fz, 3.6f, 58);
            float const pond = v - 0.34f;
            p->land->field[x][z] = pond * 3;
            /* Hummocks that shelve to the water. */
            b->height[x][z] =
                pond > 0 ? 40 : 30 + (int)lrintf(pond * 105 + 7 * land_noise(fx, fz, 2.2f, 59));
            if( x < PLACE_TILES && z < PLACE_TILES )
            {
                p->land->over[x][z] = 1;
                if( pond > -0.16f )
                    p->land->tint[x][z] = (struct TbSoil){ 27, 3, 17, -1, false };
            }
        }
    add_camera(b, 26, 26, 1280, 132, 1650);
    add_camera(b, 26, 26, 992, 128, 1000);
    add_camera(b, 26, 26, 200, 128, 1650);
    add_camera(b, 24, 28, 560, 140, 1650);
    add_camera(b, 28, 24, 1800, 150, 1650);
    add_camera(b, 26, 22, 760, 128, 1000);
    add_camera(b, 22, 26, 1536, 180, 1900);
    add_camera(b, 26, 26, 40, 250, 2400);
    place_kit(p, 24, 4, TB_HUE(27, 2), 15);
    dye(p->kit.reeds, 12, 19, 14, 3, -6);
    for( int i = 0; i < 4; i++ )
        tree[i] = keep(b, tb_model_swamp_tree(b->mesh, i));
    for( int i = 0; i < 3; i++ )
        roots[i] = keep(b, tb_model_swamp_roots(b->mesh, i));
    lilies = keep(b, tb_model_lilies(b->mesh));
    frog = keep(b, tb_model_frog(b->mesh));
    rat = keep(b, tb_model_rat(b->mesh));
    for( int z = 1; z < PLACE_TILES - 1; z++ )
        for( int x = 1; x < PLACE_TILES - 1; x++ )
        {
            float const px = (float)x + between(b, 0.25f, 0.75f);
            float const pz = (float)z + between(b, 0.25f, 0.75f);
            float const wet = p->land->field[x][z];
            int const roll = pick(b, 100), which = pick(b, 12), yaw = pick(b, 2048);
            bool clear = false;
            for( int i = 0; i < b->scene->camera_count; i++ )
            {
                float const dx = px - (float)b->scene->cameras[i].x / TILE;
                float const dz = pz - (float)b->scene->cameras[i].z / TILE;
                clear |= dx * dx + dz * dz < 12;
            }
            if( wet > 0.35f )
            {
                if( roll < 7 )
                    place(b, roots[which % 3], px, pz, yaw);
                else if( roll < 22 )
                    place(b, lilies, px, pz, yaw)->y = 38;
            }
            else if( wet > -0.5f )
            {
                /* The edge is where things grow. */
                if( roll < 14 )
                    place(b, p->kit.reeds, px, pz, yaw);
                else if( roll < 24 )
                    stand(p, roots[which % 3], px, pz, yaw, 0.6f);
                else if( roll < 28 )
                    stand(p, p->kit.rock[which % 3], px, pz, yaw, 0.4f);
            }
            else if( roll < 5 && !clear )
                stand(p, tree[which & 3], px, pz, yaw, 1.5f);
            else if( roll < 9 )
                stand(p, p->kit.fern[which & 3], px, pz, yaw, 0.4f);
            else if( roll < 24 )
                place(b, p->grass[which % 3], px, pz, yaw);
            else if( roll < 32 )
                place(b, p->scuffs[which % 3], px, pz, yaw);
        }
    for( int i = 0; i < 26; i++ )
    {
        float const x = between(b, 8, 44), z = between(b, 8, 44);
        int const yaw = pick(b, 2048);
        if( p->land->field[(int)x][(int)z] < -0.4f )
        {
            place_mover(b, i % 3 ? frog : rat, x, z, yaw);
            land_shade(p->land, x, z, 1.2f, 0.2f);
        }
    }
    {
        static const enum TbTownsfolk who[4] = { FOLK_MAN, FOLK_MAN_GREEN, FOLK_WOMAN_BLUE, FOLK_WIZARD };
        for( int i = 0, set = 0; i < 40 && set < 4; i++ )
        {
            float const x = between(b, 21, 31), z = between(b, 21, 31);
            if( p->land->field[(int)x][(int)z] > -0.5f )
                continue;
            person(p, who[set++], x, z, 26, 26);
        }
    }
    land_finish(b, p->land);
}

/* ---- The falls --------------------------------------------------------- */

/** The river's middle: it winds. */
static float
falls_centre(float z)
{
    return 26 + 2.4f * sinf(z * 0.19f) + 1.1f * sinf(z * 0.43f + 1);
}

/** How high the river runs. It drops twice. */
static int
falls_bed(int z)
{
    return z > 31 ? -560 : z > 17 ? -200 : 0;
}

static void
build_falls(struct TbBuilder* b)
{
    static const struct TbSoil soil[] = {
        { 0, 0, 0, -1, false },
        { 0, 0, 0, TB_TEXTURE_RIVER, true },
    };
    static const int drops[2] = { 31, 17 };
    struct TbSoil const earth = { 6, 5, 27, -1, false };
    struct TbPlace place_ = { .b = b }, *const p = &place_;
    struct ToriDraw_Model *sheet[2][3], *foam[4], *heap[4];
    p->land = land_new(b, soil, (struct TbSoil){ 5, 4, 24, -1, false });
    land_tint(p->land, (struct TbSoil){ 9, 5, 26, -1, false }, earth, 7, 0.1f, 65);
    for( int x = 0; x <= PLACE_TILES; x++ )
        for( int z = 0; z <= PLACE_TILES; z++ )
        {
            float const fx = (float)x, fz = (float)z;
            float const wide = 4.3f + 0.8f * land_noise(0, fz, 5, 66);
            float const away = fabsf(fx - falls_centre(fz)) - wide;
            float const rise = away < 0 ? 0 : away < 5 ? away * 52 : 260 + (away - 5) * 9;
            float const rough = away < 0.5f ? 0 : 34 * land_noise(fx, fz, 3.1f, 67);
            bool const rock = fz > 17.5f && fz < 19.5f && fabsf(fx - falls_centre(18) - 0.5f) < 1.4f;
            p->land->field[x][z] = rock ? -0.8f : -away;
            b->height[x][z] = falls_bed(z) - (int)lrintf(rise + rough) - (rock ? 26 : 0);
            if( x < PLACE_TILES && z < PLACE_TILES )
            {
                p->land->over[x][z] = 1;
                if( away < 2.4f )
                    p->land->tint[x][z] = earth;
            }
        }
    add_camera(b, 26, 16, 0, 200, 1650);
    add_camera(b, 26, 15, 200, 160, 1500);
    add_camera(b, 26, 16, 1850, 150, 1300);
    add_camera(b, 26, 29, 1800, 150, 1500);
    add_camera(b, 25, 30, 260, 180, 1300);
    add_camera(b, 26, 32, 1000, 330, 1650);
    add_camera(b, 26, 20, 1024, 260, 1650);
    add_camera(b, 26, 24, 600, 250, 2300);
    place_kit(p, 10, 4, TB_HUE(5, 4), 18);
    for( int i = 0; i < 3; i++ )
    {
        sheet[0][i] = keep(b, tb_model_falls(b->mesh, 366, i));
        sheet[1][i] = keep(b, tb_model_falls(b->mesh, 206, i));
        dye(p->kit.rock[i], 0, 63, 5, 4, -14);
    }
    for( int i = 0; i < 4; i++ )
    {
        foam[i] = keep(b, tb_model_foam(b->mesh, 9 + i * 3));
        heap[i] = keep(b, tb_model_boulders(b->mesh, 4 + i * 2, 40 + (float)i * 14));
    }
    for( int d = 0; d < 2; d++ )
        for( int x = 14; x < 38; x++ )
        {
            float const here = p->land->field[x][drops[d]], next = p->land->field[x + 1][drops[d]];
            struct TbItem* fall;
            if( here < 0.1f && next < 0.1f )
                continue;
            fall = place(b, sheet[d][x % 3], (float)x + 0.5f, (float)drops[d] + 0.1f, 0);
            fall->y = falls_bed(drops[d]) + 4;
            for( int row = 0; row < 2; row++ )
            {
                float const at = (float)x + between(b, 0.3f, 0.7f);
                struct TbItem* const spray = place(
                    b, foam[(x + row) & 3], at, (float)drops[d] - 0.5f - (float)row * 0.7f, x * 300 & 1024);
                spray->y = falls_bed(drops[d]) + 2;
            }
            if( here < 0.1f || next < 0.1f )
            {
                /* Boulders where a fall meets its bank. */
                stand(p, heap[3], (float)x + (here < 0.1f ? -0.1f : 1.1f), (float)drops[d] - 0.2f, x * 90, 0.6f);
                stand(p, heap[2], (float)x + (here < 0.1f ? -0.3f : 1.3f), (float)drops[d] + 0.9f, x * 70, 0.6f);
            }
        }
    /* Boulders along both banks, a few out in the stream. */
    for( int z = 3; z < 49; z++ )
        for( int side = -1; side <= 1; side += 2 )
        {
            float const wide = 4.3f + 0.8f * land_noise(0, (float)z, 5, 66);
            float const out = between(b, -0.3f, 1.3f), roll = between(b, 0, 1);
            float const x = falls_centre((float)z) + (float)side * (wide + out);
            int const yaw = pick(b, 2048);
            if( roll < 0.42f )
                stand(p, heap[z & 3], x, (float)z + 0.4f, yaw, 0.6f);
            else if( roll < 0.5f )
                place(b, heap[z & 1], falls_centre((float)z) + (float)side * 2.6f, (float)z + 0.5f, yaw);
        }
    stand(p, p->kit.crate, 27.6f, 18.7f, 200, 0.3f)->y -= 6;
    {
        float const edge = falls_centre(12) - 5.6f;
        stand(p, p->kit.crate, edge - 0.6f, 12.4f, 100, 0.4f);
        stand(p, p->kit.crate, edge - 0.9f, 11.5f, 300, 0.4f);
        stand(p, p->kit.barrel, edge - 0.2f, 11.3f, 0, 0.4f);
        person(p, FOLK_MAN_RED, edge - 0.1f, 13.2f, 26, 13);
        person(p, FOLK_MAN_GREEN, edge - 0.9f, 14.4f, 26, 17);
        person(p, FOLK_MAN, falls_centre(22) + 5.5f, 22.5f, 26, 22);
        person(p, FOLK_MONK, falls_centre(26) - 5.6f, 26.5f, 26, 30);
        person(p, FOLK_WOMAN_BLUE, falls_centre(36) + 5.6f, 36.4f, 26, 32);
    }
    plant(p, (struct TbPlanting){ 2, 3, 6, 7, 16, 5 }, 63);
    land_finish(b, p->land);
}
