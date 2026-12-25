// The .vcxproj turns every warning off for this file: miniaudio.h and stb_vorbis.c raise many at /W4.

#pragma warning(push, 0)

// miniaudio decodes Ogg Vorbis only when it finds stb_vorbis declared before it.
#define STB_VORBIS_HEADER_ONLY
#include "../lib/stb_vorbis.c"

// Only the decoder and the playback device are used. .flac is no audio type here (FileTypeDetector).
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_FLAC
#define MINIAUDIO_IMPLEMENTATION
#include "../lib/miniaudio.h"

#undef STB_VORBIS_HEADER_ONLY
#include "../lib/stb_vorbis.c"

#pragma warning(pop)

#include "AudioViewer.h"
#include <imgui.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>

namespace GGPKExp {

// The decoder has one user at a time: the device's thread from ma_device_start until
// ma_device_stop returned, the drawing thread otherwise. While the device runs the drawing thread
// only hands it a position (pendingSeek) and reads where it is (cursor).
struct AudioViewer::AudioEngine {
    static constexpr ma_uint64 kNoSeek = UINT64_MAX;

    ma_decoder decoder{};
    ma_device  device{};
    bool decoderInit = false;
    bool deviceInit  = false;
    std::atomic<ma_uint64> pendingSeek{kNoSeek};
    std::atomic<ma_uint64> cursor{0};

    // Only by the decoder's current user.
    void Seek(ma_uint64 frame) {
        ma_decoder_seek_to_pcm_frame(&decoder, frame);
        cursor.store(frame, std::memory_order_relaxed);
    }
    void TakePendingSeek() {
        const ma_uint64 frame = pendingSeek.exchange(kNoSeek, std::memory_order_acq_rel);
        if (frame != kNoSeek) Seek(frame);
    }
    void Read(void* output, ma_uint32 frameCount) {
        TakePendingSeek();
        ma_decoder_read_pcm_frames(&decoder, output, frameCount, nullptr);
        ma_uint64 position = 0;
        if (ma_decoder_get_cursor_in_pcm_frames(&decoder, &position) == MA_SUCCESS)
            cursor.store(position, std::memory_order_relaxed);
    }
};

static void audio_data_callback(ma_device* pDevice, void* pOutput,
                                const void* /*pInput*/, ma_uint32 frameCount)
{
    static_cast<AudioViewer::AudioEngine*>(pDevice->pUserData)->Read(pOutput, frameCount);
}

AudioViewer::AudioViewer()  = default;

AudioViewer::~AudioViewer()
{
    Clear();
}

std::string AudioViewer::DetectFormat(const std::string& filename)
{
    auto dot = filename.rfind('.');
    if (dot == std::string::npos) return "Unknown";
    std::string ext = filename.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    if (ext == ".wav")  return "WAV";
    if (ext == ".mp3")  return "MP3";
    if (ext == ".ogg")  return "OGG Vorbis";
    return "Audio";
}

// "M:SS"
std::string AudioViewer::FormatTime(float seconds)
{
    if (seconds < 0.0f) seconds = 0.0f;
    int totalSec = static_cast<int>(seconds);
    int min = totalSec / 60;
    int sec = totalSec % 60;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%d:%02d", min, sec);
    return buf;
}

void AudioViewer::StopAndCleanup()
{
    if (m_engine) {
        if (m_engine->deviceInit) {
            ma_device_stop(&m_engine->device);
            ma_device_uninit(&m_engine->device);
            m_engine->deviceInit = false;
        }
        if (m_engine->decoderInit) {
            ma_decoder_uninit(&m_engine->decoder);
            m_engine->decoderInit = false;
        }
    }
    m_playing = false;
    m_paused  = false;
}

void AudioViewer::LoadData(std::vector<uint8_t> data,
                           const std::string& path)
{
    Clear();

    if (data.empty()) {
        m_error = "No audio data";
        return;
    }

    m_data     = std::move(data);
    m_filename = path;

    m_engine = std::make_unique<AudioEngine>();

    ma_decoder_config decoderCfg = ma_decoder_config_init_default();
    ma_result result = ma_decoder_init_memory(
        m_data.data(), m_data.size(), &decoderCfg, &m_engine->decoder);

    if (result != MA_SUCCESS) {
        m_error = "Failed to decode audio (error " + std::to_string(result) + ")";
        m_engine.reset();
        return;
    }
    m_engine->decoderInit = true;

    m_sampleRate = m_engine->decoder.outputSampleRate;
    m_channels   = m_engine->decoder.outputChannels;
    m_formatName = DetectFormat(m_filename);

    ma_uint64 totalFrames = 0;
    ma_decoder_get_length_in_pcm_frames(&m_engine->decoder, &totalFrames);
    m_totalFrames = totalFrames;
    m_durationSec = (m_sampleRate > 0)
                        ? static_cast<float>(totalFrames) / static_cast<float>(m_sampleRate)
                        : 0.0f;

    ma_device_config deviceCfg = ma_device_config_init(ma_device_type_playback);
    deviceCfg.playback.format   = m_engine->decoder.outputFormat;
    deviceCfg.playback.channels = m_channels;
    deviceCfg.sampleRate        = m_sampleRate;
    deviceCfg.dataCallback      = audio_data_callback;
    deviceCfg.pUserData         = m_engine.get();

    result = ma_device_init(nullptr, &deviceCfg, &m_engine->device);
    if (result != MA_SUCCESS) {
        m_error = "Failed to initialize audio device (error " + std::to_string(result) + ")";
        ma_decoder_uninit(&m_engine->decoder);
        m_engine->decoderInit = false;
        m_engine.reset();
        return;
    }
    m_engine->deviceInit = true;

    ma_device_set_master_volume(&m_engine->device, m_volume);

    m_loaded = true;
}

void AudioViewer::Clear()
{
    StopAndCleanup();
    m_engine.reset();

    m_data.clear();
    m_filename.clear();
    m_loaded      = false;
    m_sampleRate  = 0;
    m_channels    = 0;
    m_totalFrames = 0;
    m_durationSec = 0.0f;
    m_formatName.clear();
    m_error.clear();
    // m_volume stays: it is the user's setting, not the file's.
}

void AudioViewer::Render()
{
    if (!m_error.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "Error: %s", m_error.c_str());
        return;
    }

    if (!m_loaded || !m_engine) {
        ImGui::TextDisabled("No audio loaded.");
        return;
    }

    ImGui::Spacing();

    if (m_playing && !m_paused) {
        if (ImGui::Button("Pause", ImVec2(80, 0))) {
            ma_device_stop(&m_engine->device);
            m_engine->TakePendingSeek();
            m_paused = true;
        }
    } else {
        if (ImGui::Button(m_paused ? "Resume" : "Play", ImVec2(80, 0))) {
            ma_device_start(&m_engine->device);
            m_playing = true;
            m_paused  = false;
        }
    }

    ImGui::SameLine();

    if (ImGui::Button("Stop", ImVec2(80, 0))) StopAtStart();

    ImGui::Spacing();

    // A position the device has not taken yet is shown already.
    ma_uint64 cursor = m_engine->pendingSeek.load(std::memory_order_relaxed);
    if (cursor == AudioEngine::kNoSeek) cursor = m_engine->cursor.load(std::memory_order_relaxed);

    float cursorSec = (m_sampleRate > 0)
                          ? static_cast<float>(cursor) / static_cast<float>(m_sampleRate)
                          : 0.0f;

    std::string timeText = FormatTime(cursorSec) + " / " + FormatTime(m_durationSec);

    float seekPos = cursorSec;
    float maxPos  = (m_durationSec > 0.01f) ? m_durationSec : 0.01f;

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 120.0f);
    if (ImGui::SliderFloat("##Seek", &seekPos, 0.0f, maxPos, "")) {
        ma_uint64 targetFrame = static_cast<ma_uint64>(
            seekPos * static_cast<float>(m_sampleRate));
        if (targetFrame > m_totalFrames) targetFrame = m_totalFrames;
        if (m_playing && !m_paused) m_engine->pendingSeek.store(targetFrame, std::memory_order_release);
        else m_engine->Seek(targetFrame);
    }

    ImGui::SameLine();
    ImGui::Text("%s", timeText.c_str());

    ImGui::Spacing();

    ImGui::SetNextItemWidth(200.0f);
    float volumePct = m_volume * 100.0f;
    if (ImGui::SliderFloat("Volume", &volumePct, 0.0f, 100.0f, "%.0f%%")) {
        m_volume = volumePct / 100.0f;
        if (m_engine->deviceInit) {
            ma_device_set_master_volume(&m_engine->device, m_volume);
        }
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::Text("File:        %s", m_filename.c_str());
    ImGui::Text("Format:      %s", m_formatName.c_str());
    ImGui::Text("Sample Rate: %u Hz", m_sampleRate);
    ImGui::Text("Channels:    %u", m_channels);
    ImGui::Text("Duration:    %s (%.2f sec)", FormatTime(m_durationSec).c_str(), m_durationSec);
    ImGui::Text("Total Frames:%llu", static_cast<unsigned long long>(m_totalFrames));

    float sizeMB = static_cast<float>(m_data.size()) / (1024.0f * 1024.0f);
    if (sizeMB >= 1.0f) {
        ImGui::Text("Data Size:   %.2f MB", sizeMB);
    } else {
        float sizeKB = static_cast<float>(m_data.size()) / 1024.0f;
        ImGui::Text("Data Size:   %.1f KB", sizeKB);
    }

    // The end of the file: ready to play again from the start.
    if (m_playing && !m_paused && m_totalFrames > 0 && cursor >= m_totalFrames) StopAtStart();
}

// Stops the device and puts the decoder back to the first frame.
void AudioViewer::StopAtStart()
{
    ma_device_stop(&m_engine->device);
    m_engine->pendingSeek.store(AudioEngine::kNoSeek);
    m_engine->Seek(0);
    m_playing = false;
    m_paused  = false;
}

} // namespace GGPKExp
