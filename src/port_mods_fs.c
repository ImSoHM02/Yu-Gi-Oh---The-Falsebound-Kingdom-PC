/*
 * File system helpers of the mod loader. See port_mods_fs.h.
 */
#include "port_mods_fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef _WIN32

static int to_wide(const char* utf8, wchar_t* out, int count)
{
    return MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, count) > 0;
}

static int to_utf8(const wchar_t* wide, char* out, size_t size)
{
    return WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)size, NULL, NULL) > 0;
}

int port_fs_canonical(const char* path, char* out, size_t size)
{
    wchar_t wpath[1024];
    wchar_t wfinal[1100];
    HANDLE h;
    DWORD n;
    const wchar_t* p;
    char tmp[1200];
    char* c;

    if (!to_wide(path, wpath, 1024)) {
        return 0;
    }
    h = CreateFileW(wpath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    n = GetFinalPathNameByHandleW(h, wfinal, 1100, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(h);
    if (n == 0 || n >= 1100) {
        return 0;
    }
    p = wfinal;
    if (wcsncmp(p, L"\\\\?\\UNC\\", 8) == 0) {
        /* \\?\UNC\server\share -> \\server\share */
        wfinal[6] = L'\\';
        p = wfinal + 6;
    } else if (wcsncmp(p, L"\\\\?\\", 4) == 0) {
        p += 4;
    }
    if (!to_utf8(p, tmp, sizeof(tmp))) {
        return 0;
    }
    for (c = tmp; *c != '\0'; c++) {
        if (*c == '\\') {
            *c = '/';
        }
    }
    n = (DWORD)strlen(tmp);
    while (n > 1 && tmp[n - 1] == '/' && !(n == 3 && tmp[1] == ':')) {
        tmp[--n] = '\0';
    }
    if (n + 1 > size) {
        return 0;
    }
    memcpy(out, tmp, n + 1);
    return 1;
}

static int same_char(char a, char b)
{
    if (a >= 'A' && a <= 'Z') {
        a = (char)(a - 'A' + 'a');
    }
    if (b >= 'A' && b <= 'Z') {
        b = (char)(b - 'A' + 'a');
    }
    return a == b;
}

#else /* POSIX */

int port_fs_canonical(const char* path, char* out, size_t size)
{
    char buf[PATH_MAX];
    size_t n;

    if (realpath(path, buf) == NULL) {
        return 0;
    }
    n = strlen(buf);
    while (n > 1 && buf[n - 1] == '/') {
        buf[--n] = '\0';
    }
    if (n + 1 > size) {
        return 0;
    }
    memcpy(out, buf, n + 1);
    return 1;
}

static int same_char(char a, char b)
{
    return a == b;
}

#endif

int port_fs_within(const char* root, const char* path)
{
    size_t n = strlen(root);
    size_t i;

    while (n > 1 && root[n - 1] == '/') {
        n--;
    }
    if (strlen(path) <= n + 1) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        if (!same_char(root[i], path[i])) {
            return 0;
        }
    }
    return path[n] == '/' || (n > 0 && root[n - 1] == '/');
}

int port_fs_temp_dir(char* out, size_t size)
{
#ifdef _WIN32
    char buf[MAX_PATH + 2];
    DWORD n = GetTempPathA((DWORD)sizeof(buf), buf);
    size_t i;

    if (n == 0 || n >= sizeof(buf) || n + 1 > size) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        out[i] = buf[i] == '\\' ? '/' : buf[i];
    }
    out[n] = '\0';
    return 1;
#else
    const char* t = getenv("TMPDIR");

    if (t == NULL || t[0] == '\0') {
        t = "/tmp";
    }
    if (strlen(t) + 2 > size) {
        return 0;
    }
    snprintf(out, size, "%s/", t);
    return 1;
#endif
}

int port_fs_make_dir_link(const char* link, const char* target)
{
#ifdef _WIN32
    wchar_t wl[1024];
    wchar_t wt[1024];

    if (!to_wide(link, wl, 1024) || !to_wide(target, wt, 1024)) {
        return 0;
    }
    /* A symbolic link without administrator rights works with developer mode on. */
    if (CreateSymbolicLinkW(wl, wt, SYMBOLIC_LINK_FLAG_DIRECTORY | 0x2 /* SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE */)) {
        return 1;
    }
    {
        /* A junction needs no privilege: mklink /J. */
        char cmd[2300];
        char l[1024];
        char t[1024];
        char* c;

        snprintf(l, sizeof(l), "%s", link);
        snprintf(t, sizeof(t), "%s", target);
        for (c = l; *c != '\0'; c++) {
            if (*c == '/') {
                *c = '\\';
            }
        }
        for (c = t; *c != '\0'; c++) {
            if (*c == '/') {
                *c = '\\';
            }
        }
        snprintf(cmd, sizeof(cmd), "cmd /c mklink /J \"%s\" \"%s\" >nul 2>nul", l, t);
        return system(cmd) == 0;
    }
#else
    return symlink(target, link) == 0;
#endif
}

#ifdef _WIN32
static void remove_tree_w(const wchar_t* dir)
{
    wchar_t pattern[1100];
    WIN32_FIND_DATAW fd;
    HANDLE h;

    swprintf(pattern, 1100, L"%ls\\*", dir);
    h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            wchar_t full[1100];

            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
                continue;
            }
            swprintf(full, 1100, L"%ls\\%ls", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                /* a link: remove the link itself, never what it points to */
                if (!RemoveDirectoryW(full)) {
                    DeleteFileW(full);
                }
            } else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                remove_tree_w(full);
            } else {
                SetFileAttributesW(full, FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(full);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

void port_fs_remove_tree(const char* path)
{
    wchar_t w[1024];

    if (to_wide(path, w, 1024)) {
        size_t n = wcslen(w);
        size_t i;

        for (i = 0; i < n; i++) {
            if (w[i] == L'/') {
                w[i] = L'\\';
            }
        }
        while (n > 0 && w[n - 1] == L'\\') {
            w[--n] = L'\0';
        }
        remove_tree_w(w);
    }
}
#else
void port_fs_remove_tree(const char* path)
{
    DIR* d = opendir(path);
    struct dirent* e;

    if (d != NULL) {
        while ((e = readdir(d)) != NULL) {
            char full[1024];
            struct stat st;

            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
                continue;
            }
            snprintf(full, sizeof(full), "%s/%s", path, e->d_name);
            if (lstat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
                port_fs_remove_tree(full);
            } else {
                unlink(full);
            }
        }
        closedir(d);
    }
    rmdir(path);
}
#endif

/* ---- guarded call ------------------------------------------------------------------------------------------------- */

#ifdef _WIN32
int port_fs_guarded_call(void (*fn)(void*), void* arg)
{
    __try {
        fn(arg);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 1;
}
#else
int port_fs_guarded_call(void (*fn)(void*), void* arg)
{
    fn(arg); /* no guard on this platform: a damaged file that the converter cannot handle is not caught */
    return 1;
}
#endif

int port_fs_exe_path(char* out, size_t size)
{
#ifdef _WIN32
    wchar_t w[1024];
    DWORD n = GetModuleFileNameW(NULL, w, (DWORD)(sizeof(w) / sizeof(w[0])));

    if (n == 0 || n >= sizeof(w) / sizeof(w[0])) {
        return 0;
    }
    return to_utf8(w, out, size);
#else
    ssize_t n = readlink("/proc/self/exe", out, size - 1);

    if (n <= 0 || (size_t)n >= size - 1) {
        return 0;
    }
    out[n] = '\0';
    return 1;
#endif
}
