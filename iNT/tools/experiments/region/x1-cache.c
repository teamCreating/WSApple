/* SPDX-License-Identifier: GPL-2.0-or-later
 * Optional, same-user Windows cache. Only immutable relocatable code from
 * this compiler is persisted. The directory must be trusted by the host.
 */
#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "x1.h"
#include "x1-version.h"

typedef struct {
    char version[sizeof(X1_VERSION)];
    X1Block block;
} X1Record;

enum { X1_PATH = 1024, X1_LIMIT = 4096 };

static bool x1_path(const X1Key *key, wchar_t *name)
{
    const wchar_t *dir = _wgetenv(L"IUWP_REGION_CACHE");
    if (!dir || !*dir || wcslen(dir) > X1_PATH - 100) return false;
    /* A filename collision is a miss. The sealed record contains the full
     * compiler identity and semantic key. Never treat a filename as proof. */
    uint64_t tag = UINT64_C(14695981039346656037);
    const unsigned char *p = (const unsigned char *)key;
    for (size_t i = 0; i < sizeof(*key); ++i)
        tag = (tag ^ p[i]) * UINT64_C(1099511628211);
    return swprintf(name, X1_PATH, L"%ls\\x1-%.16hs-%016llx.bin", dir,
                    X1_VERSION, (unsigned long long)tag) > 0;
}

unsigned x1_read(const X1Key *key, uint8_t *out, uint64_t *counts)
{
    wchar_t name[X1_PATH];
    if (!x1_path(key, name)) return 0;
    HANDLE h = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    BYTE raw[X1_LIMIT];
    LARGE_INTEGER size;
    DWORD n = 0;
    bool ok = GetFileType(h) == FILE_TYPE_DISK && GetFileSizeEx(h, &size) &&
              size.QuadPart > 0 && size.QuadPart <= X1_LIMIT &&
              ReadFile(h, raw, (DWORD)size.QuadPart, &n, NULL) && n == size.QuadPart;
    CloseHandle(h);
    DATA_BLOB sealed = { n, raw }, plain = {0};
    unsigned length = 0;
    if (ok && CryptUnprotectData(&sealed, NULL, NULL, NULL, NULL,
                                 CRYPTPROTECT_UI_FORBIDDEN, &plain)) {
        if (plain.cbData == sizeof(X1Record)) {
            X1Record rec;
            memcpy(&rec, plain.pbData, sizeof rec);
            if (!memcmp(rec.version, X1_VERSION, sizeof rec.version) &&
                !memcmp(&rec.block.key, key, sizeof(*key)) &&
                rec.block.length && rec.block.length <= X1_CAPACITY) {
                length = rec.block.length;
                memcpy(out, rec.block.bytes, length);
            }
        }
        LocalFree(plain.pbData);
    }
    counts[length ? X1_LOADED : X1_REJECTED]++;
    return length;
}

static bool x1_publish(const wchar_t *tmp, const wchar_t *name)
{
    /* Concurrent replacements can briefly hold the Windows rename target
     * open without delete sharing. Keep the complete private file and
     * retry the atomic rename only. Never remove another writer's record. */
    for (unsigned attempt = 0; ; ++attempt) {
        if (MoveFileExW(tmp, name, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return true;
        DWORD error = GetLastError();
        if (attempt == 4 || (error != ERROR_SHARING_VIOLATION &&
                             error != ERROR_LOCK_VIOLATION && error != ERROR_ACCESS_DENIED))
            return false;
        Sleep(1u << attempt);
    }
}

void x1_write(const X1Key *key, const uint8_t *bytes, unsigned length, uint64_t *counts)
{
    wchar_t name[X1_PATH], tmp[X1_PATH];
    if (!length || length > X1_CAPACITY || !x1_path(key, name)) return;
    X1Record rec = { .version = X1_VERSION, .block = { .key = *key, .length = length } };
    memcpy(rec.block.bytes, bytes, length);
    DATA_BLOB plain = { sizeof rec, (BYTE *)&rec }, sealed = {0};
    if (!CryptProtectData(&plain, L"iNT X1", NULL, NULL, NULL,
                          CRYPTPROTECT_UI_FORBIDDEN, &sealed)) return;
    if (sealed.cbData <= X1_LIMIT &&
        swprintf(tmp, X1_PATH, L"%ls.%lu.%lu.tmp", name, GetCurrentProcessId(),
                 GetCurrentThreadId()) > 0) {
        HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD n;
            bool ok = WriteFile(h, sealed.pbData, sealed.cbData, &n, NULL) &&
                      n == sealed.cbData && FlushFileBuffers(h);
            CloseHandle(h);
            if (ok && x1_publish(tmp, name))
                counts[X1_SAVED]++;
            else DeleteFileW(tmp);
        }
    }
    LocalFree(sealed.pbData);
}
