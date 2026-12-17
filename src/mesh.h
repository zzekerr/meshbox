#ifndef MESH_H
#define MESH_H

#include "vec.h"

typedef struct {
    vec3 p, n;
    float u, v;
} Vertex;

typedef struct {
    Vertex *v;
    int *idx;
    int nv, ni;
} Mesh;

Mesh mesh_knot(void);
Mesh mesh_torus(void);
Mesh mesh_sphere(void);
Mesh mesh_cube(void);
int mesh_load(Mesh *m, const char *path);
void gltf_load(Mesh *m, const char *path);
void mesh_free(Mesh *m);

#endif
