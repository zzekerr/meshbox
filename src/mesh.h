#ifndef MESH_H
#define MESH_H

#include "vec.h"

typedef struct {
    vec3 p, n;
    float u, v;
} Vertex;

#define REPEAT 10497
#define CLAMP 33071
#define MIRROR 33648

typedef struct {
    unsigned char *px;
    int w, h, wrap_s, wrap_t;
} Texture;

typedef struct {
    vec3 color;
    int tex, set;
} Material;

typedef struct {
    Vertex *v;
    int *idx, *mat;
    Material *mats;
    Texture *texs;
    int nv, ni, nmat, ntex;
} Mesh;

Mesh mesh_knot(void);
Mesh mesh_torus(void);
Mesh mesh_sphere(void);
Mesh mesh_cube(void);
int mesh_load(Mesh *m, const char *path);
void gltf_load(Mesh *m, const char *path);
void mesh_free(Mesh *m);

#endif
