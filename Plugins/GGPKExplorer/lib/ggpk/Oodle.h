#pragma once
#include <atomic>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace GGPK {

/// oo2core.dll, loaded at run time. Settings and scratch memory belong to the calling thread:
/// every thread calls Initialize before it uses the other methods.
class Oodle {
public:
    enum class Compressor : int32_t {
        Invalid = -1,
        None = 3,
        Kraken = 8,
        Mermaid = 9,
        Selkie = 11,
        Hydra = 12,
        Leviathan = 13
    };

    enum class CompressionLevel : int32_t {
        None = 0,
        SuperFast = 1,
        VeryFast = 2,
        Fast = 3,
        Normal = 4,
        Optimal1 = 5,
        Optimal2 = 6,
        Optimal3 = 7,
        Optimal4 = 8,
        Optimal5 = 9,
        HyperFast1 = -1,
        HyperFast2 = -2,
        HyperFast3 = -3,
        HyperFast4 = -4
    };

    struct Settings {
        int32_t chunkSize = 256 * 1024;
        Compressor compressor = Compressor::Leviathan;
        CompressionLevel compressionLevel = CompressionLevel::Normal;
        bool enableCompressing = true;
    };

    /// Comes before everything else; does nothing when the DLL is loaded. Thread-safe.
    static void LoadDll(const std::wstring& dllPath);

    /// Sets the calling thread's settings. Again whenever they change; cheap when they do not.
    static void Initialize(const Settings& settings);

    /// Returns the compressed size, <= 0 on failure. `output` holds GetCompressedBufferSize() bytes.
    static int32_t Compress(const uint8_t* input, intptr_t inputSize, uint8_t* output);

    /// Returns the decompressed size; anything but `outputSize` is a failure.
    static intptr_t Decompress(const uint8_t* input, intptr_t inputSize, uint8_t* output, intptr_t outputSize);

    /// For one chunk of the calling thread's settings.
    static int32_t GetCompressedBufferSize();

    static bool IsLoaded();

private:
    // The exports of oo2core.
    using OodleLZ_CompressFn = intptr_t(__stdcall*)(
        int32_t compressor, const uint8_t* buffer, intptr_t bufferSize,
        uint8_t* output, int32_t level,
        void* pOptions, void* dictBase, void* lrm,
        void* scratchMem, intptr_t scratchSize);

    using OodleLZ_DecompressFn = intptr_t(__stdcall*)(
        const uint8_t* buffer, intptr_t bufferSize,
        uint8_t* output, intptr_t outputSize,
        int32_t fuzzSafe, int32_t checkCRC, int32_t verbosity,
        uint8_t* dictBase, intptr_t dictSize,
        void* fpCallback, void* callbackUserData,
        void* decoderMem, intptr_t decoderMemSize, int32_t threadPhase);

    using OodleLZ_GetCompressedBufferSizeNeededFn = intptr_t(__stdcall*)(
        int32_t compressor, intptr_t bufferSize);

    using OodleLZ_GetCompressScratchMemBoundFn = intptr_t(__stdcall*)(
        int32_t compressor, int32_t level, intptr_t bufferSize, void* pOptions);

    using OodleLZDecoder_MemorySizeNeededFn = int32_t(__stdcall*)(
        int32_t compressor, intptr_t outputSize);

    static std::atomic<void*> s_dllHandle;   // set last: the pointers below are valid once it is
    static OodleLZ_CompressFn s_compress;
    static OodleLZ_DecompressFn s_decompress;
    static OodleLZ_GetCompressedBufferSizeNeededFn s_getCompressedBufferSizeNeeded;
    static OodleLZ_GetCompressScratchMemBoundFn s_getCompressScratchMemBound;
    static OodleLZDecoder_MemorySizeNeededFn s_decoderMemorySizeNeeded;

    struct ThreadState {
        Settings settings{};
        std::vector<uint8_t> scratchMemory;
        bool initialized = false;
    };
    static thread_local ThreadState t_state;
};

} // namespace GGPK
