// Offline check of the SandSampler sample decoder.
// Purpose: prove that sand::loadAudioFile really decodes a file into playable
// channels, independently of the plugin host. Prints frames, rate, peak and RMS,
// then exits non-zero if the file cannot be read or the result is silent.
// The decoders are header-only, so this single file has to instantiate them:
// otherwise the link step fails with undefined drwav_/drflac_/drmp3_ symbols.
#define DR_WAV_IMPLEMENTATION
#define DR_FLAC_IMPLEMENTATION
#define DR_MP3_IMPLEMENTATION

#include "SandAudio.hpp"

#include <cmath>
#include <cstdio>

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::printf("usage: test_load <audio-file>\n");
        return 2;
    }

    const SamplePtr sample = sand::loadAudioFile(argv[1]);

    if (!sample) {
        std::printf("FAIL: decoder returned nothing\n");
        return 1;
    }

    const size_t frames = sample->left.size();
    double sum = 0.0;
    float peak = 0.0f;

    for (size_t i = 0; i < frames; ++i) {
        const float a = std::fabs(sample->left[i]);
        if (a > peak) peak = a;
        sum += static_cast<double>(sample->left[i]) * sample->left[i];
    }

    const double rms = frames > 0 ? std::sqrt(sum / static_cast<double>(frames)) : 0.0;
    const double seconds = sample->sourceRate > 0 ? static_cast<double>(frames) / sample->sourceRate : 0.0;

    // Проверяем и автоопределение ноты: оно живёт в том же заголовке, что и плагин,
    // поэтому тест проверяет именно тот код, который работает в VST.
    // Уверенность печатаем, чтобы видеть, насколько надёжен результат.
    float confidence = -1.0f;
    const int detected = sand::detectRootNote(sample, &confidence);
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    char noteBuf[16] = "none";

    if (detected >= 0)
        std::snprintf(noteBuf, sizeof(noteBuf), "%s%d", names[detected % 12], detected / 12 - 1);

    std::printf("file=%s frames=%zu rate=%.0f seconds=%.3f peak=%.4f rms=%.4f note=%s (%d) conf=%.3f\n",
                argv[1], frames, sample->sourceRate, seconds, peak, rms, noteBuf, detected, (double)confidence);

    if (frames == 0 || peak <= 0.0f) {
        std::printf("FAIL: decoded buffer is empty or silent\n");
        return 1;
    }

    return 0;
}