/* Загрузка сэмплов и предобработка — общий код для DSP и интерфейса.
 *
 * DPF не умеет читать аудиофайлы, поэтому подключены три header-only декодера
 * (dr_wav, dr_flac, dr_mp3). Они без зависимостей и собираются тем же компилятором.
 *
 * Формат хранения: два отдельных вектора каналов. Такой вид удобнее для голосов —
 * не нужно считать индексы вида frame*2+channel в горячем цикле.
 */

#ifndef SANDSAMPLER_AUDIO_HPP
#define SANDSAMPLER_AUDIO_HPP

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// Реализация декодеров включается ровно в одном файле проекта (SandCodec.cpp).
// Иначе в плагине и в интерфейсе оказались бы два одинаковых набора символов
// и линковка упала бы на дубликатах.
#ifdef SAND_AUDIO_IMPLEMENT
#define DR_WAV_IMPLEMENTATION
#define DR_FLAC_IMPLEMENTATION
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_ONLY_MP3
#define DR_WAV_NO_WCHAR
#define DR_FLAC_NO_WCHAR
// DR_MP3_NO_STDIO специально НЕ включаем: нужен drmp3_init_file, читающий файл с диска.
#endif

#include "third_party/dr_wav.h"
#include "third_party/dr_flac.h"
#include "third_party/dr_mp3.h"

struct SampleBuffer {
    // left/right — то, что реально звучит (уже после предобработки).
    // originalLeft/originalRight — исходные данные: сохраняются один раз, чтобы
    // любой флажок (реверс, полярность, нормализация) можно было снять обратно.
    std::vector<float> left, right;
    std::vector<float> originalLeft, originalRight;
    double sourceRate = 44100.0;
    std::string name, path;

    int frames() const noexcept { return static_cast<int>(left.size()); }
    bool empty() const noexcept { return left.empty(); }
};

using SamplePtr = std::shared_ptr<SampleBuffer>;

namespace sand {

inline void splitChannels(const float* interleaved, unsigned int channels, unsigned int frames,
                          SampleBuffer& out)
{
    out.left.assign(frames, 0.0f);
    out.right.assign(frames, 0.0f);

    if (channels == 1) {
        // Моно дублируем в оба канала: иначе один выход останется тихим.
        std::copy(interleaved, interleaved + frames, out.left.begin());
        out.right = out.left;
        return;
    }

    for (unsigned int i = 0; i < frames; ++i) {
        out.left[i] = interleaved[i * channels];
        out.right[i] = interleaved[i * channels + 1];
    }
}

inline SamplePtr loadWav(const std::string& path)
{
    drwav wav;

    if (!drwav_init_file(&wav, path.c_str(), nullptr))
        return nullptr;

    auto sample = std::make_shared<SampleBuffer>();
    std::vector<float> interleaved(static_cast<size_t>(wav.totalPCMFrameCount) * wav.channels);
    const drwav_uint64 read = drwav_read_pcm_frames_f32(&wav, wav.totalPCMFrameCount, interleaved.data());

    interleaved.resize(static_cast<size_t>(read) * wav.channels);
    sample->sourceRate = static_cast<double>(wav.sampleRate);
    sample->name = path.substr(path.find_last_of("/\\") + 1);
    sample->path = path;

    splitChannels(interleaved.data(), wav.channels, static_cast<unsigned int>(read), *sample);
    drwav_uninit(&wav);
    return sample->empty() ? nullptr : sample;
}

inline SamplePtr loadFlac(const std::string& path)
{
    drflac* flac = drflac_open_file(path.c_str(), nullptr);

    if (flac == nullptr)
        return nullptr;

    auto sample = std::make_shared<SampleBuffer>();
    std::vector<float> interleaved(static_cast<size_t>(flac->totalPCMFrameCount) * flac->channels);
    const drflac_uint64 read = drflac_read_pcm_frames_f32(flac, flac->totalPCMFrameCount, interleaved.data());

    interleaved.resize(static_cast<size_t>(read) * flac->channels);
    sample->sourceRate = static_cast<double>(flac->sampleRate);
    sample->name = path.substr(path.find_last_of("/\\") + 1);
    sample->path = path;

    splitChannels(interleaved.data(), flac->channels, static_cast<unsigned int>(read), *sample);
    drflac_close(flac);
    return sample->empty() ? nullptr : sample;
}

inline SamplePtr loadMp3(const std::string& path)
{
    drmp3 mp3;

    if (!drmp3_init_file(&mp3, path.c_str(), nullptr))
        return nullptr;

    auto sample = std::make_shared<SampleBuffer>();
    drmp3_uint64 frames = 0;

    // Неизвестное заранее число кадров: читаем блоками и складываем.
    std::vector<float> interleaved;
    std::vector<float> chunk(4096 * 2);
    const unsigned int channels = mp3.channels;

    for (;;) {
        const drmp3_uint64 got = drmp3_read_pcm_frames_f32(&mp3, 4096, chunk.data());

        if (got == 0)
            break;

        interleaved.insert(interleaved.end(), chunk.begin(), chunk.begin() + got * channels);
        frames += got;
    }

    sample->sourceRate = static_cast<double>(mp3.sampleRate);
    sample->name = path.substr(path.find_last_of("/\\") + 1);
    sample->path = path;

    splitChannels(interleaved.data(), channels, static_cast<unsigned int>(frames), *sample);
    drmp3_uninit(&mp3);
    return sample->empty() ? nullptr : sample;
}

// Пробуем декодеры по расширению, затем — по содержимому.
// Порядок важен: WAV проверяется первым, потому что это основной формат библиотек.
inline SamplePtr loadAudioFile(const std::string& path)
{
    if (path.empty())
        return nullptr;

    auto lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".wav") == 0)
        return loadWav(path);

    if (lower.size() > 5 && lower.compare(lower.size() - 5, 5, ".flac") == 0)
        return loadFlac(path);

    if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".mp3") == 0)
        return loadMp3(path);

    // Расширение неизвестно — пробуем по очереди.
    if (auto s = loadWav(path)) return s;
    if (auto s = loadFlac(path)) return s;
    return loadMp3(path);
}

inline bool isAudioExtension(const std::string& name)
{
    auto dot = name.find_last_of('.');

    if (dot == std::string::npos)
        return false;

    auto ext = name.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    return ext == "wav" || ext == "flac" || ext == "mp3" || ext == "aif" || ext == "aiff";
}

// Предобработка в духе FL Studio: выполняется один раз при загрузке или по кнопке.
// original сохраняется, поэтому любой флажок можно снять и получить исходный звук.
inline void applyProcessing(const SamplePtr& sample, bool normalize, bool removeDC, bool reverse,
                            bool polarity, bool swapStereo, bool fadeStereo)
{
    if (sample == nullptr || sample->empty())
        return;

    if (sample->originalLeft.size() != sample->left.size())
    {
        sample->originalLeft = sample->left;
        sample->originalRight = sample->right;
    }

    sample->left = sample->originalLeft;
    sample->right = sample->originalRight;

    const size_t n = sample->left.size();

    if (removeDC)
    {
        double sumL = 0.0, sumR = 0.0;

        for (size_t i = 0; i < n; ++i) {
            sumL += sample->left[i];
            sumR += sample->right[i];
        }

        const float meanL = static_cast<float>(sumL / static_cast<double>(n));
        const float meanR = static_cast<float>(sumR / static_cast<double>(n));

        for (size_t i = 0; i < n; ++i) {
            sample->left[i] -= meanL;
            sample->right[i] -= meanR;
        }
    }

    if (polarity)
        for (size_t i = 0; i < n; ++i) {
            sample->left[i] = -sample->left[i];
            sample->right[i] = -sample->right[i];
        }

    if (swapStereo)
        sample->left.swap(sample->right);

    if (reverse)
    {
        std::reverse(sample->left.begin(), sample->left.end());
        std::reverse(sample->right.begin(), sample->right.end());
    }

    if (fadeStereo)
    {
        for (size_t i = 0; i < n; ++i) {
            const float mid = 0.5f * (sample->left[i] + sample->right[i]);
            const float side = 0.5f * (sample->left[i] - sample->right[i]) * 1.6f;
            sample->left[i] = mid + side;
            sample->right[i] = mid - side;
        }
    }

    if (normalize)
    {
        float peak = 0.0f;

        for (size_t i = 0; i < n; ++i)
            peak = std::max(peak, std::max(std::fabs(sample->left[i]), std::fabs(sample->right[i])));

        if (peak > 1.0e-6f)
        {
            const float gain = 0.98f / peak;

            for (size_t i = 0; i < n; ++i) {
                sample->left[i] *= gain;
                sample->right[i] *= gain;
            }
        }
    }
}

// Пики для отрисовки волновой формы: интерфейс не должен рисовать миллионы точек.
inline void computePeaks(const SamplePtr& sample, int bins,
                         std::vector<float>& minOut, std::vector<float>& maxOut)
{
    minOut.assign(bins, 0.0f);
    maxOut.assign(bins, 0.0f);

    if (sample == nullptr || sample->empty() || bins <= 0)
        return;

    const int frames = sample->frames();
    const double step = static_cast<double>(frames) / bins;

    for (int b = 0; b < bins; ++b)
    {
        const int from = static_cast<int>(b * step);
        int to = static_cast<int>((b + 1) * step);
        to = std::min(to, frames);

        float lo = 0.0f, hi = 0.0f;

        for (int i = from; i < to; ++i)
        {
            const float v = 0.5f * (sample->left[i] + sample->right[i]);
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }

        minOut[b] = lo;
        maxOut[b] = hi;
    }
}


// Основная частота сэмпла: определяет корневую ноту.
//
// Зачем: в пиано-ролле нота играет относительно корня. Если бас записан в A#,
// а корень стоит C, звук уезжает на полтора тона и на слух «не строится».
//
// Метод — YIN: кумулятивная нормированная разность. Он устойчивее простой
// автокорреляции на затухающих тонах (808, бас, ваншоты), где амплитуда падает
// и обычная корреляция уходит в максимум на самом коротком лаге, выдавая
// гармонику вместо фундаментальной частоты.
//
// Возвращает MIDI-ноту или -1, если тона нет (шум, щелчок, металл, тишина):
// тогда корень не трогаем.
inline int detectRootNote(const SamplePtr& sample, float* outConfidence = nullptr)
{
    if (sample == nullptr || sample->sourceRate <= 0.0 || sample->left.size() < 1024)
        return -1;

    const double rate = sample->sourceRate;
    const size_t total = sample->left.size();

    // Первые 5 мс пропускаем: там щелчок атаки. Дальше берём до 0,25 с —
    // на этом участке тон у ваншота ещё стабилен, а затухание не мешает.
    size_t start = (size_t)(rate * 0.01);
    if (start >= total)
        start = 0;

    size_t win = (size_t)(rate * 0.06);
    if (start + win > total)
        win = total - start;

    if (win < 1024)
        return -1;

    const float* x = sample->left.data() + start;

    double energy = 0.0;
    for (size_t i = 0; i < win; ++i)
        energy += (double)x[i] * x[i];

    if (energy / (double)win < 1e-6)   // тишина
        return -1;

    // Диапазон лагов: примерно 30…1000 Гц.
    const size_t lagMin = (size_t)std::max(2.0, rate / 1000.0);
    const size_t lagMax = (size_t)std::min((double)(win / 2), rate / 30.0);

    if (lagMax <= lagMin + 4)
        return -1;

    std::vector<double> diff(lagMax + 2, 0.0);

    // Разностная функция: чем меньше, тем ближе сигнал к самому себе со сдвигом.
    for (size_t lag = 0; lag <= lagMax + 1; ++lag) {
        double sum = 0.0;

        for (size_t i = 0; i + lag < win; ++i) {
            const double d = (double)x[i] - (double)x[i + lag];
            sum += d * d;
        }

        diff[lag] = sum;
    }


    // Кумулятивное нормирование: убирает влияние общей амплитуды и затухания.
    std::vector<double> cmnd(lagMax + 2, 1.0);
    double running = 0.0;

    for (size_t lag = 1; lag <= lagMax + 1; ++lag) {
        running += diff[lag];
        cmnd[lag] = diff[lag] * (double)lag / (running > 0.0 ? running : 1.0);
    }

    // Ищем первый локальный минимум ниже порога: это и есть период.
    const double threshold = 0.16;
    size_t bestLag = 0;

    for (size_t lag = lagMin; lag <= lagMax; ++lag) {
        if (cmnd[lag] < threshold) {
            // Спускаемся к локальному минимуму внутри подходящей зоны.
            while (lag + 1 <= lagMax && cmnd[lag + 1] < cmnd[lag])
                ++lag;

            bestLag = lag;
            break;
        }
    }

    if (bestLag == 0) {
        // Ниже порога ничего нет: берём глобальный минимум, но только если он
        // достаточно выражен, иначе честно говорим «тона нет».
        double best = 1e9;

        for (size_t lag = lagMin; lag <= lagMax; ++lag) {
            if (cmnd[lag] < best) {
                best = cmnd[lag];
                bestLag = lag;
            }
        }

        if (bestLag == 0 || best > 0.45)
            return -1;
    }

    // Параболическое уточнение вершины: точность лучше полутона.
    double refined = (double)bestLag;

    if (bestLag > lagMin && bestLag < lagMax) {
        const double y0 = cmnd[bestLag - 1];
        const double y1 = cmnd[bestLag];
        const double y2 = cmnd[bestLag + 1];
        const double denom = y0 - 2.0 * y1 + y2;

        if (std::fabs(denom) > 1e-12)
            refined += 0.5 * (y0 - y2) / denom;
    }

    if (refined <= 0.0)
        return -1;

    const double freq = rate / refined;

    if (freq < 20.0 || freq > 2000.0)
        return -1;

    if (outConfidence != nullptr)
        *outConfidence = (float)cmnd[bestLag];

    const double midi = 69.0 + 12.0 * std::log2(freq / 440.0);
    int note = (int)std::lround(midi);

    if (note < 0) note = 0;
    if (note > 127) note = 127;

    return note;
}
} // namespace sand

#endif // SANDSAMPLER_AUDIO_HPP
