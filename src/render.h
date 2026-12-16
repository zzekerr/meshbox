#ifndef RENDER_H
#define RENDER_H

#include <stdint.h>

#include "mesh.h"

#define FLOOR_Y -1.25f

enum { MODE_SHADED, MODE_WIRE, MODE_NORMALS };

typedef struct {
    vec3 eye, target, light, color;
    float fov;
    int mode, textured, aa;
} View;

int render(uint32_t *pixels, int width, int height, View *view, Mesh *object, mat4 *model);

#endif
