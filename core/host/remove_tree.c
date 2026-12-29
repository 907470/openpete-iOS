/* core/host/remove_tree.c - deletion of a directory tree. See remove_tree.h. */
#include "remove_tree.h"
#include "openpete_paths.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>

/* Capacity of a wide path, its prefix included. */
#define TREE_WIDE_MAX (OPENPETE_PATH_MAX + 8)

/** @brief Remove what stands at a wide path, depth first (op_remove_tree).
 * @param path A path that starts with `\\?\`, TREE_WIDE_MAX units of space; extended in place and restored.
 * @param len Its length.
 * @return 0 when nothing remains there, -1 otherwise. */
static int remove_wide(wchar_t* path, size_t len) {
    const DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        const DWORD err = GetLastError();
        return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ? 0 : -1;
    }
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileW(path) ? 0 : -1;
    /* A junction or a link to a directory goes as an entry. */
    if (!(attrs & FILE_ATTRIBUTE_REPARSE_POINT) && len + 2 < TREE_WIDE_MAX) {
        WIN32_FIND_DATAW e;
        wcscpy(path + len, L"\\*");
        const HANDLE find = FindFirstFileW(path, &e);
        for (BOOL more = find != INVALID_HANDLE_VALUE; more; more = FindNextFileW(find, &e)) {
            const size_t n = wcslen(e.cFileName);
            if (!wcscmp(e.cFileName, L".") || !wcscmp(e.cFileName, L"..") || len + 1 + n >= TREE_WIDE_MAX) continue;
            wcscpy(path + len + 1, e.cFileName);
            (void)remove_wide(path, len + 1 + n);
        }
        if (find != INVALID_HANDLE_VALUE) FindClose(find);
        path[len] = L'\0';
    }
    return RemoveDirectoryW(path) ? 0 : -1;
}

/* The C library's directory calls end at 260 characters, which a program that
 * writes long paths passes. A path that starts with `\\?\` has no such limit, whatever the
 * system's setting. */
int op_remove_tree(const char* path) {
    wchar_t given[OPENPETE_PATH_MAX], full[OPENPETE_PATH_MAX], wide[TREE_WIDE_MAX];
    if (!MultiByteToWideChar(CP_ACP, 0, path, -1, given, OPENPETE_PATH_MAX)) return -1;
    const DWORD n = GetFullPathNameW(given, OPENPETE_PATH_MAX, full, NULL);
    if (!n || n >= OPENPETE_PATH_MAX) return -1;
    const int unc = full[0] == L'\\' && full[1] == L'\\';
    const int prefixed = unc && full[2] == L'?';
    wcscpy(wide, prefixed ? L"" : unc ? L"\\\\?\\UNC" : L"\\\\?\\");
    wcscat(wide, unc && !prefixed ? full + 1 : full);
    return remove_wide(wide, wcslen(wide));
}

#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

int op_remove_tree(const char* path) {
    if (openpete_paths_is_link(path)) return remove(path) == 0 ? 0 : -1;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return remove(path) == 0 ? 0 : -1;
    DIR* d = opendir(path);
    if (d) {
        struct dirent* e;
        while ((e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char child[OPENPETE_PATH_MAX];
            if (snprintf(child, sizeof child, "%s/%s", path, e->d_name) < (int)sizeof child) (void)op_remove_tree(child);
        }
        closedir(d);
    }
    return rmdir(path) == 0 ? 0 : -1;
}
#endif
