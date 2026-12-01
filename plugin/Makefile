#!/usr/bin/make -f
# Сборка SandSampler как VST3 через DPF.
#
# DPF — внешняя зависимость (~30 МБ), в репозитории её нет:
#   git clone --recursive https://github.com/DISTRHO/DPF.git
#
# Сборка:
#   make -C plugin DPF_ROOT=/path/to/DPF vst3 CC=gcc CXX=g++
#   make -C plugin DPF_ROOT=/path/to/DPF            (Linux, компилятор по умолчанию)
#
# ВАЖНО про DPF_ROOT: путь указывать с прямыми слэшами и НЕ передавать
# DPF_PATH. Обратные слэши make трактует как escape-символы, а при заданном
# снаружи DPF_PATH сама DPF не вычисляет BASE_PATH — тогда объектные файлы
# уезжают в корень диска (/build/...). Здесь включается DPF_ROOT, а DPF_PATH
# DPF выводит сам из пути включённого файла.
#
# Особенности сборки MinGW (проверено опытом):
#  * CC и CXX нужно передать явно: DPF вызывает $(CC) -dumpmachine раньше,
#    чем переменная получит значение, и без этого цель vst3 пустая;
#  * TMP/TEMP должны указывать на путь без коротких имён (8.3): GCC падает
#    с «Cannot create temporary file» на путях вида C:\Users\ARINAU~1;
#  * в PATH нужен Git\usr\bin: make-файлы DPF вызывают grep, которого нет
#    в MinGW.

NAME = SandSampler

FILES_DSP = \
	SandPlugin.cpp \
	SandCodec.cpp

FILES_UI = \
	SandUI.cpp

# Каталог с DPF (в нём лежит Makefile.plugins.mk).
DPF_ROOT ?= ../DPF

# Артефакты держим рядом с исходниками плагина, а не рядом с DPF.
DPF_BUILD_DIR  ?= $(CURDIR)/build
DPF_TARGET_DIR ?= $(CURDIR)/bin

include $(DPF_ROOT)/Makefile.plugins.mk

# DPF подставляет макрос формата в нижнем регистре (DISTRHO_PLUGIN_TARGET_vst3),
# а исходники ждут верхний. C++17 нужен для std::filesystem.
CXXFLAGS += -DDISTRHO_PLUGIN_TARGET_VST3 -std=gnu++17

# Win32-диалоги выбора файла и папки живут в comdlg32/shell32, COM — в ole32.
EXTRA_LIBS += -lcomdlg32 -lshell32 -lole32 -lws2_32

TARGETS += vst3

all: $(TARGETS)
