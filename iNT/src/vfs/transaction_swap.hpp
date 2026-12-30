// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Included by mutations.hpp inside namespace iuwp, after mutations::Path.
namespace mutations {
namespace txswap {
struct Api {
    using Create = HANDLE (WINAPI*)(LPSECURITY_ATTRIBUTES, LPGUID, DWORD, DWORD, DWORD, DWORD, LPWSTR);
    using Finish = BOOL (WINAPI*)(HANDLE);
    using Current = HANDLE (NTAPI*)();
    using Set = BOOLEAN (NTAPI*)(HANDLE);

    template<class Function> static Function load(HMODULE module, const char* name) {
        auto address = module ? GetProcAddress(module, name) : nullptr;
        Function result = nullptr;
        static_assert(sizeof result == sizeof address);
        std::memcpy(&result, &address, sizeof result);
        return result;
    }
    HMODULE ktm = LoadLibraryExW(L"KtmW32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    Create create = load<Create>(ktm, "CreateTransaction");
    Finish commit = load<Finish>(ktm, "CommitTransaction");
    Finish rollback = load<Finish>(ktm, "RollbackTransaction");
    Current current = load<Current>(nt, "RtlGetCurrentTransaction");
    Set set = load<Set>(nt, "RtlSetCurrentTransaction");

    ~Api() { if (ktm) FreeLibrary(ktm); }
};

struct Transaction {
    const Api& api;
    HANDLE handle;
    bool committed = false;
    ~Transaction() {
        if (api.current() == handle) api.set(nullptr);
        if (!committed) api.rollback(handle);
        CloseHandle(handle);
    }
};

inline bool same(const BY_HANDLE_FILE_INFORMATION& a, const BY_HANDLE_FILE_INFORMATION& b) {
    return a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
           a.nFileIndexLow == b.nFileIndexLow && a.nFileIndexHigh == b.nFileIndexHigh;
}

inline bool sameOwnerKey(const BY_HANDLE_FILE_INFORMATION& a, const BY_HANDLE_FILE_INFORMATION& b) {
    return same(a, b) && !CompareFileTime(&a.ftCreationTime, &b.ftCreationTime);
}

inline int checkParents(const Path& a, const Path& b) {
    BY_HANDLE_FILE_INFORMATION left{}, right{};
    if (int e = inspect(a.parent, left)) return e;
    if (int e = inspect(b.parent, right)) return e;
    if (!(left.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !same(left, right)) return ENOTSUP_;
    wchar_t fs[32]{};
    if (!GetVolumeInformationByHandleW(a.parent, nullptr, 0, nullptr, nullptr, nullptr, fs, 32) ||
        std::wstring_view(fs) != L"NTFS") return ENOTSUP_;
    return 0;
}

// TxF rejects existing nontransactional writers. Keep the file pinned by ID
// while the write handle is absent. Never restore by resolving the old name.
class WriterLease {
    static constexpr DWORD sharing = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE* slot = nullptr;
    DWORD access = 0;
    LARGE_INTEGER position{};
    BY_HANDLE_FILE_INFORMATION original{};
public:
    WriterLease() = default;
    WriterLease(const WriterLease&) = delete;
    WriterLease& operator=(const WriterLease&) = delete;
    ~WriterLease() { restore(); }

    int suspend(HANDLE& file, bool readable) {
        if (int e = inspect(file, original)) return e;
        if (!FlushFileBuffers(file) || !SetFilePointerEx(file, {}, &position, FILE_CURRENT)) return error();
        inbox::Entry anchor;
        anchor.handle = ReOpenFile(file, FILE_READ_ATTRIBUTES | SYNCHRONIZE, sharing, FILE_FLAG_OPEN_REPARSE_POINT);
        if (anchor.handle == INVALID_HANDLE_VALUE) return error();
        BY_HANDLE_FILE_INFORMATION info{};
        if (int e = inspect(anchor.handle, info)) return e;
        if (!sameOwnerKey(original, info)) return EBUSY_;
        access = GENERIC_WRITE | (readable ? GENERIC_READ : 0);
        if (!CloseHandle(file)) return EIO_;
        file = std::exchange(anchor.handle, nullptr);
        slot = &file;
        return 0;
    }
    bool restore() noexcept {
        if (!slot) return true;
        auto& file = *std::exchange(slot, nullptr);
        inbox::Entry restored;
        restored.handle = ReOpenFile(file, access, sharing, FILE_FLAG_OPEN_REPARSE_POINT);
        if (restored.handle == INVALID_HANDLE_VALUE) return false;
        BY_HANDLE_FILE_INFORMATION info{};
        if (inspect(restored.handle, info) || !sameOwnerKey(original, info) ||
            !SetFilePointerEx(restored.handle, position, nullptr, FILE_BEGIN)) return false;
        std::swap(file, restored.handle);
        return true;
    }
};

inline int acquire(const Path& path, const BY_HANDLE_FILE_INFORMATION& expected, inbox::Entry& file) {
    BY_HANDLE_FILE_INFORMATION actual{};
    const ULONG kind = expected.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ?
                       FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE;
    if (int e = mutations::open(path.parent, path.leaf, DELETE | FILE_WRITE_ATTRIBUTES | GENERIC_READ, FILE_OPEN,
                                kind, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                file.handle, actual)) return e;
    if (!sameOwnerKey(actual, expected)) return EBUSY_;
    // Fail closed before the first rename if the volume ignored the ambient
    // transaction. A regular, nontransactional handle returns 0xfffffffe.
    TXFS_GET_TRANSACTED_VERSION version{};
    DWORD bytes = 0;
    if (!DeviceIoControl(file.handle, FSCTL_TXFS_GET_TRANSACTED_VERSION, nullptr, 0,
                         &version, sizeof version, &bytes, nullptr) || bytes != sizeof version ||
        version.ThisBaseVersion != TXFS_TRANSACTED_VERSION_UNCOMMITTED) return ENOTSUP_;
    return 0;
}

inline int renameEntry(HANDLE file, HANDLE parent, std::wstring_view leaf) {
    // FileRenameInformation, ReplaceIfExists = FALSE, with one validated leaf.
    if (!inbox::component(leaf) || device(leaf)) return EINVAL_;
    alignas(FILE_RENAME_INFO) unsigned char data[sizeof(FILE_RENAME_INFO) + 255 * sizeof(wchar_t)]{};
    auto* info = reinterpret_cast<FILE_RENAME_INFO*>(data);
    info->RootDirectory = parent;
    info->FileNameLength = DWORD(leaf.size() * sizeof(wchar_t));
    std::memcpy(data + offsetof(FILE_RENAME_INFO, FileName), leaf.data(), info->FileNameLength);
    IO_STATUS_BLOCK status{};
    auto rc = setFileInformation(file, &status, info, ULONG(sizeof(FILE_RENAME_INFO) + info->FileNameLength), 10);
    return NT_SUCCESS(rc) ? 0 : error(RtlNtStatusToDosError(rc));
}

inline bool preserveOwnerKey(HANDLE file, const BY_HANDLE_FILE_INFORMATION& expected) {
    BY_HANDLE_FILE_INFORMATION actual{};
    return SetFileTime(file, &expected.ftCreationTime, nullptr, nullptr) &&
           !inspect(file, actual) && sameOwnerKey(actual, expected);
}
} // namespace txswap

// Caller restricts both paths to the boot data volume and holds the original
// files by ID without DELETE or write access until this operation completes.
inline int transactionSwap(const Path& a, const Path& b, const BY_HANDLE_FILE_INFORMATION& expectedA,
                           const BY_HANDLE_FILE_INFORMATION& expectedB) {
    if ((expectedA.dwFileAttributes ^ expectedB.dwFileAttributes) & FILE_ATTRIBUTE_DIRECTORY) return ENOTSUP_;
    if (int e = txswap::checkParents(a, b)) return e;
    if (txswap::same(expectedA, expectedB)) return EINVAL_;
    static const txswap::Api api;
    if (!api.create || !api.commit || !api.rollback || !api.current || !api.set || api.current()) return ENOTSUP_;

    unsigned char nonce[12];
    if (!NT_SUCCESS(BCryptGenRandom(nullptr, nonce, sizeof nonce, BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return EIO_;
    constexpr wchar_t digits[] = L"0123456789abcdef";
    std::wstring temporary = L".iuwp-swap-";
    for (auto c : nonce) {
        temporary += digits[c >> 4];
        temporary += digits[c & 15];
    }

    HANDLE handle = api.create(nullptr, nullptr, 0, 0, 0, 30000, nullptr);
    if (!handle || handle == INVALID_HANDLE_VALUE) return ENOTSUP_;
    txswap::Transaction tx{api, handle};
    if (!api.set(handle) || api.current() != handle) return ENOTSUP_;
    {
        inbox::Entry first, second;
        if (int e = txswap::acquire(a, expectedA, first)) return e;
        if (int e = txswap::acquire(b, expectedB, second)) return e;
        if (int e = txswap::renameEntry(first.handle, a.parent, temporary)) return e;
        if (int e = txswap::renameEntry(second.handle, a.parent, a.leaf)) return e;
        if (int e = txswap::renameEntry(first.handle, a.parent, b.leaf)) return e;
        // NTFS name tunneling can transfer the previous occupant's creation
        // time. BootMemory ownership records use this value with the file ID.
        if (!txswap::preserveOwnerKey(first.handle, expectedA) ||
            !txswap::preserveOwnerKey(second.handle, expectedB)) return EIO_;
    }
    if (!api.set(nullptr) || api.current() || !api.commit(handle)) return EIO_;
    tx.committed = true;
    return 0;
}
} // namespace mutations
