/* SandSampler — звуковая часть плагина (DPF).
 *
 * Главная мысль: длительность звука у 808 должна управляться напрямую.
 * Здесь за это отвечают три независимых механизма:
 *   1) область воспроизведения (начало и конец сэмпла);
 *   2) петля внутри области — тело удара можно продлить до бесконечности;
 *   3) огибающая: задержка, атака, удержание, спад, удержание уровня и отпускание,
 *      плюс жёсткий ограничитель максимальной длительности.
 *
 * Потоки: run() вызывается аудиопотоком, setState()/setParameterValue() — хостом.
 * Новый сэмпл готовится в стороне и подменяется через мьютекс с флагом,
 * поэтому аудиопоток никогда не выделяет память и не читает файлы.
 */

#include "DistrhoPlugin.hpp"
#include "DistrhoPluginInfo.h"
#include "SandAudio.hpp"

#include <atomic>
#include <mutex>

// В MinGW/Math M_PI не всегда объявлен без _USE_MATH_DEFINES.
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

START_NAMESPACE_DISTRHO

namespace {

// ---------------------------------------------------------------------------
// Огибающая с расширенными стадиями.
// Задержка и удержание нужны для 808: атака может начинаться не сразу,
// а тело удара нужно удержать на полном уровне перед спадом.
struct Envelope {
    enum Stage { kIdle, kDelay, kAttack, kHold, kDecay, kSustain, kRelease };

    Stage stage = kIdle;
    float level = 0.0f;
    float releaseFrom = 0.0f;
    double elapsed = 0.0;

    double delayT = 0.0, attackT = 0.002, holdT = 0.0, decayT = 0.5, releaseT = 0.5;
    float sustain = 1.0f;

    void noteOn(double d, double a, double h, double dec, float s, double r)
    {
        delayT = d > 0.0 ? d : 0.0;
        attackT = a > 0.0005 ? a : 0.0005;
        holdT = h > 0.0 ? h : 0.0;
        decayT = dec > 0.0005 ? dec : 0.0005;
        sustain = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);
        releaseT = r > 0.0005 ? r : 0.0005;

        stage = delayT > 0.0 ? kDelay : kAttack;
        elapsed = 0.0;
        level = 0.0f;
        releaseFrom = 0.0f;
    }

    void noteOff()
    {
        if (stage == kIdle || stage == kRelease)
            return;

        releaseFrom = level;
        stage = kRelease;
        elapsed = 0.0;
    }

    bool finished() const noexcept { return stage == kIdle; }

    float next(double dt)
    {
        switch (stage) {
        case kIdle:
            level = 0.0f;
            break;

        case kDelay:
            elapsed += dt;
            if (elapsed >= delayT) { elapsed = 0.0; stage = kAttack; }
            break;

        case kAttack:
            elapsed += dt;
            level = static_cast<float>(elapsed / attackT);
            if (level >= 1.0f) {
                level = 1.0f;
                elapsed = 0.0;
                stage = holdT > 0.0 ? kHold : kDecay;
            }
            break;

        case kHold:
            elapsed += dt;
            level = 1.0f;
            if (elapsed >= holdT) { elapsed = 0.0; stage = kDecay; }
            break;

        case kDecay: {
            elapsed += dt;
            const float t = static_cast<float>(elapsed / decayT);
            // Экспоненциальный спад ближе к звучанию настоящих 808, чем линейный.
            level = sustain + (1.0f - sustain) * std::exp(-5.0f * (t > 1.0f ? 1.0f : t));
            if (elapsed >= decayT) { level = sustain; stage = kSustain; }
            break;
        }

        case kSustain:
            level = sustain;
            break;

        case kRelease: {
            elapsed += dt;
            float t = static_cast<float>(elapsed / releaseT);
            if (t > 1.0f) t = 1.0f;
            level = releaseFrom * std::exp(-5.0f * t);
            if (elapsed >= releaseT) { level = 0.0f; stage = kIdle; }
            break;
        }
        }

        return level;
    }
};

// ---------------------------------------------------------------------------
// Фильтр состояния (TPT SVF). Устойчив при перестройке частоты и не «взрывается»
// при резонансе — это важно, потому что ручку крутят прямо во время звука.
struct SVF {
    float ic1 = 0.0f, ic2 = 0.0f;

    void reset() { ic1 = ic2 = 0.0f; }

    float process(float in, float g, float k, int mode)
    {
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float a2 = g * a1;
        const float a3 = g * a2;

        const float v3 = in - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;

        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;

        if (mode == 2) return in - k * v1 - v2;  // ФВЧ
        if (mode == 3) return v1;                // полосовой
        return v2;                               // ФНЧ
    }
};

// ---------------------------------------------------------------------------
struct Voice {
    bool active = false;
    bool preview = false;
    bool held = false;
    bool releaseForced = false;

    int note = 60;
    float velocity = 0.8f;

    double pos = 0.0;
    double rate = 1.0;
    double targetRate = 1.0;
    // Портаменто: голос плавно подтягивает скорость чтения к целевой.
    bool glideActive = false;
    double glideSeconds = 0.0;
    int dir = 1;

    double startS = 0.0, endS = 0.0, loopS = 0.0, loopE = 0.0;
    bool useLoop = false, pingpong = false, oneShot = true;
    double maxSec = 0.0, played = 0.0;

    SamplePtr src;
    const float* pl = nullptr;
    const float* pr = nullptr;
    int frames = 0;

    Envelope env;
    SVF fl, fr;

    void reset()
    {
        active = false;
        preview = false;
        held = false;
        releaseForced = false;
        pos = 0.0;
        played = 0.0;
        dir = 1;
        env = Envelope();
        fl.reset();
        fr.reset();
        src.reset();
        pl = pr = nullptr;
        frames = 0;
    }
};

} // namespace

// ---------------------------------------------------------------------------
class SandSamplerPlugin : public Plugin {
public:
    SandSamplerPlugin()
        : Plugin(kParamCount, 0, kStateCount)
    {
        for (uint32_t i = 0; i < kParamCount; ++i)
            fParams[i] = 0.0f;

        // Значения по умолчанию задаются здесь же, чтобы плагин звучал осмысленно
        // сразу после загрузки на дорожку, ещё без сэмпла.
        fParams[kParamEnd] = 1.0f;
        fParams[kParamLoopEnd] = 1.0f;
        fParams[kParamLoopStart] = 0.85f;
        fParams[kParamOneShot] = 1.0f;
        fParams[kParamPoly] = 16.0f;
        fParams[kParamRoot] = 60.0f;
        fParams[kParamVelSens] = 0.5f;
        fParams[kParamCutoff] = 20000.0f;
        fParams[kParamReso] = 0.7f;
        fParams[kParamDeclick] = 5.0f;
        fParams[kParamAttack] = 0.002f;
        fParams[kParamDecay] = 0.5f;
        fParams[kParamSustain] = 1.0f;
        fParams[kParamRelease] = 0.5f;
    }

protected:
    // ---------------------------------------------------------------- описание
    const char* getLabel() const override { return "SandSampler"; }

    const char* getDescription() const override
    {
        return "Семплер для ван-шотов и 808 с управляемой длиной хвоста и браузером библиотеки.";
    }

    const char* getMaker() const override { return "Pesochnica"; }
    const char* getHomePage() const override { return "https://pesochnica.local"; }
    const char* getLicense() const override { return "ISC"; }
    uint32_t getVersion() const override { return d_version(1, 0, 0); }
    int64_t getUniqueId() const override { return d_cconst('S', 'n', 'd', 'S'); }

    // ---------------------------------------------------------------- параметры
    void initParameter(uint32_t index, Parameter& parameter) override
    {
        parameter.hints = kParameterIsAutomatable;

        switch (index) {
        case kParamVolume:
            parameter.name = "Volume"; parameter.symbol = "volume"; parameter.unit = "dB";
            parameter.ranges.min = -24.0f; parameter.ranges.max = 12.0f; parameter.ranges.def = 0.0f;
            break;
        case kParamPan:
            parameter.name = "Pan"; parameter.symbol = "pan";
            parameter.ranges.min = -1.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.0f;
            break;
        case kParamPitch:
            parameter.name = "Pitch"; parameter.symbol = "pitch"; parameter.unit = "st";
            parameter.ranges.min = -24.0f; parameter.ranges.max = 24.0f; parameter.ranges.def = 0.0f;
            parameter.hints |= kParameterIsInteger;
            break;
        case kParamFine:
            parameter.name = "Fine"; parameter.symbol = "fine"; parameter.unit = "cent";
            parameter.ranges.min = -100.0f; parameter.ranges.max = 100.0f; parameter.ranges.def = 0.0f;
            break;
        case kParamRoot:
            parameter.name = "Root note"; parameter.symbol = "root";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 127.0f; parameter.ranges.def = 60.0f;
            parameter.hints |= kParameterIsInteger;
            break;
        case kParamStart:
            parameter.name = "Start"; parameter.symbol = "start";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.0f;
            break;
        case kParamEnd:
            parameter.name = "End"; parameter.symbol = "end";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 1.0f;
            break;
        case kParamLoopStart:
            parameter.name = "Loop start"; parameter.symbol = "loop_start";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.85f;
            break;
        case kParamLoopEnd:
            parameter.name = "Loop end"; parameter.symbol = "loop_end";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 1.0f;
            break;
        case kParamLoopOn:
            parameter.name = "Loop"; parameter.symbol = "loop";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.0f;
            parameter.hints |= kParameterIsBoolean;
            break;
        case kParamPingPong:
            parameter.name = "Ping-pong"; parameter.symbol = "pingpong";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.0f;
            parameter.hints |= kParameterIsBoolean;
            break;
        case kParamOneShot:
            parameter.name = "One shot"; parameter.symbol = "oneshot";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 1.0f;
            parameter.hints |= kParameterIsBoolean;
            break;
        case kParamMaxLen:
            parameter.name = "Length limit"; parameter.symbol = "maxlen"; parameter.unit = "s";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 8.0f; parameter.ranges.def = 0.0f;
            break;
        case kParamDeclick:
            parameter.name = "Declick"; parameter.symbol = "declick"; parameter.unit = "ms";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 50.0f; parameter.ranges.def = 5.0f;
            break;
        case kParamDelay:
            parameter.name = "Env delay"; parameter.symbol = "env_delay"; parameter.unit = "s";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 2.0f; parameter.ranges.def = 0.0f;
            break;
        case kParamAttack:
            parameter.name = "Attack"; parameter.symbol = "attack"; parameter.unit = "s";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 2.0f; parameter.ranges.def = 0.002f;
            break;
        case kParamHold:
            parameter.name = "Hold"; parameter.symbol = "hold"; parameter.unit = "s";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 2.0f; parameter.ranges.def = 0.0f;
            break;
        case kParamDecay:
            parameter.name = "Decay"; parameter.symbol = "decay"; parameter.unit = "s";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 8.0f; parameter.ranges.def = 0.5f;
            break;
        case kParamSustain:
            parameter.name = "Sustain"; parameter.symbol = "sustain";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 1.0f;
            break;
        case kParamRelease:
            parameter.name = "Release"; parameter.symbol = "release"; parameter.unit = "s";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 8.0f; parameter.ranges.def = 0.5f;
            break;
        case kParamCutoff:
            parameter.name = "Cutoff"; parameter.symbol = "cutoff"; parameter.unit = "Hz";
            parameter.ranges.min = 20.0f; parameter.ranges.max = 20000.0f; parameter.ranges.def = 20000.0f;
            break;
        case kParamReso:
            parameter.name = "Resonance"; parameter.symbol = "reso";
            parameter.ranges.min = 0.1f; parameter.ranges.max = 8.0f; parameter.ranges.def = 0.7f;
            break;
        case kParamFilterType:
            parameter.name = "Filter"; parameter.symbol = "filter_type";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 3.0f; parameter.ranges.def = 0.0f;
            parameter.hints |= kParameterIsInteger;
            break;
        case kParamPoly:
            parameter.name = "Polyphony"; parameter.symbol = "poly";
            parameter.ranges.min = 1.0f; parameter.ranges.max = 32.0f; parameter.ranges.def = 16.0f;
            parameter.hints |= kParameterIsInteger;
            break;
        case kParamVelSens:
            parameter.name = "Velocity"; parameter.symbol = "velsens";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.5f;
            break;
        case kParamGlide:
            parameter.name = "Glide"; parameter.symbol = "glide"; parameter.unit = "s";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 2.0f; parameter.ranges.def = 0.0f;
            break;
        case kParamPreviewVol:
            parameter.name = "Preview volume"; parameter.symbol = "preview_vol"; parameter.unit = "dB";
            parameter.ranges.min = -24.0f; parameter.ranges.max = 12.0f; parameter.ranges.def = 0.0f;
            break;
        case kParamNormalize:
            parameter.name = "Normalize"; parameter.symbol = "normalize";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.0f;
            parameter.hints |= kParameterIsBoolean;
            break;
        case kParamRemoveDC:
            parameter.name = "Remove DC"; parameter.symbol = "remove_dc";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.0f;
            parameter.hints |= kParameterIsBoolean;
            break;
        case kParamReverse:
            parameter.name = "Reverse"; parameter.symbol = "reverse";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.0f;
            parameter.hints |= kParameterIsBoolean;
            break;
        case kParamPolarity:
            parameter.name = "Polarity"; parameter.symbol = "polarity";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.0f;
            parameter.hints |= kParameterIsBoolean;
            break;
        case kParamSwapStereo:
            parameter.name = "Swap stereo"; parameter.symbol = "swap_stereo";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.0f;
            parameter.hints |= kParameterIsBoolean;
            break;
        case kParamFadeStereo:
            parameter.name = "Fade stereo"; parameter.symbol = "fade_stereo";
            parameter.ranges.min = 0.0f; parameter.ranges.max = 1.0f; parameter.ranges.def = 0.0f;
            parameter.hints |= kParameterIsBoolean;
            break;
        default:
            break;
        }
    }

    float getParameterValue(uint32_t index) const override
    {
        return index < kParamCount ? fParams[index] : 0.0f;
    }

    void setParameterValue(uint32_t index, float value) override
    {
        if (index < kParamCount)
            fParams[index] = value;
    }

    // ---------------------------------------------------------------- состояние
    void initState(uint32_t index, State& state) override
    {
        switch (index) {
        case kStateSample:
            state.key = "sample";
            state.label = "Sample file";
            state.hints = kStateIsFilenamePath;
            break;
        case kStatePreview:
            state.key = "preview";
            state.label = "Preview file";
            state.hints = kStateIsFilenamePath;
            break;
        case kStateRoots:
            state.key = "roots";
            state.label = "Library folders";
            break;
        case kStateReprocess:
            state.key = "reprocess";
            state.label = "Reprocess sample";
            break;
        default:
            break;
        }
    }

    void setState(const char* key, const char* value) override
    {
        const std::string k(key != nullptr ? key : "");
        const std::string v(value != nullptr ? value : "");

        if (k == "sample") {
            // Файл читается здесь, на потоке хоста. Подмена указателя безопасна:
            // аудиопоток забирает готовый указатель под коротким мьютексом.
            if (auto loaded = sand::loadAudioFile(v)) {
                sand::applyProcessing(loaded, flag(kParamNormalize), flag(kParamRemoveDC),
                                      flag(kParamReverse), flag(kParamPolarity),
                                      flag(kParamSwapStereo), flag(kParamFadeStereo));
                {
                    const std::lock_guard<std::mutex> lock(fPendingLock);
                    fPendingSample = loaded;
                    fHasPendingSample = true;
                }
                fPendingSampleName = loaded->name;
            }
        } else if (k == "preview") {
            if (auto loaded = sand::loadAudioFile(v)) {
                const std::lock_guard<std::mutex> lock(fPendingLock);
                fPendingPreview = loaded;
                fHasPendingPreview = true;
            }
        } else if (k == "reprocess") {
            SamplePtr current;
            {
                const std::lock_guard<std::mutex> lock(fPendingLock);
                current = fCurrentSample;
            }
            if (current != nullptr) {
                sand::applyProcessing(current, flag(kParamNormalize), flag(kParamRemoveDC),
                                      flag(kParamReverse), flag(kParamPolarity),
                                      flag(kParamSwapStereo), flag(kParamFadeStereo));
            }
        } else if (k == "roots") {
            fRoots = v;
        }
    }

    // ---------------------------------------------------------------- звук
    void sampleRateChanged(double newSampleRate) override
    {
        fSampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
        resetVoices();
    }

    void activate() override
    {
        resetVoices();
        fSmoothedGain = 0.0f;
    }

    void run(const float**, float** outputs, uint32_t frames,
             const MidiEvent* midiEvents, uint32_t midiEventCount) override
    {
        float* outL = outputs[0];
        float* outR = outputs[1];

        std::memset(outL, 0, sizeof(float) * frames);
        std::memset(outR, 0, sizeof(float) * frames);

        // Забираем подготовленный сэмпл, если он есть. try_lock — чтобы при
        // занятом мьютексе просто отложить подмену на следующий блок.
        {
            std::unique_lock<std::mutex> lock(fPendingLock, std::try_to_lock);
            if (lock.owns_lock()) {
                if (fHasPendingSample) {
                    fCurrentSample = fPendingSample;
                    fPendingSample.reset();
                    fHasPendingSample = false;
                }
                if (fHasPendingPreview) {
                    fPreviewSample = fPendingPreview;
                    fPendingPreview.reset();
                    fHasPendingPreview = false;
                    if (fPreviewSample != nullptr)
                        startVoice(fPreviewSample, 60, 1.0f, true);
                }
            }
        }

        const double sr = fSampleRate;
        const double dt = 1.0 / sr;

        const float volumeDb = fParams[kParamVolume];
        const float previewDb = fParams[kParamPreviewVol];
        const float masterGain = std::pow(10.0f, volumeDb / 20.0f);
        const float previewGain = std::pow(10.0f, previewDb / 20.0f);
        const float pan = fParams[kParamPan];
        // Равномощное панорамирование: громкость не проваливается в центре.
        const float panL = std::cos((pan + 1.0f) * 0.25f * float(M_PI));
        const float panR = std::sin((pan + 1.0f) * 0.25f * float(M_PI));

        // Сглаживание общей громкости убирает щелчки при движении ручки.
        const float gainStep = 1.0f / (float)(sr * 0.01);

        // Коэффициенты фильтра считаем один раз на блок: на сэмпл это слишком дорого.
        const float cutoff = fParams[kParamCutoff];
        const int filterType = (int)fParams[kParamFilterType];
        float g = 0.0f, kq = 1.0f;
        if (filterType > 0) {
            const float fc = cutoff < 20.0f ? 20.0f : (cutoff > (float)sr * 0.45f ? (float)sr * 0.45f : cutoff);
            g = std::tan(float(M_PI) * fc / (float)sr);
            kq = 1.0f / (fParams[kParamReso] < 0.1f ? 0.1f : fParams[kParamReso]);
        }

        uint32_t midiIndex = 0;

        for (uint32_t i = 0; i < frames; ++i) {
            // ---- события MIDI, привязанные к этому кадру
            while (midiIndex < midiEventCount && midiEvents[midiIndex].frame <= i) {
                const MidiEvent& ev = midiEvents[midiIndex];
                const uint8_t status = ev.size > 0 ? ev.data[0] : 0;
                const uint8_t type = status & 0xf0;

                if ((type == 0x90 || type == 0x80) && ev.size >= 3) {
                    const int note = ev.data[1];
                    const int velocity = ev.data[2];
                    const bool on = (type == 0x90) && velocity > 0;

                    if (on) {
                        if (fCurrentSample != nullptr)
                            startVoice(fCurrentSample, note, velocity / 127.0f, false);
                    } else {
                        stopVoice(note);
                    }
                }
                ++midiIndex;
            }

            float mixL = 0.0f, mixR = 0.0f;

            for (auto& v : fVoices) {
                if (!v.active)
                    continue;

                const float envValue = v.env.next(dt);
                if (v.env.finished()) {
                    v.active = false;
                    continue;
                }

                v.played += dt;

                // Предел длительности: принудительное отпускание по таймеру.
                if (v.maxSec > 0.0 && v.played >= v.maxSec && !v.releaseForced) {
                    v.env.noteOff();
                    v.releaseForced = true;
                }

                if (v.frames <= 1) { v.active = false; continue; }

                // ---- чтение с линейной интерполяцией
                int i0 = (int)v.pos;
                if (i0 < 0) i0 = 0;
                if (i0 > v.frames - 2) i0 = v.frames - 2;
                const float frac = (float)(v.pos - i0);

                float l = v.pl[i0] + (v.pl[i0 + 1] - v.pl[i0]) * frac;
                float r = v.pr[i0] + (v.pr[i0 + 1] - v.pr[i0]) * frac;

                if (filterType > 0) {
                    l = v.fl.process(l, g, kq, filterType);
                    r = v.fr.process(r, g, kq, filterType);
                }

                const float gain = envValue * v.velocity;
                mixL += l * gain;
                mixR += r * gain;

                // ---- продвижение и петля
                if (v.glideActive) {
                    // Плавный переход к целевой скорости — это и есть портаменто.
                    const double glideStep = dt / (v.glideSeconds > 0.001 ? v.glideSeconds : 0.001);
                    if (v.rate < v.targetRate)
                        v.rate = std::min(v.targetRate, v.rate + glideStep * v.targetRate * 0.1);
                    else
                        v.rate = std::max(v.targetRate, v.rate - glideStep * v.rate * 0.1);
                }

                v.pos += v.rate * v.dir;

                if (v.useLoop && v.loopE > v.loopS + 1.0) {
                    if (v.dir > 0 && v.pos >= v.loopE) {
                        if (v.pingpong) { v.pos = v.loopE; v.dir = -1; }
                        else v.pos = v.loopS + (v.pos - v.loopE);
                    } else if (v.dir < 0 && v.pos <= v.loopS) {
                        v.pos = v.loopS;
                        v.dir = 1;
                    }
                } else {
                    if (v.pos >= v.endS) {
                        // Сэмпл закончился: отпускание даёт ровный хвост без щелчка.
                        if (!v.releaseForced) { v.env.noteOff(); v.releaseForced = true; }
                        v.pos = v.endS > 1.0 ? v.endS - 1.0 : 0.0;
                        if (v.env.finished()) v.active = false;
                    }
                }
            }

            // ---- общая громкость и панорама
            if (fSmoothedGain < masterGain) {
                fSmoothedGain = std::min(masterGain, fSmoothedGain + gainStep);

                if (fSmoothedGain < 1.0e-6f && masterGain > 0.0f)
                    fSmoothedGain = 1.0e-6f;
            } else if (fSmoothedGain > masterGain) {
                fSmoothedGain = std::max(masterGain, fSmoothedGain - gainStep);
            }

            float left = mixL * fSmoothedGain * panL;
            float right = mixR * fSmoothedGain * panR;

            // Прослушивание из браузера идёт своим уровнем, чтобы не зависеть от
            // громкости дорожки: иначе тихий сэмпл не расслышать.
            if (fPreviewVoice.active) {
                const float prev = fPreviewVoice.env.next(dt);
                if (fPreviewVoice.env.finished()) {
                    fPreviewVoice.active = false;
                } else if (fPreviewVoice.frames > 1) {
                    int pi = (int)fPreviewVoice.pos;
                    if (pi < 0) pi = 0;
                    if (pi > fPreviewVoice.frames - 2) pi = fPreviewVoice.frames - 2;
                    const float pf = (float)(fPreviewVoice.pos - pi);
                    const float pl = fPreviewVoice.pl[pi] + (fPreviewVoice.pl[pi + 1] - fPreviewVoice.pl[pi]) * pf;
                    const float pr = fPreviewVoice.pr[pi] + (fPreviewVoice.pr[pi + 1] - fPreviewVoice.pr[pi]) * pf;
                    left += pl * prev * previewGain;
                    right += pr * prev * previewGain;
                    fPreviewVoice.pos += fPreviewVoice.rate;
                    if (fPreviewVoice.pos >= fPreviewVoice.endS) {
                        fPreviewVoice.env.noteOff();
                        fPreviewVoice.pos = fPreviewVoice.endS > 1.0 ? fPreviewVoice.endS - 1.0 : 0.0;
                    }
                }
            }

            outL[i] += left;
            outR[i] += right;
        }

        // Мягкое ограничение: даже при большом числе голосов выход не уходит в клип.
        for (uint32_t i = 0; i < frames; ++i) {
            outL[i] = std::tanh(outL[i]);
            outR[i] = std::tanh(outR[i]);
        }
    }

private:
    // ------------------------------------------------------------------ утилиты
    bool flag(uint32_t index) const { return fParams[index] > 0.5f; }

    void resetVoices()
    {
        for (auto& v : fVoices)
            v.reset();
        fPreviewVoice.reset();
    }

    // Запуск голоса: здесь же считаются границы области и коэффициент питча.
    void startVoice(const SamplePtr& sample, int note, float velocity, bool preview)
    {
        if (sample == nullptr || sample->empty())
            return;

        Voice* target = nullptr;

        if (preview) {
            fPreviewVoice.reset();
            target = &fPreviewVoice;
        } else {
            const int polyLimit = (int)fParams[kParamPoly];
            int used = 0;

            for (auto& v : fVoices) {
                if (v.active && !v.preview)
                    ++used;
            }

            for (auto& v : fVoices) {
                if (!v.active) { target = &v; break; }
            }

            if (target == nullptr || used >= polyLimit) {
                // Все голоса заняты — забираем самый старый, чтобы не терять новые ноты.
                Voice* oldest = nullptr;
                double best = -1.0;
                for (auto& v : fVoices) {
                    if (v.preview) continue;
                    if (v.played > best) { best = v.played; oldest = &v; }
                }
                target = oldest != nullptr ? oldest : &fVoices[0];
                target->reset();
            }
        }

        Voice& v = *target;
        v.reset();
        v.active = true;
        v.preview = preview;
        v.held = true;
        v.note = note;
        v.velocity = velocity;
        v.src = sample;
        v.pl = sample->left.data();
        v.pr = sample->right.data();
        v.frames = sample->frames();

        const double length = (double)v.frames;
        const float startNorm = fParams[kParamStart];
        const float endNorm = fParams[kParamEnd];

        v.startS = juce_clamp01(startNorm) * (length - 2.0);
        v.endS = juce_clamp01(endNorm) * (length - 2.0);
        if (v.endS <= v.startS + 2.0)
            v.endS = length - 2.0;

        v.loopS = juce_clamp01(fParams[kParamLoopStart]) * (length - 2.0);
        v.loopE = juce_clamp01(fParams[kParamLoopEnd]) * (length - 2.0);
        if (v.loopE <= v.loopS + 2.0) { v.loopS = 0.0; v.loopE = length - 2.0; }

        v.useLoop = flag(kParamLoopOn);
        v.pingpong = flag(kParamPingPong);
        v.oneShot = flag(kParamOneShot);
        v.maxSec = preview ? 0.0 : fParams[kParamMaxLen];

        v.pos = v.startS;

        const double semitones = (double)(note - (int)fParams[kParamRoot])
                               + (double)fParams[kParamPitch]
                               + (double)fParams[kParamFine] * 0.01;
        v.targetRate = std::pow(2.0, semitones / 12.0) * (sample->sourceRate / fSampleRate);
        v.rate = v.targetRate;
        v.glideActive = false;
        v.glideSeconds = fParams[kParamGlide];

        const float velSens = fParams[kParamVelSens];
        v.velocity = 1.0f - velSens + velSens * velocity;

        v.env.noteOn(fParams[kParamDelay], fParams[kParamAttack], fParams[kParamHold],
                     fParams[kParamDecay], fParams[kParamSustain],
                     preview ? 0.05 : fParams[kParamRelease]);

        v.fl.reset();
        v.fr.reset();
    }

    void stopVoice(int note)
    {
        for (auto& v : fVoices) {
            if (v.active && !v.preview && v.note == note) {
                v.held = false;
                if (!v.oneShot)
                    v.env.noteOff();
            }
        }
    }

    static float juce_clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

    // ------------------------------------------------------------------ данные
    float fParams[kParamCount];
    double fSampleRate = 44100.0;
    float fSmoothedGain = 0.0f;
    std::string fRoots;
    std::string fPendingSampleName;

    Voice fVoices[32];
    Voice fPreviewVoice;

    std::mutex fPendingLock;
    SamplePtr fCurrentSample;
    SamplePtr fPreviewSample;
    SamplePtr fPendingSample;
    SamplePtr fPendingPreview;
    bool fHasPendingSample = false;
    bool fHasPendingPreview = false;

    DISTRHO_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SandSamplerPlugin)
};

// ---------------------------------------------------------------------------
Plugin* createPlugin()
{
    return new SandSamplerPlugin();
}

END_NAMESPACE_DISTRHO