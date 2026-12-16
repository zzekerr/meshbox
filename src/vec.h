#ifndef VEC_H
#define VEC_H

#include <math.h>

typedef struct {
    float x, y, z;
} vec3;

typedef struct {
    float m[4][4];
} mat4;

static inline vec3 vec(float x, float y, float z)
{
    vec3 r = {x, y, z};
    return r;
}

static inline vec3 add(vec3 a, vec3 b)
{
    return vec(a.x + b.x, a.y + b.y, a.z + b.z);
}

static inline vec3 sub(vec3 a, vec3 b)
{
    return vec(a.x - b.x, a.y - b.y, a.z - b.z);
}

static inline vec3 mul(vec3 a, float s)
{
    return vec(a.x * s, a.y * s, a.z * s);
}

static inline vec3 mix(vec3 a, vec3 b, float t)
{
    return add(a, mul(sub(b, a), t));
}

static inline float dot(vec3 a, vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline vec3 cross(vec3 a, vec3 b)
{
    return vec(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

static inline float length(vec3 a)
{
    return sqrtf(dot(a, a));
}

static inline vec3 normalize(vec3 a)
{
    float l = length(a);
    return l > 0 ? mul(a, 1 / l) : a;
}

static inline mat4 identity(void)
{
    mat4 r = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};
    return r;
}

static inline mat4 matmul(mat4 a, mat4 b)
{
    mat4 r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] +
                        a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
    return r;
}

static inline mat4 rotate_x(float a)
{
    mat4 r = identity();
    r.m[1][1] = cosf(a);
    r.m[1][2] = -sinf(a);
    r.m[2][1] = sinf(a);
    r.m[2][2] = cosf(a);
    return r;
}

static inline mat4 rotate_y(float a)
{
    mat4 r = identity();
    r.m[0][0] = cosf(a);
    r.m[0][2] = sinf(a);
    r.m[2][0] = -sinf(a);
    r.m[2][2] = cosf(a);
    return r;
}

static inline vec3 point(mat4 *m, vec3 p)
{
    return vec(m->m[0][0] * p.x + m->m[0][1] * p.y + m->m[0][2] * p.z + m->m[0][3],
               m->m[1][0] * p.x + m->m[1][1] * p.y + m->m[1][2] * p.z + m->m[1][3],
               m->m[2][0] * p.x + m->m[2][1] * p.y + m->m[2][2] * p.z + m->m[2][3]);
}

static inline vec3 direction(mat4 *m, vec3 d)
{
    return vec(m->m[0][0] * d.x + m->m[0][1] * d.y + m->m[0][2] * d.z,
               m->m[1][0] * d.x + m->m[1][1] * d.y + m->m[1][2] * d.z,
               m->m[2][0] * d.x + m->m[2][1] * d.y + m->m[2][2] * d.z);
}

static inline mat4 look_at(vec3 eye, vec3 target, vec3 up)
{
    vec3 f = normalize(sub(target, eye));
    vec3 s = normalize(cross(f, up));
    vec3 u = cross(s, f);
    mat4 r = {{{s.x, s.y, s.z, -dot(s, eye)},
               {u.x, u.y, u.z, -dot(u, eye)},
               {-f.x, -f.y, -f.z, dot(f, eye)},
               {0, 0, 0, 1}}};
    return r;
}

#endif
