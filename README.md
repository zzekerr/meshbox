# meshbox

3D software renderer in C. Win32 only, no libs, no GPU.

Comes with a few shapes, or load your own `.obj`, `.stl` or `.gltf` / `.glb`. Runs at 60 fps at 1080p.

![screenshot](images/print.png)

![meshbox](images/meshbox.gif)

## Controls

**Mouse**

| | |
| --- | --- |
| Left drag | orbit the camera |
| Wheel | zoom |
| R | reset the camera |
| Menu (top left) | pick a shape or open a file |
| Drop a file | load it |

**Keys**

| | |
| --- | --- |
| Tab | next shape |
| O | open a file |
| 1 | shaded |
| 2 | wireframe |
| 3 | normals |
| T | checker texture on/off |
| C | cycle model color |
| A | antialiasing on/off |
| Space | pause the rotation |
| F11 / F | fullscreen |
| Esc | quit |

You can also pass a file: `meshbox.exe model.obj`

## Build

Needs Visual Studio with C++. From the x64 Native Tools Command Prompt:

```bat
cl /O2 /fp:fast /Fe:meshbox.exe src\main.c src\render.c src\mesh.c src\gltf.c user32.lib gdi32.lib winmm.lib shell32.lib comdlg32.lib dwmapi.lib uxtheme.lib windowscodecs.lib ole32.lib /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED
meshbox.exe
```

## How it works

Edge functions + depth buffer, near plane clipping, perspective correct uv. Blinn-Phong per pixel. glTF colors and textures, PNG/JPEG decoded with WIC. The floor is a ray hit per pixel instead of triangles, and the shadow is the mesh squashed onto it along the light. 2x2 AA, only shaded on edges. SSE2 and a small thread pool.

## License

MIT
