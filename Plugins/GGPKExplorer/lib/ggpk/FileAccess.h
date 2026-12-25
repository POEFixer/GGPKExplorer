#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace GGPK {

/// How the library opens game files.
///  - ReadWrite (default): read-only when write access is refused (the running game, a
///    read-only attribute). Writes then fail with a clear error; reads work.
///  - ReadOnly: never asks for write access. Index / BundledGGPK opened this way refuse
///    FileRecord::Write and Save with a clear error.
enum class OpenMode { ReadWrite, ReadOnly };

/// Every path that crosses the library API is a UTF-8 narrow string. These convert it with
/// CP_UTF8 (never the ANSI code page). Utf8Path throws std::runtime_error on invalid UTF-8.
std::filesystem::path Utf8Path(const std::string& utf8);
std::string PathToUtf8(const std::filesystem::path& path);

/// Human-readable reason for a Win32 error code (with the library's hints for a sharing
/// violation and a missing file).
std::string DescribeWin32Error(unsigned long error);

/// Which file a handle reads, and its state: two equal ones are the same file, unchanged.
struct FileIdentity {
    uint32_t volume = 0;
    uint64_t index = 0;       // the file's number on its volume (a replaced file gets another)
    int64_t size = 0;
    int64_t lastWrite = 0;    // FILETIME ticks

    bool SameFile(const FileIdentity& other) const { return volume == other.volume && index == other.index; }
    bool operator==(const FileIdentity& other) const {
        return SameFile(other) && size == other.size && lastWrite == other.lastWrite;
    }
};

/// A file opened for reading only: GENERIC_READ with FILE_SHARE_READ | FILE_SHARE_WRITE |
/// FILE_SHARE_DELETE, so it never blocks the game or its patcher (which may write, rename or
/// delete the file while it is open). Reads are positional (OVERLAPPED offsets on an
/// overlapped handle with a per-thread event): no seek state, safe from any number of threads.
class ReadOnlyFile {
public:
    ReadOnlyFile() = default;
    ~ReadOnlyFile();
    ReadOnlyFile(ReadOnlyFile&& other) noexcept;
    ReadOnlyFile& operator=(ReadOnlyFile&& other) noexcept;
    ReadOnlyFile(const ReadOnlyFile&) = delete;
    ReadOnlyFile& operator=(const ReadOnlyFile&) = delete;

    /// Opens `utf8Path`; throws std::runtime_error("<what>: <path> (<reason>)") on failure.
    static ReadOnlyFile Open(const std::string& utf8Path, const char* what = "Failed to open file");

    bool IsOpen() const { return m_handle != nullptr; }
    /// The file and its size and last-write time when it was opened.
    const FileIdentity& Identity() const { return m_identity; }
    int64_t Size() const { return m_identity.size; }

    /// True while the file this handle reads still has the size and last-write time it had
    /// when it was opened and still has a name (not deleted). One GetFileInformationByHandle
    /// on the handle (about 2 us); false when it fails or the file is closed.
    bool Unchanged() const;

    /// Reads up to `size` bytes at `offset`; returns the count (short only at the end of the
    /// file). Throws std::runtime_error on an I/O error.
    size_t ReadAt(int64_t offset, void* buffer, size_t size) const;

    /// Reads exactly `size` bytes or throws std::runtime_error(what).
    void ReadExact(int64_t offset, void* buffer, size_t size, const std::string& what) const;

    void Close();

private:
    void* m_handle = nullptr;   // HANDLE; nullptr when closed
    FileIdentity m_identity;
};

/// A file opened for writing through a Win32 handle, for one operation. Every write is
/// positional and its result and byte count are checked when it is made: nothing waits in a
/// buffer of this process, so a refused write is never found out later or lost. Writes to a
/// failed file may be tried again (no error state).
class WritableFile {
public:
    WritableFile() = default;
    ~WritableFile() { Close(); }
    WritableFile(WritableFile&& other) noexcept;
    WritableFile& operator=(WritableFile&& other) noexcept;
    WritableFile(const WritableFile&) = delete;
    WritableFile& operator=(const WritableFile&) = delete;

    /// A new, empty file (an existing one is emptied); others may only read it meanwhile.
    /// Create and OpenExisting throw std::runtime_error("<what>: <path> (<reason>)") on failure.
    static WritableFile Create(const std::string& utf8Path, const char* what);
    /// An existing file, shared with the readers and writers it already has.
    static WritableFile OpenExisting(const std::string& utf8Path, const char* what);

    /// Throws std::runtime_error with the OS reason and the free space of the drive.
    void WriteAt(int64_t offset, const void* data, size_t size);
    int64_t Size() const;
    void Resize(int64_t size);
    /// Everything written so far is on the disk, not in a cache, when it returns.
    void Flush();
    void Close();
    /// False when another program holds the lock: two writers of this library never change
    /// one file at the same time (they lock one byte far behind its end until they close it).
    bool TryLockAgainstOtherWriters();
    FileIdentity Identity() const;

private:
    [[noreturn]] void Fail(const std::string& what, unsigned long error) const;

    void* m_handle = nullptr;   // HANDLE; nullptr when closed
    std::string m_path;
};

/// Whether `utf8Path` can be replaced by a new version (opened for reading, writing and
/// deleting, and closed again at once). "" when it can, else the reason.
std::string WhyNotReplaceable(const std::string& utf8Path);

/// Puts the complete file `utf8New` in the place of `utf8Path` in one step: a program that
/// ends or a power cut leaves the old or the new file under that name, never a mixture.
/// Readers of the old file (ReadOnlyFile) keep reading the old one. Retries for a moment when
/// a scanner holds either file. On an exception the old file is untouched and `utf8New` is
/// deleted, but for the one failure that leaves only the new file (the text names it).
void ReplaceFileWith(const std::string& utf8Path, const std::string& utf8New);

} // namespace GGPK
