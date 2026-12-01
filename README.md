# SandSampler

**VST3-семплер для Windows x64** · **VST3 sampler for Windows x64**

![SandSampler](docs/screenshots/banner.png)

[![Release](https://img.shields.io/badge/release-v1.0.0-c6e84a)](https://github.com/AlaMakaka/SandSampler/releases)
![Platform](https://img.shields.io/badge/platform-Windows%20x64-0b111e)
![Format](https://img.shields.io/badge/format-VST3-c6e84a)

---

## Русский

### Что это

Семплер, написанный с нуля на C++ (DPF + NanoVG): свой звуковой движок, свой
интерфейс, свой браузер библиотеки. Один сэмпл на дорожку, четыре маркера
границ, петля с пинг-понгом и огибающая с настраиваемым хвостом — то есть
полный контроль над длиной звучания, включая длинные 808.

![Интерфейс SandSampler](docs/screenshots/ui-ru.png)

### Что умеет

| Блок | Возможности |
|---|---|
| Сэмпл | WAV / FLAC / MP3, питч, центы, основа (нота оригинала), начало, конец, длина |
| Петля | петля по маркерам, пинг-понг, ван-шот, сглаживание стыка (мс) |
| Огибающая | задержка, атака, удерж, спад, уровень и **хвост** (release) |
| Фильтр и голоса | ФНЧ с резонансом, полифония, чувствительность к силе удара, глайд, громкость, панорама |
| Библиотека | дерево папок, поиск по всем папкам, прослушивание по клику, загрузка двойным кликом, drag-and-drop файла в окно |
| Интерфейс | тёмная тема, RU / EN (переключается кнопкой, выбор запоминается) |

### Установка

1. Скачайте `SandSampler-1.0.0-Setup.exe` из [релизов](https://github.com/AlaMakaka/SandSampler/releases).
2. Запустите установщик (потребуются права администратора — плагин ставится
   в общую папку `C:\Program Files\Common Files\VST3`).
3. Выберите язык установщика (русский / английский) и папку, если ваша DAW
   сканирует не стандартный путь.
4. В DAW запустите поиск плагинов и добавьте **SandSampler** как инструмент.

Удаление: «Параметры» → «Приложения» → SandSampler (или ярлык в меню «Пуск»).
Перед удалением закройте DAW — занятый файл плагина не удаляется.

### Сборка из исходников

Нужны: MinGW-w64 (gcc/g++), make, git и [DPF](https://github.com/DISTRHO/DPF).

```powershell
git clone --recursive https://github.com/DISTRHO/DPF.git D:\DPF
git clone https://github.com/AlaMakaka/SandSampler.git D:\SandSampler

$tc = "C:\mingw64"                # ваш MinGW
$env:PATH = "$tc\bin;C:\Program Files\Git\usr\bin;$env:PATH"
$env:TMP = "D:\temp"; $env:TEMP = "D:\temp"   # путь без имён 8.3 (см. ниже)

mingw32-make -C D:\SandSampler\plugin DPF_ROOT=D:/DPF vst3 CC=gcc CXX=g++
```

Готовый бандл: `plugin\bin\SandSampler.vst3`.

Три особенности, проверенные на практике:

1. `CC=gcc CXX=g++` обязательны: DPF вызывает `$(CC) -dumpmachine` до того, как
   переменная получит значение, и без этого цель `vst3` оказывается пустой.
2. `DPF_ROOT` указывайте **с прямыми слэшами** и не передавайте `DPF_PATH`:
   при заданном снаружи `DPF_PATH` DPF не вычисляет `BASE_PATH`, и объектные
   файлы уезжают в `/build/...` в корне диска.
3. `TMP`/`TEMP` должны быть путём без коротких имён: GCC падает с
   «Cannot create temporary file» на `C:\Users\ARINAU~1\...`.
   В `PATH` нужен `Git\usr\bin` — make-файлы DPF вызывают `grep`.

### Установщик

Установщик собран на NSIS 3 (MUI2) и лежит в `installer/`:

```powershell
powershell -ExecutionPolicy Bypass -File installer\build.ps1 `
    -PluginBinary plugin\bin\SandSampler.vst3\Contents\x86_64-win\SandSampler.vst3 `
    -NsisPath D:\nsis
```

`build.ps1` копирует плагин в `dist`, считает размер (установщик сверяет его
после копирования) и пишет `SHA256SUMS.txt`.

Что делает установщик:

- спрашивает язык интерфейса (**русский / английский**);
- ставит бандл в `C:\Program Files\Common Files\VST3` (или в выбранную папку);
- кладёт рядом руководство на двух языках и превью интерфейса;
- создаёт ярлыки «руководство» и «удалить» в меню «Пуск»;
- прописывает запись в «Программы и компоненты» с тихим удалением (`/S`);
- проверяет размер установленного файла и предлагает повторить, если файл
  занят работающей DAW.

Графика установщика (`installer/assets`) генерируется из логотипа:

```powershell
python tools\make_assets.py --logo installer\assets\logo.png --out installer\assets
```

### Управление плагином по HTTP (мост)

Хост AI Music Studio не отдаёт VST3-параметры нашего плагина (в его списке только
MIDI-CC), поэтому в SandSampler встроен собственный локальный HTTP-мост. Он поднимается
вместе с окном плагина, слушает только `127.0.0.1` и работает без внешних зависимостей.

Порт по умолчанию `47653`; если он занят, берётся следующий, а фактический номер
пишется в `%APPDATA%\SandSampler\bridge_port.txt`.

| Команда | Что делает |
|---|---|
| `GET /ping` | проверка связи, версия порта |
| `GET /state` | все 33 параметра (имя, значение, диапазон) и путь к сэмплу |
| `GET /param?name=pitch&value=2` | установить параметр в физических единицах |
| `GET /sample?path=D:/pesochnica/ams/samples/808-12.wav` | загрузить сэмпл |
| `GET /library?dir=<путь>&limit=50` | список аудиофайлов каталога |

```bash
curl "http://127.0.0.1:47653/sample?path=D:/pesochnica/ams/samples/808-12.wav"
curl "http://127.0.0.1:47653/param?name=release&value=1.2"
curl "http://127.0.0.1:47653/param?name=loopOn&value=1"
```

Имена параметров: `volume, pan, pitch, fine, root, start, end, loopStart, loopEnd,
loopOn, pingPong, oneShot, maxLen, declick, delay, attack, hold, decay, sustain,
release, cutoff, reso, filterType, poly, velSens, glide, previewVol, normalize,
removeDC, reverse, polarity, swapStereo, fadeStereo` (можно и по индексу `i=2`).

Ограничения: мост живёт в интерфейсе — окно плагина должно быть открыто; команды
исполняются в UI-потоке (без гонок с отрисовкой), ответ отдаётся с таймаутом 5 с.

### Структура репозитория

```
plugin/     исходники VST3 (DPF): движок, интерфейс, декодеры dr_libs
installer/  скрипт NSIS, сборка, графика установщика, тексты руководств
tools/      генератор графики (иконка, картинки мастера, баннер)
docs/       скриншоты и страницы установщика
dist/       собранные артефакты (в релизе, не в git)
```

### Лицензия

MIT — см. [LICENSE](LICENSE). DPF распространяется по лицензии ISC,
декодеры dr_libs — public domain / MIT.

---

## English

### What it is

A sampler written from scratch in C++ (DPF + NanoVG): its own audio engine,
its own UI, its own library browser. One sample per track, four boundary
markers, a loop with ping-pong and an envelope with an adjustable tail — full
control over how long a sound rings, long 808s included.

![SandSampler UI](docs/screenshots/ui-en.png)

### Features

| Block | What it does |
|---|---|
| Sample | WAV / FLAC / MP3, pitch, cents, root note, start, end, length |
| Loop | loop between markers, ping-pong, one-shot, loop seam smoothing (ms) |
| Envelope | delay, attack, hold, decay, level and **tail** (release) |
| Filter & voices | low-pass with resonance, polyphony, velocity sensitivity, glide, volume, pan |
| Library | folder tree, search across all folders, click to preview, double-click to load, drag-and-drop onto the window |
| UI | dark theme, RU / EN (button in the corner, the choice is remembered) |

### Install

1. Download `SandSampler-1.0.0-Setup.exe` from [releases](https://github.com/AlaMakaka/SandSampler/releases).
2. Run it (administrator rights are required: the plugin goes into the shared
   `C:\Program Files\Common Files\VST3` folder).
3. Choose the installer language (Russian / English) and a folder if your DAW
   scans a non-standard path.
4. Rescan plugins in your DAW and add **SandSampler** as an instrument.

Uninstall via Settings → Apps → SandSampler (or the Start menu shortcut).
Close your DAW first: a locked plugin file cannot be removed.

### Build from source

Requirements: MinGW-w64 (gcc/g++), make, git and [DPF](https://github.com/DISTRHO/DPF).

```powershell
git clone --recursive https://github.com/DISTRHO/DPF.git D:\DPF
git clone https://github.com/AlaMakaka/SandSampler.git D:\SandSampler

$tc = "C:\mingw64"
$env:PATH = "$tc\bin;C:\Program Files\Git\usr\bin;$env:PATH"
$env:TMP = "D:\temp"; $env:TEMP = "D:\temp"

mingw32-make -C D:\SandSampler\plugin DPF_ROOT=D:/DPF vst3 CC=gcc CXX=g++
```

The bundle lands in `plugin\bin\SandSampler.vst3`.

Three gotchas that were verified the hard way:

1. `CC=gcc CXX=g++` are mandatory: DPF runs `$(CC) -dumpmachine` before the
   variable is set, and without them the `vst3` target stays empty.
2. Pass `DPF_ROOT` **with forward slashes** and do not pass `DPF_PATH`: with an
   externally supplied `DPF_PATH`, DPF skips computing `BASE_PATH` and object
   files end up in `/build/...` at the drive root.
3. `TMP`/`TEMP` must not contain 8.3 short names: GCC fails with
   “Cannot create temporary file” on `C:\Users\ARINAU~1\...`. Also,
   `Git\usr\bin` must be in `PATH`, because DPF makefiles call `grep`.

### Installer

Built with NSIS 3 (MUI2), sources in `installer/`:

```powershell
powershell -ExecutionPolicy Bypass -File installer\build.ps1 `
    -PluginBinary plugin\bin\SandSampler.vst3\Contents\x86_64-win\SandSampler.vst3 `
    -NsisPath D:\nsis
```

`build.ps1` copies the plugin into `dist`, computes its size (the installer
verifies the copy against it) and writes `SHA256SUMS.txt`.

The installer asks for the UI language (Russian / English), installs the bundle
into `C:\Program Files\Common Files\VST3` (or a folder you pick), ships both
guides plus a UI preview, creates Start menu shortcuts, registers itself in
Apps & Features with silent uninstall (`/S`), and verifies the copied file size,
offering a retry when a running DAW holds the file.

Installer graphics (`installer/assets`) are generated from the logo with
`tools\make_assets.py`.

### HTTP control bridge

The AI Music Studio host does not expose our VST3 parameters (it lists only MIDI CC),
so SandSampler ships its own local HTTP bridge. It starts together with the plugin window,
listens on `127.0.0.1` only, and needs no external dependencies.

Default port is `47653` (the next free one is used if busy); the actual port is written to
`%APPDATA%\SandSampler\bridge_port.txt`.

| Endpoint | Purpose |
|---|---|
| `GET /ping` | liveness check |
| `GET /state` | all 33 parameters (name, value, range) plus the current sample path |
| `GET /param?name=pitch&value=2` | set a parameter in its physical units |
| `GET /sample?path=D:/pesochnica/ams/samples/808-12.wav` | load a sample |
| `GET /library?dir=<path>&limit=50` | list audio files in a folder |

```bash
curl "http://127.0.0.1:47653/state"
curl "http://127.0.0.1:47653/sample?path=D:/pesochnica/ams/samples/808-12.wav"
curl "http://127.0.0.1:47653/param?name=release&value=1.2"
```

Parameter names: `volume, pan, pitch, fine, root, start, end, loopStart, loopEnd,
loopOn, pingPong, oneShot, maxLen, declick, delay, attack, hold, decay, sustain,
release, cutoff, reso, filterType, poly, velSens, glide, previewVol, normalize,
removeDC, reverse, polarity, swapStereo, fadeStereo` (indices via `i=2` also work).

Limits: the bridge lives inside the UI, so the plugin window must be open; commands run in
the UI thread (no races with drawing) and answers time out after 5 s.

### License

MIT — see [LICENSE](LICENSE). DPF is ISC-licensed, dr_libs decoders are public
domain / MIT.

---

Автор · Author: **Prod.BiraBeat**
