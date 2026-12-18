#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <timeapi.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "render.h"

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df'\"")

#define STEP (1.0f / 60)
#define SHAPES 4

static uint32_t *pixels;
static int width, height;
static BITMAPINFO bmi;

static Mesh shapes[SHAPES + 1];
static int shape, loaded, color_offset;
static HWND picker;
static HBRUSH dark;
static char loaded_name[64], note[96];
static vec3 colors[SHAPES + 1] = {
    {0.85f, 0.32f, 0.12f}, {0.2f, 0.45f, 0.85f}, {0.75f, 0.7f, 0.6f},
    {0.3f, 0.75f, 0.35f}, {0.7f, 0.7f, 0.72f}};

static View view = {{0, 0, 0}, {0, -0.2f, 0}, {0, 0, 0}, {0, 0, 0}, 0.9f, MODE_SHADED, 0, 1};
static float yaw = 0.6f, pitch = 0.35f, dist = 4.5f, spin;
static int running = 1, paused, dragging, last_x, last_y, fps, tri_count;

static void resize(int w, int h)
{
    free(pixels);
    pixels = NULL;
    width = w;
    height = h;
    if (w > 0 && h > 0)
        pixels = malloc(w * h * sizeof *pixels);
    bmi.bmiHeader.biSize = sizeof bmi.bmiHeader;
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
}

static void present(HDC dc)
{
    if (pixels)
        SetDIBitsToDevice(dc, 0, 0, width, height, 0, 0, 0, height, pixels, &bmi,
                          DIB_RGB_COLORS);
}

static void draw(void)
{
    if (!pixels)
        return;
    view.eye = add(view.target, mul(vec(cosf(pitch) * sinf(yaw), sinf(pitch),
                                        cosf(pitch) * cosf(yaw)), dist));
    view.color = colors[(shape + color_offset) % (SHAPES + 1)];
    mat4 model = matmul(rotate_y(spin), rotate_x(spin * 0.37f));
    tri_count = render(pixels, width, height, &view, &shapes[shape], &model);
}

static void update_title(HWND window)
{
    static const char *modes[] = {"shaded", "wireframe", "normals"};
    char title[200];
    snprintf(title, sizeof title, "meshbox  |  %d fps  |  %d tris  |  %d verts  |  %s%s%s%s%s", fps,
             tri_count, shapes[shape].nv, modes[view.mode], view.aa ? "  |  aa" : "",
             view.textured ? "  |  texture" : "", paused ? "  |  paused" : "",
             shape == SHAPES ? "  |  " : "");
    if (shape == SHAPES)
        strncat(title, loaded_name, sizeof title - strlen(title) - 1);
    strncat(title, note, sizeof title - strlen(title) - 1);
    SetWindowTextA(window, title);
}

static void fill_picker(void)
{
    static const char *names[] = {"Knot", "Torus", "Sphere", "Cube"};
    SendMessageA(picker, CB_RESETCONTENT, 0, 0);
    for (int k = 0; k < SHAPES; k++)
        SendMessageA(picker, CB_ADDSTRING, 0, (LPARAM)names[k]);
    if (loaded)
        SendMessageA(picker, CB_ADDSTRING, 0, (LPARAM)loaded_name);
    SendMessageA(picker, CB_ADDSTRING, 0, (LPARAM)"Open file...");
    SendMessageA(picker, CB_SETCURSEL, shape, 0);
}

static void load(HWND window, const char *path)
{
    Mesh m;
    const char *name = strrchr(path, '\\');
    name = name ? name + 1 : path;
    if (!mesh_load(&m, path)) {
        snprintf(note, sizeof note, "  |  could not read %s", name);
        update_title(window);
        return;
    }
    note[0] = 0;
    if (loaded)
        mesh_free(&shapes[SHAPES]);
    shapes[SHAPES] = m;
    loaded = 1;
    shape = SHAPES;
    strncpy(loaded_name, name, sizeof loaded_name - 1);
    fill_picker();
    update_title(window);
}

static void open_file(HWND window)
{
    char path[MAX_PATH] = "";
    OPENFILENAMEA ofn = {sizeof ofn};
    ofn.hwndOwner = window;
    ofn.lpstrFilter = "3D models (*.obj, *.stl, *.gltf, *.glb)\0*.obj;*.stl;*.gltf;*.glb\0All files\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn))
        load(window, path);
    SendMessageA(picker, CB_SETCURSEL, shape, 0);
}

static void picked(HWND window)
{
    int k = (int)SendMessageA(picker, CB_GETCURSEL, 0, 0);
    int count = (int)SendMessageA(picker, CB_GETCOUNT, 0, 0);
    SetFocus(window);
    if (k == count - 1) {
        open_file(window);
        return;
    }
    if (k >= 0) {
        shape = k;
        note[0] = 0;
        update_title(window);
    }
}

static void toggle_fullscreen(HWND window)
{
    static WINDOWPLACEMENT place = {sizeof place};
    DWORD style = GetWindowLongA(window, GWL_STYLE);
    if (style & WS_OVERLAPPEDWINDOW) {
        MONITORINFO info = {sizeof info};
        if (GetWindowPlacement(window, &place) &&
            GetMonitorInfoA(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info)) {
            SetWindowLongA(window, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(window, HWND_TOP, info.rcMonitor.left, info.rcMonitor.top,
                         info.rcMonitor.right - info.rcMonitor.left,
                         info.rcMonitor.bottom - info.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    } else {
        SetWindowLongA(window, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(window, &place);
        SetWindowPos(window, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER |
                         SWP_FRAMECHANGED);
    }
}

static void key(HWND window, WPARAM code)
{
    note[0] = 0;
    switch (code) {
    case VK_ESCAPE:
        DestroyWindow(window);
        return;
    case VK_F11:
    case 'F':
        toggle_fullscreen(window);
        break;
    case VK_SPACE:
        paused = !paused;
        break;
    case 'R':
        yaw = 0.6f;
        pitch = 0.35f;
        dist = 4.5f;
        break;
    case 'C':
        color_offset = (color_offset + 1) % (SHAPES + 1);
        break;
    case VK_TAB:
        shape = (shape + 1) % (loaded ? SHAPES + 1 : SHAPES);
        SendMessageA(picker, CB_SETCURSEL, shape, 0);
        break;
    case 'O':
        open_file(window);
        break;
    case 'T':
        view.textured = !view.textured;
        break;
    case 'A':
        view.aa = !view.aa;
        break;
    case '1':
    case '2':
    case '3':
        view.mode = (int)code - '1';
        break;
    }
    update_title(window);
}

static LRESULT CALLBACK proc(HWND window, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_DESTROY:
        running = 0;
        PostQuitMessage(0);
        return 0;
    case WM_SIZE:
        resize(LOWORD(lp), HIWORD(lp));
        draw();
        return 0;
    case WM_COMMAND:
        if ((HWND)lp == picker && HIWORD(wp) == CBN_SELCHANGE)
            picked(window);
        else if ((HWND)lp == picker && HIWORD(wp) == CBN_CLOSEUP)
            SetFocus(window);
        return 0;
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp, RGB(225, 225, 230));
        SetBkColor((HDC)wp, RGB(32, 33, 38));
        return (LRESULT)dark;
    case WM_LBUTTONDOWN:
        SetFocus(window);
        dragging = 1;
        last_x = (short)LOWORD(lp);
        last_y = (short)HIWORD(lp);
        SetCapture(window);
        return 0;
    case WM_LBUTTONUP:
        dragging = 0;
        ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        dragging = 0;
        return 0;
    case WM_MOUSEMOVE:
        if (dragging) {
            int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
            yaw -= (x - last_x) * 0.008f;
            pitch += (y - last_y) * 0.008f;
            pitch = fminf(fmaxf(pitch, -0.2f), 1.45f);
            last_x = x;
            last_y = y;
        }
        return 0;
    case WM_MOUSEWHEEL:
        dist *= powf(0.9f, (short)HIWORD(wp) / 120.0f);
        dist = fminf(fmaxf(dist, 2), 12);
        return 0;
    case WM_DROPFILES: {
        char path[MAX_PATH];
        if (DragQueryFileA((HDROP)wp, 0, path, MAX_PATH))
            load(window, path);
        DragFinish((HDROP)wp);
        return 0;
    }
    case WM_KEYDOWN:
        if (!(lp & (1 << 30)))
            key(window, wp);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        present(dc);
        EndPaint(window, &ps);
        return 0;
    }
    }
    return DefWindowProcA(window, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE prev, LPSTR cmd, int show)
{
    SetProcessDPIAware();
    shapes[0] = mesh_knot();
    shapes[1] = mesh_torus();
    shapes[2] = mesh_sphere();
    shapes[3] = mesh_cube();
    view.light = normalize(vec(0.5f, 1, 0.35f));

    WNDCLASSA wc = {0};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = "meshbox";
    RegisterClassA(&wc);

    RECT rect = {0, 0, 1024, 640};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    HWND window = CreateWindowA("meshbox", "meshbox", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
                                rect.bottom - rect.top, NULL, NULL, instance, NULL);
    DragAcceptFiles(window, TRUE);
    HDC screen = GetDC(NULL);
    int dpi = GetDeviceCaps(screen, LOGPIXELSY);
    ReleaseDC(NULL, screen);
    picker = CreateWindowA("COMBOBOX", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST,
                           MulDiv(10, dpi, 96), MulDiv(10, dpi, 96), MulDiv(170, dpi, 96),
                           MulDiv(240, dpi, 96), window, NULL, instance, NULL);
    HFONT font = CreateFontA(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0,
                             0, CLEARTYPE_QUALITY, 0, "Segoe UI");
    SendMessageA(picker, WM_SETFONT, (WPARAM)font, 0);
    BOOL on = TRUE;
    DwmSetWindowAttribute(window, 20, &on, sizeof on);
    dark = CreateSolidBrush(RGB(32, 33, 38));
    SetWindowTheme(picker, L"DarkMode_CFD", NULL);
    COMBOBOXINFO info = {sizeof info};
    if (GetComboBoxInfo(picker, &info))
        SetWindowTheme(info.hwndList, L"DarkMode_Explorer", NULL);
    fill_picker();
    if (cmd && *cmd) {
        char path[MAX_PATH];
        strncpy(path, cmd[0] == '"' ? cmd + 1 : cmd, MAX_PATH - 1);
        path[MAX_PATH - 1] = 0;
        char *quote = strchr(path, '"');
        if (quote)
            *quote = 0;
        load(window, path);
    }
    ShowWindow(window, show);
    SetFocus(window);
    HDC dc = GetDC(window);

    timeBeginPeriod(1);
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_ALL_ACCESS);
    LARGE_INTEGER freq, last, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&last);
    LARGE_INTEGER second = last;
    int count = 0;

    while (running) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT)
                running = 0;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (!running)
            break;

        if (!paused)
            spin += STEP * 0.5f;
        draw();
        present(dc);

        count++;
        for (;;) {
            QueryPerformanceCounter(&now);
            double wait = STEP - (double)(now.QuadPart - last.QuadPart) / freq.QuadPart;
            if (wait <= 0)
                break;
            if (timer && wait > 0.0008) {
                LARGE_INTEGER due = {.QuadPart = -(LONGLONG)((wait - 0.0005) * 1e7)};
                SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
                WaitForSingleObject(timer, INFINITE);
            } else if (wait > 0.002) {
                Sleep(1);
            }
        }
        last = now;
        if (now.QuadPart - second.QuadPart >= freq.QuadPart) {
            fps = count;
            update_title(window);
            count = 0;
            second = now;
        }
    }

    timeEndPeriod(1);
    return 0;
}
