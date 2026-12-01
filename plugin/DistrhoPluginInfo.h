/* SandSampler — конфигурация плагина для DPF.
 *
 * Здесь задаётся всё, что DPF должен знать до создания объекта плагина:
 * бренд, имя, количество портов, наличие интерфейса, поддержка MIDI и состояния.
 * Номера параметров вынесены в enum, чтобы DSP и UI пользовались одними именами.
 */

#ifndef SANDSAMPLER_DISTRHO_PLUGIN_INFO_H
#define SANDSAMPLER_DISTRHO_PLUGIN_INFO_H

#define DISTRHO_PLUGIN_BRAND "Pesochnica"
#define DISTRHO_PLUGIN_NAME  "SandSampler"
#define DISTRHO_PLUGIN_URI   "https://pesochnica.local/plugins/SandSampler"

// Плагин — синтезатор-семплер: входов нет, два выхода, MIDI обязателен.
#define DISTRHO_PLUGIN_IS_SYNTH        1
#define DISTRHO_PLUGIN_HAS_UI          1
#define DISTRHO_PLUGIN_IS_RT_SAFE      1
#define DISTRHO_PLUGIN_NUM_INPUTS      0
#define DISTRHO_PLUGIN_NUM_OUTPUTS     2
#define DISTRHO_PLUGIN_WANT_MIDI_INPUT 1
#define DISTRHO_PLUGIN_WANT_STATE      1
#define DISTRHO_PLUGIN_WANT_PROGRAMS   0
#define DISTRHO_PLUGIN_WANT_TIMEPOS    0

// Интерфейс рисуется NanoVG: так доступны градиенты, дуги и произвольная геометрия.
#define DISTRHO_UI_USE_NANOVG      1
#define DISTRHO_UI_DEFAULT_WIDTH   980
#define DISTRHO_UI_DEFAULT_HEIGHT  640
#define DISTRHO_UI_USER_RESIZABLE  1

enum Parameters {
    kParamVolume = 0,   // общая громкость, дБ
    kParamPan,          // панорама, -1..1
    kParamPitch,        // питч, полутона
    kParamFine,         // подстройка, центы
    kParamRoot,         // нота, при которой сэмпл звучит как есть
    kParamStart,        // начало воспроизводимой области, 0..1
    kParamEnd,          // конец области, 0..1
    kParamLoopStart,    // начало петли, 0..1
    kParamLoopEnd,      // конец петли, 0..1
    kParamLoopOn,       // петля включена
    kParamPingPong,     // петля ходит вперёд-назад
    kParamOneShot,      // не реагировать на отпускание ноты
    kParamMaxLen,       // предел длительности звучания, секунды (0 — без предела)
    kParamDeclick,      // сглаживание стыков, миллисекунды
    kParamDelay,        // задержка огибающей
    kParamAttack,       // атака
    kParamHold,         // удержание
    kParamDecay,        // спад
    kParamSustain,      // уровень удержания
    kParamRelease,      // отпускание — это и есть длина хвоста
    kParamCutoff,       // частота фильтра
    kParamReso,         // резонанс
    kParamFilterType,   // 0 выкл, 1 ФНЧ, 2 ФВЧ, 3 полосовой
    kParamPoly,         // максимальное число голосов
    kParamVelSens,      // чувствительность к силе удара
    kParamGlide,        // портаменто между нотами, секунды
    kParamPreviewVol,   // громкость прослушивания в браузере, дБ
    kParamNormalize,    // нормализация при загрузке
    kParamRemoveDC,     // убрать постоянную составляющую
    kParamReverse,      // реверс сэмпла
    kParamPolarity,     // инверсия полярности
    kParamSwapStereo,   // поменять каналы местами
    kParamFadeStereo,   // стерео-расширение
    kParamCount
};

enum States {
    kStateSample = 0,   // путь загруженного сэмпла
    kStatePreview,      // путь файла для прослушивания
    kStateRoots,        // папки библиотеки, разделитель ';'
    kStateReprocess,    // команда пересчитать предобработку
    kStateCount
};

#endif // SANDSAMPLER_DISTRHO_PLUGIN_INFO_H