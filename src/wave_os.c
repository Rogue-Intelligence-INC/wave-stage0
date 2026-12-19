#include "os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static OsShare g_share;
static char g_path[MAX_PATH];
static HWND g_hwnd;
static DWORD g_last_beat;
static uint32_t g_seen_beat;

static int read_share(void) {
    FILE *f = fopen(g_path, "rb");
    if (!f) return -1;
    if (fread(&g_share, 1, sizeof(g_share), f) != sizeof(g_share) ||
        memcmp(g_share.magic, OS_SHARE_MAGIC, 8) != 0) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

static int write_share(void) {
    FILE *f = fopen(g_path, "wb");
    if (!f) return -1;
    if (fwrite(&g_share, 1, sizeof(g_share), f) != sizeof(g_share)) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

static void push_event(uint64_t ev) {
    uint32_t next = (g_share.in_head + 1) & (OS_INPUT_CAP - 1);
    if (next == g_share.in_tail) return;
    g_share.events[g_share.in_head] = ev;
    g_share.in_head = next;
}

static void blit(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    BITMAPINFO bmi;
    int w = (int)g_share.width;
    int h = (int)g_share.height;
    RECT rc;
    if (w < 1) w = 64;
    if (h < 1) h = 64;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    GetClientRect(hwnd, &rc);
    StretchDIBits(hdc, 0, 0, rc.right, rc.bottom, 0, 0, w, h,
                  g_share.pixels, &bmi, DIB_RGB_COLORS, SRCCOPY);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT:
        blit(hwnd);
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP: {
        int x = (int)(short)LOWORD(lp);
        int y = (int)(short)HIWORD(lp);
        RECT rc;
        int w = (int)g_share.width;
        int h = (int)g_share.height;
        GetClientRect(hwnd, &rc);
        if (rc.right > 0) x = x * w / rc.right;
        if (rc.bottom > 0) y = y * h / rc.bottom;
        push_event((uint64_t)OS_EV_MOUSE | ((uint64_t)(x & 0xffff) << 8) |
                   ((uint64_t)(y & 0xffff) << 24) | ((uint64_t)(msg == WM_LBUTTONDOWN) << 40));
        write_share();
        return 0;
    }
    case WM_KEYDOWN: {
        UINT scan = MapVirtualKeyA((UINT)wp, MAPVK_VK_TO_VSC);
        if (wp == VK_ESCAPE) scan = 0x01;
        else if (wp == VK_UP) scan = 0x48;
        else if (wp == VK_DOWN) scan = 0x50;
        else if (wp == VK_LEFT) scan = 0x4B;
        else if (wp == VK_RIGHT) scan = 0x4D;
        push_event((uint64_t)OS_EV_KEY | ((uint64_t)(scan & 0xff) << 8));
        write_share();
        return 0;
    }
    case WM_CLOSE:
        g_share.stop = 1;
        push_event(OS_EV_CLOSE);
        write_share();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_TIMER:
        if (read_share() == 0) {
            if (g_share.stop) {
                DestroyWindow(hwnd);
                return 0;
            }
            if (g_share.heartbeat != g_seen_beat) {
                g_seen_beat = g_share.heartbeat;
                g_last_beat = GetTickCount();
            } else if (GetTickCount() - g_last_beat > 3000) {
                DestroyWindow(hwnd);
                return 0;
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int main(int argc, char **argv) {
    WNDCLASSA wc;
    MSG msg;
    int w, h;
    if (argc < 2) return 1;
    strncpy(g_path, argv[1], MAX_PATH - 1);
    if (read_share() != 0) return 1;
    w = (int)g_share.width;
    h = (int)g_share.height;
    if (w < 64) w = 64;
    if (h < 64) h = 64;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "WaveOsBridge";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassA(&wc);
    g_hwnd = CreateWindowA("WaveOsBridge", "Wave", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           CW_USEDEFAULT, CW_USEDEFAULT, w * 8, h * 8,
                           NULL, NULL, wc.hInstance, NULL);
    if (!g_hwnd) return 1;
    g_seen_beat = g_share.heartbeat;
    g_last_beat = GetTickCount();
    SetTimer(g_hwnd, 1, 16, NULL);
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    g_share.stop = 1;
    write_share();
    return 0;
}
