// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file file_utils.c
 * @brief File operations implementation (cross-platform).
 */

#include "../memory/airy_memory.h"
#include "io.h"
#include "airy_memory.h"
#include "airy_dirent.h"
#include "platform.h"
#include "platform_paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>
#include "error.h"

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
/* UCRT <io.h> is shadowed by this directory's io.h (PUBLIC -I leakage);
 * declare the needed CRT prototype locally until the shadow is removed. */
int _commit(int fd);
int _write(int fd, const void *buf, unsigned count);
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
/* Windows 无 lstat；目录树删除对 reparse point 的处理由 remove() 保证
 * 删除链接本身。 */
#define AIRY_LSTAT(p, st) stat((p), (st))
#else
#include <unistd.h>
/* 目录树删除必须用 lstat：stat 会跟随软链，把链外目录当作本树子树递归
 * 删除，造成越界删除。 */
#define AIRY_LSTAT(p, st) lstat((p), (st))
#endif

/**
 * @brief Read the full contents of a file into a heap buffer.
 */
int airy_io_read_file(const char *path, char **out_buf, size_t *out_len)
{
    if (!path || !out_buf) {
        AIRY_ERROR(AIRY_ERR_INVALID_PARAM, "null parameter");
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno == ENOENT)
            AIRY_ERROR(AIRY_ENOENT, "file not found");
        AIRY_ERROR(AIRY_ERR_IO, "open failed");
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        AIRY_ERROR(AIRY_ERR_IO, "seek failed");
    }
    long size = ftell(f);
    if (size < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        AIRY_ERROR(AIRY_ERR_IO, "seek failed");
    }
    char *buf = (char *)memory_alloc((size_t)size + 1, "file_read_buffer");
    if (!buf) {
        fclose(f);
        AIRY_ERROR(AIRY_ENOMEM, "alloc failed");
    }
    size_t rd = fread(buf, 1, (size_t)size, f);
    fclose(f);
    if (rd != (size_t)size) {
        memory_free(buf);
        AIRY_ERROR(AIRY_ERR_IO, "io operation failed");
    }
    buf[rd] = '\0';
    *out_buf = buf;
    if (out_len)
        *out_len = rd;
    return 0;
}

/* Durability checkpoint for a stream: fsync (POSIX) / _commit (Windows).
 * Callers flush buffered data with fflush() before calling this. */
int airy_io_sync(FILE *f)
{
#ifndef _WIN32
    int fd = fileno(f);
    return fd >= 0 && fsync(fd) == 0 ? 0 : -1;
#else
    int fd = _fileno(f);
    return fd >= 0 && _commit(fd) == 0 ? 0 : -1;
#endif
}

int airy_io_write_file(const char *path, const void *data, size_t len)
{
    if (!path || !data)
        return AIRY_EINVAL;
    if (len == (size_t)-1)
        len = strlen((const char *)data);

    /* P2: atomic write - write to a temp file in the same directory, fsync,
     * then rename over the target, so a crash mid-write never leaves a
     * truncated/partial file at the destination. */
    char tmppath[AIRY_PATH_MAX + 8];
    if (snprintf(tmppath, sizeof(tmppath), "%s.tmp", path) >= (int)sizeof(tmppath))
        return -1;

    FILE *f = fopen(tmppath, "wb");
    if (!f)
        return -1;

    int failed = 0;
    size_t written = fwrite(data, 1, len, f);
    if (written != len)
        failed = 1;
    if (!failed && (fflush(f) != 0 || airy_io_sync(f) != 0))
        failed = 1;
    if (fclose(f) != 0)
        failed = 1;

    if (failed) {
        remove(tmppath);
        return -1;
    }

    if (airy_file_rename(tmppath, path) != 0) {
        remove(tmppath);
        return -1;
    }
    return 0;
}

/* 平台写原语适配器：POSIX 走 write()，Windows 走 CRT _write()（此处 fd 为
 * _open_osfhandle 包装出的 CRT 描述符）。 */
#ifndef _WIN32
static long io_write_once_posix(int fd, const void *buf, unsigned n)
{
    return (long)write(fd, buf, (size_t)n);
}
#else
static long io_write_once_win(int fd, const void *buf, unsigned n)
{
    return (long)_write(fd, buf, n);
}
#endif

/* 写循环公共骨架：EINTR 重试、零写判错、满额返回已写字节数。两平台系统
 * 调用形态经 io_write_once 适配器注入，Windows 在此处做 32 位分块截断。 */
typedef long (*airy_io_write_once_fn)(int fd, const void *buf, unsigned n);

static ssize_t io_write_all_via(airy_io_write_once_fn once, int fd, const void *buf,
                                size_t len)
{
    const char *p = (const char *)buf;
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off;
#ifdef _WIN32
        if (chunk > 0x7fffffffU)
            chunk = 0x7fffffffU;
#endif
        long n = once(fd, p + off, (unsigned)chunk);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            return -1;
        off += (size_t)n;
    }
    return (ssize_t)off;
}

#ifndef _WIN32
ssize_t airy_io_write_all(int fd, const void *buf, size_t len)
{
    return io_write_all_via(io_write_once_posix, fd, buf, len);
}
#else
ssize_t airy_io_write_all(int fd, const void *buf, size_t len)
{
    return io_write_all_via(io_write_once_win, fd, buf, len);
}
#endif

int airy_io_ensure_dir(const char *path)
{
    if (!path)
        return AIRY_EINVAL;
    struct stat st = {0};
    if (stat(path, &st) == -1) {
#ifdef _WIN32
        if (_mkdir(path) != 0)
            return AIRY_EINVAL;
#else
        if (mkdir(path, 0755) != 0)
            return AIRY_EINVAL;
#endif
    }
    return 0;
}

static void file_list_free(char **files, size_t count)
{
    for (size_t i = 0; i < count; i++)
        AIRY_FREE(files[i]);
    AIRY_FREE(files);
}

static int file_list_add(char ***files, size_t *count, size_t *cap, const char *name)
{
    if (*count >= *cap) {
        *cap *= 2;
        char **grown = (char **)AIRY_REALLOC(*files, *cap * sizeof(char *));
        if (!grown)
            return -1;
        *files = grown;
    }
    (*files)[*count] = AIRY_STRDUP(name);
    if (!(*files)[*count])
        return -1;
    (*count)++;
    return 0;
}

int airy_io_list_files(const char *path, char ***out_files, size_t *out_count)
{
    if (!path || !out_files || !out_count)
        return AIRY_EINVAL;

#ifdef _WIN32
    char search_path[MAX_PATH];
    snprintf(search_path, sizeof(search_path), "%s\\*", path);

    WIN32_FIND_DATAA find_data;
    HANDLE hFind = FindFirstFileA(search_path, &find_data);
    if (hFind == INVALID_HANDLE_VALUE)
        return AIRY_EINVAL;

    size_t capacity = 64;
    size_t count = 0;
    char **files = NULL;
    SAFE_MALLOC_ARRAY(files, capacity, sizeof(char *));

    do {
        if (!(find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            if (file_list_add(&files, &count, &capacity, find_data.cFileName) != 0) {
                file_list_free(files, count);
                FindClose(hFind);
                return AIRY_EINVAL;
            }
        }
    } while (FindNextFileA(hFind, &find_data));

    FindClose(hFind);
    *out_files = files;
    *out_count = count;
    return 0;
#else
    DIR *dir = opendir(path);
    if (!dir)
        return AIRY_EINVAL;

    size_t capacity = 64;
    size_t count = 0;
    char **files = NULL;
    SAFE_MALLOC_ARRAY(files, capacity, sizeof(char *));

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_type == DT_REG) {
            if (file_list_add(&files, &count, &capacity, entry->d_name) != 0) {
                file_list_free(files, count);
                closedir(dir);
                return AIRY_EINVAL;
            }
        }
    }
    closedir(dir);
    *out_files = files;
    *out_count = count;
    return 0;
#endif
}

void airy_io_free_list(char **files, size_t count)
{
    if (!files)
        return;
    for (size_t i = 0; i < count; i++)
        AIRY_FREE(files[i]);
    AIRY_FREE(files);
}

int airy_io_mkdir_p(const char *path, int mode)
{
    if (!path)
        return AIRY_EINVAL;

    struct stat st = {0};
    if (stat(path, &st) == 0) {
        return S_ISDIR(st.st_mode) ? 0 : -1;
    }

    char path_copy[1024];
    AIRY_STRNCPY_TERM(path_copy, path, sizeof(path_copy));
    path_copy[sizeof(path_copy) - 1] = '\0';

    size_t len = strlen(path_copy);

#ifdef _WIN32
    size_t start_pos = 0;
    if (len >= 2 && path_copy[1] == ':') {
        /* Start past "X:\": the bare "X:" drive-root segment is not a
         * creatable path and its stat resolves via the per-drive CWD. */
        start_pos = (len >= 3 && (path_copy[2] == '/' || path_copy[2] == '\\'))
                        ? 3
                        : 2;
    }

    for (size_t i = start_pos; i < len; i++) {
        if (path_copy[i] == '/') {
            path_copy[i] = '\\';
        }
    }
#else
    size_t start_pos = 0;
    if (path_copy[0] == '/') {
        start_pos = 1;
    }
#endif

    for (size_t i = start_pos; i < len; i++) {
#ifdef _WIN32
        if (path_copy[i] == '\\') {
#else
        if (path_copy[i] == '/') {
#endif
            char save_char = path_copy[i];
            path_copy[i] = '\0';

            if (stat(path_copy, &st) == -1) {
#ifdef _WIN32
                if (_mkdir(path_copy) != 0 && errno != EEXIST) {
                    return AIRY_EINVAL;
                }
#else
                if (mkdir(path_copy, mode) != 0 && errno != EEXIST) {
                    return AIRY_EINVAL;
                }
#endif
            } else if (!S_ISDIR(st.st_mode)) {
                return AIRY_EINVAL;
            }

            path_copy[i] = save_char;
        }
    }

#ifdef _WIN32
    if (_mkdir(path_copy) == 0) {
        return 0;
    }
#else
    if (mkdir(path_copy, mode) == 0) {
        return 0;
    }
#endif
    if (errno == EEXIST && stat(path_copy, &st) == 0 && S_ISDIR(st.st_mode)) {
        return 0;
    }
    return -1;
}

/**
 * @brief Recursively delete a directory tree (cross-platform).
 *
 * Used by tests and runtime cleanup to remove temporary workspaces under
 * $AIRY_HOME/tmp without leaving stale artifacts. Deleting a non-existent
 * path is a no-op success (idempotent).
 *
 * @param path Directory path
 * @return 0 on success (including not-exists), AIRY_EINVAL on failure
 */
int airy_io_remove_dir_recursive(const char *path)
{
    if (!path || !path[0])
        return AIRY_EINVAL;

    struct stat st = {0};
    if (AIRY_LSTAT(path, &st) != 0)
        return 0; /* not exists → idempotent success */

    if (!S_ISDIR(st.st_mode))
        return (remove(path) == 0) ? 0 : AIRY_EINVAL;

    DIR *dir = opendir(path);
    if (!dir)
        return AIRY_EINVAL;

    struct dirent *entry;
    char child[1024];
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;
        snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        struct stat cst = {0};
        if (AIRY_LSTAT(child, &cst) != 0)
            continue;
        if (S_ISDIR(cst.st_mode)) {
            if (airy_io_remove_dir_recursive(child) != 0) {
                closedir(dir);
                return AIRY_EINVAL;
            }
        } else {
            if (remove(child) != 0) {
                closedir(dir);
                return AIRY_EINVAL;
            }
        }
    }
    closedir(dir);
#ifdef _WIN32
    if (_rmdir(path) != 0)
        return AIRY_EINVAL;
#else
    if (rmdir(path) != 0)
        return AIRY_EINVAL;
#endif
    return 0;
}

/**
 * @brief Delete a single file (cross-platform).
 *
 * Deleting a non-existent file is a no-op success (idempotent), matching
 * the semantics of airy_io_remove_dir_recursive.
 *
 * @param path File path
 * @return 0 on success (including not-exists), AIRY_EINVAL on failure
 */
int airy_io_remove_file(const char *path)
{
    if (!path || !path[0])
        return AIRY_EINVAL;

    if (remove(path) != 0) {
        if (errno == ENOENT)
            return 0; /* not exists → idempotent success */
        return AIRY_EINVAL;
    }
    return 0;
}
