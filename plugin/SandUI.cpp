/* SandSampler — интерфейс плагина.
 *
 * Рисуется NanoVG: это даёт градиенты, произвольные дуги и полный контроль над видом.
 * Оформление: почти чёрный синий фон, панели с мягким градиентом, салатовые акценты.
 *
 * Логика интерфейса:
 *   * значения параметров хранятся локально и отправляются в плагин при изменении;
 *   * браузер библиотеки ходит по файловой системе сам, а выбранный файл передаёт
 *     плагину через состояние (setState) — так аудиопоток не трогает диск;
 *   * волновая форма декодируется в интерфейсе независимо, чтобы плагин не тратил
 *     время на передачу миллионов точек через хост.
 */

#include "DistrhoUI.hpp"
#include "DistrhoPluginInfo.h"
#include "SandAudio.hpp"
#include "SandLogo.hpp"
#include "SandIcon.hpp"
#include "SandBridge.hpp"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <vector>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

// Системный диалог выбора файла: надёжнее и привычнее, чем собственное окно.
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>

START_NAMESPACE_DISTRHO

namespace fs = std::filesystem;

namespace {

// Параметры отрисовки: цвета собраны в одном месте, чтобы вид был цельным.
constexpr int kBgTop = 0;
const Color colBgTop(4.0f / 255.0f, 7.0f / 255.0f, 13.0f / 255.0f, 1.0f);
const Color colBgBottom(20.0f / 255.0f, 38.0f / 255.0f, 64.0f / 255.0f, 1.0f);
const Color colPanelTop(16.0f / 255.0f, 30.0f / 255.0f, 48.0f / 255.0f, 1.0f);
const Color colPanelBottom(9.0f / 255.0f, 17.0f / 255.0f, 29.0f / 255.0f, 1.0f);
const Color colLime(198.0f / 255.0f, 244.0f / 255.0f, 60.0f / 255.0f, 1.0f);
const Color colLimeDim(140.0f / 255.0f, 180.0f / 255.0f, 40.0f / 255.0f, 1.0f);
const Color colText(216.0f / 255.0f, 230.0f / 255.0f, 244.0f / 255.0f, 1.0f);
const Color colTextDim(120.0f / 255.0f, 142.0f / 255.0f, 168.0f / 255.0f, 1.0f);
const Color colWave(150.0f / 255.0f, 210.0f / 255.0f, 255.0f / 255.0f, 1.0f);

struct ParamInfo {
    float min, max;
    bool isInt;
    const char* unit;
};

// Таблица диапазонов: интерфейсу нужны границы, чтобы считать долю поворота ручки.
const ParamInfo& info(uint32_t index)
{
    static const ParamInfo table[kParamCount] = {
        {-24.0f, 12.0f, false, "дБ"},     // volume
        {-1.0f, 1.0f, false, ""},         // pan
        {-24.0f, 24.0f, true, "пт"},      // pitch
        {-100.0f, 100.0f, false, "ц"},    // fine
        {0.0f, 127.0f, true, ""},         // root
        {0.0f, 1.0f, false, ""},          // start
        {0.0f, 1.0f, false, ""},          // end
        {0.0f, 1.0f, false, ""},          // loopStart
        {0.0f, 1.0f, false, ""},          // loopEnd
        {0.0f, 1.0f, true, ""},           // loopOn
        {0.0f, 1.0f, true, ""},           // pingpong
        {0.0f, 1.0f, true, ""},           // oneShot
        {0.0f, 8.0f, false, "с"},         // maxLen
        {0.0f, 50.0f, false, "мс"},       // declick
        {0.0f, 2.0f, false, "с"},         // delay
        {0.0f, 2.0f, false, "с"},         // attack
        {0.0f, 2.0f, false, "с"},         // hold
        {0.0f, 8.0f, false, "с"},         // decay
        {0.0f, 1.0f, false, ""},          // sustain
        {0.0f, 8.0f, false, "с"},         // release
        {20.0f, 20000.0f, false, "Гц"},   // cutoff
        {0.1f, 8.0f, false, ""},          // reso
        {0.0f, 3.0f, true, ""},           // filterType
        {1.0f, 32.0f, true, ""},          // poly
        {0.0f, 1.0f, false, ""},          // velSens
        {0.0f, 2.0f, false, "с"},         // glide
        {-24.0f, 12.0f, false, "дБ"},     // previewVol
        {0.0f, 1.0f, true, ""},           // normalize
        {0.0f, 1.0f, true, ""},           // removeDC
        {0.0f, 1.0f, true, ""},           // reverse
        {0.0f, 1.0f, true, ""},           // polarity
        {0.0f, 1.0f, true, ""},           // swapStereo
        {0.0f, 1.0f, true, ""}            // fadeStereo
    };

    static const ParamInfo fallback = {0.0f, 1.0f, false, ""};
    return index < kParamCount ? table[index] : fallback;
}

std::string noteNameFromMidi(float midi)
{
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

    int note = (int)std::lround(midi);

    if (note < 0) note = 0;
    if (note > 127) note = 127;

    // Октавы как в MIDI: нота 60 — это C4, значит 0 — это C-1.
    const int octave = note / 12 - 1;

    char buf[16];
    std::snprintf(buf, sizeof(buf), "%s%d", names[note % 12], octave);

    return std::string(buf);
}

std::string formatValue(uint32_t index, float value)
{
    // У основы (корневой ноты) показываем имя ноты, а не число: так видно,
    // в какой ноте сэмпл, и не нужно пересчитывать 61 в C#4 в голове.
    if (index == kParamRoot)
        return noteNameFromMidi(value);

    const ParamInfo& pi = info(index);
    char buf[64];

    if (pi.isInt)
        std::snprintf(buf, sizeof(buf), "%d", (int)(value + 0.5f));
    else if (pi.max >= 1000.0f)
        std::snprintf(buf, sizeof(buf), "%.0f", value);
    else if (pi.max >= 10.0f)
        std::snprintf(buf, sizeof(buf), "%.1f", value);
    else
        std::snprintf(buf, sizeof(buf), "%.2f", value);

    std::string out(buf);

    if (pi.unit[0] != '\0') {
        out += " ";
        out += pi.unit;
    }

    return out;
}

struct Knob {
    uint32_t param;
    const char* ru;     // подпись на русском
    const char* en;     // подпись на английском
    float x, y, r;
};

struct Toggle {
    uint32_t param;
    const char* ru;
    const char* en;
    float x, y, w, h;
};

struct Button {
    int action;             // 1 — выбрать файл, 2 — стоп, 3 — загрузить выбранное,
                            // 4 — добавить папку, 5 — переключить язык
    const char* ru;
    const char* en;
    float x, y, w, h;
};

struct Node {
    std::string path;
    std::string name;
    int depth;
    bool isDir;
    bool expanded;
};

} // namespace

// ---------------------------------------------------------------------------
class SandSamplerUI : public UI {
public:
    SandSamplerUI()
        : UI(DISTRHO_UI_DEFAULT_WIDTH, DISTRHO_UI_DEFAULT_HEIGHT)
    {
        // Кириллица: системный шрифт Windows её точно содержит, в отличие от
        // встроенного в NanoVG набора глифов.
        createFontFromFile("ui", "C:/Windows/Fonts/segoeui.ttf");
        createFontFromFile("uib", "C:/Windows/Fonts/segoeuib.ttf");

        std::memset(fValues, 0, sizeof(fValues));
        for (uint32_t i = 0; i < kParamCount; ++i)
            fValues[i] = info(i).min;

        // Значения по умолчанию повторяют плагин, чтобы интерфейс не показывал нули
        // в первый момент, пока хост ещё не прислал настоящие значения.
        fValues[kParamEnd] = 1.0f;
        fValues[kParamLoopEnd] = 1.0f;
        fValues[kParamLoopStart] = 0.85f;
        fValues[kParamOneShot] = 1.0f;
        fValues[kParamPoly] = 16.0f;
        fValues[kParamRoot] = 60.0f;
        fValues[kParamVelSens] = 0.5f;
        fValues[kParamCutoff] = 20000.0f;
        fValues[kParamReso] = 0.7f;
        fValues[kParamDeclick] = 5.0f;
        fValues[kParamAttack] = 0.002f;
        fValues[kParamDecay] = 0.5f;
        fValues[kParamSustain] = 1.0f;
        fValues[kParamRelease] = 0.5f;

        loadUiConfig();      // язык интерфейса запоминается между запусками
        buildLayout();
        loadRoots();
        rebuildBrowser();
    }

protected:
    // ------------------------------------------------------------ от хоста
    void parameterChanged(uint32_t index, float value) override
    {
        if (index < kParamCount) {
            fValues[index] = value;
            repaint();
        }
    }

    void stateChanged(const char* key, const char* value) override
    {
        if (std::strcmp(key, "sample") == 0) {
            fSamplePath = value != nullptr ? value : "";
            loadWaveform(fSamplePath);
            repaint();
        }
    }

    // ------------------------------------------------------------ отрисовка
    void onNanoDisplay() override
    {
        // Мост управления обслуживается здесь: команды извне исполняются
        // в том же потоке, что и мышь, поэтому параметры и загрузка сэмпла
        // не гоняются с отрисовкой.
        if (!fBridge.running())
            startBridge();
        bridgeProcessJobs();

        const float w = (float)getWidth();
        const float h = (float)getHeight();

        updateUiTransform(w, h);

        // Фон занимает всё окно целиком, поэтому рисуется до масштабирования:
        // иначе по краям остались бы поля цвета окна хоста.
        drawBackground(w, h);

        // Дальше всё рисуется в координатах проекта 980x640. Хост вправе дать окно
        // другого размера (а пользователь — потянуть за угол), поэтому рисунок
        // масштабируется целиком и центрируется: ни один блок не обрезается.
        save();
        translate(fUiOffsetX, fUiOffsetY);
        scale(fUiScale, fUiScale);

        drawHeader(kDesignW);
        drawWaveform();
        drawSamplePanel();
        drawEnvelopePanel();
        drawVoicePanel();
        drawBrowser();
        drawCredit();

        restore();
    }

    // Подпись автора внизу окна. Рисуется после transform-а, в координатах разметки.
    void drawCredit()
    {
        // Слева — подпись, справа — горячие клавиши библиотеки: всё в одной
        // нижней строке, чтобы не занимать место у панелей.
        fontFace("ui");
        fontSize(9.5f);
        textAlign(ALIGN_LEFT | ALIGN_MIDDLE);
        beginPath();
        fillColor(160, 188, 216, 200);
        textBox(12.0f, kDesignH - 8.0f, 220.0f, "Prod.BiraBeat");
        closePath();

        fontSize(8.8f);
        textAlign(ALIGN_RIGHT | ALIGN_MIDDLE);
        beginPath();
        fillColor(108, 132, 158, 215);
        textBox(kDesignW - 622.0f, kDesignH - 8.0f, 610.0f,
                tr(u8"↑↓ — выбор сэмпла · ←→ — папки · Enter — загрузить · клик колесом — папка в Проводнике",
                   u8"↑↓ — pick a sample · ←→ — folders · Enter — load · middle-click — show folder"));
        closePath();
    }

    // ------------------------------------------------------------ масштаб
    // Разметка ниже задана в пикселях проекта 980x640. Эти две функции держат
    // соответствие между ними и реальным размером окна хоста.
    void updateUiTransform(float w, float h)
    {
        const float sx = w / kDesignW;
        const float sy = h / kDesignH;

        fUiScale = sx < sy ? sx : sy;

        if (fUiScale <= 0.05f)
            fUiScale = 1.0f;

        fUiOffsetX = (w - kDesignW * fUiScale) * 0.5f;
        fUiOffsetY = (h - kDesignH * fUiScale) * 0.5f;
    }

    // Обратное преобразование для мыши: из пикселей окна в координаты разметки.
    void toUiCoords(float& mx, float& my) const
    {
        mx = (mx - fUiOffsetX) / fUiScale;
        my = (my - fUiOffsetY) / fUiScale;
    }

    void drawBackground(float w, float h)
    {
        // Диагональ по всему окну: сверху-слева темнее, снизу-справа светлее.
        // Так фон не выглядит плоской заливкой и держит объём под панелями.
        beginPath();
        rect(0.0f, 0.0f, w, h);
        fillPaint(linearGradient(0.0f, 0.0f, w, h, colBgTop, colBgBottom));
        fill();

        // Второй, более мягкий слой по вертикали: добавляет глубину снизу.
        beginPath();
        rect(0.0f, 0.0f, w, h);
        fillPaint(linearGradient(0.0f, 0.0f, 0.0f, h,
                                 Color(0.0f, 0.0f, 0.0f, 0.0f),
                                 Color(30.0f / 255.0f, 62.0f / 255.0f, 104.0f / 255.0f, 0.35f)));
        fill();

        // Мягкий салатовый ореол сверху слева — он даёт ощущение подсветки.
        beginPath();
        circle(120.0f, -60.0f, 260.0f);
        fillColor(198, 244, 60, 12);
        fill();
    }

    void drawHeader(float w)
    {
        beginPath();
        fillColor(4, 8, 14, 190);
        rect(0.0f, 0.0f, w, 46.0f);
        fill();

        beginPath();
        fillColor(198, 244, 60, 210);
        rect(0.0f, 45.0f, w, 1.0f);
        fill();

        // Логотип: PNG вшит в плагин, фон у него прозрачный, поэтому он просто
        // ложится на тёмную шапку без рамки и подложки.
        ensureLogo();
        applyWindowIcon();

        if (fLogo.isValid()) {
            beginPath();
            rect(8.0f, 2.0f, 46.0f, 42.0f);
            fillPaint(imagePattern(8.0f, 2.0f, 46.0f, 42.0f, 0.0f, fLogo, 1.0f));
            fill();
        }

        // Название уже нарисовано внутри логотипа, поэтому отдельного
        // «SAND SAMPLER» текстом в шапке нет — иначе оно дублируется.

        // Имя загруженного сэмпла.
        const std::string name = fSamplePath.empty()
                               ? std::string(tr("сэмпл не загружен", "no sample loaded"))
                               : fs::path(fSamplePath).filename().string();

        fontFace("ui");
        fontSize(12.5f);
        textAlign(ALIGN_LEFT | ALIGN_MIDDLE);
        beginPath();
        fillColor(140, 168, 196, 255);
        textBox(60.0f, 23.0f, 480.0f, name.c_str());
        closePath();

        for (const auto& b : fButtons)
            drawButton(b);
    }

    // Иконка окна плагина. Окно редактора создаёт хост, поэтому иконку ставим
    // изнутри процесса: собираем HICON из вшитых пикселей и находим окно,
    // принадлежащее нашей нити интерфейса.
    void applyWindowIcon()
    {
        if (fIconApplied)
            return;

        fIconApplied = true;

        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = sand::kIconSize;
        bmi.bmiHeader.biHeight = -sand::kIconSize;   // минус: строки сверху вниз
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP color = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &pixels, nullptr, 0);

        if (color == nullptr || pixels == nullptr) {
            if (color != nullptr) DeleteObject(color);
            if (dc != nullptr) DeleteDC(dc);
            return;
        }

        std::memcpy(pixels, sand::kIconRgba, sizeof(sand::kIconRgba));

        HBITMAP mask = CreateBitmap(sand::kIconSize, sand::kIconSize, 1, 1, nullptr);

        ICONINFO info = {};
        info.fIcon = TRUE;
        info.hbmColor = color;
        info.hbmMask = mask;

        HICON icon = CreateIconIndirect(&info);

        DeleteObject(color);
        if (mask != nullptr) DeleteObject(mask);
        if (dc != nullptr) DeleteDC(dc);

        if (icon == nullptr)
            return;

        EnumThreadWindows(GetCurrentThreadId(), &SandSamplerUI::setIconOnWindow, (LPARAM)icon);
    }

    static BOOL CALLBACK setIconOnWindow(HWND hwnd, LPARAM lParam)
    {
        const HICON icon = (HICON)lParam;
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
        return TRUE;
    }

    // Логотип создаётся один раз, при первой отрисовке: контекст NanoVG
    // к моменту конструктора ещё не готов.
    void ensureLogo()
    {
        if (fLogo.isValid() || fLogoFailed)
            return;

        fLogo = createImageFromMemory(sand::kLogoPng, sand::kLogoPngSize, 0);

        if (!fLogo.isValid())
            fLogoFailed = true;
    }

    void drawButton(const Button& b)
    {
        const bool hot = b.action == fHoverAction;

        beginPath();
        roundedRect(b.x, b.y, b.w, b.h, 6.0f);
        fillPaint(boxGradient(b.x, b.y, b.w, b.h, 6.0f, 14.0f,
                              hot ? Color(46.0f / 255.0f, 60.0f / 255.0f, 84.0f / 255.0f, 1.0f)
                                  : Color(24.0f / 255.0f, 40.0f / 255.0f, 60.0f / 255.0f, 1.0f),
                              Color(12.0f / 255.0f, 22.0f / 255.0f, 36.0f / 255.0f, 1.0f)));
        fill();

        beginPath();
        roundedRect(b.x + 0.5f, b.y + 0.5f, b.w - 1.0f, b.h - 1.0f, 6.0f);
        strokeColor(198, 244, 60, hot ? 200 : 90);
        strokeWidth(1.0f);
        stroke();

        fontFace("ui");
        fontSize(11.5f);
        textAlign(ALIGN_CENTER | ALIGN_MIDDLE);
        beginPath();
        fillColor(hot ? 255 : 200, hot ? 255 : 220, hot ? 255 : 235, 255);
        textBox(b.x, b.y + b.h * 0.5f, b.w, labelOf(b));
        closePath();
    }

    void panel(float x, float y, float w, float h, const char* title)
    {
        beginPath();
        roundedRect(x, y, w, h, 10.0f);
        fillPaint(boxGradient(x, y, w, h, 10.0f, 18.0f, colPanelTop, colPanelBottom));
        fill();

        beginPath();
        roundedRect(x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, 10.0f);
        strokeColor(80, 130, 180, 55);
        strokeWidth(1.0f);
        stroke();

        // Салатовая полоска-заголовок панели.
        beginPath();
        fillColor(198, 244, 60, 200);
        roundedRect(x + 12.0f, y + 10.0f, 3.0f, 12.0f, 1.5f);
        fill();

        fontFace("uib");
        fontSize(10.5f);
        textAlign(ALIGN_LEFT | ALIGN_MIDDLE);
        beginPath();
        fillColor(150, 180, 210, 255);
        textBox(x + 22.0f, y + 16.0f, w - 40.0f, title);
        closePath();
    }

    void drawWaveform()
    {
        const float x = 14.0f, y = 54.0f, w = 612.0f, h = 150.0f;
        panel(x, y, w, h, tr("ВОЛНОВАЯ ФОРМА И ГРАНИЦЫ", "WAVEFORM AND BOUNDARIES"));

        const float wx = x + 10.0f, wy = y + 30.0f, ww = w - 20.0f, wh = h - 40.0f;

        beginPath();
        roundedRect(wx, wy, ww, wh, 6.0f);
        fillColor(5, 9, 16, 235);
        fill();

        if (fPeakMin.empty()) {
            fontFace("ui");
            fontSize(12.0f);
            textAlign(ALIGN_CENTER | ALIGN_MIDDLE);
            beginPath();
            fillColor(90, 110, 135, 255);
            textBox(wx, wy + wh * 0.5f, ww, tr("перетащите сюда файл или выберите в библиотеке", "drop a file here or pick one in the library"));
            closePath();
            return;
        }

        const float midY = wy + wh * 0.5f;
        const int bins = (int)fPeakMin.size();

        // Область между началом и концом — то, что реально звучит.
        const float startX = wx + fValues[kParamStart] * ww;
        const float endX = wx + fValues[kParamEnd] * ww;

        beginPath();
        rect(startX, wy, std::max(1.0f, endX - startX), wh);
        fillColor(120, 190, 255, 22);
        fill();

        // Область петли — салатовая: сразу видно, где зацикливается хвост.
        if (fValues[kParamLoopOn] > 0.5f) {
            const float lsX = wx + fValues[kParamLoopStart] * ww;
            const float leX = wx + fValues[kParamLoopEnd] * ww;

            beginPath();
            rect(lsX, wy, std::max(1.0f, leX - lsX), wh);
            fillColor(198, 244, 60, 30);
            fill();

            // Рамка петли: даже на тихой волне видно, где именно начинается
            // и где кончается цикл.
            beginPath();
            rect(lsX, wy, std::max(1.0f, leX - lsX), wh);
            strokeColor(198, 244, 60, 90);
            strokeWidth(1.0f);
            stroke();

            // Подпись в секундах — по ней удобно выставлять границы ручками.
            if (fSampleSeconds > 0.0) {
                char buf[80];
                std::snprintf(buf, sizeof(buf), "%s %.3f – %.3f s",
                              tr("петля", "loop"),
                              fValues[kParamLoopStart] * fSampleSeconds,
                              fValues[kParamLoopEnd] * fSampleSeconds);

                fontFace("ui");
                fontSize(10.0f);
                textAlign(ALIGN_RIGHT | ALIGN_TOP);
                beginPath();
                roundedRect(wx + ww - 176.0f, wy + 4.0f, 168.0f, 16.0f, 4.0f);
                fillColor(6, 11, 19, 200);
                fill();
                beginPath();
                fillColor(198, 244, 60, 225);
                textBox(wx + ww - 172.0f, wy + 6.0f, 160.0f, buf);
                closePath();
            }
        }

        // Сама волна: для каждого пикселя берём минимум и максимум.
        beginPath();
        strokeColor(150, 210, 255, 210);
        strokeWidth(1.0f);

        const int pixels = (int)ww;

        for (int px = 0; px < pixels; ++px) {
            const int b = (int)((float)px / (float)pixels * (float)bins);

            if (b < 0 || b >= bins)
                continue;

            const float lo = fPeakMin[b];
            const float hi = fPeakMax[b];
            const float px2 = wx + (float)px;

            moveTo(px2, midY - hi * (wh * 0.5f) * 0.95f);
            lineTo(px2, midY - lo * (wh * 0.5f) * 0.95f);
        }

        stroke();

        // Маркеры: четыре ручки — начало, конец, начало и конец петли.
        drawMarker(wx + fValues[kParamStart] * ww, wy, wh, colLime, 0);
        drawMarker(wx + fValues[kParamEnd] * ww, wy, wh, colLime, 1);
        drawMarker(wx + fValues[kParamLoopStart] * ww, wy, wh, Color(255.0f / 255.0f, 190.0f / 255.0f, 60.0f / 255.0f, 1.0f), 2);
        drawMarker(wx + fValues[kParamLoopEnd] * ww, wy, wh, Color(255.0f / 255.0f, 190.0f / 255.0f, 60.0f / 255.0f, 1.0f), 3);
    }

    void drawMarker(float x, float y, float h, const Color& c, int which)
    {
        const bool active = fActiveMarker == which;

        beginPath();
        rect(x - (active ? 1.5f : 1.0f), y, active ? 3.0f : 2.0f, h);
        fillColor(c);
        fill();

        // «Ушко» сверху — за него удобно тянуть.
        beginPath();
        rect(x - 4.0f, y - 3.0f, 8.0f, 6.0f);
        fillColor(c);
        fill();
    }

    void drawSamplePanel()
    {
        const float x = 14.0f, y = 212.0f, w = 612.0f, h = 128.0f;
        panel(x, y, w, h, tr("СЭМПЛ: ГРАНИЦЫ, ПЕТЛЯ, ХВОСТ", "SAMPLE: BOUNDARIES, LOOP, TAIL"));

        // Справа в заголовке — в какой ноте сэмпл. Если тон определить не удалось,
        // честно пишем, что нота выставлена вручную.
        if (!fPeakMin.empty()) {
            std::string noteInfo = std::string(tr("НОТА ", "NOTE ")) + noteNameFromMidi(fValues[kParamRoot]);

            if (fDetectedNote < 0)
                noteInfo += tr(" · вручную", " · manual");

            fontFace("uib");
            fontSize(10.0f);
            textAlign(ALIGN_RIGHT | ALIGN_MIDDLE);
            beginPath();
            fillColor(198, 244, 60, 225);
            textBox(x + w - 268.0f, y + 16.0f, 256.0f, noteInfo.c_str());
            closePath();
        }

        for (const auto& k : fKnobs)
            if (k.y > y && k.y < y + h)
                drawKnob(k);

        for (const auto& t : fToggles)
            if (t.y > y && t.y < y + h)
                drawToggle(t);
    }

    void drawEnvelopePanel()
    {
        const float x = 14.0f, y = 348.0f, w = 612.0f, h = 132.0f;
        panel(x, y, w, h, tr("ОГИБАЮЩАЯ: ОТПУСКАНИЕ ЗАДАЁТ ДЛИНУ ХВОСТА", "ENVELOPE: RELEASE SETS THE TAIL LENGTH"));

        // Справа от ручек рисуется живая кривая: она меняется, пока крутишь
        // регуляторы, — видно форму звука, а не только цифры.
        drawEnvelopeCurve(x + 410.0f, y + 26.0f, 190.0f, 88.0f);

        for (const auto& k : fKnobs)
            if (k.y > y && k.y < y + h)
                drawKnob(k);
    }

    // Кривая огибающей по текущим значениям: задержка, атака, удержание, спад,
    // уровень, отпускание. Длительности сжимаются корнем — иначе при хвосте 8 с
    // остальные стадии выглядели бы вертикальной линией.
    void drawEnvelopeCurve(float x, float y, float w, float h)
    {
        const float delay = std::sqrt(std::max(0.0f, fValues[kParamDelay])) * 0.8f;
        const float attack = std::sqrt(std::max(0.001f, fValues[kParamAttack]));
        const float hold = std::sqrt(std::max(0.0f, fValues[kParamHold])) * 0.8f;
        const float decay = std::sqrt(std::max(0.001f, fValues[kParamDecay]));
        const float sustain = std::min(1.0f, std::max(0.0f, fValues[kParamSustain]));
        const float release = 0.35f + 0.9f * std::sqrt(std::max(0.0f, fValues[kParamRelease]));

        // Короткая полка уровня sustain между спадом и отпусканием.
        const float plateau = 0.28f;

        const float total = delay + attack + hold + decay + plateau + release;

        if (total <= 0.00001f)
            return;

        const float floorY = y + h - 2.0f;
        const float topY = y + 2.0f;
        const float span = floorY - topY;

        auto px = [&](float units) { return x + (units / total) * w; };
        auto py = [&](float level) { return floorY - level * span; };

        float t = 0.0f;

        const float p0x = px(t), p0y = py(0.0f);
        t += delay;
        const float p1x = px(t), p1y = py(0.0f);
        t += attack;
        const float p2x = px(t), p2y = py(1.0f);
        t += hold;
        const float p3x = px(t), p3y = py(1.0f);
        t += decay;
        const float p4x = px(t), p4y = py(sustain);
        t += plateau;
        const float p5x = px(t), p5y = py(sustain);
        t += release;
        const float p6x = px(t), p6y = py(0.0f);

        // Заливка под кривой.
        beginPath();
        moveTo(p0x, p0y);
        lineTo(p1x, p1y);
        lineTo(p2x, p2y);
        lineTo(p3x, p3y);
        lineTo(p4x, p4y);
        lineTo(p5x, p5y);
        lineTo(p6x, p6y);
        lineTo(p6x, floorY);
        lineTo(p0x, floorY);
        closePath();
        fillPaint(linearGradient(0.0f, topY, 0.0f, floorY,
                                 Color(198.0f / 255.0f, 244.0f / 255.0f, 60.0f / 255.0f, 0.22f),
                                 Color(198.0f / 255.0f, 244.0f / 255.0f, 60.0f / 255.0f, 0.02f)));
        fill();

        // Сама кривая.
        beginPath();
        moveTo(p0x, p0y);
        lineTo(p1x, p1y);
        lineTo(p2x, p2y);
        lineTo(p3x, p3y);
        lineTo(p4x, p4y);
        lineTo(p5x, p5y);
        lineTo(p6x, p6y);
        strokeColor(198, 244, 60, 235);
        strokeWidth(2.0f);
        stroke();

        // Опорные точки — по ним видно, где кончается стадия.
        const float dots[5][2] = {{p2x, p2y}, {p3x, p3y}, {p4x, p4y}, {p5x, p5y}, {p6x, p6y}};

        for (const auto& d : dots) {
            beginPath();
            circle(d[0], d[1], 2.4f);
            fillColor(198, 244, 60, 230);
            fill();
        }

        // Базовая линия и подпись.
        beginPath();
        moveTo(x, floorY);
        lineTo(x + w, floorY);
        strokeColor(70, 96, 124, 150);
        strokeWidth(1.0f);
        stroke();
    }

    void drawVoicePanel()
    {
        const float x = 14.0f, y = 488.0f, w = 612.0f, h = 138.0f;
        panel(x, y, w, h, tr("ФИЛЬТР, ГОЛОСА И УРОВЕНЬ", "FILTER, VOICES AND LEVEL"));

        for (const auto& k : fKnobs)
            if (k.y > y && k.y < y + h)
                drawKnob(k);
    }

    void drawKnob(const Knob& k)
    {
        const ParamInfo& pi = info(k.param);
        const float value = fValues[k.param];
        const float span = pi.max - pi.min;
        const float norm = span > 0.0f ? (value - pi.min) / span : 0.0f;
        const float angle = -2.356194f + norm * 4.712389f; // от -135° до +135°

        // Корпус ручки с градиентом.
        beginPath();
        circle(k.x, k.y, k.r);
        fillPaint(boxGradient(k.x - k.r, k.y - k.r, k.r * 2.0f, k.r * 2.0f, k.r, 10.0f,
                              Color(38.0f / 255.0f, 56.0f / 255.0f, 82.0f / 255.0f, 1.0f),
                              Color(10.0f / 255.0f, 18.0f / 255.0f, 30.0f / 255.0f, 1.0f)));
        fill();

        beginPath();
        circle(k.x, k.y, k.r);
        strokeColor(90, 140, 190, 70);
        strokeWidth(1.0f);
        stroke();

        // Дуга-индикатор: рисуем отрезками, чтобы не зависеть от констант направления.
        const float arcR = k.r + 6.0f;
        const int steps = 36;
        const int litSteps = (int)(norm * steps);

        for (int i = 0; i < steps; ++i) {
            const float a0 = -2.356194f + (float)i / steps * 4.712389f;
            const float a1 = -2.356194f + (float)(i + 1) / steps * 4.712389f;

            beginPath();
            moveTo(k.x + std::cos(a0) * arcR, k.y + std::sin(a0) * arcR);
            lineTo(k.x + std::cos(a1) * arcR, k.y + std::sin(a1) * arcR);
            strokeColor(i < litSteps ? 198 : 60, i < litSteps ? 244 : 90, i < litSteps ? 60 : 120, i < litSteps ? 235 : 110);
            strokeWidth(3.0f);
            stroke();
        }

        // Указатель.
        beginPath();
        moveTo(k.x, k.y);
        lineTo(k.x + std::cos(angle) * (k.r - 6.0f), k.y + std::sin(angle) * (k.r - 6.0f));
        strokeColor(198, 244, 60, 255);
        strokeWidth(2.5f);
        stroke();

        fontFace("ui");
        fontSize(9.5f);
        textAlign(ALIGN_CENTER | ALIGN_TOP);
        beginPath();
        fillColor(146, 172, 200, 255);
        textBox(k.x - 40.0f, k.y + k.r + 8.0f, 80.0f, labelOf(k));
        closePath();

        fontSize(9.0f);
        beginPath();
        fillColor(198, 244, 60, 190);
        textBox(k.x - 40.0f, k.y + k.r + 20.0f, 80.0f, formatValue(k.param, value).c_str());
        closePath();
    }

    void drawToggle(const Toggle& t)
    {
        const bool on = fValues[t.param] > 0.5f;

        beginPath();
        roundedRect(t.x, t.y, t.w, t.h, t.h * 0.5f);
        if (on)
            fillPaint(linearGradient(t.x, t.y, t.x + t.w, t.y,
                                     Color(214.0f / 255.0f, 255.0f / 255.0f, 96.0f / 255.0f, 1.0f),
                                     Color(160.0f / 255.0f, 206.0f / 255.0f, 44.0f / 255.0f, 1.0f)));
        else
            fillColor(22, 36, 54, 255);
        fill();

        beginPath();
        roundedRect(t.x + 0.5f, t.y + 0.5f, t.w - 1.0f, t.h - 1.0f, t.h * 0.5f);
        strokeColor(on ? 20 : 90, on ? 40 : 130, on ? 20 : 170, on ? 120 : 80);
        strokeWidth(1.0f);
        stroke();

        // Кружок-переключатель внутри.
        beginPath();
        circle(on ? t.x + t.w - t.h * 0.5f : t.x + t.h * 0.5f, t.y + t.h * 0.5f, t.h * 0.5f - 3.0f);
        fillColor(on ? 12 : 60, on ? 22 : 88, on ? 18 : 118, 255);
        fill();

        fontFace("ui");
        fontSize(9.0f);
        textAlign(ALIGN_CENTER | ALIGN_TOP);
        beginPath();
        fillColor(on ? 235 : 140, on ? 255 : 165, on ? 190 : 195, 255);
        textBox(t.x - 12.0f, t.y + t.h + 4.0f, t.w + 24.0f, labelOf(t));
        closePath();
    }

    void drawBrowser()
    {
        const float x = 640.0f, y = 54.0f, w = 326.0f, h = 572.0f;
        panel(x, y, w, h, tr("БИБЛИОТЕКА СЭМПЛОВ", "SAMPLE LIBRARY"));

        // Кнопка добавления папки живёт в массиве кнопок: так она сама получает
        // подсветку под курсором и обрабатывается тем же кодом, что и шапка.
        constexpr float kFoldersButtonW = 84.0f;
        const float searchW = w - 20.0f - kFoldersButtonW - 8.0f;

        // Поле поиска.
        beginPath();
        roundedRect(x + 10.0f, y + 28.0f, searchW, 24.0f, 5.0f);
        fillColor(6, 11, 19, 255);
        fill();
        beginPath();
        roundedRect(x + 10.5f, y + 28.5f, searchW - 1.0f, 23.0f, 5.0f);
        strokeColor(fSearchActive ? 198 : 70, fSearchActive ? 244 : 110, fSearchActive ? 60 : 160, 150);
        strokeWidth(1.0f);
        stroke();

        fontFace("ui");
        fontSize(10.5f);
        textAlign(ALIGN_LEFT | ALIGN_MIDDLE);
        beginPath();
        fillColor(fSearch.empty() ? 90 : 230, fSearch.empty() ? 110 : 244, fSearch.empty() ? 135 : 200, 255);
        textBox(x + 18.0f, y + 40.0f, searchW - 24.0f,
                fSearch.empty() ? (fSearchActive ? "" : tr("поиск по всем папкам…", "search all folders…")) : fSearch.c_str());
        closePath();

        if (fSearchActive) {
            beginPath();
            fillColor(198, 244, 60, 220);
            rect(x + 18.0f, y + 34.0f, 1.5f, 14.0f);
            fill();
        }

        // Кнопка «+ ПАПКА».
        for (const auto& b : fButtons) {
            if (b.action == 4)
                drawButton(b);
        }

        // Список.
        const float listX = x + 8.0f, listY = y + 60.0f, listW = w - 16.0f, listH = h - 96.0f;
        const float rowH = 20.0f;
        const float thumbW = 42.0f;   // ширина миниатюры в конце файловой строки

        beginPath();
        roundedRect(listX, listY, listW, listH, 6.0f);
        fillColor(5, 9, 16, 210);
        fill();

        int first = (int)(fScroll / rowH);

        // Обрезка по области списка: NanoVG не режет сам, и без scissor последние
        // строки вылезали на подсказку под списком.
        save();
        scissor(listX, listY, listW, listH);

        for (int i = first; i < (int)fNodes.size(); ++i) {
            const float rowY = listY + i * rowH - fScroll;

            if (rowY > listY + listH)
                break;

            if (rowY + rowH < listY)
                continue;

            const Node& n = fNodes[i];
            const bool selected = i == fSelected;

            if (selected) {
                beginPath();
                rect(listX, rowY, listW, rowH);
                fillColor(198, 244, 60, 34);
                fill();

                beginPath();
                rect(listX, rowY, 2.5f, rowH);
                fillColor(198, 244, 60, 240);
                fill();
            }

            // Отступ считается от левого края списка: раньше он прибавлялся к нулю
            // координат окна, и строки ложились поверх левых панелей.
            const float indent = 8.0f + n.depth * 12.0f;
            const float rowX = listX + indent;

            if (n.isDir) {
                // Треугольник раскрытия.
                beginPath();
                if (n.expanded) {
                    moveTo(rowX, rowY + 8.0f);
                    lineTo(rowX + 8.0f, rowY + 8.0f);
                    lineTo(rowX + 4.0f, rowY + 13.0f);
                } else {
                    moveTo(rowX, rowY + 6.0f);
                    lineTo(rowX + 5.0f, rowY + 10.0f);
                    lineTo(rowX, rowY + 14.0f);
                }
                fillColor(198, 244, 60, 210);
                fill();
            } else {
                beginPath();
                rect(rowX + 1.0f, rowY + 7.0f, 6.0f, 8.0f);
                fillColor(110, 160, 210, 190);
                fill();
            }

            const float nameW = listW - indent - 16.0f - (n.isDir ? 0.0f : thumbW + 8.0f);

            fontFace("ui");
            fontSize(10.5f);
            textAlign(ALIGN_LEFT | ALIGN_MIDDLE);
            beginPath();
            if (n.isDir)
                fillColor(190, 210, 232, 255);
            else
                fillColor(150, 176, 204, 255);
            textBox(rowX + 14.0f, rowY + rowH * 0.5f, nameW, n.name.c_str());
            closePath();

            if (!n.isDir) {
                // Миниатюра: если она уже посчитана — рисуем, иначе ставим файл
                // в очередь на расчёт в простое и показываем тонкую линию.
                const auto it = fThumbs.find(n.path);
                const float tx = listX + listW - thumbW - 6.0f;
                const float ty = rowY + 4.0f;
                const float th = rowH - 8.0f;

                if (it != fThumbs.end()) {
                    const std::vector<float>& peaks = it->second;
                    const float barW = thumbW / (float)std::max<size_t>(1, peaks.size());

                    for (size_t k = 0; k < peaks.size(); ++k) {
                        const float a = std::min(1.0f, peaks[k]);
                        const float barH = std::max(1.0f, a * th);
                        beginPath();
                        rect(tx + k * barW, ty + (th - barH) * 0.5f, std::max(1.0f, barW - 0.6f), barH);
                        fillColor(120, (int)(170 + 60 * a), 210, (int)(120 + 90 * a));
                        fill();
                    }
                } else {
                    // Файл ещё не читали — очередь на миниатюру (не более 64 в работе).
                    if (fThumbTried.count(n.path) == 0 && fThumbQueue.size() < 64
                        && std::find(fThumbQueue.begin(), fThumbQueue.end(), n.path) == fThumbQueue.end())
                        fThumbQueue.push_back(n.path);

                    beginPath();
                    rect(tx, ty + th * 0.5f - 0.5f, thumbW, 1.0f);
                    fillColor(70, 96, 124, 160);
                    fill();
                }
            }
        }

        restore();

        // Подсказка внизу панели.
        fontFace("ui");
        fontSize(9.0f);
        textAlign(ALIGN_LEFT | ALIGN_MIDDLE);
        beginPath();
        fillColor(96, 118, 144, 255);
        textBox(x + 12.0f, y + h - 16.0f, 196.0f, tr("клик — превью, двойной — загрузить", "click to preview, double-click to load"));
        closePath();
    }

    // ------------------------------------------------------------ события
    bool onMouse(const MouseEvent& ev) override
    {
        // Правая кнопка и клик колесом по строке библиотеки — открыть файл
        // в Проводнике Windows. Оттуда сэмпл удобно перетащить на дорожку вручную.
        if (ev.button == 2 || ev.button == 3) {
            if (!ev.press)
                return false;

            float mx = (float)ev.pos.getX(), my = (float)ev.pos.getY();
            updateUiTransform((float)getWidth(), (float)getHeight());
            toUiCoords(mx, my);

            const float listX = 648.0f, listY = 114.0f, listW = 302.0f, listH = 476.0f;
            const float rowH = 20.0f;

            if (mx > listX && mx < listX + listW && my > listY && my < listY + listH) {
                const int index = (int)((my - listY + fScroll) / rowH);

                if (index >= 0 && index < (int)fNodes.size())
                    revealInExplorer(fNodes[(size_t)index].path);
            }

            return true;
        }

        if (ev.button != 1)
            return false;

        if (ev.press) {
            float mx = (float)ev.pos.getX(), my = (float)ev.pos.getY();
            updateUiTransform((float)getWidth(), (float)getHeight());
            toUiCoords(mx, my);

            fSearchActive = (mx > 650.0f && mx < 864.0f && my > 82.0f && my < 106.0f);

            for (size_t i = 0; i < fButtons.size(); ++i) {
                const Button& b = fButtons[i];

                if (mx >= b.x && mx <= b.x + b.w && my >= b.y && my <= b.y + b.h) {
                    doAction(b.action);
                    return true;
                }
            }

            for (const auto& k : fKnobs) {
                const float dx = mx - k.x, dy = my - k.y;

                if (dx * dx + dy * dy <= (k.r + 8.0f) * (k.r + 8.0f)) {
                    fActiveKnob = (int)k.param;
                    fDragStartY = my;
                    fDragStartValue = fValues[k.param];
                    editParameter(k.param, true);
                    return true;
                }
            }

            for (const auto& t : fToggles) {
                if (mx >= t.x && mx <= t.x + t.w && my >= t.y && my <= t.y + t.h) {
                    editParameter(t.param, true);
                    setParam(t.param, fValues[t.param] > 0.5f ? 0.0f : 1.0f);
                    editParameter(t.param, false);
                    repaint();
                    return true;
                }
            }

            // Маркеры волновой формы.
            const int marker = hitMarker(mx, my);

            if (marker >= 0) {
                fActiveMarker = marker;
                return true;
            }

            // Строки браузера.
            if (mx > 648.0f && mx < 958.0f && my > 114.0f && my < 594.0f) {
                const int index = (int)((my - 114.0f + fScroll) / 20.0f);

                if (index >= 0 && index < (int)fNodes.size())
                    handleBrowserClick(index);

                return true;
            }

            return false;
        }

        // Отпускание кнопки.
        if (fActiveKnob >= 0) {
            editParameter((uint32_t)fActiveKnob, false);
            fActiveKnob = -1;
        }

        fActiveMarker = -1;
        return false;
    }

    bool onMotion(const MotionEvent& ev) override
    {
        float mx = (float)ev.pos.getX(), my = (float)ev.pos.getY();
        updateUiTransform((float)getWidth(), (float)getHeight());
        toUiCoords(mx, my);

        if (fActiveKnob >= 0) {
            const uint32_t index = (uint32_t)fActiveKnob;
            const ParamInfo& pi = info(index);
            const float span = pi.max - pi.min;

            // Верх — больше, низ — меньше. Сдвиг мыши на 200 пикселей проходит
            // весь диапазон настройки.
            const float delta = (fDragStartY - my) / 200.0f * span;

            float value = fDragStartValue + delta;

            if (pi.isInt) value = std::round(value);
            if (value < pi.min) value = pi.min;
            if (value > pi.max) value = pi.max;

            setParam(index, value);
            repaint();
            return true;
        }

        if (fActiveMarker >= 0) {
            const float wx = 24.0f, ww = 592.0f;
            float norm = (mx - wx) / ww;
            if (norm < 0.0f) norm = 0.0f;
            if (norm > 1.0f) norm = 1.0f;

            switch (fActiveMarker) {
            case 0: setParam(kParamStart, norm); break;
            case 1: setParam(kParamEnd, norm); break;
            case 2: setParam(kParamLoopStart, norm); break;
            case 3: setParam(kParamLoopEnd, norm); break;
            default: break;
            }

            repaint();
            return true;
        }

        // Подсветка кнопок под курсором.
        int hover = 0;
        for (const auto& b : fButtons) {
            if (mx >= b.x && mx <= b.x + b.w && my >= b.y && my <= b.y + b.h) {
                hover = b.action;
                break;
            }
        }

        if (hover != fHoverAction) {
            fHoverAction = hover;
            repaint();
        }

        return false;
    }

    bool onScroll(const ScrollEvent& ev) override
    {
        float mx = (float)ev.pos.getX(), my = (float)ev.pos.getY();
        updateUiTransform((float)getWidth(), (float)getHeight());
        toUiCoords(mx, my);

        if (mx > 640.0f && mx < 966.0f && my > 110.0f && my < 600.0f) {
            const float maxScroll = std::max(0.0f, (float)fNodes.size() * 20.0f - 480.0f);
            fScroll -= (float)ev.delta.getY() * 30.0f;
            if (fScroll < 0.0f) fScroll = 0.0f;
            if (fScroll > maxScroll) fScroll = maxScroll;
            repaint();
            return true;
        }

        return false;
    }

    bool onKeyboard(const KeyboardEvent& ev) override
    {
        if (!ev.press)
            return false;

        // Коды стрелок из pugl: ими листается библиотека без мыши.
        constexpr uint kKeyLeft  = 0xE035u;
        constexpr uint kKeyUp    = 0xE036u;
        constexpr uint kKeyRight = 0xE037u;
        constexpr uint kKeyDown  = 0xE038u;

        // Стрелки вверх/вниз листают список и сразу проигрывают превью сэмпла,
        // влево/вправо раскрывают и закрывают папки. Это работает и при активном
        // поиске: набранный фильтр остаётся, а по результатам можно ходить стрелками.
        if (ev.key == kKeyDown) {
            moveSelection(+1);
            return true;
        }

        if (ev.key == kKeyUp) {
            moveSelection(-1);
            return true;
        }

        if (ev.key == kKeyLeft) {
            collapseOrGoToParent();
            return true;
        }

        if (ev.key == kKeyRight) {
            expandSelectedFolder();
            return true;
        }

        if (!fSearchActive) {
            // Enter загружает выбранный файл даже без фокуса в поиске.
            if (ev.key == '\r' && fSelected >= 0 && fSelected < (int)fNodes.size()
                && !fNodes[(size_t)fSelected].isDir) {
                loadSelected();
                return true;
            }
            return false;
        }

        if (ev.key == 8) { // Backspace
            if (!fSearch.empty()) {
                fSearch.pop_back();
                rebuildBrowser();
                repaint();
            }
            return true;
        }

        if (ev.key == '\r') {
            if (fSelected >= 0 && fSelected < (int)fNodes.size() && !fNodes[(size_t)fSelected].isDir)
                loadSelected();
            else
                fSearchActive = false;
            repaint();
            return true;
        }

        if (ev.key == 27) { // Esc
            fSearchActive = false;
            repaint();
            return true;
        }

        if (ev.key >= 32 && ev.key < 127) {
            fSearch.push_back((char)ev.key);
            rebuildBrowser();
            repaint();
            return true;
        }

        return false;
    }

private:
    // Системный диалог открытия файла. Возвращает путь или nullptr при отмене.
    // Тексты в исходнике — UTF-8, а диалоги Windows (ANSI-варианты) ждут
    // системную кодировку. Без этого заголовок и фильтр показывались мусором.
    static std::string utf8ToAnsi(const char* text)
    {
        if (text == nullptr || text[0] == '\0')
            return std::string();

        const int wlen = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
        if (wlen <= 1)
            return std::string();

        std::wstring wide((size_t)wlen, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text, -1, &wide[0], wlen);

        const int alen = WideCharToMultiByte(CP_ACP, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (alen <= 1)
            return std::string();

        std::string ansi((size_t)alen, '\0');
        WideCharToMultiByte(CP_ACP, 0, wide.c_str(), -1, &ansi[0], alen, nullptr, nullptr);

        // WideCharToMultiByte кладёт завершающий ноль — он не нужен в std::string.
        if (!ansi.empty() && ansi.back() == '\0')
            ansi.pop_back();

        return ansi;
    }

    const char* openFileDialog()
    {
        static char buffer[1024];
        buffer[0] = '\0';

        // Фильтр собирается из UTF-8-литералов и переводится в системную кодировку;
        // разделители — нули, поэтому строки конвертируются по отдельности.
        static const std::string filter =
            utf8ToAnsi("Сэмплы (*.wav;*.flac;*.mp3)") + '\0' + "*.wav;*.flac;*.mp3" + '\0' +
            utf8ToAnsi("Все файлы") + '\0' + "*.*" + '\0';

        static const std::string title = utf8ToAnsi("Выберите сэмпл");

        OPENFILENAMEA ofn;
        std::memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrTitle = title.empty() ? nullptr : title.c_str();
        ofn.lpstrFile = buffer;
        ofn.nMaxFile = sizeof(buffer);
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

        return GetOpenFileNameA(&ofn) ? buffer : nullptr;
    }

    static double nowSeconds()
    {
        using clock = std::chrono::steady_clock;
        return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
    }

    // ------------------------------------------------------------ язык
    // Интерфейс двуязычный: русские подписи для местных, английские — чтобы
    // плагином могли пользоваться звукорежиссёры по всему миру.
    const char* labelOf(const Knob& k) const { return fEnglish ? k.en : k.ru; }
    const char* labelOf(const Toggle& t) const { return fEnglish ? t.en : t.ru; }
    const char* labelOf(const Button& b) const { return fEnglish ? b.en : b.ru; }

    const char* tr(const char* ru, const char* en) const { return fEnglish ? en : ru; }

    static std::string uiConfigPath()
    {
        const char* appData = std::getenv("APPDATA");

        if (appData != nullptr && appData[0] != '\0')
            return std::string(appData) + "\\SandSampler\\ui.txt";

        return std::string("SandSampler-ui.txt");
    }

    void loadUiConfig()
    {
        std::ifstream in(uiConfigPath());

        if (!in)
            return;

        std::string line;

        while (std::getline(in, line)) {
            if (line.rfind("lang=", 0) == 0)
                fEnglish = line.substr(5, 2) == "en";
        }
    }

    void saveUiConfig() const
    {
        const std::string path = uiConfigPath();
        std::error_code ec;

        fs::path parent = fs::path(path).parent_path();
        if (!parent.empty())
            fs::create_directories(parent, ec);

        std::ofstream out(path, std::ios::trunc);

        if (!out)
            return;

        out << "lang=" << (fEnglish ? "en" : "ru") << "\n";
    }

    void toggleLanguage()
    {
        fEnglish = !fEnglish;
        saveUiConfig();
        repaint();
    }

    // ------------------------------------------------------------ действия
    void doAction(int action)
    {
        if (action == 1) {
            // Выбор файла: открываем системный диалог Windows и сразу грузим.
            if (const char* path = openFileDialog()) {
                setState("sample", path);
                fSamplePath = path;
                loadWaveform(fSamplePath);
                repaint();
            }
        } else if (action == 2) {
            setState("preview", "");
        } else if (action == 3) {
            loadSelected();
        } else if (action == 4) {
            // Кнопка «+ ПАПКА» в панели библиотеки: добавить корень поиска.
            addRoot(openFolderDialog());
        } else if (action == 5) {
            // Переключатель языка RU / EN.
            toggleLanguage();
        } else if (action == 6) {
            // Показать выбранный файл в Проводнике Windows.
            if (fSelected >= 0 && fSelected < (int)fNodes.size())
                revealInExplorer(fNodes[(size_t)fSelected].path);
            else if (!fSamplePath.empty())
                revealInExplorer(fSamplePath);
        }
    }

    void loadSelected()
    {
        if (fSelected >= 0 && fSelected < (int)fNodes.size() && !fNodes[(size_t)fSelected].isDir) {
            setState("sample", fNodes[(size_t)fSelected].path.c_str());
            fSamplePath = fNodes[(size_t)fSelected].path;
            loadWaveform(fSamplePath);
            repaint();
        }
    }

    void handleBrowserClick(int index)
    {
        const double now = nowSeconds();

        if (index == fSelected && now - fLastClickTime < 0.4) {
            // Двойной клик по файлу — загрузка в сэмплер.
            if (!fNodes[(size_t)index].isDir)
                loadSelected();

            fLastClickTime = 0.0;
            return;
        }

        fLastClickTime = now;
        fSelected = index;
        fSelectedPath = fNodes[(size_t)index].path;

        if (fNodes[(size_t)index].isDir) {
            // Один клик по папке — раскрыть или свернуть её.
            toggleDir(index);
        } else {
            // Один клик по файлу — прослушивание, как в браузере FL Studio.
            setState("preview", fNodes[(size_t)index].path.c_str());
        }

        repaint();
    }

    // ------------------------------------------------------------ клавиатура
    // Выбор строки стрелками. На файле сразу звучит превью — так сэмплы
    // перебираются на слух, а Enter ставит выбранный в сэмплер.
    void moveSelection(int step)
    {
        if (fNodes.empty())
            return;

        int index = fSelected;

        if (index < 0)
            index = step > 0 ? -1 : (int)fNodes.size();

        int next = index + step;

        if (next < 0)
            next = 0;

        if (next >= (int)fNodes.size())
            next = (int)fNodes.size() - 1;

        if (next == fSelected)
            return;

        fSelected = next;
        fSelectedPath = fNodes[(size_t)next].path;

        if (!fNodes[(size_t)next].isDir)
            setState("preview", fNodes[(size_t)next].path.c_str());

        ensureSelectionVisible();
        repaint();
    }

    // Список должен прокрутиться за выбором, иначе стрелки «уходят» за границу.
    void ensureSelectionVisible()
    {
        const float rowH = 20.0f;
        const float listH = 476.0f;   // высота области списка при h = 572

        const float top = (float)fSelected * rowH;
        const float bottom = top + rowH;

        if (top < fScroll)
            fScroll = top;
        else if (bottom > fScroll + listH)
            fScroll = bottom - listH;

        if (fScroll < 0.0f)
            fScroll = 0.0f;
    }

    // Стрелка влево: папку свернуть, с файла — перейти к его папке.
    void collapseOrGoToParent()
    {
        if (fSelected < 0 || fSelected >= (int)fNodes.size())
            return;

        const Node& node = fNodes[(size_t)fSelected];

        if (node.isDir) {
            if (fExpanded.count(node.path) != 0) {
                fExpanded.erase(node.path);
                rebuildBrowser();
                repaint();
            }
            return;
        }

        for (int i = fSelected - 1; i >= 0; --i) {
            if (fNodes[(size_t)i].isDir && fNodes[(size_t)i].depth < node.depth) {
                fSelected = i;
                fSelectedPath = fNodes[(size_t)i].path;
                ensureSelectionVisible();
                repaint();
                return;
            }
        }
    }

    // Стрелка вправо: раскрыть выбранную папку.
    void expandSelectedFolder()
    {
        if (fSelected < 0 || fSelected >= (int)fNodes.size())
            return;

        const Node& node = fNodes[(size_t)fSelected];

        if (!node.isDir || fExpanded.count(node.path) != 0)
            return;

        fExpanded.insert(node.path);
        rebuildBrowser();
        repaint();
    }

    void toggleDir(int index)
    {
        const Node& n = fNodes[(size_t)index];

        if (fExpanded.count(n.path) != 0)
            fExpanded.erase(n.path);
        else
            fExpanded.insert(n.path);

        rebuildBrowser();
    }

    void setParam(uint32_t index, float value) { fValues[index] = value; setParameterValue(index, value); }

    // ------------------------------------------------------------ браузер

    // Настройки библиотеки живут отдельно от хоста: список папок — это привычка
    // пользователя, а не свойство проекта, поэтому файл лежит в %APPDATA%.
    static std::string rootsConfigPath()
    {
        const char* appData = std::getenv("APPDATA");

        if (appData != nullptr && appData[0] != '\0')
            return std::string(appData) + "\\SandSampler\\library.txt";

        return std::string("SandSampler-library.txt");
    }

    void loadRoots()
    {
        fRoots.clear();

        std::ifstream in(rootsConfigPath());
        bool droppedOldRoots = false;

        if (in) {
            std::string line;

            while (std::getline(in, line)) {
                // Убираем \r от файлов, записанных в текстовом режиме.
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
                    line.pop_back();

                if (line.empty())
                    continue;

                // Старая запись могла добавить пресеты FL Studio. Их больше не
                // показываем: это не сэмплы, а патчи самого FL.
                if (line.find("Image-Line") != std::string::npos
                    && line.find("Patches") != std::string::npos) {
                    droppedOldRoots = true;
                    continue;
                }

                std::error_code ec;
                if (!fs::exists(line, ec) || !fs::is_directory(line, ec))
                    continue;

                if (std::find(fRoots.begin(), fRoots.end(), line) == fRoots.end())
                    fRoots.push_back(line);
            }
        }

        if (fRoots.empty())
            buildDefaultRoots();

        // Корни показываются раскрытыми: так сразу видно содержимое первой папки.
        for (const auto& root : fRoots)
            fExpanded.insert(root);

        // Чистим файл настроек, чтобы выброшенный путь больше не появлялся.
        if (droppedOldRoots)
            saveRoots();
    }

    void saveRoots() const
    {
        const std::string path = rootsConfigPath();
        std::error_code ec;

        fs::path parent = fs::path(path).parent_path();
        if (!parent.empty())
            fs::create_directories(parent, ec);

        std::ofstream out(path, std::ios::trunc);

        if (!out)
            return;

        for (const auto& root : fRoots)
            out << root << "\n";
    }

    // Добавление папки — единственный способ сказать плагину, где искать сэмплы.
    void addRoot(const std::string& dir)
    {
        if (dir.empty())
            return;

        std::error_code ec;
        if (!fs::is_directory(dir, ec))
            return;

        if (std::find(fRoots.begin(), fRoots.end(), dir) != fRoots.end())
            return;

        fRoots.push_back(dir);
        fExpanded.insert(dir);
        fSearch.clear();
        fScroll = 0.0f;
        saveRoots();
        rebuildBrowser();
        repaint();
    }

        void removeRootAt(size_t index)
    {
        if (index >= fRoots.size())
            return;

        fExpanded.erase(fRoots[index]);
        fRoots.erase(fRoots.begin() + (std::ptrdiff_t)index);
        saveRoots();
        rebuildBrowser();
        repaint();
    }

    // Открыть файл (или папку) в Проводнике Windows с выделением.
    // Правая кнопка по строке библиотеки: оттуда сэмпл удобно перетащить
    // на дорожку хоста вручную.
    void revealInExplorer(const std::string& path)
    {
        if (path.empty())
            return;

        // SHOpenFolderAndSelectItems требует инициализированного COM,
        // а поток интерфейса плагина его не инициализирует.
        static bool comReady = false;

        if (!comReady) {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            comReady = true;
        }

        std::error_code ec;
        const bool isDir = fs::is_directory(path, ec);

        // Для папки выделение не нужно — открываем её саму.
        if (!isDir) {
            LPITEMIDLIST pidl = ILCreateFromPathA(path.c_str());

            if (pidl != nullptr) {
                SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
                ILFree(pidl);
                return;
            }
        }

        // Запасной путь: открыть папку в новом окне Проводника.
        const std::string target = isDir ? path : fs::path(path).parent_path().string();

        if (!target.empty())
            ShellExecuteA(nullptr, "open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    // Системный диалог выбора папки: пользователь указывает корень библиотеки.
    std::string openFolderDialog()
    {
        char display[MAX_PATH] = {};
        const std::string title = utf8ToAnsi("Выберите папку с сэмплами");

        BROWSEINFOA info = {};
        info.lpszTitle = title.c_str();
        info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
        info.pszDisplayName = display;

        LPITEMIDLIST idList = SHBrowseForFolderA(&info);

        if (idList == nullptr)
            return std::string();

        char path[MAX_PATH] = {};
        const bool ok = SHGetPathFromIDListA(idList, path) != FALSE;
        CoTaskMemFree(idList);

        return ok ? std::string(path) : std::string();
    }

    void buildDefaultRoots()
    {
        if (!fRoots.empty())
            return;

        // Только папка с сэмплами. Библиотеку FL Studio (Data/Patches) не добавляем:
        // это пресеты самого FL, и в списке сэмплов они только мешают.
        std::error_code ec;
        if (fs::is_directory("D:/pesochnica/ams/samples", ec))
            fRoots.push_back("D:/pesochnica/ams/samples");
    }

    void rebuildBrowser()
    {
        fNodes.clear();

        // При активном поиске показываем плоский список совпадений по всем корням:
        // дерево в этом случае только мешает.
        if (!fSearch.empty()) {
            std::string needle = fSearch;
            std::transform(needle.begin(), needle.end(), needle.begin(),
                           [](unsigned char c) { return (char)std::tolower(c); });

            for (const auto& root : fRoots) {
                std::error_code ec;
                if (!fs::exists(root, ec))
                    continue;

                for (auto it = fs::recursive_directory_iterator(
                         root, fs::directory_options::skip_permission_denied, ec);
                     it != fs::recursive_directory_iterator(); it.increment(ec)) {
                    if (ec)
                        break;

                    if (fNodes.size() >= 400)
                        break;

                    if (!it->is_regular_file(ec))
                        continue;

                    const std::string name = it->path().filename().string();

                    if (!sand::isAudioExtension(name))
                        continue;

                    std::string lower = name;
                    std::transform(lower.begin(), lower.end(), lower.begin(),
                                   [](unsigned char c) { return (char)std::tolower(c); });

                    if (lower.find(needle) == std::string::npos)
                        continue;

                    Node node;
                    node.path = it->path().string();
                    node.name = name;
                    node.depth = 0;
                    node.isDir = false;
                    node.expanded = false;
                    fNodes.push_back(node);
                }
            }

            fSelected = fNodes.empty() ? -1 : 0;
            return;
        }

        for (const auto& root : fRoots) {
            std::error_code ec;
            if (!fs::exists(root, ec))
                continue;

            Node node;
            node.path = root;
            node.name = fs::path(root).filename().string();
            if (node.name.empty()) node.name = root;
            node.depth = 0;
            node.isDir = true;
            node.expanded = fExpanded.count(root) != 0;
            fNodes.push_back(node);

            if (node.expanded)
                appendChildren(node.path, 1);
        }

        // Выбор держим по пути: после раскрытия папки индексы сдвигаются.
        fSelected = -1;

        if (!fSelectedPath.empty()) {
            for (size_t i = 0; i < fNodes.size(); ++i) {
                if (fNodes[i].path == fSelectedPath) {
                    fSelected = (int)i;
                    break;
                }
            }
        }

        if (fSelected >= (int)fNodes.size())
            fSelected = -1;
    }

    void appendChildren(const std::string& dir, int depth)
    {
        // Глубже пяти уровней не ходим: библиотеки сэмплов редко бывают глубже,
        // а рекурсия по всему диску заморозила бы интерфейс.
        if (depth > 5)
            return;

        std::error_code ec;
        std::vector<fs::directory_entry> dirs, files;

        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.is_directory(ec)) {
                const std::string name = entry.path().filename().string();
                // Служебные папки не нужны в списке сэмплов.
                if (name.empty() || name[0] == '.')
                    continue;
                dirs.push_back(entry);
            } else if (sand::isAudioExtension(entry.path().filename().string())) {
                files.push_back(entry);
            }
        }

        auto byName = [](const fs::directory_entry& a, const fs::directory_entry& b) {
            return a.path().filename().string() < b.path().filename().string();
        };

        std::sort(dirs.begin(), dirs.end(), byName);
        std::sort(files.begin(), files.end(), byName);

        for (const auto& d : dirs) {
            Node node;
            node.path = d.path().string();
            node.name = d.path().filename().string();
            node.depth = depth;
            node.isDir = true;
            node.expanded = fExpanded.count(node.path) != 0;
            fNodes.push_back(node);

            // Раскрытая папка сразу показывает своё содержимое — это и есть
            // навигация по библиотеке.
            if (node.expanded)
                appendChildren(node.path, depth + 1);
        }

        for (const auto& f : files) {
            Node node;
            node.path = f.path().string();
            node.name = f.path().filename().string();
            node.depth = depth;
            node.isDir = false;
            node.expanded = false;
            fNodes.push_back(node);
        }
    }

    // Одна миниатюра за вызов: интерфейс не должен замирать на больших папках.
    void uiIdle() override
    {
        if (fThumbQueue.empty())
            return;

        const std::string path = fThumbQueue.front();
        fThumbQueue.pop_front();

        if (fThumbs.count(path) != 0 || fThumbTried.count(path) != 0)
            return;

        fThumbTried.insert(path);

        std::error_code ec;
        const auto size = fs::file_size(path, ec);

        // Файлы больше 40 МБ не рисуем миниатюрой: чтение займёт слишком много времени.
        if (ec || size > 40u * 1024u * 1024u)
            return;

        if (auto sample = sand::loadAudioFile(path)) {
            std::vector<float> minv, maxv;
            sand::computePeaks(sample, 32, minv, maxv);

            std::vector<float> thumb(32, 0.0f);

            for (size_t i = 0; i < thumb.size() && i < minv.size(); ++i)
                thumb[i] = std::max(std::fabs(minv[i]), std::fabs(maxv[i]));

            fThumbs[path] = std::move(thumb);
            repaint();
        }
    }


    void loadWaveform(const std::string& path)
    {
        fPeakMin.clear();
        fPeakMax.clear();
        fDetectedNote = -1;
        fSampleSeconds = 0.0;

        if (path.empty())
            return;

        if (auto sample = sand::loadAudioFile(path)) {
            sand::computePeaks(sample, 900, fPeakMin, fPeakMax);

            fSampleSeconds = sample->sourceRate > 0.0
                           ? (double)sample->left.size() / sample->sourceRate
                           : 0.0;

            // Автоопределение корневой ноты: пиано-ролл играет от неё, и если
            // сэмпл записан не в C, без этого он звучит на полтора тона мимо.
            fDetectedNote = sand::detectRootNote(sample);

            if (fDetectedNote >= 0)
                setParam(kParamRoot, (float)fDetectedNote);
        }
    }

    // ------------------------------------------------------------ разметка
    void buildLayout()
    {
        // Кнопка языка стоит отдельно слева от основных кнопок шапки.
        fButtons.push_back({5, "RU", "EN", 596.0f, 11.0f, 40.0f, 24.0f});
        fButtons.push_back({1, "ЗАГРУЗИТЬ", "LOAD", 700.0f, 11.0f, 92.0f, 24.0f});
        fButtons.push_back({3, "В ДОРОЖКУ", "TO TRACK", 798.0f, 11.0f, 92.0f, 24.0f});
        fButtons.push_back({2, "СТОП", "STOP", 896.0f, 11.0f, 60.0f, 24.0f});
        // Добавление папки библиотеки: кнопка стоит справа от поля поиска.
        fButtons.push_back({4, "+ ПАПКА", "+ FOLDER", 872.0f, 82.0f, 84.0f, 24.0f});
        // Открыть выбранный файл в Проводнике: то же, что правая кнопка мыши,
        // но доступно и там, где хост не передаёт правую кнопку в плагин.
        fButtons.push_back({6, "В ПРОВОДНИК", "REVEAL", 850.0f, 598.0f, 106.0f, 18.0f});

        // Панель «СЭМПЛ» (y 212..340): восемь ручек. Петля получила свои две
        // ручки («откуда» и «докуда»), поэтому шаг и радиус меньше.
        float x = 44.0f;
        const float rowY = 268.0f;

        fKnobs.push_back({kParamPitch, "ПИТЧ", "PITCH", x, rowY, 17.0f}); x += 60.0f;
        fKnobs.push_back({kParamFine, "ЦЕНТЫ", "CENTS", x, rowY, 17.0f}); x += 60.0f;
        fKnobs.push_back({kParamRoot, "ОСНОВА", "ROOT", x, rowY, 17.0f}); x += 60.0f;
        fKnobs.push_back({kParamStart, "НАЧАЛО", "START", x, rowY, 17.0f}); x += 60.0f;
        fKnobs.push_back({kParamEnd, "КОНЕЦ", "END", x, rowY, 17.0f}); x += 60.0f;
        fKnobs.push_back({kParamLoopStart, "ПЕТЛЯ ОТ", "LOOP IN", x, rowY, 17.0f}); x += 60.0f;
        fKnobs.push_back({kParamLoopEnd, "ПЕТЛЯ ДО", "LOOP OUT", x, rowY, 17.0f}); x += 60.0f;
        fKnobs.push_back({kParamMaxLen, "ДЛИНА", "LENGTH", x, rowY, 17.0f});

        fToggles.push_back({kParamLoopOn, "ПЕТЛЯ", "LOOP", 524.0f, 232.0f, 44.0f, 16.0f});
        fToggles.push_back({kParamPingPong, "ПИНГ-ПОНГ", "PING-PONG", 574.0f, 232.0f, 40.0f, 16.0f});
        fToggles.push_back({kParamOneShot, "ВАН-ШОТ", "ONE-SHOT", 524.0f, 274.0f, 44.0f, 16.0f});

        // Панель «ОГИБАЮЩАЯ» (y 348..480). Ручки сжаты влево: справа живёт
        // кривая огибающей, поэтому шаг меньше, чем в других панелях.
        x = 44.0f;
        const float envY = 404.0f;

        fKnobs.push_back({kParamDelay, "ЗАДЕРЖКА", "DELAY", x, envY, 17.0f}); x += 58.0f;
        fKnobs.push_back({kParamAttack, "АТАКА", "ATTACK", x, envY, 17.0f}); x += 58.0f;
        fKnobs.push_back({kParamHold, "УДЕРЖ.", "HOLD", x, envY, 17.0f}); x += 58.0f;
        fKnobs.push_back({kParamDecay, "СПАД", "DECAY", x, envY, 17.0f}); x += 58.0f;
        fKnobs.push_back({kParamSustain, "УРОВЕНЬ", "SUSTAIN", x, envY, 17.0f}); x += 58.0f;
        fKnobs.push_back({kParamRelease, "ХВОСТ", "RELEASE", x, envY, 17.0f}); x += 58.0f;
        fKnobs.push_back({kParamDeclick, "СТЫК", "SMOOTH", x, envY, 17.0f});

        // Панель «ФИЛЬТР / ГОЛОС» (y 488..626).
        x = 44.0f;
        const float voiceY = 546.0f;

        fKnobs.push_back({kParamFilterType, "ФИЛЬТР", "FILTER", x, voiceY, 20.0f}); x += 74.0f;
        fKnobs.push_back({kParamCutoff, "СРЕЗ", "CUTOFF", x, voiceY, 20.0f}); x += 74.0f;
        fKnobs.push_back({kParamReso, "РЕЗОНАНС", "RESO", x, voiceY, 20.0f}); x += 74.0f;
        fKnobs.push_back({kParamPoly, "ГОЛОСА", "VOICES", x, voiceY, 20.0f}); x += 74.0f;
        fKnobs.push_back({kParamVelSens, "СИЛА", "VELO", x, voiceY, 20.0f}); x += 74.0f;
        fKnobs.push_back({kParamGlide, "ГЛАЙД", "GLIDE", x, voiceY, 20.0f}); x += 74.0f;
        fKnobs.push_back({kParamVolume, "ГРОМК.", "VOLUME", x, voiceY, 20.0f}); x += 74.0f;
        fKnobs.push_back({kParamPan, "ПАНОРАМА", "PAN", x, voiceY, 20.0f});
    }

    int hitMarker(float mx, float my) const
    {
        if (my < 84.0f || my > 200.0f)
            return -1;

        const float wx = 24.0f, ww = 592.0f;
        const uint32_t markers[4] = {kParamStart, kParamEnd, kParamLoopStart, kParamLoopEnd};
        int best = -1;
        float bestDist = 8.0f;

        for (int i = 0; i < 4; ++i) {
            const float mxMarker = wx + fValues[markers[i]] * ww;
            const float dist = std::fabs(mx - mxMarker);

            if (dist < bestDist) {
                bestDist = dist;
                best = i;
            }
        }

        return best;
    }

    // ------------------------------------------------------------ данные
    // Размер, под который нарисована вся разметка. Совпадает с
    // DISTRHO_UI_DEFAULT_WIDTH/HEIGHT, но хранится отдельно: разметка ниже считает
    // координаты от него, а не от текущего размера окна.
    static constexpr float kDesignW = 980.0f;
    static constexpr float kDesignH = 640.0f;

    // Текущее отображение координат разметки в окно хоста.
    float fUiScale = 1.0f;
    float fUiOffsetX = 0.0f;
    float fUiOffsetY = 0.0f;

    float fValues[kParamCount];

    std::vector<Knob> fKnobs;
    std::vector<Toggle> fToggles;
    std::vector<Button> fButtons;
    std::vector<Node> fNodes;
    std::vector<std::string> fRoots;

    // Раскрытые папки дерева. Хранятся по полному пути, потому что список строк
    // дерева пересобирается заново после каждого клика, и без этого состояния
    // раскрытая папка тут же схлопывалась обратно.
    std::set<std::string> fExpanded;

    // Миниатюры волновой формы для строк библиотеки: 32 значения амплитуды.
    std::unordered_map<std::string, std::vector<float>> fThumbs;
    std::set<std::string> fThumbTried;      // уже пробовали читать файл
    std::deque<std::string> fThumbQueue;    // ждут расчёта, по одной за тик простоя

    std::string fSamplePath;
    std::vector<float> fPeakMin, fPeakMax;

    // Нота, определённая по звуку. -1 — тон не распознан (шум, щелчок, металл),
    // тогда основа остаётся той, что выставил пользователь.
    int fDetectedNote = -1;

    // Длительность загруженного сэмпла в секундах: по ней считаются границы
    // петли и хвоста в понятных единицах.
    double fSampleSeconds = 0.0;

    // Язык интерфейса: false — русский, true — английский.
    bool fEnglish = false;

    // Логотип в шапке: текстура создаётся из вшитых байтов при первой отрисовке.
    NanoImage fLogo;
    bool fLogoFailed = false;

    // Иконку окна ставим один раз за жизнь экземпляра интерфейса.
    bool fIconApplied = false;

    int fActiveKnob = -1;
    int fActiveMarker = -1;
    int fHoverAction = 0;
    int fSelected = -1;
    std::string fSelectedPath;              // выбор переживает пересборку дерева
    float fScroll = 0.0f;
    float fDragStartY = 0.0f;
    float fDragStartValue = 0.0f;
    double fLastClickTime = 0.0;
    bool fSearchActive = false;
    std::string fSearch;

    // ------------------------------------------------------------ мост управления
    //
    // Зачем: хост не отдаёт параметры плагина как VST3-параметры (в его списке
    // только MIDI-CC), поэтому снаружи ручки и сэмпл иначе недоступны. Мост
    // даёт локальный HTTP-интерфейс: /state, /param, /sample, /library.
    //
    // Команды выполняются в UI-потоке (см. onNanoDisplay), ответ отдаётся
    // потоку сервера через condition_variable с таймаутом.

    struct BridgeJob {
        std::string path;
        sand::BridgeQuery query;
        std::string result;
        bool done = false;
    };

    void startBridge()
    {
        fBridge.start(47653, [this](const std::string& p, const sand::BridgeQuery& q) {
            return bridgeDispatch(p, q);
        });

        if (!fBridge.running())
            return;

        // Фактический порт кладём в файл: внешний скрипт читает его и не гадает,
        // какой из портов диапазона удалось занять.
        const std::string file = bridgePortPath();

        if (!file.empty()) {
            std::ofstream out(file, std::ios::trunc);

            if (out)
                out << fBridge.port() << "\n";
        }
    }

    static std::string bridgePortPath()
    {
        const char* appData = std::getenv("APPDATA");

        if (appData == nullptr || appData[0] == '\0')
            return std::string();

        std::string dir(appData);
        dir += "\\SandSampler";

        std::error_code ec;
        fs::create_directories(dir, ec);

        return dir + "\\bridge_port.txt";
    }

    // Вызывается потоком сервера: ставит задачу в очередь и ждёт результат.
    std::string bridgeDispatch(const std::string& path, const sand::BridgeQuery& query)
    {
        auto job = std::make_shared<BridgeJob>();
        job->path = path;
        job->query = query;

        {
            std::lock_guard<std::mutex> lock(fBridgeMutex);
            fBridgeJobs.push_back(job);
        }

        repaint();   // разбудить UI-цикл, чтобы он забрал задачу

        std::unique_lock<std::mutex> lock(fBridgeMutex);
        const bool ready = fBridgeCv.wait_for(lock, std::chrono::seconds(5), [&job] { return job->done; });

        if (!ready)
            return "{\"ok\":false,\"error\":\"timeout waiting for UI thread\"}";

        return job->result;
    }

    // Вызывается в UI-потоке: забирает накопленные задачи и исполняет.
    void bridgeProcessJobs()
    {
        std::deque<std::shared_ptr<BridgeJob>> jobs;

        {
            std::lock_guard<std::mutex> lock(fBridgeMutex);

            if (fBridgeJobs.empty())
                return;

            jobs.swap(fBridgeJobs);
        }

        for (auto& job : jobs) {
            std::string result;

            try {
                result = bridgeExecute(job->path, job->query);
            } catch (const std::exception& e) {
                result = std::string("{\"ok\":false,\"error\":\"") + sand::bridgeJsonEscape(e.what()) + "\"}";
            }

            {
                std::lock_guard<std::mutex> lock(fBridgeMutex);
                job->result = result;
                job->done = true;
            }

            fBridgeCv.notify_all();
        }
    }

    // Имена параметров для внешнего API: короткие, латиницей, без пробелов.
    static const char* bridgeParamName(uint32_t index)
    {
        static const char* names[kParamCount] = {
            "volume", "pan", "pitch", "fine", "root", "start", "end",
            "loopStart", "loopEnd", "loopOn", "pingPong", "oneShot",
            "maxLen", "declick", "delay", "attack", "hold", "decay",
            "sustain", "release", "cutoff", "reso", "filterType", "poly",
            "velSens", "glide", "previewVol", "normalize", "removeDC",
            "reverse", "polarity", "swapStereo", "fadeStereo"
        };

        return index < kParamCount ? names[index] : "";
    }

    static int bridgeFindParam(const std::string& key)
    {
        // Число — это индекс параметра, строка — имя (регистр не важен).
        if (!key.empty()) {
            bool numeric = true;

            for (const char c : key) {
                if (!std::isdigit((unsigned char)c)) { numeric = false; break; }
            }

            if (numeric) {
                const int index = std::atoi(key.c_str());
                return index >= 0 && index < (int)kParamCount ? index : -1;
            }
        }

        std::string lower = key;

        for (char& c : lower)
            c = (char)std::tolower((unsigned char)c);

        for (uint32_t i = 0; i < kParamCount; ++i) {
            std::string name = bridgeParamName(i);

            for (char& c : name)
                c = (char)std::tolower((unsigned char)c);

            if (name == lower)
                return (int)i;
        }

        return -1;
    }

    static void appendNumber(std::string& out, const float value)
    {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.6g", (double)value);
        out += buf;
    }

    std::string bridgeState()
    {
        std::string out = "{\"ok\":true,\"plugin\":\"SandSampler\",\"port\":";
        appendNumber(out, (float)fBridge.port());
        out += ",\"sample\":\"";
        out += sand::bridgeJsonEscape(fSamplePath);
        out += "\",\"params\":[";

        for (uint32_t i = 0; i < kParamCount; ++i) {
            if (i > 0)
                out += ",";

            const ParamInfo& pi = info(i);
            out += "{\"i\":";
            appendNumber(out, (float)i);
            out += ",\"name\":\"";
            out += bridgeParamName(i);
            out += "\",\"value\":";
            appendNumber(out, fValues[i]);
            out += ",\"min\":";
            appendNumber(out, pi.min);
            out += ",\"max\":";
            appendNumber(out, pi.max);
            out += ",\"int\":";
            out += pi.isInt ? "true" : "false";
            out += "}";
        }

        out += "]}";
        return out;
    }

    std::string bridgeLibrary(const std::string& dir, const int limit)
    {
        std::string base = dir;

        if (base.empty() && !fSamplePath.empty()) {
            std::error_code ec;
            base = fs::path(fSamplePath).parent_path().string();
        }

        if (base.empty())
            base = "D:/pesochnica/ams/samples";

        if (!fs::is_directory(base)) {
            return std::string("{\"ok\":false,\"error\":\"not a directory\",\"dir\":\"")
                   + sand::bridgeJsonEscape(base) + "\"}";
        }

        std::vector<std::string> files;
        std::error_code ec;

        for (const auto& entry : fs::directory_iterator(base, ec)) {
            if (!entry.is_regular_file(ec))
                continue;

            const std::string ext = entry.path().extension().string();

            if (ext != ".wav" && ext != ".WAV" && ext != ".flac" && ext != ".mp3"
                && ext != ".aiff" && ext != ".ogg") {
                continue;
            }

            files.push_back(entry.path().filename().string());
        }

        std::sort(files.begin(), files.end());

        std::string out = "{\"ok\":true,\"dir\":\"";
        out += sand::bridgeJsonEscape(base);
        out += "\",\"count\":";

        const int count = (int)files.size();
        const int shown = limit > 0 && limit < count ? limit : count;
        appendNumber(out, (float)shown);
        out += ",\"files\":[";

        for (int i = 0; i < shown; ++i) {
            if (i > 0)
                out += ",";

            out += "\"";
            out += sand::bridgeJsonEscape(files[(size_t)i]);
            out += "\"";
        }

        out += "]}";
        return out;
    }

    std::string bridgeExecute(const std::string& path, const sand::BridgeQuery& query)
    {
        if (path == "/ping" || path == "/")
            return bridgeState().substr(0, 0) + "{\"ok\":true,\"plugin\":\"SandSampler\",\"port\":" + std::to_string(fBridge.port()) + "}";

        if (path == "/state")
            return bridgeState();

        if (path == "/library")
            return bridgeLibrary(sand::bridgeGet(query, "dir"), std::atoi(sand::bridgeGet(query, "limit", "0").c_str()));

        if (path == "/param") {
            const std::string key = sand::bridgeGet(query, "name", sand::bridgeGet(query, "i"));
            const int index = bridgeFindParam(key);

            if (index < 0) {
                return std::string("{\"ok\":false,\"error\":\"unknown parameter\",\"name\":\"")
                       + sand::bridgeJsonEscape(key) + "\"}";
            }

            const std::string raw = sand::bridgeGet(query, "value", sand::bridgeGet(query, "v", ""));

            if (raw.empty())
                return std::string("{\"ok\":false,\"error\":\"value is required\"}");

            float value = (float)std::atof(raw.c_str());
            const ParamInfo& pi = info((uint32_t)index);

            if (value < pi.min) value = pi.min;
            if (value > pi.max) value = pi.max;

            setParam((uint32_t)index, value);
            repaint();

            std::string out = "{\"ok\":true,\"name\":\"";
            out += bridgeParamName((uint32_t)index);
            out += "\",\"value\":";
            appendNumber(out, value);
            out += "}";
            return out;
        }

        if (path == "/sample") {
            const std::string file = sand::bridgeGet(query, "path");

            if (file.empty())
                return std::string("{\"ok\":false,\"error\":\"path is required\"}");

            if (!fs::is_regular_file(file))
                return std::string("{\"ok\":false,\"error\":\"file not found\",\"path\":\"")
                       + sand::bridgeJsonEscape(file) + "\"}";

            // Тот же путь, что и у двойного клика в браузере: состояние для
            // плагина + перерисовка волновой формы в интерфейсе.
            setState("sample", file.c_str());
            fSamplePath = file;
            loadWaveform(fSamplePath);
            repaint();

            return std::string("{\"ok\":true,\"sample\":\"") + sand::bridgeJsonEscape(fSamplePath) + "\"}";
        }

        return std::string("{\"ok\":false,\"error\":\"unknown command\",\"path\":\"")
               + sand::bridgeJsonEscape(path)
               + "\",\"commands\":[\"/state\",\"/param?name=pitch&value=2\",\"/sample?path=...\",\"/library?dir=...\"]}";
    }

    sand::Bridge fBridge;
    std::deque<std::shared_ptr<BridgeJob>> fBridgeJobs;
    std::mutex fBridgeMutex;
    std::condition_variable fBridgeCv;
    DISTRHO_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SandSamplerUI)
};

UI* createUI()
{
    return new SandSamplerUI();
}

END_NAMESPACE_DISTRHO
