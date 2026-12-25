#include "Bundle.h"
#include "BundleRecord.h"
#include "GGPK.h"
#include "GGPKHost.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <utility>

namespace GGPK {

std::filesystem::path Utf8Path(const std::string& utf8) {
    if (utf8.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                                      static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0)
        throw std::runtime_error("Path is not valid UTF-8: " + utf8);
    std::wstring wide(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                        wide.data(), n);
    return std::filesystem::path(std::move(wide));
}

std::string PathToUtf8(const std::filesystem::path& path) {
    const std::wstring& wide = path.native();
    if (wide.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                      nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0)
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n,
                            nullptr, nullptr);
    return out;
}

std::string DescribeWin32Error(unsigned long error) {
    std::string msg;
    wchar_t* text = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                   FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0,
                                   reinterpret_cast<LPWSTR>(&text), 0, nullptr);
    if (n > 0 && text) {
        msg = PathToUtf8(std::filesystem::path(std::wstring(text, n)));
        while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ' || msg.back() == '.'))
            msg.pop_back();
    }
    if (text)
        LocalFree(text);
    msg = (msg.empty() ? std::string("Win32 error") : msg) + " (" + std::to_string(error) + ")";
    if (error == ERROR_SHARING_VIOLATION)
        msg += "; file is locked by another process - close the game and try again";
    else if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        msg += "; file is missing - verify/repair the game files and try again";
    return msg;
}

namespace {

// One manual-reset event per thread for overlapped reads (ReadFile resets it when the
// operation starts; a thread has at most one read in flight).
struct ThreadEvent {
    HANDLE handle = nullptr;
    ~ThreadEvent() {
        if (handle)
            CloseHandle(handle);
    }
};

HANDLE ReadEvent() {
    thread_local ThreadEvent event;
    if (!event.handle) {
        event.handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event.handle)
            throw std::runtime_error("CreateEvent failed (" + DescribeWin32Error(GetLastError()) + ")");
    }
    return event.handle;
}

} // namespace

ReadOnlyFile::~ReadOnlyFile() { Close(); }

ReadOnlyFile::ReadOnlyFile(ReadOnlyFile&& other) noexcept
    : m_handle(std::exchange(other.m_handle, nullptr))
    , m_identity(std::exchange(other.m_identity, {})) {}

ReadOnlyFile& ReadOnlyFile::operator=(ReadOnlyFile&& other) noexcept {
    if (this != &other) {
        Close();
        m_handle = std::exchange(other.m_handle, nullptr);
        m_identity = std::exchange(other.m_identity, {});
    }
    return *this;
}

namespace {

// The file behind a handle, its size, its last-write time and whether it still has a name,
// from the handle itself (one call: about 2 us on the overlapped handle, two
// GetFileInformationByHandleEx calls cost more).
bool QueryIdentity(HANDLE h, FileIdentity& id, bool& named) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info))
        return false;
    auto join = [](DWORD high, DWORD low) { return (static_cast<uint64_t>(high) << 32) | low; };
    id.volume = info.dwVolumeSerialNumber;
    id.index = join(info.nFileIndexHigh, info.nFileIndexLow);
    id.size = static_cast<int64_t>(join(info.nFileSizeHigh, info.nFileSizeLow));
    id.lastWrite = static_cast<int64_t>(join(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime));
    named = info.nNumberOfLinks > 0;   // 0 once deleted or replaced (POSIX semantics: the name is free again)
    return true;
}

// The path of an open for the messages "<what>: <path> (<reason>)".
std::filesystem::path PathFor(const std::string& utf8Path, const char* what) {
    try {
        return Utf8Path(utf8Path);
    } catch (const std::exception& ex) {
        throw std::runtime_error(std::string(what) + ": " + utf8Path + " (" + ex.what() + ")");
    }
}

} // namespace

bool ReadOnlyFile::Unchanged() const {
    if (!m_handle)
        return false;
    FileIdentity now;
    bool named = false;
    return QueryIdentity(static_cast<HANDLE>(m_handle), now, named)
        && named && now.size == m_identity.size && now.lastWrite == m_identity.lastWrite;
}

ReadOnlyFile ReadOnlyFile::Open(const std::string& utf8Path, const char* what) {
    const std::filesystem::path wide = PathFor(utf8Path, what);
    ReadOnlyFile file;
    const HANDLE h = CreateFileW(wide.c_str(), GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
    if (h != INVALID_HANDLE_VALUE)
        file.m_handle = h;
    // The identity is taken before anything is read, so a change made after this point is
    // always seen by Unchanged().
    bool named = false;
    if (h == INVALID_HANDLE_VALUE || !QueryIdentity(h, file.m_identity, named)) {
        const DWORD error = GetLastError();
        throw std::runtime_error(std::string(what) + ": " + utf8Path + " (" + DescribeWin32Error(error) + ")");
    }
    return file;
}

size_t ReadOnlyFile::ReadAt(int64_t offset, void* buffer, size_t size) const {
    if (!m_handle)
        throw std::runtime_error("Read from a closed file");
    if (offset < 0)
        throw std::runtime_error("Read at a negative offset");
    auto* out = static_cast<uint8_t*>(buffer);
    size_t total = 0;
    while (total < size) {
        const DWORD want = static_cast<DWORD>((std::min)(size - total, static_cast<size_t>(1u << 30)));
        const int64_t at = offset + static_cast<int64_t>(total);
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(static_cast<uint64_t>(at) & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>(static_cast<uint64_t>(at) >> 32);
        ov.hEvent = ReadEvent();
        DWORD got = 0;
        BOOL ok = ReadFile(static_cast<HANDLE>(m_handle), out + total, want, nullptr, &ov);
        DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        if (ok || error == ERROR_IO_PENDING) {
            ok = GetOverlappedResult(static_cast<HANDLE>(m_handle), &ov, &got, TRUE);
            error = ok ? ERROR_SUCCESS : GetLastError();
        }
        if (!ok) {
            if (error == ERROR_HANDLE_EOF)
                break;
            throw std::runtime_error("Read error at offset " + std::to_string(at) + " ("
                                     + DescribeWin32Error(error) + ")");
        }
        if (got == 0)
            break;
        total += got;
    }
    return total;
}

void ReadOnlyFile::ReadExact(int64_t offset, void* buffer, size_t size, const std::string& what) const {
    if (ReadAt(offset, buffer, size) != size)
        throw std::runtime_error(what);
}

void ReadOnlyFile::Close() {
    if (m_handle) {
        CloseHandle(static_cast<HANDLE>(m_handle));
        m_handle = nullptr;
    }
    m_identity = {};
}

WritableFile::WritableFile(WritableFile&& other) noexcept
    : m_handle(std::exchange(other.m_handle, nullptr)), m_path(std::move(other.m_path)) {}

WritableFile& WritableFile::operator=(WritableFile&& other) noexcept {
    if (this != &other) {
        Close();
        m_handle = std::exchange(other.m_handle, nullptr);
        m_path = std::move(other.m_path);
    }
    return *this;
}

WritableFile WritableFile::Create(const std::string& utf8Path, const char* what) {
    const std::filesystem::path wide = PathFor(utf8Path, what);
    WritableFile file;
    file.m_path = utf8Path;
    const HANDLE h = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        throw std::runtime_error(std::string(what) + ": " + utf8Path + " (" + DescribeWriteError(utf8Path, GetLastError()) + ")");
    file.m_handle = h;
    return file;
}

WritableFile WritableFile::OpenExisting(const std::string& utf8Path, const char* what) {
    const std::filesystem::path wide = PathFor(utf8Path, what);
    WritableFile file;
    file.m_path = utf8Path;
    const HANDLE h = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        throw std::runtime_error(std::string(what) + ": " + utf8Path + " (" + DescribeWin32Error(GetLastError()) + ")");
    file.m_handle = h;
    return file;
}

void WritableFile::Fail(const std::string& what, unsigned long error) const {
    throw std::runtime_error(what + ": " + m_path + " (" + DescribeWriteError(m_path, error) + ")");
}

void WritableFile::WriteAt(int64_t offset, const void* data, size_t size) {
    const auto* from = static_cast<const uint8_t*>(data);
    size_t total = 0;
    while (total < size) {
        const DWORD want = static_cast<DWORD>((std::min)(size - total, static_cast<size_t>(1u << 30)));
        const uint64_t at = static_cast<uint64_t>(offset) + total;
        OVERLAPPED position{};
        position.Offset = static_cast<DWORD>(at & 0xFFFFFFFFull);
        position.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD written = 0;
        const BOOL ok = WriteFile(static_cast<HANDLE>(m_handle), from + total, want, &written, &position);
        if (!ok || written == 0)
            Fail("Failed to write " + std::to_string(size) + " bytes at offset " + std::to_string(offset),
                 ok ? ERROR_DISK_FULL : GetLastError());
        total += written;
    }
}

int64_t WritableFile::Size() const {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(static_cast<HANDLE>(m_handle), &size))
        Fail("Failed to read the size of a file", GetLastError());
    return size.QuadPart;
}

void WritableFile::Resize(int64_t size) {
    FILE_END_OF_FILE_INFO end{};
    end.EndOfFile.QuadPart = size;
    if (!SetFileInformationByHandle(static_cast<HANDLE>(m_handle), FileEndOfFileInfo, &end, sizeof(end)))
        Fail("Failed to resize a file", GetLastError());
}

void WritableFile::Flush() {
    if (!FlushFileBuffers(static_cast<HANDLE>(m_handle)))
        Fail("Failed to write a file to the drive", GetLastError());
}

void WritableFile::Close() {
    if (m_handle) {
        CloseHandle(static_cast<HANDLE>(m_handle));
        m_handle = nullptr;
    }
}

bool WritableFile::TryLockAgainstOtherWriters() {
    OVERLAPPED position{};
    position.OffsetHigh = 0x7FFFFFFF;
    return LockFileEx(static_cast<HANDLE>(m_handle), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                      0, 1, 0, &position) != 0;
}

FileIdentity WritableFile::Identity() const {
    FileIdentity id;
    bool named = false;
    if (!QueryIdentity(static_cast<HANDLE>(m_handle), id, named))
        Fail("Failed to identify a file", GetLastError());
    return id;
}

std::string WhyNotReplaceable(const std::string& utf8Path) {
    auto tryOpen = [wide = Utf8Path(utf8Path)](DWORD access) -> DWORD {
        const HANDLE h = CreateFileW(wide.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return GetLastError();
        CloseHandle(h);
        return ERROR_SUCCESS;
    };
    const DWORD error = tryOpen(GENERIC_READ | GENERIC_WRITE | DELETE);
    if (error == ERROR_SUCCESS)
        return {};
    if (error == ERROR_SHARING_VIOLATION && tryOpen(GENERIC_READ | GENERIC_WRITE) == ERROR_SUCCESS)
        return "another program keeps the file open and does not let it be replaced - close other archive tools, "
               "unload the archive in GGPK Explorer and try again";
    return DescribeWin32Error(error);
}

void ReplaceFileWith(const std::string& utf8Path, const std::string& utf8New) {
    const std::filesystem::path target = Utf8Path(utf8Path), source = Utf8Path(utf8New);
    constexpr int kAttempts = 30;          // a scanner that just saw the new file: up to 3 s
    constexpr DWORD kPauseMs = 100;
    auto targetMissing = [&target] {
        if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES)
            return false;
        const DWORD why = GetLastError();
        return why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND;
    };
    DWORD error = ERROR_SUCCESS;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        if (attempt > 0)
            Sleep(kPauseMs);
        // ReplaceFileW works while readers hold the old file open (they share delete) and
        // keeps its permissions.
        if (ReplaceFileW(target.c_str(), source.c_str(), nullptr,
                         REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr, nullptr))
            return;
        error = GetLastError();
        // For a drive that does not know ReplaceFileW, and to finish a ReplaceFileW that stopped
        // after it had removed the old file.
        if (MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return;
        const bool retry = error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION
            || error == ERROR_ACCESS_DENIED || error == ERROR_UNABLE_TO_REMOVE_REPLACED
            || error == ERROR_UNABLE_TO_MOVE_REPLACEMENT || error == ERROR_UNABLE_TO_MOVE_REPLACEMENT_2
            || error == ERROR_USER_MAPPED_FILE;
        if (!retry && !targetMissing())
            break;
    }
    if (targetMissing())   // the new file is the only one left: never delete it
        throw std::runtime_error("The new version of " + utf8Path + " is complete but could not take its name ("
                                 + DescribeWin32Error(error) + "). Rename " + utf8New + " to that name.");
    DeleteFileW(source.c_str());
    throw std::runtime_error("Failed to replace " + utf8Path + " (" + DescribeWin32Error(error)
                             + "). The old file is unchanged.");
}

std::string DescribeLastOpenError() {
    const int err = errno;
    const unsigned long oserr = _doserrno; // Win32 error captured by the CRT
    char buf[128]{};
    if (strerror_s(buf, sizeof(buf), err) != 0 || buf[0] == '\0')
        return "errno " + std::to_string(err);
    std::string msg = buf;
    if (oserr == 32ul) // ERROR_SHARING_VIOLATION
        msg += "; file is locked by another process - close the game and try again";
    else if (err == ENOENT)
        msg += "; file is missing - verify/repair the game files and try again";
    return msg;
}

namespace {

/// "<reason>; <free space on the target volume>": together they tell a full disk from a lock
/// (antivirus, the game) and a device error.
std::string WithFreeSpace(std::string reason, const std::string& path) {
    std::error_code ec;
    std::filesystem::space_info info{};
    try {
        info = std::filesystem::space(Utf8Path(path).parent_path(), ec);
    } catch (...) {
        ec = std::make_error_code(std::errc::invalid_argument);
    }
    if (!path.empty() && !ec) {
        if (!reason.empty()) reason += "; ";
        reason += std::to_string(static_cast<unsigned long long>(info.available) / (1024ull * 1024ull))
                + " MiB free on target drive";
    }
    return reason.empty() ? std::string("disk full or file locked?") : reason;
}

std::string DescribeWriteReason(unsigned long error) {
    std::string msg = "OS error " + std::to_string(error);
    switch (error) {
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:
            msg += " - the drive is full"; break;
        case ERROR_LOCK_VIOLATION:
            msg += " - the file is locked (antivirus may be scanning it; add the game folder to AV exclusions)"; break;
        case ERROR_SHARING_VIOLATION:
            msg += " - the file is in use (close the game and any antivirus scanning it)"; break;
        case ERROR_ACCESS_DENIED:
            msg += " - access denied (run as administrator or check game-folder permissions)"; break;
        default: break;
    }
    return msg;
}

} // namespace

std::string DescribeWriteError(const std::string& path) {
    // An fstream learns of an OS error only when its buffer goes to the disk; the CRT's last
    // _write then left the reason in errno/_doserrno.
    const int err = errno;
    const unsigned long oserr = _doserrno; // Win32 error captured by the CRT
    std::string reason;
    if (oserr != 0ul) {
        reason = DescribeWriteReason(oserr);
    } else if (err != 0) {
        char buf[128]{};
        if (strerror_s(buf, sizeof(buf), err) == 0 && buf[0] != '\0')
            reason = buf;
        else
            reason = "errno " + std::to_string(err);
    }
    return WithFreeSpace(std::move(reason), path);
}

std::string DescribeWriteError(const std::string& path, unsigned long error) {
    return WithFreeSpace(DescribeWriteReason(error), path);
}

namespace {

// BundleHeader::head_size counts the head from behind its first three integers.
constexpr int64_t kHeadSizeBase = 3 * sizeof(int32_t);

// Headers and chunk tables come from the disk and are untrusted (a truncated file, a stale
// custom bundle of an interrupted save): refused here, before they reach size arithmetic,
// where they turn into wild memmoves (crash_506).
void ValidateBundleHeader(const BundleHeader& h, const std::string& source) {
    const int64_t cs = h.chunk_size;
    const int64_t cc = h.chunk_count;
    const int64_t u  = h.uncompressed_size;
    const bool ok = cs > 0 && cs <= kMaxBundleChunkSize && cc >= 0 && u >= 0 &&
                    cc * cs >= u &&
                    (cc == 0 ? u == 0 : (cc - 1) * cs < u);
    if (!ok)
        throw std::runtime_error("Corrupt bundle header in " + source
            + " (uncompressed_size=" + std::to_string(h.uncompressed_size)
            + ", chunk_count=" + std::to_string(h.chunk_count)
            + ", chunk_size=" + std::to_string(h.chunk_size) + ")");
}

/// The chunk size table must lie inside the storage before it sizes any buffer
/// (a corrupt count would otherwise allocate up to 8 GB).
void ValidateTableFits(const BundleHeader& h, int64_t storageSize, const std::string& what) {
    const int64_t tableEnd = static_cast<int64_t>(sizeof(BundleHeader))
                           + static_cast<int64_t>(h.chunk_count) * static_cast<int64_t>(sizeof(int32_t));
    if (storageSize >= 0 && tableEnd > storageSize)
        throw std::runtime_error(what);
}

} // namespace

size_t BundleBytesSize(const uint8_t* data, size_t size) {
    BundleHeader h;
    if (size < sizeof(BundleHeader))
        throw std::runtime_error("Bundle data too small for header");
    std::memcpy(&h, data, sizeof(BundleHeader));
    ValidateBundleHeader(h, "bundle data");
    const int64_t exact = kHeadSizeBase + h.head_size + h.compressed_size;
    if (h.head_size < 0 || h.compressed_size < 0 || exact < static_cast<int64_t>(sizeof(BundleHeader))
        || exact > static_cast<int64_t>(size))
        throw std::runtime_error("Truncated bundle: " + std::to_string(size) + " bytes of " + std::to_string(exact));
    return static_cast<size_t>(exact);
}

// The complete next version of a bundle file lies beside it under its name with this ending
// until it takes the file's place (Save). A program killed meanwhile leaves it there.
constexpr const char* kNewVersion = ".new";

void CreateBundleFile(const std::string& fullPath) {
    std::filesystem::create_directories(Utf8Path(fullPath).parent_path());
    // On disk at once: from its creation the file is a valid empty bundle, never 0 bytes. A
    // record may name it with nothing else ever written into it (a zero-size
    // FileRecord::Write leaves the write buffer empty, so Save never rewrites it) and is
    // read from it before and after Save.
    WritableFile file = WritableFile::Create(fullPath, "Failed to create bundle");
    const BundleHeader empty{};
    file.WriteAt(0, &empty, sizeof(empty));
    file.Flush();
}

bool DeleteBundleFile(const std::string& fullPath) {
    std::error_code ec;
    std::filesystem::path path;
    try {
        path = Utf8Path(fullPath);
        std::filesystem::remove(Utf8Path(fullPath + kNewVersion), ec);
    } catch (...) {
        return false;
    }
    if (!std::filesystem::remove(path, ec) || ec)
        return false;
    const auto folder = path.parent_path();
    if (std::filesystem::is_empty(folder, ec) && !ec)
        std::filesystem::remove(folder, ec);
    return true;
}

Bundle::Bundle(const std::string& filePath, BundleRecord* record, OpenMode mode)
    : m_record(record)
    , m_filePath(filePath) {
    // A running game (or antivirus) holds bundle files with deny-write sharing, and a
    // read-only attribute refuses writes too. Reading needs no write access: only Save does.
    if (mode == OpenMode::ReadWrite)
        m_readOnlyReason = WhyNotReplaceable(filePath);
    m_readOnly = mode == OpenMode::ReadOnly || !m_readOnlyReason.empty();
    m_readFile = ReadOnlyFile::Open(filePath, "Failed to open bundle file");
    m_identity = m_readFile.Identity();
    LoadHeaderAndTable(m_readFile.Size(), filePath);
}

Bundle::Bundle(std::vector<uint8_t> data, BundleRecord* record)
    : m_record(record)
    , m_memoryData(std::move(data))
    , m_isMemoryBased(true) {
    if (m_memoryData.size() < sizeof(BundleHeader))
        throw std::runtime_error("Bundle data too small for header");

    std::memcpy(&m_header, m_memoryData.data(), sizeof(BundleHeader));

    ValidateBundleHeader(m_header, "memory bundle");
    ValidateTableFits(m_header, static_cast<int64_t>(m_memoryData.size()),
                      "Bundle data too small for chunk size table");

    if (record)
        record->SetUncompressedSize(m_header.uncompressed_size);

    m_compressedChunkSizes.resize(static_cast<size_t>(m_header.chunk_count));
    if (m_header.chunk_count > 0) {
        const size_t tableBytes = static_cast<size_t>(m_header.chunk_count) * sizeof(int32_t);
        std::memcpy(m_compressedChunkSizes.data(),
                     m_memoryData.data() + sizeof(BundleHeader),
                     tableBytes);
    }
    BuildChunkOffsets();
}

Bundle::Bundle(const GGPKFile& parent, int64_t baseOffset, int64_t totalSize, BundleRecord* record)
    : m_record(record)
    , m_parent(&parent)
    , m_parentBaseOffset(baseOffset)
    , m_subSize(totalSize < 0 ? 0 : totalSize)
    , m_isSubStream(true) {
    m_readOnly = true;
    if (m_subSize < static_cast<int64_t>(sizeof(BundleHeader)))
        throw std::runtime_error("Truncated bundle header in GGPK sub-stream");
    LoadHeaderAndTable(m_subSize, "GGPK sub-stream");
}

void Bundle::LoadHeaderAndTable(int64_t storageSize, const std::string& source) {
    const bool sub = m_isSubStream;
    try {
        ReadRaw(0, &m_header, sizeof(BundleHeader));
    } catch (const std::exception&) {
        throw std::runtime_error(sub ? std::string("Truncated bundle header in GGPK sub-stream")
                                     : "Failed to read bundle header from: " + source);
    }
    ValidateBundleHeader(m_header, source);
    const std::string truncated = sub ? std::string("Truncated bundle (chunk size table) in GGPK sub-stream")
                                      : "Truncated bundle (chunk size table): " + source;
    ValidateTableFits(m_header, storageSize, truncated);

    if (m_record)
        m_record->SetUncompressedSize(m_header.uncompressed_size);

    m_compressedChunkSizes.resize(static_cast<size_t>(m_header.chunk_count));
    if (m_header.chunk_count > 0) {
        try {
            ReadRaw(sizeof(BundleHeader), m_compressedChunkSizes.data(),
                    static_cast<size_t>(m_header.chunk_count) * sizeof(int32_t));
        } catch (const std::exception&) {
            throw std::runtime_error(truncated);
        }
    }
    BuildChunkOffsets();
}

void Bundle::BuildChunkOffsets() {
    // int64: the table is untrusted and not checked here; DecodeChunks refuses a bad entry.
    const size_t count = m_compressedChunkSizes.size();
    m_chunkOffsets.resize(count + 1);
    int64_t offset = kHeadSizeBase + static_cast<int64_t>(m_header.head_size);
    for (size_t i = 0; i < count; ++i) {
        m_chunkOffsets[i] = offset;
        offset += m_compressedChunkSizes[i];
    }
    m_chunkOffsets[count] = offset;
}

void Bundle::ReleaseStorage() {
    m_readFile.Close();
    (void)TakeMemoryData();
}

std::vector<uint8_t> Bundle::TakeMemoryData() {
    return std::exchange(m_memoryData, {});
}

bool Bundle::IsCurrentOnDisk() const {
    const Bundle now(m_filePath, nullptr, OpenMode::ReadOnly);
    return (m_identity == FileIdentity{} || now.m_identity == m_identity)
        && std::memcmp(&now.m_header, &m_header, sizeof(BundleHeader)) == 0
        && now.m_compressedChunkSizes == m_compressedChunkSizes;
}

void Bundle::ReadRaw(int64_t offset, void* buffer, size_t size) {
    if (offset < 0)
        throw std::runtime_error("Read at a negative offset in bundle "
                                 + (m_filePath.empty() ? std::string("<memory>") : m_filePath));
    if (m_isMemoryBased) {
        if (static_cast<uint64_t>(offset) + size > m_memoryData.size())
            throw std::runtime_error("Read past end of memory bundle");
        std::memcpy(buffer, m_memoryData.data() + offset, size);
    } else if (m_isSubStream) {
        // Never outside this bundle's region of Content.ggpk (a corrupt table must not
        // read the neighbouring records).
        if (offset + static_cast<int64_t>(size) > m_subSize)
            throw std::runtime_error("Read past the end of the bundle in GGPK sub-stream");
        m_parent->ReadExact(m_parentBaseOffset + offset, buffer, size, "Failed to read from GGPK sub-stream");
    } else {
        if (!m_readFile.IsOpen())
            throw std::runtime_error("Bundle storage is closed: " + m_filePath);
        m_readFile.ReadExact(offset, buffer, size, "Failed to read from bundle file");
    }
}

namespace {

constexpr size_t kCompressedPad = 64;                         // slack after compressed bytes
constexpr int64_t kWindowCompressedBytes = 16ll * 1024 * 1024; // one compressed read at most
constexpr size_t kThreadBufferCap = 2u * 1024 * 1024;          // per-thread buffers kept up to this
constexpr int32_t kParallelMinChunks = 8;                      // parallel decode from 2 MiB (256 KiB chunks)
constexpr unsigned kMaxDecodeThreads = 8;
constexpr int32_t kParallelSaveMinChunks = 4;
constexpr unsigned kMaxSaveThreads = 8;

/// Buffers reused by every read on a thread (no allocation or zero-fill per small read).
struct ThreadBuffers {
    std::vector<uint8_t> compressed;
    std::vector<uint8_t> bounce;
};

ThreadBuffers& LocalBuffers() {
    thread_local ThreadBuffers buffers;
    return buffers;
}

/// A scratch area of `size` bytes: the thread's own buffer when small, else `spill`.
uint8_t* Scratch(std::vector<uint8_t>& threadBuffer, std::vector<uint8_t>& spill, size_t size) {
    std::vector<uint8_t>& target = size <= kThreadBufferCap ? threadBuffer : spill;
    if (target.size() < size)
        target.resize(size);
    return target.data();
}

/// Bounds of a read, in int64 (offset + length must not wrap around int32).
void CheckReadRange(int32_t offset, int32_t length, int32_t size) {
    if (offset < 0 || length < 0 || static_cast<int64_t>(offset) + length > static_cast<int64_t>(size))
        throw std::out_of_range("Read range out of bounds");
}

void InitDecoder(const BundleHeader& h) {
    Oodle::Settings settings;
    settings.chunkSize = h.chunk_size;
    settings.compressor = static_cast<Oodle::Compressor>(h.compressor);
    settings.enableCompressing = false;
    Oodle::Initialize(settings);
}

unsigned DecodeThreads(int32_t chunks) {
    const unsigned hw = std::thread::hardware_concurrency();
    unsigned n = hw == 0 ? 2u : hw;
    n = (std::min)(n, kMaxDecodeThreads);
    n = (std::min)(n, static_cast<unsigned>((chunks + 1) / 2));
    return n < 1 ? 1u : n;
}

unsigned SaveThreads(int32_t chunks) {
    const unsigned hw = std::thread::hardware_concurrency();
    unsigned n = hw == 0 ? 2u : hw;
    n = (std::min)(n, kMaxSaveThreads);
    n = (std::min)(n, static_cast<unsigned>(chunks));
    return n < 1 ? 1u : n;
}

/// Runs fn(k) for k in [0, count) on up to `threads` threads (the caller included).
/// Every thread runs `init` first. The exception of the lowest failing k is rethrown.
template <class Init, class Fn>
void ParallelFor(int32_t count, unsigned threads, Init&& init, Fn&& fn) {
    std::atomic<int32_t> next{0};
    std::atomic<bool> stop{false};
    std::mutex failMutex;
    int32_t failIndex = count;
    std::exception_ptr failure;
    auto body = [&]() {
        try {
            init();
        } catch (...) {
            std::lock_guard<std::mutex> lock(failMutex);
            if (!failure) { failure = std::current_exception(); failIndex = -1; }
            stop = true;
            return;
        }
        for (;;) {
            if (stop.load(std::memory_order_relaxed))
                return;
            const int32_t k = next.fetch_add(1);
            if (k >= count)
                return;
            try {
                fn(k);
            } catch (...) {
                std::lock_guard<std::mutex> lock(failMutex);
                if (k < failIndex) { failIndex = k; failure = std::current_exception(); }
                stop = true;
            }
        }
    };
    std::vector<std::thread> pool;
    pool.reserve(threads > 0 ? threads - 1 : 0);
    try {
        for (unsigned t = 1; t < threads; ++t)
            pool.emplace_back(body);
    } catch (...) {
        // Could not start more threads: the caller still does all the work.
    }
    body();
    for (auto& th : pool)
        th.join();
    if (failure)
        std::rethrow_exception(failure);
}

} // namespace

void Bundle::DecodeChunks(int32_t first, int32_t end, uint8_t* out, bool allowParallel) {
    if (first < 0 || end > m_header.chunk_count || first > end)
        throw std::out_of_range("Chunk range out of bounds");
    if (first == end)
        return;

    Host::SetCrashStep("ggpk:oodle_decompress");
    InitDecoder(m_header);

    // The chunk size table is untrusted: a negative or oversized entry must not reach the
    // buffer sizes and pointers of the windows below.
    const int32_t compressedBufferSize = Oodle::GetCompressedBufferSize();
    for (int32_t i = first; i < end; ++i) {
        const int32_t compSize = m_compressedChunkSizes[static_cast<size_t>(i)];
        if (compSize < 0 || compSize > compressedBufferSize)
            throw std::runtime_error("Corrupt bundle: chunk " + std::to_string(i)
                + " compressed size " + std::to_string(compSize)
                + " exceeds buffer size " + std::to_string(compressedBufferSize));
    }

    const int64_t stride = m_header.chunk_size;
    std::vector<uint8_t> spill;
    int32_t i = first;
    while (i < end) {
        // A window of consecutive chunks: one contiguous read of their compressed bytes.
        int32_t j = i;
        int64_t bytes = 0;
        while (j < end && (j == i || bytes + m_compressedChunkSizes[static_cast<size_t>(j)] <= kWindowCompressedBytes)) {
            bytes += m_compressedChunkSizes[static_cast<size_t>(j)];
            ++j;
        }
        uint8_t* compressed = Scratch(LocalBuffers().compressed, spill, static_cast<size_t>(bytes) + kCompressedPad);
        ReadRaw(GetChunkDataOffset(i), compressed, static_cast<size_t>(bytes));

        const int32_t windowFirst = i;
        auto decodeOne = [&](int32_t k) {
            const int32_t chunk = windowFirst + k;
            const int64_t src = GetChunkDataOffset(chunk) - GetChunkDataOffset(windowFirst);
            const int32_t expectedSize = GetChunkDecodedSize(chunk);
            uint8_t* dest = out + static_cast<int64_t>(chunk - first) * stride;
            const auto result = Oodle::Decompress(compressed + src,
                m_compressedChunkSizes[static_cast<size_t>(chunk)], dest, expectedSize);
            if (result != expectedSize)
                throw std::runtime_error("Failed to decompress chunk " + std::to_string(chunk));
        };
        const int32_t count = j - i;
        if (allowParallel && count >= kParallelMinChunks) {
            const BundleHeader header = m_header;
            ParallelFor(count, DecodeThreads(count), [&header] { InitDecoder(header); }, decodeOne);
        } else {
            for (int32_t k = 0; k < count; ++k)
                decodeOne(k);
        }
        i = j;
    }
}

void Bundle::ReadInto(int32_t offset, int32_t length, uint8_t* out, bool allowParallel) {
    CheckReadRange(offset, length, m_header.uncompressed_size);
    if (length == 0)
        return;

    const int64_t cs = m_header.chunk_size;
    const int64_t begin = offset;
    const int64_t end = static_cast<int64_t>(offset) + length;
    const int32_t c0 = static_cast<int32_t>(begin / cs);
    const int32_t c1 = static_cast<int32_t>((end - 1) / cs) + 1;
    auto chunkStart = [&](int32_t c) { return static_cast<int64_t>(c) * cs; };
    auto chunkEnd = [&](int32_t c) {
        return (std::min)(static_cast<int64_t>(c + 1) * cs, static_cast<int64_t>(m_header.uncompressed_size));
    };
    // Chunks wholly inside the range decode straight into `out`.
    const int32_t f0 = chunkStart(c0) == begin ? c0 : c0 + 1;
    const int32_t f1 = chunkEnd(c1 - 1) == end ? c1 : c1 - 1;

    std::vector<uint8_t> spill;
    if (f0 >= f1) {
        // Only partial chunks (one, or two straddled): one read, one copy.
        const size_t span = static_cast<size_t>(chunkEnd(c1 - 1) - chunkStart(c0));
        uint8_t* bounce = Scratch(LocalBuffers().bounce, spill, span);
        DecodeChunks(c0, c1, bounce, false);
        std::memcpy(out, bounce + (begin - chunkStart(c0)), static_cast<size_t>(length));
        return;
    }
    if (c0 < f0) {
        uint8_t* bounce = Scratch(LocalBuffers().bounce, spill, static_cast<size_t>(cs));
        DecodeChunks(c0, c0 + 1, bounce, false);
        std::memcpy(out, bounce + (begin - chunkStart(c0)), static_cast<size_t>(chunkEnd(c0) - begin));
    }
    DecodeChunks(f0, f1, out + (chunkStart(f0) - begin), allowParallel);
    if (f1 < c1) {
        uint8_t* bounce = Scratch(LocalBuffers().bounce, spill, static_cast<size_t>(cs));
        DecodeChunks(c1 - 1, c1, bounce, false);
        std::memcpy(out + (chunkStart(c1 - 1) - begin), bounce, static_cast<size_t>(end - chunkStart(c1 - 1)));
    }
}

std::vector<uint8_t> Bundle::ReadAll() {
    if (m_header.uncompressed_size == 0)
        return {};

    std::vector<uint8_t> result(static_cast<size_t>(m_header.uncompressed_size));
    DecodeChunks(0, m_header.chunk_count, result.data(), true);
    return result;
}

std::vector<uint8_t> Bundle::Read(int32_t offset, int32_t length) {
    if (length == 0)
        return {};
    CheckReadRange(offset, length, m_header.uncompressed_size);

    const int64_t cs = m_header.chunk_size;
    const int32_t c0 = static_cast<int32_t>(offset / cs);
    const int32_t c1 = static_cast<int32_t>((static_cast<int64_t>(offset) + length - 1) / cs) + 1;
    if (c1 - c0 <= 2) {
        // Small read: decode into the thread's buffer and copy the range out once (no
        // zero-filled result).
        const int64_t spanEnd = (std::min)(static_cast<int64_t>(c1) * cs, static_cast<int64_t>(m_header.uncompressed_size));
        const size_t span = static_cast<size_t>(spanEnd - static_cast<int64_t>(c0) * cs);
        std::vector<uint8_t> spill;
        uint8_t* bounce = Scratch(LocalBuffers().bounce, spill, span);
        DecodeChunks(c0, c1, bounce, false);
        const uint8_t* from = bounce + (offset - static_cast<int64_t>(c0) * cs);
        return std::vector<uint8_t>(from, from + length);
    }
    std::vector<uint8_t> result(static_cast<size_t>(length));
    ReadInto(offset, length, result.data(), true);
    return result;
}

BundleHeader Bundle::CompressChunks(const uint8_t* content, int32_t contentSize, Oodle::CompressionLevel level,
                                    std::vector<int32_t>& sizes,
                                    const std::function<void(int64_t, const uint8_t*, size_t)>& write) const {
    BundleHeader header = m_header;
    Oodle::Settings settings;
    settings.chunkSize = header.chunk_size;
    settings.compressor = static_cast<Oodle::Compressor>(header.compressor);
    settings.compressionLevel = level;
    settings.enableCompressing = true;
    Oodle::Initialize(settings);

    header.uncompressed_size = contentSize;
    header.uncompressed_size_long = contentSize;
    header.chunk_count = contentSize / header.chunk_size;
    if (contentSize > header.chunk_count * header.chunk_size)
        ++header.chunk_count;
    header.head_size = header.chunk_count * sizeof(int32_t) + (sizeof(BundleHeader) - sizeof(int32_t) * 3);
    header.compressed_size = 0;

    int64_t writeOffset = kHeadSizeBase + static_cast<int64_t>(header.head_size);
    sizes.assign(static_cast<size_t>(header.chunk_count), 0);

    const int32_t compBufSize = Oodle::GetCompressedBufferSize();
    const int32_t count = header.chunk_count;
    const int32_t lastChunk = count - 1;

    // Chunks are independent: compress a window of them in parallel (Oodle state is per
    // thread), then validate and write them strictly in order. The bytes, their offsets and
    // the failure point equal those of a serial loop (Oodle is deterministic; gate:
    // tools/ggpk_bundle_test save_layout).
    const unsigned threads = count >= kParallelSaveMinChunks ? SaveThreads(count) : 1u;
    const int32_t window = static_cast<int32_t>(threads) * 4;
    std::vector<std::vector<uint8_t>> slots(static_cast<size_t>((std::min)(window, (std::max)(count, 1))));
    for (auto& slot : slots)
        slot.resize(static_cast<size_t>(compBufSize));
    std::vector<int32_t> results(slots.size());

    for (int32_t base = 0; base < count; base += window) {
        const int32_t n = (std::min)(window, count - base);
        auto compressOne = [&](int32_t k) {
            const int32_t i = base + k;
            const int32_t chunkInputSize = (i == lastChunk) ? header.GetLastChunkSize() : header.chunk_size;
            results[static_cast<size_t>(k)] = Oodle::Compress(
                content + static_cast<int64_t>(i) * header.chunk_size, chunkInputSize,
                slots[static_cast<size_t>(k)].data());
        };
        if (threads > 1 && n > 1)
            ParallelFor(n, (std::min)(threads, static_cast<unsigned>(n)), [&settings] { Oodle::Initialize(settings); }, compressOne);
        else
            for (int32_t k = 0; k < n; ++k)
                compressOne(k);

        for (int32_t k = 0; k < n; ++k) {
            const int32_t i = base + k;
            const int32_t compSize = results[static_cast<size_t>(k)];
            // Oodle returns the compressed size, or <= 0 on failure.
            if (compSize <= 0 || compSize > compBufSize)
                throw std::runtime_error("Oodle compression failed for chunk "
                    + std::to_string(i) + " (returned " + std::to_string(compSize)
                    + ", buffer size " + std::to_string(compBufSize) + ")");

            sizes[static_cast<size_t>(i)] = compSize;
            header.compressed_size += compSize;
            write(writeOffset, slots[static_cast<size_t>(k)].data(), static_cast<size_t>(compSize));
            writeOffset += compSize;
        }
    }

    header.compressed_size_long = header.compressed_size;
    return header;
}

void Bundle::Save(const uint8_t* newContent, int32_t contentSize, Oodle::CompressionLevel level) {
    // Refuse before compressing anything: these bundles can never be written.
    if (m_isSubStream)
        throw std::runtime_error("Bundle is a read-only GGPK sub-stream and cannot be written "
            "(its on-disk custom bundle file is missing, so it resolved from inside Content.ggpk)");
    if (m_readOnly)
        throw std::runtime_error("Bundle is read-only (file was locked when opened): " + m_filePath);

    // The new bundle is built beside the old one: the storage and this object change only
    // when it is complete.
    BundleHeader header;
    std::vector<int32_t> sizes;
    auto headBytes = [&] {
        std::vector<uint8_t> head(sizeof(BundleHeader) + sizes.size() * sizeof(int32_t));
        std::memcpy(head.data(), &header, sizeof(BundleHeader));
        if (!sizes.empty())
            std::memcpy(head.data() + sizeof(BundleHeader), sizes.data(), sizes.size() * sizeof(int32_t));
        return head;
    };
    if (m_isMemoryBased) {
        std::vector<uint8_t> image;
        image.reserve(static_cast<size_t>(contentSize));
        header = CompressChunks(newContent, contentSize, level, sizes, [&](int64_t offset, const uint8_t* bytes, size_t size) {
            if (image.empty())
                image.resize(static_cast<size_t>(offset));   // room for the head
            image.insert(image.end(), bytes, bytes + size);
        });
        const std::vector<uint8_t> head = headBytes();
        if (image.empty())
            image.resize(head.size());
        std::memcpy(image.data(), head.data(), head.size());
        m_memoryData = std::move(image);
    } else {
        const std::string newPath = m_filePath + kNewVersion;
        WritableFile file = WritableFile::Create(newPath, "Failed to create the new version of a bundle file");
        Host::SetCrashStep("ggpk:save_write");
        try {
            header = CompressChunks(newContent, contentSize, level, sizes, [&](int64_t offset, const uint8_t* bytes, size_t size) {
                file.WriteAt(offset, bytes, size);
            });
            const std::vector<uint8_t> head = headBytes();
            file.WriteAt(0, head.data(), head.size());
            file.Flush();
            file.Close();
            Host::SetCrashStep("ggpk:save_replace");
            // Another program may have saved the file while this one was compressing.
            if (!IsCurrentOnDisk())
                throw std::runtime_error("Another program changed " + m_filePath + " since it was opened. Nothing was "
                                         "written to it.");
        } catch (...) {
            file.Close();
            DeleteFileW(Utf8Path(newPath).c_str());
            throw;
        }
        ReplaceFileWith(m_filePath, newPath);

        const bool keepOpen = m_readFile.IsOpen();
        m_readFile.Close();
        m_identity = {};
        try {
            ReadOnlyFile saved = ReadOnlyFile::Open(m_filePath);
            m_identity = saved.Identity();
            if (keepOpen)
                m_readFile = std::move(saved);
        } catch (const std::exception& ex) {
            // The save itself is done: only later reads of this object are refused.
            Host::LogWarn("[GGPK] Saved, but not opened again: " + std::string(ex.what()));
        }
    }
    m_header = header;
    m_compressedChunkSizes = std::move(sizes);
    BuildChunkOffsets();

    if (m_record)
        m_record->SetUncompressedSize(m_header.uncompressed_size);
}

} // namespace GGPK
