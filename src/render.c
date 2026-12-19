#include "render.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <emmintrin.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CLOSE 0.05f
#define ATTR 8
#define BAND 8
#define CHUNK 2048
#define MAX_THREADS 64

typedef void (*Task)(void *a, int j);

static Task task;
static void *task_arg;
static int task_end, threads;
static volatile LONG task_next, task_round, task_left;
static SRWLOCK lock = SRWLOCK_INIT;
static CONDITION_VARIABLE wake = CONDITION_VARIABLE_INIT;
static __declspec(thread) int self;

static void run(void)
{
    int j;
    while ((j = InterlockedIncrement(&task_next) - 1) <= task_end)
        task(task_arg, j);
}

static DWORD WINAPI worker(void *id)
{
    LONG seen = 0;
    self = (int)(INT_PTR)id;
    for (;;) {
        for (int spin = 0; task_round == seen && spin < 300; spin++)
            if (spin < 200) YieldProcessor(); else SwitchToThread();
        if (task_round == seen) {
            AcquireSRWLockExclusive(&lock);
            while (task_round == seen)
                SleepConditionVariableSRW(&wake, &lock, INFINITE, 0);
            ReleaseSRWLockExclusive(&lock);
        }
        seen = task_round;
        run();
        InterlockedDecrement(&task_left);
    }
}

static void start(void)
{
    if (threads)
        return;
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    threads = info.dwNumberOfProcessors * 3 / 4;
    if (threads < 1)
        threads = 1;
    if (threads > MAX_THREADS)
        threads = MAX_THREADS;
    for (int n = 1; n < threads; n++)
        CloseHandle(CreateThread(NULL, 0, worker, (void *)(INT_PTR)n, 0, NULL));
}

static void parallel(int from, int to, Task fn, void *a)
{
    if (to < from)
        return;
    task = fn;
    task_arg = a;
    task_next = from;
    task_end = to;
    task_left = threads - 1;
    AcquireSRWLockExclusive(&lock);
    InterlockedIncrement(&task_round);
    WakeAllConditionVariable(&wake);
    ReleaseSRWLockExclusive(&lock);
    run();
    for (int spin = 0; task_left; spin++)
        if (spin < 200) YieldProcessor(); else SwitchToThread();
}

// a = posição no mundo, normal e uv
typedef struct {
    float x, y, w;
    float a[ATTR];
} Clip;

typedef struct {
    float x, y, iw;
    float a[ATTR];
} Point;

typedef struct {
    Point p[3];
    float inv, l0, l1, l2;
    int x0, y0, x1, y1, mat;
} Tri;

typedef struct {
    float x[3], y[3];
    int x0, y0, x1, y1;
} Shadow;

typedef struct {
    vec3 p, n;
    float x, y, w;
} Corner;

typedef struct {
    float *depth, *b1, *b2, *edge, *check, *fog;
    int *tri;
    unsigned char *mask;
    int size, width;
    int lo[BAND * 2], hi[BAND * 2], mlo[BAND * 2], mhi[BAND * 2];
} Scratch;

typedef struct {
    Tri *tris;
    Shadow *shadows;
    int tri_count, tri_cap, shadow_count, shadow_cap;
    int tri_base, shadow_base;
    int *tri_at, *shadow_at;
    int at_cap;
} Batch;

typedef struct {
    vec3 bg;
    float t, ax, ay, az, ratio, step;
    int hit;
} Row;

static Tri *tris;
static Shadow *shadows;
static Corner *corners;
static int *tri_start, *tri_list, *shadow_start, *shadow_list;
static int tri_count, tri_cap, shadow_count, shadow_cap, corner_cap, start_cap;
static int tri_list_cap, shadow_list_cap, band_count, band_rows;
static Batch batches[MAX_THREADS];
static Scratch scratch[MAX_THREADS];

static View *view;
static Mesh *mesh;
static mat4 *model;
static mat4 camera;
static vec3 right, up, ahead;
static int out_w, out_h, scale, full_w, full_h, wire;
static float fx, fy, sx_scale, sx_shift;
static uint32_t *frame;

static float clamp(float x, float lo, float hi)
{
    return x < lo ? lo : x > hi ? hi : x;
}

static void *grow(void *p, int *cap, int need, size_t size)
{
    if (need <= *cap)
        return p;
    while (*cap < need)
        *cap = *cap ? *cap * 2 : 1024;
    return realloc(p, *cap * size);
}

static void transform(void *unused, int chunk)
{
    int end = (chunk + 1) * CHUNK < mesh->nv ? (chunk + 1) * CHUNK : mesh->nv;
    for (int k = chunk * CHUNK; k < end; k++) {
        Corner *c = &corners[k];
        c->p = point(model, mesh->v[k].p);
        c->n = direction(model, mesh->v[k].n);
        vec3 q = point(&camera, c->p);
        c->x = q.x;
        c->y = q.y;
        c->w = -q.z;
    }
}

static int clip_near(Clip *in, int n, Clip *res)
{
    int count = 0;
    for (int k = 0; k < n; k++) {
        Clip *a = &in[k], *b = &in[(k + 1) % n];
        float da = a->w - CLOSE, db = b->w - CLOSE;
        if (da >= 0)
            res[count++] = *a;
        if (da * db < 0) {
            float t = da / (da - db);
            Clip *c = &res[count++];
            c->x = a->x + (b->x - a->x) * t;
            c->y = a->y + (b->y - a->y) * t;
            c->w = a->w + (b->w - a->w) * t;
            for (int i = 0; i < ATTR; i++)
                c->a[i] = a->a[i] + (b->a[i] - a->a[i]) * t;
        }
    }
    return count;
}

static Point project(Clip *c)
{
    Point p;
    p.iw = 1 / c->w;
    p.x = (0.5f + 0.5f * c->x * fx * p.iw) * full_w;
    p.y = (0.5f - 0.5f * c->y * fy * p.iw) * full_h;
    memcpy(p.a, c->a, sizeof p.a);
    return p;
}

static int bounds(float *x, float *y, int *x0, int *y0, int *x1, int *y1)
{
    *x0 = (int)floorf(fminf(x[0], fminf(x[1], x[2])));
    *x1 = (int)ceilf(fmaxf(x[0], fmaxf(x[1], x[2])));
    *y0 = (int)floorf(fminf(y[0], fminf(y[1], y[2])));
    *y1 = (int)ceilf(fmaxf(y[0], fmaxf(y[1], y[2])));
    if (*x0 < 0) *x0 = 0;
    if (*y0 < 0) *y0 = 0;
    if (*x1 > full_w - 1) *x1 = full_w - 1;
    if (*y1 > full_h - 1) *y1 = full_h - 1;
    return *x0 <= *x1 && *y0 <= *y1;
}

static float span(Point *a, Point *b)
{
    return 1 / (sqrtf((b->x - a->x) * (b->x - a->x) + (b->y - a->y) * (b->y - a->y)) * scale);
}

static void push_tri(Batch *out, Point a, Point b, Point c, int mat)
{
    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (fabsf(area) < 1e-6f)
        return;
    if (area < 0) {
        Point t = b;
        b = c;
        c = t;
        area = -area;
    }
    Tri t;
    float x[3] = {a.x, b.x, c.x}, y[3] = {a.y, b.y, c.y};
    if (!bounds(x, y, &t.x0, &t.y0, &t.x1, &t.y1))
        return;
    out->tris = grow(out->tris, &out->tri_cap, out->tri_count + 1, sizeof *out->tris);
    t.p[0] = a;
    t.p[1] = b;
    t.p[2] = c;
    t.inv = 1 / area;
    t.l0 = span(&b, &c);
    t.l1 = span(&c, &a);
    t.l2 = span(&a, &b);
    t.mat = mat;
    out->tris[out->tri_count++] = t;
    for (int n = t.y0 / band_rows; n <= t.y1 / band_rows; n++)
        out->tri_at[n]++;
}

static void push_shadow(Batch *out, Point a, Point b, Point c)
{
    Shadow s = {{a.x, b.x, c.x}, {a.y, b.y, c.y}};
    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (fabsf(area) < 1e-6f)
        return;
    if (area < 0) {
        s.x[1] = c.x;
        s.y[1] = c.y;
        s.x[2] = b.x;
        s.y[2] = b.y;
    }
    if (!bounds(s.x, s.y, &s.x0, &s.y0, &s.x1, &s.y1))
        return;
    out->shadows = grow(out->shadows, &out->shadow_cap, out->shadow_count + 1, sizeof *out->shadows);
    out->shadows[out->shadow_count++] = s;
    for (int n = s.y0 / band_rows; n <= s.y1 / band_rows; n++)
        out->shadow_at[n]++;
}

static void setup(void *unused, int j)
{
    Batch *out = &batches[j];
    vec3 light = view->light;
    int floor_seen = view->eye.y > FLOOR_Y;
    int total = mesh->ni / 3;
    int end = (int)((long long)total * (j + 1) / threads) * 3;
    out->tri_count = out->shadow_count = 0;
    memset(out->tri_at, 0, band_count * sizeof *out->tri_at);
    memset(out->shadow_at, 0, band_count * sizeof *out->shadow_at);
    for (int k = (int)((long long)total * j / threads) * 3; k < end; k += 3) {
        int idx[3] = {mesh->idx[k], mesh->idx[k + 1], mesh->idx[k + 2]};
        int mat = mesh->mat ? mesh->mat[k / 3] : -1;
        Corner *c[3] = {&corners[idx[0]], &corners[idx[1]], &corners[idx[2]]};
        vec3 face = cross(sub(c[1]->p, c[0]->p), sub(c[2]->p, c[0]->p));
        Clip in[3], res[4];
        int count;
        if (floor_seen && dot(face, light) > 0) {
            for (int i = 0; i < 3; i++) {
                vec3 s = sub(c[i]->p, mul(light, (c[i]->p.y - FLOOR_Y) / light.y));
                vec3 q = point(&camera, s);
                in[i].x = q.x;
                in[i].y = q.y;
                in[i].w = -q.z;
                memset(in[i].a, 0, sizeof in[i].a);
            }
            if (in[0].w >= CLOSE && in[1].w >= CLOSE && in[2].w >= CLOSE) {
                push_shadow(out, project(&in[0]), project(&in[1]), project(&in[2]));
            } else {
                count = clip_near(in, 3, res);
                for (int i = 2; i < count; i++)
                    push_shadow(out, project(&res[0]), project(&res[i - 1]), project(&res[i]));
            }
        }
        if (dot(face, sub(view->eye, c[0]->p)) <= 0)
            continue;
        for (int i = 0; i < 3; i++) {
            Vertex *v = &mesh->v[idx[i]];
            Clip r = {c[i]->x, c[i]->y, c[i]->w,
                      {c[i]->p.x, c[i]->p.y, c[i]->p.z, c[i]->n.x, c[i]->n.y, c[i]->n.z, v->u, v->v}};
            in[i] = r;
        }
        if (in[0].w >= CLOSE && in[1].w >= CLOSE && in[2].w >= CLOSE) {
            push_tri(out, project(&in[0]), project(&in[1]), project(&in[2]), mat);
            continue;
        }
        count = clip_near(in, 3, res);
        for (int i = 2; i < count; i++)
            push_tri(out, project(&res[0]), project(&res[i - 1]), project(&res[i]), mat);
    }
}

static void gather(void *unused, int j)
{
    Batch *b = &batches[j];
    memcpy(tris + b->tri_base, b->tris, b->tri_count * sizeof *tris);
    memcpy(shadows + b->shadow_base, b->shadows, b->shadow_count * sizeof *shadows);
    for (int k = 0; k < b->tri_count; k++)
        for (int n = b->tris[k].y0 / band_rows; n <= b->tris[k].y1 / band_rows; n++)
            tri_list[b->tri_at[n]++] = b->tri_base + k;
    for (int k = 0; k < b->shadow_count; k++)
        for (int n = b->shadows[k].y0 / band_rows; n <= b->shadows[k].y1 / band_rows; n++)
            shadow_list[b->shadow_at[n]++] = k + b->shadow_base;
}

static int offsets(int *start, int which)
{
    int total = 0;
    for (int n = 0; n < band_count; n++) {
        start[n] = total;
        for (int j = 0; j < threads; j++) {
            int *at = which ? batches[j].shadow_at : batches[j].tri_at;
            int count = at[n];
            at[n] = total;
            total += count;
        }
    }
    start[band_count] = total;
    return total;
}

static float edge(float ax, float ay, float bx, float by, float x, float y)
{
    return (bx - ax) * (y - ay) - (by - ay) * (x - ax);
}

static int cut(float x)
{
    x = clamp(x, -1e6f, 1e6f);
    int i = (int)x;
    return i - (x < i);
}

static int inside(float *e, float *d, int x0, int x1, int *lo, int *hi)
{
    int a = x0, b = x1;
    for (int i = 0; i < 3; i++) {
        if (d[i] > 0) {
            int last = x0 + cut(e[i] / d[i]);
            if (last < b)
                b = last;
        } else if (d[i] < 0) {
            int first = x0 - cut(-e[i] / d[i]);
            if (first > a)
                a = first;
        } else if (e[i] < 0) {
            return 0;
        }
    }
    *lo = a;
    *hi = b;
    return a <= b;
}

static void raster(Scratch *s, int id, int top, int bottom)
{
    Tri *t = &tris[id];
    Point *a = &t->p[0], *b = &t->p[1], *c = &t->p[2];
    float ia = t->inv * a->iw, ib = t->inv * b->iw, ic = t->inv * c->iw;
    int y0 = t->y0 > top ? t->y0 : top;
    int y1 = t->y1 < bottom - 1 ? t->y1 : bottom - 1;
    float d[3] = {c->y - b->y, a->y - c->y, b->y - a->y};
    for (int y = y0; y <= y1; y++) {
        float px = t->x0 + 0.5f, py = y + 0.5f;
        float e[3] = {edge(b->x, b->y, c->x, c->y, px, py), edge(c->x, c->y, a->x, a->y, px, py),
                      edge(a->x, a->y, b->x, b->y, px, py)};
        int lo, hi;
        if (!inside(e, d, t->x0, t->x1, &lo, &hi))
            continue;
        float e0 = e[0] - d[0] * (lo - t->x0), e1 = e[1] - d[1] * (lo - t->x0);
        float e2 = e[2] - d[2] * (lo - t->x0);
        int row = (y - top) * full_w;
        if (lo < s->lo[y - top])
            s->lo[y - top] = lo;
        if (hi > s->hi[y - top])
            s->hi[y - top] = hi;
        for (int x = lo; x <= hi; x++, e0 -= d[0], e1 -= d[1], e2 -= d[2]) {
            float w1 = e1 * ib, w2 = e2 * ic;
            float iw = e0 * ia + w1 + w2;
            int k = row + x;
            if (s->tri[k] >= 0 && iw <= s->depth[k])
                continue;
            float inv = 1 / iw;
            s->depth[k] = iw;
            s->tri[k] = id;
            s->b1[k] = w1 * inv;
            s->b2[k] = w2 * inv;
            if (wire)
                s->edge[k] = fmaxf(fminf(e0 * t->l0, fminf(e1 * t->l1, e2 * t->l2)), 0);
        }
    }
}

static void raster_shadow(Scratch *s, Shadow *t, int top, int bottom)
{
    int y0 = t->y0 > top ? t->y0 : top;
    int y1 = t->y1 < bottom - 1 ? t->y1 : bottom - 1;
    float d[3] = {t->y[2] - t->y[1], t->y[0] - t->y[2], t->y[1] - t->y[0]};
    for (int y = y0; y <= y1; y++) {
        float px = t->x0 + 0.5f, py = y + 0.5f;
        float e[3] = {edge(t->x[1], t->y[1], t->x[2], t->y[2], px, py),
                      edge(t->x[2], t->y[2], t->x[0], t->y[0], px, py),
                      edge(t->x[0], t->y[0], t->x[1], t->y[1], px, py)};
        int lo, hi;
        if (!inside(e, d, t->x0, t->x1, &lo, &hi))
            continue;
        memset(s->mask + (y - top) * full_w + lo, 1, hi - lo + 1);
        if (lo < s->mlo[y - top])
            s->mlo[y - top] = lo;
        if (hi > s->mhi[y - top])
            s->mhi[y - top] = hi;
    }
}

static void make_row(Row *r, float y)
{
    float sy = (1 - y / out_h * 2) / fy;
    r->bg = mix(vec(0.012f, 0.014f, 0.022f), vec(0.045f, 0.05f, 0.065f), y / out_h);
    r->ay = ahead.y + up.y * sy;
    r->hit = view->eye.y > FLOOR_Y && r->ay < -1e-4f;
    if (!r->hit)
        return;
    r->t = (FLOOR_Y - view->eye.y) / r->ay;
    r->ax = ahead.x + up.x * sy;
    r->az = ahead.z + up.z * sy;
    r->ratio = up.y / r->ay;
    r->step = 2 / (out_h * fy) * r->t;
}

static __m128 fract4(__m128 x)
{
    __m128 f = _mm_cvtepi32_ps(_mm_cvttps_epi32(x));
    f = _mm_sub_ps(f, _mm_and_ps(_mm_cmplt_ps(x, f), _mm_set1_ps(1)));
    return _mm_sub_ps(x, f);
}

static __m128 abs4(__m128 x)
{
    return _mm_andnot_ps(_mm_set1_ps(-0.0f), x);
}

static __m128 wave(__m128 x)
{
    __m128 half = _mm_set1_ps(0.5f);
    return abs4(_mm_sub_ps(fract4(_mm_mul_ps(x, half)), half));
}

// xadrez filtrado
static __m128 filtered(__m128 p, __m128 w)
{
    __m128 h = _mm_mul_ps(w, _mm_set1_ps(0.5f));
    __m128 d = _mm_sub_ps(wave(_mm_sub_ps(p, h)), wave(_mm_add_ps(p, h)));
    return _mm_div_ps(_mm_add_ps(d, d), w);
}

// chão por raio, 4 pixels por vez
static void ground_row(Row *r, float *check, float *fog)
{
    if (!r->hit)
        return;
    __m128 half = _mm_set1_ps(0.5f), one = _mm_set1_ps(1), zero = _mm_setzero_ps();
    __m128 t = _mm_set1_ps(r->t), ratio = _mm_set1_ps(r->ratio), step = _mm_set1_ps(r->step);
    __m128 ax = _mm_set1_ps(r->ax), az = _mm_set1_ps(r->az), ay2 = _mm_set1_ps(r->ay * r->ay);
    __m128 rx = _mm_set1_ps(right.x), rz = _mm_set1_ps(right.z);
    __m128 ux = _mm_set1_ps(up.x), uz = _mm_set1_ps(up.z);
    __m128 wx0 = _mm_set1_ps(fabsf(right.x * sx_scale * r->t));
    __m128 wz0 = _mm_set1_ps(fabsf(right.z * sx_scale * r->t));
    __m128 ex = _mm_set1_ps(view->eye.x), ez = _mm_set1_ps(view->eye.z);
    __m128 small = _mm_set1_ps(0.01f), ninth = _mm_set1_ps(1.0f / 9), seven = _mm_set1_ps(7);
    __m128 scl = _mm_set1_ps(sx_scale), shift = _mm_set1_ps(sx_shift), four = _mm_set1_ps(4);
    __m128 x = _mm_setr_ps(0.5f, 1.5f, 2.5f, 3.5f);
    for (int ox = 0; ox < out_w; ox += 4, x = _mm_add_ps(x, four)) {
        __m128 sx = _mm_sub_ps(_mm_mul_ps(x, scl), shift);
        __m128 dx = _mm_add_ps(ax, _mm_mul_ps(rx, sx));
        __m128 dz = _mm_add_ps(az, _mm_mul_ps(rz, sx));
        __m128 wx = _mm_max_ps(wx0, abs4(_mm_mul_ps(_mm_sub_ps(ux, _mm_mul_ps(dx, ratio)), step)));
        __m128 wz = _mm_max_ps(wz0, abs4(_mm_mul_ps(_mm_sub_ps(uz, _mm_mul_ps(dz, ratio)), step)));
        __m128 ix = filtered(_mm_add_ps(ex, _mm_mul_ps(dx, t)), _mm_add_ps(wx, small));
        __m128 iz = filtered(_mm_add_ps(ez, _mm_mul_ps(dz, t)), _mm_add_ps(wz, small));
        __m128 len = _mm_sqrt_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dz, dz)), ay2));
        __m128 f = _mm_mul_ps(_mm_sub_ps(_mm_mul_ps(t, len), seven), ninth);
        _mm_storeu_ps(check + ox, _mm_sub_ps(half, _mm_mul_ps(half, _mm_mul_ps(ix, iz))));
        _mm_storeu_ps(fog + ox, _mm_min_ps(_mm_max_ps(f, zero), one));
    }
}

static vec3 ground(Row *r, float check, float fog, float shade)
{
    if (!r->hit || fog >= 1)
        return r->bg;
    float lit = view->light.y * (1 - 0.75f * shade);
    float g = (0.2f + 0.1f * check) * (lit + 0.13f);
    return mix(vec(g, g, g * 1.07f), r->bg, fog);
}

static float fract(float x)
{
    int i = (int)x;
    return x - (float)(i - (x < i));
}

static int wrap(int i, int size, int mode)
{
    if (mode == CLAMP)
        return i < 0 ? 0 : i >= size ? size - 1 : i;
    if (mode == MIRROR) {
        i %= size * 2;
        if (i < 0)
            i += size * 2;
        return i < size ? i : size * 2 - 1 - i;
    }
    i %= size;
    return i < 0 ? i + size : i;
}

static vec3 texel(Texture *t, int x, int y)
{
    unsigned char *p = t->px + ((size_t)y * t->w + x) * 4;
    return vec(p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f);
}

// bilinear
static vec3 lookup(Texture *t, float u, float v)
{
    float x = clamp(u, -1e4f, 1e4f) * t->w - 0.5f;
    float y = clamp(1 - v, -1e4f, 1e4f) * t->h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float tx = x - x0, ty = y - y0;
    int xa = wrap(x0, t->w, t->wrap_s), xb = wrap(x0 + 1, t->w, t->wrap_s);
    int ya = wrap(y0, t->h, t->wrap_t), yb = wrap(y0 + 1, t->h, t->wrap_t);
    vec3 top = mix(texel(t, xa, ya), texel(t, xb, ya), tx);
    vec3 bottom = mix(texel(t, xa, yb), texel(t, xb, yb), tx);
    return mix(top, bottom, ty);
}

static vec3 surface(int id, float w1, float w2, float lines, Row *r)
{
    Tri *t = &tris[id];
    float w0 = 1 - w1 - w2;
    float a[ATTR];
    for (int i = 0; i < ATTR; i++)
        a[i] = t->p[0].a[i] * w0 + t->p[1].a[i] * w1 + t->p[2].a[i] * w2;
    vec3 p = vec(a[0], a[1], a[2]);
    vec3 n = normalize(vec(a[3], a[4], a[5]));
    vec3 c;
    if (view->mode == MODE_NORMALS) {
        c = add(mul(n, 0.5f), vec(0.5f, 0.5f, 0.5f));
        c = vec(c.x * c.x, c.y * c.y, c.z * c.z);
    } else {
        vec3 l = view->light;
        vec3 v = normalize(sub(view->eye, p));
        float diff = fmaxf(dot(n, l), 0);
        float amb = n.y * 0.5f + 0.5f;
        vec3 albedo = view->color;
        Material *mat = t->mat >= 0 ? &mesh->mats[t->mat] : NULL;
        if (mat && mat->set) {
            albedo = mat->color;
            Texture *tex = mat->tex >= 0 ? &mesh->texs[mat->tex] : NULL;
            if (tex && tex->px) {
                vec3 col = lookup(tex, a[6], a[7]);
                albedo = vec(albedo.x * col.x, albedo.y * col.y, albedo.z * col.z);
            }
        }
        if (view->textured && fract(a[6] * 2) < 0.5f != fract(a[7] * 2) < 0.5f)
            albedo = mul(albedo, 0.55f);
        float h = fmaxf(dot(n, normalize(add(l, v))), 0);
        h *= h;
        h *= h;
        h *= h;
        h *= h;
        h *= h;
        float spec = h * 0.6f;
        c = vec(albedo.x * (0.05f + 0.05f * amb + diff) + spec,
                albedo.y * (0.045f + 0.075f * amb + diff) + spec,
                albedo.z * (0.04f + 0.12f * amb + diff) + spec);
    }
    if (wire)
        c = mix(c, vec(0.15f, 0.6f, 1), clamp(1.1f - lines, 0, 1) * 0.7f);
    float fog = clamp((length(sub(p, view->eye)) - 7) / 9, 0, 1);
    return mix(c, r->bg, fog);
}

static vec3 sample(Scratch *s, int k, int ox, Row *r)
{
    int id = s->tri[k];
    if (id < 0)
        return ground(r, s->check[ox], s->fog[ox], s->mask[k]);
    return surface(id, s->b1[k], s->b2[k], wire ? s->edge[k] : 0, r);
}

// aa só nas bordas
static vec3 pixel(Scratch *s, int k, int ox, Row *r)
{
    if (scale == 1)
        return sample(s, k, ox, r);
    int k1 = k + 1, k2 = k + full_w, k3 = k + full_w + 1;
    int id = s->tri[k];
    if (s->tri[k1] != id || s->tri[k2] != id || s->tri[k3] != id) {
        vec3 c = add(add(sample(s, k, ox, r), sample(s, k1, ox, r)),
                     add(sample(s, k2, ox, r), sample(s, k3, ox, r)));
        return mul(c, 0.25f);
    }
    if (id < 0)
        return ground(r, s->check[ox], s->fog[ox],
                      (s->mask[k] + s->mask[k1] + s->mask[k2] + s->mask[k3]) * 0.25f);
    float w1 = (s->b1[k] + s->b1[k1] + s->b1[k2] + s->b1[k3]) * 0.25f;
    float w2 = (s->b2[k] + s->b2[k1] + s->b2[k2] + s->b2[k3]) * 0.25f;
    float lines = wire ? (s->edge[k] + s->edge[k1] + s->edge[k2] + s->edge[k3]) * 0.25f : 0;
    return surface(id, w1, w2, lines, r);
}

static __m128i pack(__m128 r, __m128 g, __m128 b)
{
    __m128 one = _mm_set1_ps(1), most = _mm_set1_ps(255), half = _mm_set1_ps(0.5f);
    __m128i ir = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_sqrt_ps(_mm_min_ps(r, one)), most), half));
    __m128i ig = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_sqrt_ps(_mm_min_ps(g, one)), most), half));
    __m128i ib = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_sqrt_ps(_mm_min_ps(b, one)), most), half));
    return _mm_or_si128(_mm_or_si128(_mm_slli_epi32(ir, 16), _mm_slli_epi32(ig, 8)), ib);
}

static void floor_row(Scratch *s, Row *r, int base, uint32_t *row)
{
    __m128 br = _mm_set1_ps(r->bg.x), bg = _mm_set1_ps(r->bg.y), bb = _mm_set1_ps(r->bg.z);
    if (!r->hit) {
        uint32_t c = _mm_cvtsi128_si32(pack(br, bg, bb));
        for (int ox = 0; ox < out_w; ox++)
            row[ox] = c;
        return;
    }
    unsigned char *m = s->mask + base, *m2 = m + full_w;
    __m128 lit = _mm_set1_ps(view->light.y), dim = _mm_set1_ps(-0.75f * view->light.y);
    __m128 base_g = _mm_set1_ps(0.2f), step_g = _mm_set1_ps(0.1f), add = _mm_set1_ps(0.13f);
    __m128 blue = _mm_set1_ps(1.07f), quarter = _mm_set1_ps(0.25f);
    for (int ox = 0; ox < out_w; ox += 4) {
        __m128 shade;
        if (scale == 1) {
            shade = _mm_setr_ps(m[ox], m[ox + 1], m[ox + 2], m[ox + 3]);
        } else {
            int k = ox * 2;
            shade = _mm_mul_ps(_mm_setr_ps((float)(m[k] + m[k + 1] + m2[k] + m2[k + 1]),
                                           (float)(m[k + 2] + m[k + 3] + m2[k + 2] + m2[k + 3]),
                                           (float)(m[k + 4] + m[k + 5] + m2[k + 4] + m2[k + 5]),
                                           (float)(m[k + 6] + m[k + 7] + m2[k + 6] + m2[k + 7])),
                               quarter);
        }
        __m128 l = _mm_add_ps(_mm_add_ps(lit, _mm_mul_ps(dim, shade)), add);
        __m128 g = _mm_mul_ps(_mm_add_ps(base_g, _mm_mul_ps(step_g, _mm_loadu_ps(s->check + ox))), l);
        __m128 gb = _mm_mul_ps(g, blue);
        __m128 f = _mm_loadu_ps(s->fog + ox);
        __m128i c = pack(_mm_add_ps(g, _mm_mul_ps(_mm_sub_ps(br, g), f)),
                         _mm_add_ps(g, _mm_mul_ps(_mm_sub_ps(bg, g), f)),
                         _mm_add_ps(gb, _mm_mul_ps(_mm_sub_ps(bb, gb), f)));
        if (ox + 4 <= out_w) {
            _mm_storeu_si128((__m128i *)(row + ox), c);
        } else {
            uint32_t tmp[4];
            _mm_storeu_si128((__m128i *)tmp, c);
            for (int k = 0; ox + k < out_w; k++)
                row[ox + k] = tmp[k];
        }
    }
}

static void band(void *unused, int b)
{
    Scratch *s = &scratch[self];
    int oy0 = b * BAND;
    int oy1 = oy0 + BAND < out_h ? oy0 + BAND : out_h;
    int top = oy0 * scale, bottom = oy1 * scale;
    for (int y = 0; y < bottom - top; y++) {
        s->lo[y] = s->mlo[y] = full_w;
        s->hi[y] = s->mhi[y] = -1;
    }
    for (int k = tri_start[b]; k < tri_start[b + 1]; k++)
        raster(s, tri_list[k], top, bottom);
    for (int k = shadow_start[b]; k < shadow_start[b + 1]; k++)
        raster_shadow(s, &shadows[shadow_list[k]], top, bottom);
    for (int oy = oy0; oy < oy1; oy++) {
        Row r;
        make_row(&r, oy + 0.5f);
        uint32_t *row = frame + oy * out_w;
        int base = (oy * scale - top) * full_w;
        ground_row(&r, s->check, s->fog);
        floor_row(s, &r, base, row);
        int *a = s->tri + base, *c = a + full_w;
        int y = oy * scale - top, y2 = scale == 1 ? y : y + 1;
        int from = (s->lo[y] < s->lo[y2] ? s->lo[y] : s->lo[y2]) / scale;
        int to = (s->hi[y] > s->hi[y2] ? s->hi[y] : s->hi[y2]) / scale;
        for (int ox = from; ox <= to; ox++) {
            int k = ox * scale;
            if (scale == 1 ? a[k] < 0 : (a[k] & a[k + 1] & c[k] & c[k + 1]) == -1)
                continue;
            vec3 v = pixel(s, base + k, ox, &r);
            row[ox] = _mm_cvtsi128_si32(pack(_mm_set1_ps(v.x), _mm_set1_ps(v.y), _mm_set1_ps(v.z)));
        }
    }
    // limpa só o que foi usado
    for (int y = 0; y < bottom - top; y++) {
        int *t = s->tri + y * full_w;
        for (int x = s->lo[y]; x <= s->hi[y]; x++)
            t[x] = -1;
        if (s->mlo[y] <= s->mhi[y])
            memset(s->mask + y * full_w + s->mlo[y], 0, s->mhi[y] - s->mlo[y] + 1);
    }
}

int render(uint32_t *pixels, int width, int height, View *v, Mesh *object, mat4 *m)
{
    start();
    view = v;
    mesh = object;
    model = m;
    frame = pixels;
    out_w = width;
    out_h = height;
    scale = v->aa ? 2 : 1;
    wire = v->mode == MODE_WIRE;
    full_w = width * scale;
    full_h = height * scale;
    fy = 1 / tanf(v->fov * 0.5f);
    fx = fy * height / width;
    sx_scale = 2 / (width * fx);
    sx_shift = 1 / fx;
    camera = look_at(v->eye, v->target, vec(0, 1, 0));
    right = vec(camera.m[0][0], camera.m[0][1], camera.m[0][2]);
    up = vec(camera.m[1][0], camera.m[1][1], camera.m[1][2]);
    ahead = vec(-camera.m[2][0], -camera.m[2][1], -camera.m[2][2]);
    band_count = (height + BAND - 1) / BAND;
    band_rows = BAND * scale;

    corners = grow(corners, &corner_cap, mesh->nv, sizeof *corners);
    parallel(0, (mesh->nv - 1) / CHUNK, transform, NULL);

    for (int j = 0; j < threads; j++) {
        Batch *b = &batches[j];
        if (b->at_cap < band_count) {
            b->at_cap = band_count;
            b->tri_at = realloc(b->tri_at, band_count * sizeof *b->tri_at);
            b->shadow_at = realloc(b->shadow_at, band_count * sizeof *b->shadow_at);
        }
    }
    parallel(0, threads - 1, setup, NULL);

    tri_count = shadow_count = 0;
    for (int j = 0; j < threads; j++) {
        batches[j].tri_base = tri_count;
        batches[j].shadow_base = shadow_count;
        tri_count += batches[j].tri_count;
        shadow_count += batches[j].shadow_count;
    }
    tris = grow(tris, &tri_cap, tri_count, sizeof *tris);
    shadows = grow(shadows, &shadow_cap, shadow_count, sizeof *shadows);
    tri_start = grow(tri_start, &start_cap, band_count + 1, sizeof *tri_start);
    shadow_start = realloc(shadow_start, start_cap * sizeof *shadow_start);
    tri_list = grow(tri_list, &tri_list_cap, offsets(tri_start, 0) + 1, sizeof *tri_list);
    shadow_list = grow(shadow_list, &shadow_list_cap, offsets(shadow_start, 1) + 1, sizeof *shadow_list);
    parallel(0, threads - 1, gather, NULL);

    int size = full_w * band_rows;
    for (int k = 0; k < threads; k++) {
        Scratch *s = &scratch[k];
        if (s->size < size) {
            free(s->depth);
            free(s->b1);
            free(s->b2);
            free(s->edge);
            free(s->tri);
            free(s->mask);
            s->depth = malloc(size * sizeof(float));
            s->b1 = malloc(size * sizeof(float));
            s->b2 = malloc(size * sizeof(float));
            s->edge = malloc(size * sizeof(float));
            s->tri = malloc(size * sizeof(int));
            s->mask = calloc(size + 16, 1);
            memset(s->tri, 0xff, size * sizeof(int));
            s->size = size;
        }
        if (s->width < width + 4) {
            free(s->check);
            free(s->fog);
            s->check = malloc((width + 4) * sizeof(float));
            s->fog = malloc((width + 4) * sizeof(float));
            s->width = width + 4;
        }
    }
    parallel(0, band_count - 1, band, NULL);
    return tri_count;
}
