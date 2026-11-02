/*
 * Debug screenshots of the game window as PNG (Windows only; port_screenshot_png returns 0 elsewhere).
 *
 * Aurora has no frame readback API, so this asks the desktop compositor for the window's own content
 * (PrintWindow with PW_RENDERFULLCONTENT) and cuts out the client area, so windows in front of the game
 * do not end up in the picture. The window must not be minimised. The PNG is written with stored
 * (uncompressed) deflate blocks: big files but no dependency. Used by the boot bring-up (`--shot`), never
 * in a shipping path.
 */
#include "port_screenshot.h"

#ifdef _WIN32

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

typedef struct FindWindowCtx {
    DWORD pid;
    HWND hwnd;
} FindWindowCtx;

static BOOL CALLBACK find_window_cb(HWND hwnd, LPARAM param)
{
    FindWindowCtx* ctx = (FindWindowCtx*)param;
    DWORD pid = 0;

    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->pid && IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == NULL) {
        RECT rc;

        GetClientRect(hwnd, &rc);
        if (rc.right > 64 && rc.bottom > 64) {
            ctx->hwnd = hwnd;
            return FALSE;
        }
    }
    return TRUE;
}

static uint32_t crc_table[256];

static void crc_init(void)
{
    uint32_t n, k;

    if (crc_table[1] != 0) {
        return;
    }
    for (n = 0; n < 256; n++) {
        uint32_t c = n;

        for (k = 0; k < 8; k++) {
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        crc_table[n] = c;
    }
}

static uint32_t crc_update(uint32_t crc, const uint8_t* buf, size_t len)
{
    size_t i;

    for (i = 0; i < len; i++) {
        crc = crc_table[(crc ^ buf[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc;
}

static void put_be32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void write_chunk(FILE* f, const char* type, const uint8_t* data, size_t len)
{
    uint8_t hdr[8];
    uint8_t tail[4];
    uint32_t crc;

    put_be32(hdr, (uint32_t)len);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if (len != 0) {
        fwrite(data, 1, len, f);
    }
    crc = crc_update(0xFFFFFFFFu, (const uint8_t*)type, 4);
    crc = crc_update(crc, data, len) ^ 0xFFFFFFFFu;
    put_be32(tail, crc);
    fwrite(tail, 1, 4, f);
}

/* rgb: width * height * 3 bytes. */
static int write_png(const char* path, const uint8_t* rgb, int width, int height)
{
    FILE* f = fopen(path, "wb");
    size_t row = (size_t)width * 3 + 1;
    size_t raw_len = row * (size_t)height;
    uint8_t* raw;
    uint8_t* z;
    size_t z_len, pos = 0, off = 0;
    uint32_t a = 1, b = 0;
    uint8_t ihdr[13];
    int y;
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };

    if (f == NULL) {
        return 0;
    }
    raw = (uint8_t*)malloc(raw_len);
    z_len = 2 + raw_len + ((raw_len + 65534) / 65535) * 5 + 4;
    z = (uint8_t*)malloc(z_len);
    if (raw == NULL || z == NULL) {
        free(raw);
        free(z);
        fclose(f);
        return 0;
    }
    for (y = 0; y < height; y++) {
        raw[(size_t)y * row] = 0; /* filter: none */
        memcpy(raw + (size_t)y * row + 1, rgb + (size_t)y * width * 3, (size_t)width * 3);
    }
    z[pos++] = 0x78;
    z[pos++] = 0x01;
    while (off < raw_len) {
        size_t n = raw_len - off > 65535 ? 65535 : raw_len - off;
        size_t i;

        z[pos++] = (off + n == raw_len) ? 1 : 0;
        z[pos++] = (uint8_t)(n & 0xFF);
        z[pos++] = (uint8_t)(n >> 8);
        z[pos++] = (uint8_t)(~n & 0xFF);
        z[pos++] = (uint8_t)((~n >> 8) & 0xFF);
        memcpy(z + pos, raw + off, n);
        pos += n;
        for (i = 0; i < n; i++) {
            a = (a + raw[off + i]) % 65521u;
            b = (b + a) % 65521u;
        }
        off += n;
    }
    put_be32(z + pos, (b << 16) | a);
    pos += 4;

    crc_init();
    fwrite(sig, 1, 8, f);
    put_be32(ihdr, (uint32_t)width);
    put_be32(ihdr + 4, (uint32_t)height);
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 2;  /* RGB */
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    write_chunk(f, "IHDR", ihdr, 13);
    write_chunk(f, "IDAT", z, pos);
    write_chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
    return 1;
}

/* The window's client area as top-down BGRA (malloc'd), or NULL. */
static uint8_t* grab_bgra(int* out_w, int* out_h)
{
    FindWindowCtx ctx = { GetCurrentProcessId(), NULL };
    RECT rc;
    POINT origin = { 0, 0 };
    HDC screen, mem;
    HBITMAP bmp;
    BITMAPINFO bi;
    uint8_t* bgra;
    uint8_t* rgb;
    uint8_t* result = NULL;
    int width, height, grabbed;

    EnumWindows(find_window_cb, (LPARAM)&ctx);
    if (ctx.hwnd == NULL) {
        return NULL;
    }
    GetClientRect(ctx.hwnd, &rc);
    ClientToScreen(ctx.hwnd, &origin);
    width = rc.right - rc.left;
    height = rc.bottom - rc.top;

    screen = GetDC(NULL);
    mem = CreateCompatibleDC(screen);
    bmp = CreateCompatibleBitmap(screen, width, height);
    SelectObject(mem, bmp);
    /* PrintWindow with PW_RENDERFULLCONTENT (2) asks DWM for the window's own content, so another window in front of
     * it (or the desktop behind) does not end up in the picture. The client area is cut out of the full window. */
    {
        RECT wr;
        HDC full = CreateCompatibleDC(screen);
        int fw, fh;
        HBITMAP fbmp;

        GetWindowRect(ctx.hwnd, &wr);
        fw = wr.right - wr.left;
        fh = wr.bottom - wr.top;
        fbmp = CreateCompatibleBitmap(screen, fw, fh);
        SelectObject(full, fbmp);
        grabbed = PrintWindow(ctx.hwnd, full, 2) &&
                  BitBlt(mem, 0, 0, width, height, full, origin.x - wr.left, origin.y - wr.top, SRCCOPY);
        DeleteObject(fbmp);
        DeleteDC(full);
    }
    if (grabbed) {
        memset(&bi, 0, sizeof(bi));
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = width;
        bi.bmiHeader.biHeight = -height; /* top-down */
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        bgra = (uint8_t*)malloc((size_t)width * height * 4);
        if (bgra != NULL && GetDIBits(mem, bmp, 0, (UINT)height, bgra, &bi, DIB_RGB_COLORS) == height) {
            result = bgra;
            *out_w = width;
            *out_h = height;
        } else {
            free(bgra);
        }
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
    return result;
}

int port_screenshot_png(const char* path)
{
    const char* delay = getenv("PORT_SHOT_DELAY_MS"); /* an unpaced run presents faster than the compositor shows: wait for the last present to appear */
    uint8_t* bgra;
    uint8_t* rgb;
    int width = 0, height = 0, i, ok = 0;

    if (delay != NULL && atoi(delay) > 0) {
        Sleep((DWORD)atoi(delay));
    }
    bgra = grab_bgra(&width, &height);
    if (bgra == NULL) {
        return 0;
    }
    rgb = (uint8_t*)malloc((size_t)width * height * 3);
    if (rgb != NULL) {
        for (i = 0; i < width * height; i++) {
            rgb[i * 3 + 0] = bgra[i * 4 + 2];
            rgb[i * 3 + 1] = bgra[i * 4 + 1];
            rgb[i * 3 + 2] = bgra[i * 4 + 0];
        }
        ok = write_png(path, rgb, width, height);
    }
    free(bgra);
    free(rgb);
    return ok;
}

unsigned char* port_screenshot_rgba(int* out_w, int* out_h, int max_width)
{
    int w = 0, h = 0, step = 1, x, y;
    uint8_t* bgra = grab_bgra(&w, &h);
    uint8_t* rgba;

    if (bgra == NULL || w <= 0 || h <= 0) {
        free(bgra);
        return NULL;
    }
    while (max_width > 0 && w / step > max_width) {
        step *= 2;
    }
    rgba = (uint8_t*)malloc((size_t)(w / step) * (size_t)(h / step) * 4);
    if (rgba != NULL) {
        for (y = 0; y < h / step; y++) {
            for (x = 0; x < w / step; x++) {
                const uint8_t* s = bgra + ((size_t)(y * step) * (size_t)w + (size_t)(x * step)) * 4;
                uint8_t* d = rgba + ((size_t)y * (size_t)(w / step) + (size_t)x) * 4;

                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
                d[3] = 255;
            }
        }
        *out_w = w / step;
        *out_h = h / step;
    }
    free(bgra);
    return rgba;
}

#else

int port_screenshot_png(const char* path)
{
    (void)path;
    return 0;
}

unsigned char* port_screenshot_rgba(int* width, int* height, int max_width)
{
    (void)width;
    (void)height;
    (void)max_width;
    return NULL;
}

#endif
