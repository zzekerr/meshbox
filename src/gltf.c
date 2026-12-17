#define _CRT_SECURE_NO_WARNINGS
#include "mesh.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char type;
    int start, end, size, skip;
} Tok;

typedef struct {
    unsigned char *p;
    size_t n;
} Buf;

typedef struct {
    const char *s;
    int len, pos;
    Tok *t;
    int nt, cap;
    Buf *bufs;
    int nbufs;
    Mesh *m;
} Gltf;

typedef struct {
    const unsigned char *p;
    int count, comps, type, size, stride, norm;
} Acc;

static void ws(Gltf *g)
{
    while (g->pos < g->len && strchr(" \t\r\n", g->s[g->pos]))
        g->pos++;
}

static int value(Gltf *g, int depth)
{
    ws(g);
    if (g->pos >= g->len || depth > 64)
        return 0;
    if (g->nt == g->cap) {
        g->cap = g->cap ? g->cap * 2 : 1024;
        g->t = realloc(g->t, g->cap * sizeof *g->t);
    }
    int k = g->nt++;
    Tok *t = &g->t[k];
    char c = g->s[g->pos];
    t->start = g->pos;
    t->size = 0;
    if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        g->t[k].type = c;
        g->pos++;
        for (;;) {
            ws(g);
            if (g->pos >= g->len)
                return 0;
            if (g->s[g->pos] == close) {
                g->pos++;
                break;
            }
            if (c == '{') {
                if (!value(g, depth + 1))
                    return 0;
                ws(g);
                if (g->pos >= g->len || g->s[g->pos] != ':')
                    return 0;
                g->pos++;
            }
            if (!value(g, depth + 1))
                return 0;
            g->t[k].size++;
            ws(g);
            if (g->pos < g->len && g->s[g->pos] == ',')
                g->pos++;
        }
    } else if (c == '"') {
        t->type = 's';
        t->start = ++g->pos;
        while (g->pos < g->len && g->s[g->pos] != '"')
            g->pos += g->s[g->pos] == '\\' ? 2 : 1;
        if (g->pos >= g->len)
            return 0;
        t->end = g->pos++;
        t->skip = g->nt;
        return 1;
    } else {
        t->type = 'p';
        while (g->pos < g->len && !strchr(",}] \t\r\n", g->s[g->pos]))
            g->pos++;
    }
    g->t[k].end = g->pos;
    g->t[k].skip = g->nt;
    return 1;
}

static int field(Gltf *g, int obj, const char *name)
{
    if (obj < 0 || g->t[obj].type != '{')
        return -1;
    int k = obj + 1, n = (int)strlen(name);
    for (int i = 0; i < g->t[obj].size; i++) {
        Tok *key = &g->t[k];
        if (key->end - key->start == n && memcmp(g->s + key->start, name, n) == 0)
            return k + 1;
        k = g->t[k + 1].skip;
    }
    return -1;
}

static int item(Gltf *g, int arr, int i)
{
    if (arr < 0 || g->t[arr].type != '[' || i < 0 || i >= g->t[arr].size)
        return -1;
    int k = arr + 1;
    while (i--)
        k = g->t[k].skip;
    return k;
}

static double num(Gltf *g, int t, double def)
{
    if (t < 0 || g->t[t].type != 'p')
        return def;
    return strtod(g->s + g->t[t].start, NULL);
}

static int inum(Gltf *g, int obj, const char *name, int def)
{
    return (int)num(g, field(g, obj, name), def);
}

static int is(Gltf *g, int t, const char *text)
{
    int n = (int)strlen(text);
    return t >= 0 && g->t[t].type == 's' && g->t[t].end - g->t[t].start == n &&
           memcmp(g->s + g->t[t].start, text, n) == 0;
}

static int flag(Gltf *g, int obj, const char *name)
{
    int t = field(g, obj, name);
    return t >= 0 && g->t[t].type == 'p' && g->s[g->t[t].start] == 't';
}

static unsigned char *read_all(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *p = size >= 0 ? malloc(size + 1) : NULL;
    if (p && fread(p, 1, size, f) != (size_t)size) {
        free(p);
        p = NULL;
    }
    fclose(f);
    *n = p ? size : 0;
    return p;
}

static int b64(char c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}

static Buf load_buffer(Gltf *g, int t, const char *dir, Buf bin)
{
    Buf b = {0};
    int uri = field(g, t, "uri");
    if (uri < 0) {
        if (bin.p) {
            b.p = malloc(bin.n);
            if (b.p) {
                memcpy(b.p, bin.p, bin.n);
                b.n = bin.n;
            }
        }
        return b;
    }
    const char *s = g->s + g->t[uri].start;
    int n = g->t[uri].end - g->t[uri].start;
    if (n > 5 && memcmp(s, "data:", 5) == 0) {
        const char *comma = memchr(s, ',', n);
        if (!comma)
            return b;
        b.p = malloc(n);
        unsigned bits = 0;
        int have = 0;
        for (const char *c = comma + 1; c < s + n && b.p; c++) {
            int v = b64(*c);
            if (v < 0)
                continue;
            bits = bits << 6 | v;
            have += 6;
            if (have >= 8) {
                have -= 8;
                b.p[b.n++] = (unsigned char)(bits >> have);
            }
        }
        return b;
    }
    char path[1024];
    int k = snprintf(path, sizeof path, "%s", dir);
    for (int i = 0; i < n && k < (int)sizeof path - 1; i++) {
        int hi, lo;
        if (s[i] == '%' && i + 2 < n && sscanf(s + i + 1, "%1x%1x", &hi, &lo) == 2) {
            path[k++] = (char)(hi * 16 + lo);
            i += 2;
        } else {
            path[k++] = s[i];
        }
    }
    path[k] = 0;
    b.p = read_all(path, &b.n);
    return b;
}

static int accessor(Gltf *g, int index, Acc *a)
{
    int t = item(g, field(g, 0, "accessors"), index);
    int view = item(g, field(g, 0, "bufferViews"), inum(g, t, "bufferView", -1));
    if (t < 0 || view < 0)
        return 0;
    int buf = inum(g, view, "buffer", -1);
    if (buf < 0 || buf >= g->nbufs || !g->bufs[buf].p)
        return 0;
    int type = field(g, t, "type");
    a->comps = is(g, type, "SCALAR") ? 1 : is(g, type, "VEC2") ? 2 : is(g, type, "VEC3") ? 3 : 0;
    a->type = inum(g, t, "componentType", 0);
    a->size = a->type == 5126 || a->type == 5125 ? 4 : a->type == 5122 || a->type == 5123 ? 2 : 1;
    a->count = inum(g, t, "count", 0);
    a->norm = flag(g, t, "normalized");
    a->stride = inum(g, view, "byteStride", a->comps * a->size);
    long long at = inum(g, view, "byteOffset", 0), len = inum(g, view, "byteLength", 0);
    long long off = inum(g, t, "byteOffset", 0);
    if (!a->comps || a->count <= 0 || a->stride <= 0 || at < 0 || off < 0 ||
        at + len > (long long)g->bufs[buf].n ||
        off + (long long)a->stride * (a->count - 1) + a->comps * a->size > len)
        return 0;
    a->p = g->bufs[buf].p + at + off;
    return 1;
}

static float comp(Acc *a, int i, int c)
{
    const unsigned char *q = a->p + (size_t)i * a->stride + c * a->size;
    float f;
    switch (a->type) {
    case 5126:
        memcpy(&f, q, 4);
        return f;
    case 5120:
        return a->norm ? fmaxf(*(signed char *)q / 127.0f, -1) : *(signed char *)q;
    case 5121:
        return a->norm ? *q / 255.0f : *q;
    case 5122: {
        short s;
        memcpy(&s, q, 2);
        return a->norm ? fmaxf(s / 32767.0f, -1) : s;
    }
    case 5123: {
        unsigned short s;
        memcpy(&s, q, 2);
        return a->norm ? s / 65535.0f : s;
    }
    }
    return 0;
}

static unsigned index_at(Acc *a, int i)
{
    const unsigned char *q = a->p + (size_t)i * a->stride;
    unsigned v = 0;
    memcpy(&v, q, a->size);
    return v;
}

// cofatora, aguenta escala não uniforme
static vec3 normal(mat4 *m, vec3 n)
{
    vec3 a = vec(m->m[0][0], m->m[1][0], m->m[2][0]);
    vec3 b = vec(m->m[0][1], m->m[1][1], m->m[2][1]);
    vec3 c = vec(m->m[0][2], m->m[1][2], m->m[2][2]);
    vec3 r = add(add(mul(cross(b, c), n.x), mul(cross(c, a), n.y)), mul(cross(a, b), n.z));
    return dot(a, cross(b, c)) < 0 ? mul(r, -1) : r;
}

static int add_space(Mesh *m, int nv, int ni)
{
    Vertex *v = realloc(m->v, (size_t)(m->nv + nv) * sizeof *v);
    if (v)
        m->v = v;
    int *idx = realloc(m->idx, (size_t)(m->ni + ni) * sizeof *idx);
    if (idx)
        m->idx = idx;
    return v && idx;
}

static void primitive(Gltf *g, int prim, mat4 *m)
{
    int attrs = field(g, prim, "attributes");
    Acc pos, nor, uv, idx;
    if (inum(g, prim, "mode", 4) != 4 || !accessor(g, inum(g, attrs, "POSITION", -1), &pos) ||
        pos.comps != 3)
        return;
    int has_n = accessor(g, inum(g, attrs, "NORMAL", -1), &nor) && nor.comps == 3 &&
                nor.count >= pos.count;
    int has_uv = accessor(g, inum(g, attrs, "TEXCOORD_0", -1), &uv) && uv.comps == 2 &&
                 uv.count >= pos.count;
    int has_i = accessor(g, inum(g, prim, "indices", -1), &idx) && idx.comps == 1 &&
                idx.type != 5126;
    int n = has_i ? idx.count : pos.count;
    n -= n % 3;
    Mesh *out = g->m;
    if (out->nv + (long long)pos.count + n > 50000000 || !add_space(out, has_n ? pos.count : n, n))
        return;
    int base = out->nv;
    if (has_n) {
        for (int i = 0; i < pos.count; i++) {
            Vertex *v = &out->v[out->nv++];
            v->p = point(m, vec(comp(&pos, i, 0), comp(&pos, i, 1), comp(&pos, i, 2)));
            v->n = normal(m, vec(comp(&nor, i, 0), comp(&nor, i, 1), comp(&nor, i, 2)));
            v->u = has_uv ? comp(&uv, i, 0) : 0;
            v->v = has_uv ? 1 - comp(&uv, i, 1) : 0;
        }
    }
    for (int k = 0; k < n; k += 3) {
        unsigned c[3];
        for (int j = 0; j < 3; j++)
            c[j] = has_i ? index_at(&idx, k + j) : (unsigned)(k + j);
        unsigned top = (unsigned)pos.count;
        if (c[0] >= top || c[1] >= top || c[2] >= top)
            continue;
        if (has_n) {
            for (int j = 0; j < 3; j++)
                out->idx[out->ni++] = base + c[j];
            continue;
        }
        // sem normal: face chapada
        Vertex *v = &out->v[out->nv];
        for (int j = 0; j < 3; j++) {
            v[j].p = point(m, vec(comp(&pos, c[j], 0), comp(&pos, c[j], 1), comp(&pos, c[j], 2)));
            v[j].u = has_uv ? comp(&uv, c[j], 0) : 0;
            v[j].v = has_uv ? 1 - comp(&uv, c[j], 1) : 0;
        }
        vec3 f = cross(sub(v[1].p, v[0].p), sub(v[2].p, v[0].p));
        for (int j = 0; j < 3; j++) {
            v[j].n = f;
            out->idx[out->ni++] = out->nv++;
        }
    }
}

static void draw_mesh(Gltf *g, int index, mat4 *m)
{
    int prims = field(g, item(g, field(g, 0, "meshes"), index), "primitives");
    for (int i = 0; prims >= 0 && i < g->t[prims].size; i++)
        primitive(g, item(g, prims, i), m);
}

static mat4 local(Gltf *g, int node)
{
    mat4 m = identity();
    float t[3] = {0, 0, 0}, q[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1};
    int mat = field(g, node, "matrix");
    if (mat >= 0 && g->t[mat].size == 16) {
        // coluna por coluna
        for (int i = 0; i < 16; i++)
            m.m[i % 4][i / 4] = (float)num(g, item(g, mat, i), 0);
        return m;
    }
    for (int i = 0; i < 3; i++) {
        t[i] = (float)num(g, item(g, field(g, node, "translation"), i), 0);
        s[i] = (float)num(g, item(g, field(g, node, "scale"), i), 1);
    }
    for (int i = 0; i < 4; i++)
        q[i] = (float)num(g, item(g, field(g, node, "rotation"), i), i == 3);
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float r[9] = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w),
                  2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w),
                  2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)};
    for (int c = 0; c < 3; c++) {
        for (int i = 0; i < 3; i++)
            m.m[i][c] = r[c * 3 + i] * s[c];
        m.m[c][3] = t[c];
    }
    return m;
}

static void walk(Gltf *g, int index, mat4 *parent, int depth)
{
    int node = item(g, field(g, 0, "nodes"), index);
    if (node < 0 || depth > 32)
        return;
    mat4 m = matmul(*parent, local(g, node));
    int mesh = inum(g, node, "mesh", -1);
    if (mesh >= 0)
        draw_mesh(g, mesh, &m);
    int kids = field(g, node, "children");
    for (int i = 0; kids >= 0 && i < g->t[kids].size; i++)
        walk(g, (int)num(g, item(g, kids, i), -1), &m, depth + 1);
}

void gltf_load(Mesh *out, const char *path)
{
    size_t size;
    unsigned char *file = read_all(path, &size);
    if (!file)
        return;
    Gltf g = {(const char *)file, (int)size};
    Buf bin = {0};
    unsigned head[7] = {0};
    if (size >= 28)
        memcpy(head, file, 28);
    // glb: cabeçalho, chunk json, chunk bin
    if (head[0] == 0x46546C67) {
        if (head[3] + 20ull > size || head[4] != 0x4E4F534A) {
            free(file);
            return;
        }
        g.s = (const char *)file + 20;
        g.len = head[3];
        size_t at = 20 + ((head[3] + 3) & ~3u);
        unsigned chunk[2] = {0};
        if (at + 8 <= size)
            memcpy(chunk, file + at, 8);
        if (chunk[1] == 0x004E4942 && at + 8 + chunk[0] <= size) {
            bin.p = file + at + 8;
            bin.n = chunk[0];
        }
    }
    char dir[1024];
    int cut = 0;
    for (int i = 0; path[i] && i < (int)sizeof dir - 1; i++) {
        dir[i] = path[i];
        if (path[i] == '\\' || path[i] == '/')
            cut = i + 1;
    }
    dir[cut] = 0;
    if (value(&g, 0) && g.t[0].type == '{') {
        int bufs = field(&g, 0, "buffers");
        g.nbufs = bufs >= 0 ? g.t[bufs].size : 0;
        g.bufs = calloc(g.nbufs + 1, sizeof *g.bufs);
        Buf none = {0};
        for (int i = 0; i < g.nbufs; i++)
            g.bufs[i] = load_buffer(&g, item(&g, bufs, i), dir, i == 0 ? bin : none);
        g.m = out;
        mat4 id = identity();
        int scene = item(&g, field(&g, 0, "scenes"), inum(&g, 0, "scene", 0));
        int roots = field(&g, scene, "nodes");
        if (scene >= 0) {
            for (int i = 0; roots >= 0 && i < g.t[roots].size; i++)
                walk(&g, (int)num(&g, item(&g, roots, i), -1), &id, 0);
        } else {
            int meshes = field(&g, 0, "meshes");
            for (int i = 0; meshes >= 0 && i < g.t[meshes].size; i++)
                draw_mesh(&g, i, &id);
        }
        for (int i = 0; i < g.nbufs; i++)
            free(g.bufs[i].p);
        free(g.bufs);
    }
    free(g.t);
    free(file);
}
