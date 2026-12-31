#include "tb_mesh.h"

#include "toridraw_model.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TB_TAU 6.28318530718f

struct TbMeshFace
{
    int corner[3];
    int hue;
    int light;
    int texture;
    int transparency;
    int frame;
    int priority;
    bool flat;
};

struct TbMesh
{
    struct TbRandom random;
    int vertex_count;
    int face_count;
    int frame_count;
    int texture;
    int transparency;
    int priority;
    int mapping;
    int frame;
    bool flat;
    struct TbVec vertices[TB_MESH_VERTICES_MAX];
    struct TbMeshFace faces[TB_MESH_FACES_MAX];
    int frames[TB_MESH_FACES_MAX][3];
    uint8_t frame_types[TB_MESH_FACES_MAX];
};

uint32_t
tb_random(struct TbRandom* random)
{
    uint32_t s;
    assert(random);
    s = random->state;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    random->state = s;
    return s;
}

float
tb_random_range(struct TbRandom* random, float low, float high)
{
    return low + (high - low) * ((float)(tb_random(random) & 0xFFFF) / 65535.0f);
}

static void
mesh_reset(struct TbMesh* mesh)
{
    mesh->vertex_count = 0;
    mesh->face_count = 0;
    mesh->frame_count = 0;
    mesh->texture = -1;
    mesh->transparency = 0;
    mesh->priority = 0;
    mesh->mapping = 0;
    mesh->frame = -1;
    mesh->flat = false;
}

struct TbMesh*
tb_mesh_new(uint32_t seed)
{
    struct TbMesh* mesh = malloc(sizeof(*mesh));
    assert(mesh);
    assert(seed != 0);
    mesh_reset(mesh);
    mesh->random.state = seed;
    return mesh;
}

void
tb_mesh_free(struct TbMesh* mesh)
{
    free(mesh);
}

struct TbRandom*
tb_mesh_random(struct TbMesh* mesh)
{
    assert(mesh);
    return &mesh->random;
}

void
tb_mesh_texture(struct TbMesh* mesh, int texture)
{
    assert(mesh);
    assert(texture < TB_TEXTURE_COUNT);
    mesh->texture = texture;
}

void
tb_mesh_transparency(struct TbMesh* mesh, int transparency)
{
    assert(mesh);
    mesh->transparency = transparency;
}

void
tb_mesh_priority(struct TbMesh* mesh, int priority)
{
    assert(mesh);
    assert(priority >= 0);
    assert(priority < 12);
    mesh->priority = priority;
}

void
tb_mesh_mapping(struct TbMesh* mesh, int render_type)
{
    assert(mesh);
    assert(render_type >= 0);
    assert(render_type <= 3);
    mesh->mapping = render_type;
}

void
tb_mesh_frame(struct TbMesh* mesh, int corner, int u_end, int v_end)
{
    assert(mesh);
    mesh->frame = mesh->frame_count++;
    mesh->frames[mesh->frame][0] = corner;
    mesh->frames[mesh->frame][1] = u_end;
    mesh->frames[mesh->frame][2] = v_end;
    mesh->frame_types[mesh->frame] = 0;
}

int
tb_vertex(struct TbMesh* mesh, float x, float y, float z)
{
    assert(mesh);
    assert(mesh->vertex_count < TB_MESH_VERTICES_MAX);
    mesh->vertices[mesh->vertex_count] = tb_vec(x, y, z);
    return mesh->vertex_count++;
}

void
tb_face(struct TbMesh* mesh, int a, int b, int c, int hue, int light)
{
    struct TbMeshFace* face;
    assert(mesh);
    assert(mesh->face_count < TB_MESH_FACES_MAX);
    face = &mesh->faces[mesh->face_count++];
    /* The library's front faces wind the other way round. */
    face->corner[0] = a;
    face->corner[1] = c;
    face->corner[2] = b;
    face->hue = hue;
    face->light = light;
    face->texture = mesh->texture;
    face->transparency = mesh->transparency;
    face->priority = mesh->priority;
    face->flat = mesh->flat;
    face->frame = mesh->texture >= 0 ? mesh->frame : -1;
}

void
tb_quad(struct TbMesh* mesh, int a, int b, int c, int d, int hue, int light)
{
    int frame = -1;
    assert(mesh);
    if( mesh->texture >= 0 )
    {
        frame = mesh->frame_count++;
        mesh->frames[frame][0] = a;
        mesh->frames[frame][1] = b;
        mesh->frames[frame][2] = d;
        mesh->frame_types[frame] = (uint8_t)mesh->mapping;
    }
    tb_face(mesh, a, b, c, hue, light);
    mesh->faces[mesh->face_count - 1].frame = frame;
    tb_face(mesh, a, c, d, hue, light);
    mesh->faces[mesh->face_count - 1].frame = frame;
}

void
tb_panel(
    struct TbMesh* mesh, struct TbVec a, struct TbVec b, struct TbVec c, struct TbVec d, int hue,
    int light)
{
    int const first = tb_vertex(mesh, a.x, a.y, a.z);
    tb_vertex(mesh, b.x, b.y, b.z);
    tb_vertex(mesh, c.x, c.y, c.z);
    tb_vertex(mesh, d.x, d.y, d.z);
    /* A textured panel keeps per-corner light: the textured-gouraud path. */
    mesh->flat = mesh->texture < 0;
    tb_quad(mesh, first, first + 1, first + 2, first + 3, hue, light);
    mesh->flat = false;
}

void
tb_sheet(
    struct TbMesh* mesh, struct TbVec a, struct TbVec b, struct TbVec c, struct TbVec d, int hue,
    int light)
{
    tb_panel(mesh, a, b, c, d, hue, light);
    tb_panel(mesh, b, a, d, c, hue, light - 3);
}

void
tb_box(struct TbMesh* mesh, struct TbVec low, struct TbVec high, int hue, int light)
{
    float const x0 = low.x, y0 = low.y, z0 = low.z;
    float const x1 = high.x, y1 = high.y, z1 = high.z;
    tb_panel(
        mesh, tb_vec(x0, y0, z0), tb_vec(x1, y0, z0), tb_vec(x1, y1, z0), tb_vec(x0, y1, z0), hue,
        light);
    tb_panel(
        mesh, tb_vec(x1, y0, z1), tb_vec(x0, y0, z1), tb_vec(x0, y1, z1), tb_vec(x1, y1, z1), hue,
        light);
    tb_panel(
        mesh, tb_vec(x0, y0, z1), tb_vec(x0, y0, z0), tb_vec(x0, y1, z0), tb_vec(x0, y1, z1), hue,
        light);
    tb_panel(
        mesh, tb_vec(x1, y0, z0), tb_vec(x1, y0, z1), tb_vec(x1, y1, z1), tb_vec(x1, y1, z0), hue,
        light);
    tb_panel(
        mesh, tb_vec(x0, y0, z1), tb_vec(x1, y0, z1), tb_vec(x1, y0, z0), tb_vec(x0, y0, z0), hue,
        light + 3);
}

void
tb_loft(
    struct TbMesh* mesh, int sides, int ring_count, const struct TbRing* rings, int hue, int light,
    bool cap)
{
    int first;
    assert(mesh);
    assert(rings);
    assert(sides >= 3);
    first = mesh->vertex_count;
    for( int j = 0; j < ring_count; j++ )
        for( int i = 0; i < sides; i++ )
        {
            float const angle = ((float)i + 0.5f) * TB_TAU / (float)sides;
            tb_vertex(
                mesh, rings[j].x + rings[j].radius_x * cosf(angle), rings[j].y,
                rings[j].z + rings[j].radius_z * sinf(angle));
        }
    for( int j = 0; j + 1 < ring_count; j++ )
        for( int i = 0; i < sides; i++ )
        {
            int const next = (i + 1) % sides;
            int const row = first + j * sides;
            tb_quad(mesh, row + i, row + next, row + sides + next, row + sides + i, hue, light);
        }
    if( cap )
    {
        int const top = tb_vertex(mesh, rings[0].x, rings[0].y, rings[0].z);
        for( int i = 0; i < sides; i++ )
            tb_face(mesh, top, first + (i + 1) % sides, first + i, hue, light);
    }
}

void
tb_tube(
    struct TbMesh* mesh, struct TbVec from, struct TbVec to, float radius_from, float radius_to,
    int sides, int hue, int light)
{
    float dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    float const length = sqrtf(dx * dx + dy * dy + dz * dz);
    float ux, uy, uz, wx, wy, wz, along, size;
    int first, cap_from, cap_to;

    assert(mesh);
    assert(length > 0.0f);
    dx /= length;
    dy /= length;
    dz /= length;
    /* Any direction not along the tube, made square to it. */
    ux = fabsf(dx) > 0.8f ? 0.0f : 1.0f;
    uy = 0.0f;
    uz = fabsf(dx) > 0.8f ? 1.0f : 0.0f;
    along = ux * dx + uz * dz;
    ux -= along * dx;
    uy -= along * dy;
    uz -= along * dz;
    size = sqrtf(ux * ux + uy * uy + uz * uz);
    ux /= size;
    uy /= size;
    uz /= size;
    wx = uy * dz - uz * dy;
    wy = uz * dx - ux * dz;
    wz = ux * dy - uy * dx;

    first = mesh->vertex_count;
    for( int i = 0; i < sides; i++ )
    {
        float const angle = ((float)i + 0.5f) * TB_TAU / (float)sides;
        float const c = cosf(angle), s = sinf(angle);
        float const ox = ux * c + wx * s, oy = uy * c + wy * s, oz = uz * c + wz * s;
        tb_vertex(
            mesh, from.x + radius_from * ox, from.y + radius_from * oy, from.z + radius_from * oz);
        tb_vertex(mesh, to.x + radius_to * ox, to.y + radius_to * oy, to.z + radius_to * oz);
    }
    for( int i = 0; i < sides; i++ )
    {
        int const next = (i + 1) % sides;
        tb_quad(
            mesh, first + 2 * i, first + 2 * next, first + 2 * next + 1, first + 2 * i + 1, hue,
            light);
    }
    cap_from = tb_vertex(mesh, from.x, from.y, from.z);
    cap_to = tb_vertex(mesh, to.x, to.y, to.z);
    for( int i = 0; i < sides; i++ )
    {
        int const next = (i + 1) % sides;
        tb_face(mesh, cap_from, first + 2 * next, first + 2 * i, hue, light);
        tb_face(mesh, cap_to, first + 2 * i + 1, first + 2 * next + 1, hue, light);
    }
}

static int
clump_light(struct TbMesh* mesh, int light, int variation)
{
    if( variation == 0 )
        return light;
    return light + (int)(tb_random(&mesh->random) % (uint32_t)variation) - variation / 2;
}

void
tb_clump(
    struct TbMesh* mesh, struct TbVec centre, struct TbVec radius, int sides, int bands, int hue,
    int light, float unevenness, int light_variation)
{
    int top, first, bottom;
    assert(mesh);
    assert(sides >= 3);
    assert(bands >= 2);
    top = tb_vertex(mesh, centre.x, centre.y - radius.y, centre.z);
    first = mesh->vertex_count;
    for( int j = 1; j < bands; j++ )
        for( int i = 0; i < sides; i++ )
        {
            float const angle = ((float)i + (float)(j & 1) * 0.5f) * TB_TAU / (float)sides;
            float const tilt = (float)j * (TB_TAU / 2.0f) / (float)bands;
            float const k = 1.0f + tb_random_range(&mesh->random, -unevenness, unevenness);
            tb_vertex(
                mesh, centre.x + radius.x * k * sinf(tilt) * cosf(angle),
                centre.y - radius.y * k * cosf(tilt),
                centre.z + radius.z * k * sinf(tilt) * sinf(angle));
        }
    bottom = tb_vertex(mesh, centre.x, centre.y + radius.y * 0.8f, centre.z);
    for( int i = 0; i < sides; i++ )
    {
        int const next = (i + 1) % sides;
        int const last = first + (bands - 2) * sides;
        tb_face(
            mesh, top, first + next, first + i, hue, clump_light(mesh, light, light_variation));
        for( int j = 0; j < bands - 2; j++ )
        {
            int const row = first + j * sides;
            tb_quad(
                mesh, row + i, row + next, row + sides + next, row + sides + i, hue,
                clump_light(mesh, light, light_variation));
        }
        tb_face(mesh, bottom, last + i, last + next, hue, light - 4);
    }
}

/* ---- Finishing --------------------------------------------------------- */

/* The vertex kernels read eight-aligned arrays in fours, past the end. */
static void*
model_array(int count, size_t size)
{
    size_t const bytes = (((size_t)count + 8) * size + 31) & ~(size_t)15;
    void* p = calloc(1, bytes);
    assert(p);
    return p;
}

static struct TbVec
face_normal(const struct TbMesh* mesh, const struct TbMeshFace* face)
{
    struct TbVec const a = mesh->vertices[face->corner[0]];
    struct TbVec const b = mesh->vertices[face->corner[1]];
    struct TbVec const c = mesh->vertices[face->corner[2]];
    float const ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
    float const wx = c.x - a.x, wy = c.y - a.y, wz = c.z - a.z;
    struct TbVec n = tb_vec(uy * wz - uz * wy, uz * wx - ux * wz, ux * wy - uy * wx);
    float const length = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z) + 1e-3f;
    return tb_vec(n.x / length, n.y / length, n.z / length);
}

static int
lit(const struct TbMeshFace* face, struct TbVec n)
{
    float const length = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z) + 1e-3f;
    float const facing = -(n.x * 0.50f + n.y * 0.62f + n.z * 0.60f) / length;
    /* A textured face stores light alone, 0..127; a solid one stores a colour. */
    int const light = face->texture >= 0 ? 74 + (int)(36.0f * facing)
                                         : (int)((float)face->light * (0.70f + 0.46f * facing));
    return light < 2 ? 2 : light > 124 ? 124 : light;
}

struct ToriDraw_Model*
tb_mesh_finish(struct TbMesh* mesh, bool hd)
{
    struct ToriDraw_Model* m;
    struct TbVec* normals;
    bool textured = false, translucent = false, prioritised = false;
    float radius = 0.0f, low = 1e9f, high = -1e9f;
    int nv, nf;

    assert(mesh);
    assert(mesh->face_count > 0);
    nv = mesh->vertex_count;
    nf = mesh->face_count;
    m = calloc(1, hd ? sizeof(struct ToriDraw_ModelHD) : sizeof(struct ToriDraw_Model));
    assert(m);
    normals = calloc((size_t)nv, sizeof(*normals));
    assert(normals);

    m->vertex_count = nv;
    m->face_count = nf;
    m->vertices_x = model_array(nv, sizeof(vertexint_t));
    m->vertices_y = model_array(nv, sizeof(vertexint_t));
    m->vertices_z = model_array(nv, sizeof(vertexint_t));
    m->face_indices_a = model_array(nf, sizeof(faceint_t));
    m->face_indices_b = model_array(nf, sizeof(faceint_t));
    m->face_indices_c = model_array(nf, sizeof(faceint_t));
    m->face_colors_a = model_array(nf, sizeof(hsl16_t));
    m->face_colors_b = model_array(nf, sizeof(hsl16_t));
    m->face_colors_c = model_array(nf, sizeof(hsl16_t));

    for( int i = 0; i < nf; i++ )
    {
        const struct TbMeshFace* face = &mesh->faces[i];
        struct TbVec const n = face_normal(mesh, face);
        for( int k = 0; k < 3; k++ )
        {
            normals[face->corner[k]].x += n.x;
            normals[face->corner[k]].y += n.y;
            normals[face->corner[k]].z += n.z;
        }
        textured |= face->texture >= 0;
        translucent |= face->transparency != 0;
        prioritised |= face->priority != 0;
    }
    for( int i = 0; i < nv; i++ )
    {
        struct TbVec const v = mesh->vertices[i];
        float const r = sqrtf(v.x * v.x + v.z * v.z);
        m->vertices_x[i] = (vertexint_t)lrintf(v.x);
        m->vertices_y[i] = (vertexint_t)lrintf(v.y);
        m->vertices_z[i] = (vertexint_t)lrintf(v.z);
        radius = r > radius ? r : radius;
        low = v.y < low ? v.y : low;
        high = v.y > high ? v.y : high;
    }
    if( textured || hd )
    {
        m->face_textures = model_array(nf, sizeof(faceint_t));
        m->face_texture_coords = model_array(nf, sizeof(faceint_t));
        m->textured_p_coordinate = model_array(mesh->frame_count, sizeof(faceint_t));
        m->textured_m_coordinate = model_array(mesh->frame_count, sizeof(faceint_t));
        m->textured_n_coordinate = model_array(mesh->frame_count, sizeof(faceint_t));
        m->textured_face_count = mesh->frame_count;
        /* The authored colour, which is what an HD material is tinted by. A face
         * given none is tinted white, which leaves the material alone. */
        m->face_colors = model_array(nf, sizeof(hsl16_t));
        for( int i = 0; i < nf; i++ )
        {
            const struct TbMeshFace* face = &mesh->faces[i];
            m->face_colors[i] =
                (hsl16_t)(face->light ? face->hue << 7 | face->light : TB_HUE(8, 0) << 7 | 100);
        }
        for( int i = 0; i < mesh->frame_count; i++ )
        {
            m->textured_p_coordinate[i] = (faceint_t)mesh->frames[i][0];
            m->textured_m_coordinate[i] = (faceint_t)mesh->frames[i][1];
            m->textured_n_coordinate[i] = (faceint_t)mesh->frames[i][2];
        }
        if( hd )
        {
            m->texture_render_types = model_array(mesh->frame_count, sizeof(uint8_t));
            memcpy(m->texture_render_types, mesh->frame_types, (size_t)mesh->frame_count);
        }
    }
    if( translucent )
        m->face_alphas = model_array(nf, sizeof(alphaint_t));
    if( prioritised )
        m->face_priorities = model_array(nf / 2 + 1, sizeof(uint8_t));

    for( int i = 0; i < nf; i++ )
    {
        const struct TbMeshFace* face = &mesh->faces[i];
        int const colour = face->texture >= 0 ? 0 : face->hue << 7;
        m->face_indices_a[i] = (faceint_t)face->corner[0];
        m->face_indices_b[i] = (faceint_t)face->corner[1];
        m->face_indices_c[i] = (faceint_t)face->corner[2];
        m->face_colors_a[i] = (hsl16_t)(colour | lit(face, normals[face->corner[0]]));
        m->face_colors_b[i] = (hsl16_t)(colour | lit(face, normals[face->corner[1]]));
        m->face_colors_c[i] =
            face->flat ? TORIDRAWHSL16_FLAT
                       : (hsl16_t)(colour | lit(face, normals[face->corner[2]]));
        if( m->face_textures )
        {
            m->face_textures[i] = (faceint_t)face->texture;
            m->face_texture_coords[i] = (faceint_t)face->frame;
        }
        if( m->face_alphas )
            m->face_alphas[i] = (alphaint_t)face->transparency;
        if( m->face_priorities )
            m->face_priorities[i >> 1] |= (uint8_t)(face->priority << ((i & 1) * 4));
    }

    m->has_bounds_cylinder = true;
    m->bounds_cylinder.min_y = (int)floorf(low);
    m->bounds_cylinder.max_y = (int)ceilf(high);
    m->bounds_cylinder.radius = (int)radius + 1;
    m->bounds_cylinder.center_to_top_edge = (int)sqrtf(radius * radius + low * low) + 1;
    m->bounds_cylinder.center_to_bottom_edge = (int)sqrtf(radius * radius + high * high) + 1;
    m->bounds_cylinder.min_z_depth_any_rotation =
        (-low > high ? m->bounds_cylinder.center_to_top_edge
                     : m->bounds_cylinder.center_to_bottom_edge);

    free(normals);
    mesh_reset(mesh);
    return m;
}

void
tb_model_free(struct ToriDraw_Model* m)
{
    if( !m )
        return;
    free(m->vertices_x);
    free(m->vertices_y);
    free(m->vertices_z);
    free(m->face_indices_a);
    free(m->face_indices_b);
    free(m->face_indices_c);
    free(m->face_colors_a);
    free(m->face_colors_b);
    free(m->face_colors_c);
    free(m->face_colors);
    free(m->face_textures);
    free(m->face_texture_coords);
    free(m->textured_p_coordinate);
    free(m->textured_m_coordinate);
    free(m->textured_n_coordinate);
    free(m->texture_render_types);
    free(m->face_alphas);
    free(m->face_priorities);
    free(m);
}
