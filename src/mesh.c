#define _CRT_SECURE_NO_WARNINGS
#include "mesh.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.1415927f

static void *grow(void *p, int *cap, int need, size_t size)
{
    if (need <= *cap)
        return p;
    while (*cap < need)
        *cap = *cap ? *cap * 2 : 256;
    return realloc(p, *cap * size);
}

static Mesh grid(int nu, int nv)
{
    Mesh m = {0};
    m.nv = (nu + 1) * (nv + 1);
    m.ni = nu * nv * 6;
    m.v = malloc(m.nv * sizeof *m.v);
    m.idx = malloc(m.ni * sizeof *m.idx);
    int n = 0;
    for (int j = 0; j < nv; j++) {
        for (int i = 0; i < nu; i++) {
            int a = j * (nu + 1) + i;
            int c = a + nu + 1;
            m.idx[n++] = a;
            m.idx[n++] = c;
            m.idx[n++] = a + 1;
            m.idx[n++] = a + 1;
            m.idx[n++] = c;
            m.idx[n++] = c + 1;
        }
    }
    return m;
}

// vira o triângulo pro lado da normal
static void fix_winding(Mesh *m)
{
    for (int k = 0; k < m->ni; k += 3) {
        Vertex *a = &m->v[m->idx[k]];
        Vertex *b = &m->v[m->idx[k + 1]];
        Vertex *c = &m->v[m->idx[k + 2]];
        vec3 face = cross(sub(b->p, a->p), sub(c->p, a->p));
        if (dot(face, add(add(a->n, b->n), c->n)) < 0) {
            int t = m->idx[k + 1];
            m->idx[k + 1] = m->idx[k + 2];
            m->idx[k + 2] = t;
        }
    }
}

static void fit(Mesh *m)
{
    vec3 lo = m->v[0].p, hi = lo;
    for (int k = 1; k < m->nv; k++) {
        vec3 p = m->v[k].p;
        lo = vec(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z));
        hi = vec(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
    }
    vec3 mid = mul(add(lo, hi), 0.5f);
    float r = 0;
    for (int k = 0; k < m->nv; k++)
        r = fmaxf(r, length(sub(m->v[k].p, mid)));
    for (int k = 0; k < m->nv; k++)
        m->v[k].p = mul(sub(m->v[k].p, mid), r > 0 ? 1 / r : 1);
}

static void finish(Mesh *m)
{
    fix_winding(m);
    fit(m);
}

static vec3 knot_curve(float t)
{
    float r = 2 + cosf(3 * t);
    return vec(r * cosf(2 * t), -sinf(3 * t), r * sinf(2 * t));
}

Mesh mesh_knot(void)
{
    int nu = 400, nv = 24;
    Mesh m = grid(nu, nv);
    float e = 1e-3f;
    for (int j = 0; j <= nv; j++) {
        for (int i = 0; i <= nu; i++) {
            float t = 2 * PI * i / nu;
            float s = 2 * PI * j / nv;
            vec3 c = knot_curve(t);
            vec3 next = knot_curve(t + e), prev = knot_curve(t - e);
            vec3 tan = normalize(sub(next, prev));
            vec3 bend = sub(add(next, prev), mul(c, 2));
            vec3 b = normalize(cross(tan, bend));
            vec3 n = cross(b, tan);
            vec3 dir = add(mul(n, cosf(s)), mul(b, sinf(s)));
            Vertex *v = &m.v[j * (nu + 1) + i];
            v->p = add(c, mul(dir, 0.55f));
            v->n = dir;
            v->u = (float)i / nu * 8;
            v->v = (float)j / nv;
        }
    }
    finish(&m);
    return m;
}

Mesh mesh_torus(void)
{
    int nu = 96, nv = 48;
    Mesh m = grid(nu, nv);
    for (int j = 0; j <= nv; j++) {
        for (int i = 0; i <= nu; i++) {
            float a = 2 * PI * i / nu;
            float b = 2 * PI * j / nv;
            Vertex *v = &m.v[j * (nu + 1) + i];
            v->n = vec(cosf(b) * cosf(a), sinf(b), cosf(b) * sinf(a));
            v->p = vec((1 + 0.4f * cosf(b)) * cosf(a), 0.4f * sinf(b),
                       (1 + 0.4f * cosf(b)) * sinf(a));
            v->u = (float)i / nu * 4;
            v->v = (float)j / nv;
        }
    }
    finish(&m);
    return m;
}

Mesh mesh_sphere(void)
{
    int nu = 96, nv = 48;
    Mesh m = grid(nu, nv);
    for (int j = 0; j <= nv; j++) {
        for (int i = 0; i <= nu; i++) {
            float a = 2 * PI * i / nu;
            float b = PI * j / nv;
            Vertex *v = &m.v[j * (nu + 1) + i];
            v->p = vec(sinf(b) * cosf(a), cosf(b), sinf(b) * sinf(a));
            v->n = v->p;
            v->u = (float)i / nu * 2;
            v->v = (float)j / nv;
        }
    }
    finish(&m);
    return m;
}

Mesh mesh_cube(void)
{
    static vec3 dirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static float corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    Mesh m = {0};
    m.nv = 24;
    m.ni = 36;
    m.v = malloc(m.nv * sizeof *m.v);
    m.idx = malloc(m.ni * sizeof *m.idx);
    for (int f = 0; f < 6; f++) {
        vec3 n = dirs[f];
        vec3 up = fabsf(n.y) > 0.5f ? vec(0, 0, 1) : vec(0, 1, 0);
        vec3 s = cross(up, n);
        vec3 t = cross(n, s);
        for (int k = 0; k < 4; k++) {
            Vertex *v = &m.v[f * 4 + k];
            v->p = add(n, add(mul(s, corners[k][0]), mul(t, corners[k][1])));
            v->n = n;
            v->u = (corners[k][0] + 1) * 0.5f;
            v->v = (corners[k][1] + 1) * 0.5f;
        }
        int *idx = m.idx + f * 6;
        idx[0] = f * 4;
        idx[1] = f * 4 + 1;
        idx[2] = f * 4 + 2;
        idx[3] = f * 4;
        idx[4] = f * 4 + 2;
        idx[5] = f * 4 + 3;
    }
    finish(&m);
    return m;
}

typedef struct {
    Mesh m;
    int cap_v, cap_i;
} Builder;

static void face(Builder *b, Vertex *f, int count, int plain)
{
    if (plain) {
        vec3 n = normalize(cross(sub(f[1].p, f[0].p), sub(f[2].p, f[0].p)));
        for (int k = 0; k < count; k++)
            f[k].n = n;
    }
    Mesh *m = &b->m;
    m->v = grow(m->v, &b->cap_v, m->nv + count, sizeof *m->v);
    m->idx = grow(m->idx, &b->cap_i, m->ni + (count - 2) * 3, sizeof *m->idx);
    for (int k = 0; k < count; k++)
        m->v[m->nv + k] = f[k];
    for (int k = 2; k < count; k++) {
        m->idx[m->ni++] = m->nv;
        m->idx[m->ni++] = m->nv + k - 1;
        m->idx[m->ni++] = m->nv + k;
    }
    m->nv += count;
}

static int ref(int i, int count)
{
    if (i > 0)
        i--;
    else if (i < 0)
        i += count;
    else
        return -1;
    return i < count ? i : -1;
}

static void read_obj(Builder *out, FILE *file)
{
    vec3 *pos = NULL, *nor = NULL;
    float *uv = NULL;
    int np = 0, nn = 0, nt = 0, cap_p = 0, cap_n = 0, cap_t = 0;
    char buf[1024];
    while (fgets(buf, sizeof buf, file)) {
        char *line = buf;
        float x, y, z;
        while (*line == ' ' || *line == '\t')
            line++;
        if (line[0] == 'v' && (line[1] == ' ' || line[1] == '\t')) {
            if (sscanf(line + 2, "%f %f %f", &x, &y, &z) == 3) {
                pos = grow(pos, &cap_p, np + 1, sizeof *pos);
                pos[np++] = vec(x, y, z);
            }
        } else if (line[0] == 'v' && line[1] == 'n') {
            if (sscanf(line + 3, "%f %f %f", &x, &y, &z) == 3) {
                nor = grow(nor, &cap_n, nn + 1, sizeof *nor);
                nor[nn++] = vec(x, y, z);
            }
        } else if (line[0] == 'v' && line[1] == 't') {
            if (sscanf(line + 3, "%f %f", &x, &y) == 2) {
                uv = grow(uv, &cap_t, nt * 2 + 2, sizeof *uv);
                uv[nt * 2] = x;
                uv[nt * 2 + 1] = y;
                nt++;
            }
        } else if (line[0] == 'f' && (line[1] == ' ' || line[1] == '\t')) {
            Vertex f[64];
            int count = 0, plain = 0;
            for (char *tok = strtok(line + 2, " \t\r\n"); tok && count < 64;
                 tok = strtok(NULL, " \t\r\n")) {
                int a = 0, b = 0, c = 0;
                if (strstr(tok, "//"))
                    sscanf(tok, "%d//%d", &a, &c);
                else
                    sscanf(tok, "%d/%d/%d", &a, &b, &c);
                a = ref(a, np);
                b = ref(b, nt);
                c = ref(c, nn);
                if (a < 0)
                    break;
                Vertex *v = &f[count++];
                v->p = pos[a];
                v->n = c >= 0 ? nor[c] : vec(0, 0, 0);
                v->u = b >= 0 ? uv[b * 2] : 0;
                v->v = b >= 0 ? uv[b * 2 + 1] : 0;
                if (c < 0)
                    plain = 1;
            }
            if (count >= 3)
                face(out, f, count, plain);
        }
    }
    free(pos);
    free(nor);
    free(uv);
}

// stl vem com z pra cima
static Vertex corner(float x, float y, float z)
{
    Vertex v = {{x, z, -y}, {0, 0, 0}, 0, 0};
    return v;
}

static void read_stl(Builder *out, FILE *file)
{
    unsigned char head[84];
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (size >= 84 && fread(head, 1, 84, file) == 84) {
        unsigned int count;
        memcpy(&count, head + 80, 4);
        if (84 + (long long)count * 50 == size) {
            unsigned char rec[50];
            while (count-- && fread(rec, 1, 50, file) == 50) {
                float p[9];
                memcpy(p, rec + 12, sizeof p);
                Vertex f[3] = {corner(p[0], p[1], p[2]), corner(p[3], p[4], p[5]),
                               corner(p[6], p[7], p[8])};
                face(out, f, 3, 1);
            }
            return;
        }
    }
    fseek(file, 0, SEEK_SET);
    char line[512];
    Vertex f[3];
    int n = 0;
    while (fgets(line, sizeof line, file)) {
        float x, y, z;
        char *s = strstr(line, "vertex");
        if (s && sscanf(s + 6, "%f %f %f", &x, &y, &z) == 3) {
            f[n++] = corner(x, y, z);
            if (n == 3) {
                face(out, f, 3, 1);
                n = 0;
            }
        }
    }
}

int mesh_load(Mesh *out, const char *path)
{
    Builder b = {0};
    const char *dot = strrchr(path, '.');
    if (dot && (_stricmp(dot, ".gltf") == 0 || _stricmp(dot, ".glb") == 0)) {
        gltf_load(&b.m, path);
    } else {
        FILE *file = fopen(path, "rb");
        if (!file)
            return 0;
        if (dot && _stricmp(dot, ".stl") == 0)
            read_stl(&b, file);
        else
            read_obj(&b, file);
        fclose(file);
    }
    Mesh m = b.m;
    if (m.ni == 0) {
        mesh_free(&m);
        return 0;
    }
    for (int k = 0; k < m.nv; k++)
        m.v[k].n = normalize(m.v[k].n);
    finish(&m);
    *out = m;
    return 1;
}

void mesh_free(Mesh *m)
{
    free(m->v);
    free(m->idx);
    free(m->mat);
    free(m->mats);
    for (int i = 0; i < m->ntex; i++)
        free(m->texs[i].px);
    free(m->texs);
    Mesh empty = {0};
    *m = empty;
}
