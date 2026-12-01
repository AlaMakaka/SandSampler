; ============================================================================
;  SandSampler — установщик VST3 для Windows x64 (NSIS 3, MUI2)
; ============================================================================
;
;  Что делает установщик:
;    * спрашивает язык интерфейса (русский / английский);
;    * кладёт бандл SandSampler.vst3 в общую папку VST3
;      (C:\Program Files\Common Files\VST3) — её сканируют почти все DAW;
;    * позволяет выбрать другую папку, если у пользователя своя схема
;      каталогов плагинов (страница «Папка установки»);
;    * ставит ярлыки «руководство» и «удалить» в меню «Пуск»;
;    * прописывает запись в «Программы и компоненты» с тихим удалением;
;    * проверяет размер установленного файла и, если файл занят хостом,
;      предлагает закрыть DAW и повторить.
;
;  Почему RequestExecutionLevel admin, а не user:
;    целевая папка Program Files\Common Files\VST3 защищена правами
;    администратора, поэтому запрос UAC здесь неизбежен и ожидаем — так же
;    ведут себя установщики коммерческих плагинов. Варианты user/highest
;    в проверенной среде вообще не выполняют секции (NSIS выдаёт
;    «Error writing temporary file»), то есть нерабочие.
;
;  Почему собственная страница языка, а не MUI_LANGDLL_DISPLAY:
;    встроенный диалог MUI и LangDLL::LangDialog в проверенной среде
;    не показываются вообще, и установщик молча стартует на языке системы.
;    Своя страница на nsDialogs гарантированно видна и не зависит от плагина.
;
;  Сборка (см. installer\build.ps1):
;    makensis /DPLUGIN_FILE=<путь к .vst3> /DPLUGIN_SIZE=<байты> SandSampler.nsi
; ============================================================================

Unicode true
SetCompressor /SOLID lzma
SetCompressorDictSize 32

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
!include "nsDialogs.nsh"
!include "FileFunc.nsh"

; ---------------------------------------------------------------------------
;  Данные о продукте
; ---------------------------------------------------------------------------
!define PRODUCT_NAME      "SandSampler"
!define PRODUCT_VERSION   "1.0.0"
!define PRODUCT_PUBLISHER "Prod.BiraBeat"
!define PRODUCT_URL       "https://github.com/AlaMakaka/SandSampler"
!define PRODUCT_DIR_REGKEY "Software\${PRODUCT_NAME}"
!define PRODUCT_UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PRODUCT_NAME}"
!define BUNDLE_DIR        "SandSampler.vst3"

; Файл плагина и его размер передаются из build.ps1, чтобы установщик мог
; проверить, что скопировал ровно то, что собрано.
!ifndef PLUGIN_FILE
  !define PLUGIN_FILE "..\dist\SandSampler.vst3"
!endif
!ifndef PLUGIN_SIZE
  !define PLUGIN_SIZE "0"
!endif
; Размер установленного комплекта в килобайтах для «Программ и компонентов».
!ifndef ESTIMATED_KB
  !define ESTIMATED_KB "3400"
!endif

Name "${PRODUCT_NAME} ${PRODUCT_VERSION}"
BrandingText "${PRODUCT_NAME} ${PRODUCT_VERSION} — ${PRODUCT_PUBLISHER}"
OutFile "..\dist\SandSampler-${PRODUCT_VERSION}-Setup.exe"
InstallDir "$COMMONFILES64\VST3"
InstallDirRegKey HKLM "${PRODUCT_DIR_REGKEY}" "Vst3Dir"
RequestExecutionLevel admin
ShowInstDetails show
ShowUnInstDetails show
XPStyle on

VIProductVersion "1.0.0.0"
VIAddVersionKey /LANG=1049 "ProductName"     "${PRODUCT_NAME}"
VIAddVersionKey /LANG=1049 "FileDescription" "Установщик ${PRODUCT_NAME} — VST3 семплер"
VIAddVersionKey /LANG=1049 "FileVersion"     "${PRODUCT_VERSION}"
VIAddVersionKey /LANG=1049 "ProductVersion"  "${PRODUCT_VERSION}"
VIAddVersionKey /LANG=1049 "CompanyName"     "${PRODUCT_PUBLISHER}"
VIAddVersionKey /LANG=1049 "LegalCopyright"  "${PRODUCT_PUBLISHER}"
VIAddVersionKey "ProductName"     "${PRODUCT_NAME}"
VIAddVersionKey "FileDescription" "${PRODUCT_NAME} installer — VST3 sampler"
VIAddVersionKey "FileVersion"     "${PRODUCT_VERSION}"
VIAddVersionKey "ProductVersion"  "${PRODUCT_VERSION}"
VIAddVersionKey "CompanyName"     "${PRODUCT_PUBLISHER}"
VIAddVersionKey "LegalCopyright"  "${PRODUCT_PUBLISHER}"

; ---------------------------------------------------------------------------
;  Оформление: иконка и картинки мастера (файлы готовит tools\make_assets.py)
; ---------------------------------------------------------------------------
!define MUI_ICON                          "assets\app.ico"
!define MUI_UNICON                        "assets\app.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEFINISHPAGE_BITMAP      "assets\wizard.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP    "assets\wizard.bmp"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_RIGHT
!define MUI_HEADERIMAGE_BITMAP            "assets\header.bmp"

; Удалятор берёт язык оттуда же, куда его пишет установщик.
!define MUI_LANGDLL_REGISTRY_ROOT "HKLM"
!define MUI_LANGDLL_REGISTRY_KEY "${PRODUCT_DIR_REGKEY}"
!define MUI_LANGDLL_REGISTRY_VALUENAME "InstallerLanguage"

; ---------------------------------------------------------------------------
;  Переменные
; ---------------------------------------------------------------------------
Var TargetDir       ; фактический корень VST3 (Program Files или выбранный вручную)
Var Attempt         ; счётчик попыток копирования (занятый файл)
Var RadioRu         ; переключатель «Русский» на странице языка
Var RadioEn         ; переключатель «English» на странице языка
Var LangFromCmd     ; "1", если язык уже задан параметром командной строки /LANG=

; ---------------------------------------------------------------------------
;  Страницы
;
;  О выборе языка. NSIS создаёт окна всех страниц сразу при старте мастера,
;  поэтому поменять $LANGUAGE «на ходу» бесполезно: тексты уже созданных
;  страниц не перерисуются (проверено — следующая страница остаётся на
;  прежнем языке). Язык можно задать только до создания мастера, поэтому
;  страница языка при смене языка перезапускает установщик с параметром
;  /LANG=<id>: NSIS разбирает его сам и выставляет $LANGUAGE в .onInit.
;  Второго запроса UAC не будет: дочерний процесс наследует повышенные права.
;  На втором проходе страница языка показывается ещё раз, но с уже выбранным
;  языком: пропустить страницу нельзя — PageEx custom в NSIS 3.04 принимает
;  только два колбэка (проверено опытом), хука «pre» для своих страниц нет.
; ---------------------------------------------------------------------------
Page custom LangPageShow LangPageLeave

!define MUI_WELCOMEPAGE_TITLE  "$(WELCOME_TITLE)"
!define MUI_WELCOMEPAGE_TEXT   "$(WELCOME_TEXT)"
!insertmacro MUI_PAGE_WELCOME

!define MUI_DIRECTORYPAGE_TEXT_TOP "$(DIR_TEXT_TOP)"
!insertmacro MUI_PAGE_DIRECTORY

!insertmacro MUI_PAGE_INSTFILES

!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "$(FINISH_RUN)"
!define MUI_FINISHPAGE_RUN_FUNCTION OpenPluginFolder
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "Russian"
!insertmacro MUI_LANGUAGE "English"

; ---------------------------------------------------------------------------
;  Строки интерфейса
; ---------------------------------------------------------------------------
LangString PAGE_LANG_TITLE  ${LANG_RUSSIAN} "Язык установки"
LangString PAGE_LANG_TITLE  ${LANG_ENGLISH} "Installer language"
LangString PAGE_LANG_SUB    ${LANG_RUSSIAN} "Выберите язык, на котором будет работать установщик"
LangString PAGE_LANG_SUB    ${LANG_ENGLISH} "Choose the language for the installer"
LangString PAGE_LANG_HINT   ${LANG_RUSSIAN} "Язык мастера / Installer language:"
LangString PAGE_LANG_HINT   ${LANG_ENGLISH} "Installer language / Язык мастера:"
LangString PAGE_LANG_APPLIED ${LANG_RUSSIAN} "Выбранный язык уже применён — нажмите «Далее», чтобы продолжить."
LangString PAGE_LANG_APPLIED ${LANG_ENGLISH} "The selected language is already applied — press Next to continue."

LangString WELCOME_TITLE    ${LANG_RUSSIAN} "Установка ${PRODUCT_NAME} ${PRODUCT_VERSION}"
LangString WELCOME_TITLE    ${LANG_ENGLISH} "${PRODUCT_NAME} ${PRODUCT_VERSION} setup"
LangString WELCOME_TEXT     ${LANG_RUSSIAN} "Семплер VST3 для Windows x64: волновая форма, петля и пинг-понг, огибающая с хвостом, браузер сэмплов.$\r$\n$\r$\nМастер скопирует плагин в общую папку VST3, чтобы его увидели ваши DAW."
LangString WELCOME_TEXT     ${LANG_ENGLISH} "VST3 sampler for Windows x64: waveform, loop and ping-pong, envelope with tail, sample browser.$\r$\n$\r$\nThe wizard copies the plugin into the shared VST3 folder so your DAWs can find it."

LangString SEC_PLUGIN       ${LANG_RUSSIAN} "Плагин ${PRODUCT_NAME} (VST3)"
LangString SEC_PLUGIN       ${LANG_ENGLISH} "${PRODUCT_NAME} plugin (VST3)"

LangString DIR_TEXT_TOP     ${LANG_RUSSIAN} "Выберите папку, которую сканирует ваша DAW. По умолчанию это общая папка VST3."
LangString DIR_TEXT_TOP     ${LANG_ENGLISH} "Choose the folder your DAW scans. The shared VST3 folder is used by default."

LangString FINISH_RUN       ${LANG_RUSSIAN} "Открыть папку с установленным плагином"
LangString FINISH_RUN       ${LANG_ENGLISH} "Open the folder with the installed plugin"

LangString SHORTCUT_DOCS    ${LANG_RUSSIAN} "Руководство (RU)"
LangString SHORTCUT_DOCS    ${LANG_ENGLISH} "Guide (RU)"
LangString SHORTCUT_GUIDE   ${LANG_RUSSIAN} "Guide (EN)"
LangString SHORTCUT_GUIDE   ${LANG_ENGLISH} "Guide (EN)"
LangString SHORTCUT_UNINST  ${LANG_RUSSIAN} "Удалить ${PRODUCT_NAME}"
LangString SHORTCUT_UNINST  ${LANG_ENGLISH} "Uninstall ${PRODUCT_NAME}"

LangString SIZE_MISMATCH    ${LANG_RUSSIAN} "Файл плагина скопирован не полностью.$\r$\n$\r$\nЧаще всего причина в том, что плагин загружен в работающей DAW и файл занят.$\r$\nЗакройте DAW и нажмите «Повторить»."
LangString SIZE_MISMATCH    ${LANG_ENGLISH} "The plugin file was not copied completely.$\r$\n$\r$\nUsually the plugin is loaded in a running DAW and the file is locked.$\r$\nClose the DAW and press Retry."

LangString UNINST_LOCKED    ${LANG_RUSSIAN} "Не удалось удалить файл плагина: он занят работающей DAW.$\r$\nЗакройте DAW и запустите удаление снова."
LangString UNINST_LOCKED    ${LANG_ENGLISH} "Could not delete the plugin file: it is locked by a running DAW.$\r$\nClose the DAW and run the uninstaller again."

LangString NEED_X64         ${LANG_RUSSIAN} "${PRODUCT_NAME} собран только для 64-битной Windows."
LangString NEED_X64         ${LANG_ENGLISH} "${PRODUCT_NAME} is built for 64-bit Windows only."

; ---------------------------------------------------------------------------
;  Страница выбора языка
; ---------------------------------------------------------------------------
Function LangPageShow
  ; Второй проход после выбора языка (/LANG= уже разобран в .onInit):
  ; страница не нужна — программно нажимаем «Далее», чтобы пользователь
  ; не выбирал одно и то же дважды. Окно страницы всё равно создаём пустым:
  ; без него мастеру нечего показать на этом шаге.
  ${If} $LangFromCmd == "1"
    nsDialogs::Create 1018
    Pop $0
    ${If} $0 == error
      Abort
    ${EndIf}
    GetDlgItem $0 $HWNDPARENT 1
    ${If} $0 != 0
      SendMessage $0 ${BM_CLICK} 0 0
    ${EndIf}
    nsDialogs::Show
    Return
  ${EndIf}

  ; Подзаголовок страницы берём из уже выбранного языка (по умолчанию — системный).
  !insertmacro MUI_HEADER_TEXT "$(PAGE_LANG_TITLE)" "$(PAGE_LANG_SUB)"

  nsDialogs::Create 1018
  Pop $0
  ${If} $0 == error
    Abort
  ${EndIf}

  ${NSD_CreateLabel} 0 0 100% 20u "$(PAGE_LANG_HINT)"
  Pop $0

  ; Подписи переключателей не переводятся: «Русский» и «English» понятны всегда.
  ${NSD_CreateRadioButton} 0 28u 100% 12u "Русский"
  Pop $RadioRu
  ${NSD_CreateRadioButton} 0 48u 100% 12u "English"
  Pop $RadioEn

  ${If} $LANGUAGE == ${LANG_ENGLISH}
    ${NSD_SetState} $RadioEn ${BST_CHECKED}
  ${Else}
    ${NSD_SetState} $RadioRu ${BST_CHECKED}
  ${EndIf}

  ; Второй проход (после перезапуска с /LANG=): выбор уже применён,
  ; предупреждаем об этом, чтобы повторное нажатие «Далее» не удивляло.
  ${If} $LangFromCmd == "1"
    ${NSD_CreateLabel} 0 72u 100% 24u "$(PAGE_LANG_APPLIED)"
    Pop $0
  ${EndIf}

  nsDialogs::Show
FunctionEnd

Function LangPageLeave
  ; Выбранный язык сравниваем с текущим. Если он другой — перезапускаем
  ; установщик с /LANG=: только так язык применяется ко всем страницам,
  ; потому что окна страниц уже созданы (см. комментарий к разделу «Страницы»).
  ${NSD_GetState} $RadioRu $0
  ${If} $0 == ${BST_CHECKED}
    StrCpy $2 ${LANG_RUSSIAN}
  ${Else}
    StrCpy $2 ${LANG_ENGLISH}
  ${EndIf}

  ${If} $2 != $LANGUAGE
    ; Exec, а не ExecShell: дочерний процесс наследует токен администратора,
    ; поэтому UAC не спрашивает подтверждение повторно.
    Exec '"$EXEPATH" /LANG=$2'
    Quit
  ${EndIf}
FunctionEnd

; ---------------------------------------------------------------------------
;  .onInit: проверки до показа страниц
; ---------------------------------------------------------------------------
Function .onInit
  ; Установщик 32-битный, и без этой строки все записи реестра уходят
  ; в HKLM\SOFTWARE\WOW6432Node: там их не видит «Программы и компоненты»,
  ; а удалятор потом не находит папку установки. Продукт 64-битный,
  ; поэтому работаем с нативным 64-битным видом реестра.
  SetRegView 64

  ; 32-битная Windows не поддерживается: бинарник собран под x86-64.
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "$(NEED_X64)"
    Abort
  ${EndIf}

  ; Если язык пришёл параметром /LANG= (перезапуск после выбора), страницу
  ; выбора языка показывать не нужно.
  ; Разбираем параметр вручную: встроенный разбор /LANG= в этой сборке NSIS
  ; не срабатывает (проверено — страница остаётся на прежнем языке), а
  ; $LANGUAGE, выставленный в .onInit, действует на все страницы, потому что
  ; мастер ещё не создан.
  StrCpy $LangFromCmd "0"
  ${GetParameters} $0
  ${GetOptions} $0 "/LANG=" $1
  ${If} $1 != ""
    StrCpy $LANGUAGE $1
    StrCpy $LangFromCmd "1"
  ${EndIf}
FunctionEnd

; ---------------------------------------------------------------------------
;  Установка
; ---------------------------------------------------------------------------
Section "$(SEC_PLUGIN)" SecMain
  SectionIn RO
  SetShellVarContext all
  SetRegView 64

  StrCpy $TargetDir "$INSTDIR"
  StrCpy $Attempt "0"

  ; --- Копирование самого плагина -----------------------------------------
  ; File не умеет сообщать об ошибке, поэтому копируем и сверяем размер:
  ; при занятом файле (плагин открыт в DAW) размер не совпадёт.
  ${Do}
    IntOp $Attempt $Attempt + 1
    Call ExtractPlugin
    Call VerifyPlugin
    ${If} $0 == "ok"
      ${ExitDo}
    ${EndIf}
    ${If} $Attempt > "2"
      MessageBox MB_ICONSTOP "$(SIZE_MISMATCH)"
      Abort
    ${EndIf}
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "$(SIZE_MISMATCH)" /SD IDCANCEL IDRETRY retry
    Abort
    retry:
  ${Loop}

  ; --- Документация рядом с плагином --------------------------------------
  ; Отдельная папка внутри бандла: хосты читают только Contents\x86_64-win,
  ; лишние каталоги им не мешают.
  SetOutPath "$TargetDir\${BUNDLE_DIR}\Documentation"
  File "docs\README.ru.txt"
  File "docs\README.en.txt"

  ; --- Ярлыки в меню «Пуск» ----------------------------------------------
  CreateDirectory "$SMPROGRAMS\${PRODUCT_NAME}"
  CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}\$(SHORTCUT_DOCS).lnk" \
                 "$TargetDir\${BUNDLE_DIR}\Documentation\README.ru.txt"
  CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}\$(SHORTCUT_GUIDE).lnk" \
                 "$TargetDir\${BUNDLE_DIR}\Documentation\README.en.txt"

  ; --- Запись в реестре и удалятор ---------------------------------------
  ; Uninstall-ключ пишем в HKLM: установка общесистемная (манифест admin).
  WriteRegStr HKLM "${PRODUCT_DIR_REGKEY}" "Vst3Dir"  "$TargetDir"
  WriteRegStr HKLM "${PRODUCT_DIR_REGKEY}" "Version"  "${PRODUCT_VERSION}"
  ; Язык установки запоминаем: удалятор прочитает его через MUI_UNGETLANGUAGE.
  WriteRegStr HKLM "${PRODUCT_DIR_REGKEY}" "InstallerLanguage" "$LANGUAGE"

  WriteUninstaller "$TargetDir\${BUNDLE_DIR}\uninstall.exe"

  CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}\$(SHORTCUT_UNINST).lnk" \
                 "$TargetDir\${BUNDLE_DIR}\uninstall.exe"

  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayName"     "${PRODUCT_NAME} ${PRODUCT_VERSION} (VST3)"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayVersion"  "${PRODUCT_VERSION}"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "Publisher"       "${PRODUCT_PUBLISHER}"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "URLInfoAbout"    "${PRODUCT_URL}"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayIcon"     "$TargetDir\${BUNDLE_DIR}\uninstall.exe"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "UninstallString" '"$TargetDir\${BUNDLE_DIR}\uninstall.exe"'
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "QuietUninstallString" '"$TargetDir\${BUNDLE_DIR}\uninstall.exe" /S'
  WriteRegDWORD HKLM "${PRODUCT_UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${PRODUCT_UNINST_KEY}" "NoRepair" 1
  ; Размер для «Программ и компонентов» считает build.ps1 по фактическим файлам.
  WriteRegDWORD HKLM "${PRODUCT_UNINST_KEY}" "EstimatedSize" ${ESTIMATED_KB}
SectionEnd

; ---------------------------------------------------------------------------
;  Вспомогательные функции установки
; ---------------------------------------------------------------------------
Function ExtractPlugin
  SetOutPath "$TargetDir\${BUNDLE_DIR}\Contents\x86_64-win"
  ; try: не падать, если файл занят — проверку и повтор делаем выше.
  SetOverwrite try
  File "/oname=${BUNDLE_DIR}" "${PLUGIN_FILE}"

  ; Картинка интерфейса рядом с плагином: удобно посмотреть без запуска DAW.
  SetOutPath "$TargetDir\${BUNDLE_DIR}"
  File "/oname=preview.png" "assets\preview.png"
FunctionEnd

; Возвращает в $0 "ok", если скопированный файл совпал по размеру с ожидаемым.
;
; Размер читаем через FileSeek с режимом END: это чистый NSIS без внешних
; макросов, и он работает одинаково для файла любого размера. Попытка
; использовать ${GetSize} из FileFunc.nsh давала ложное несовпадение и
; установщик обрывался на проверке.
Function VerifyPlugin
  ClearErrors
  FileOpen $9 "$TargetDir\${BUNDLE_DIR}\Contents\x86_64-win\${BUNDLE_DIR}" r
  ${If} ${Errors}
    StrCpy $0 "bad"
    Return
  ${EndIf}

  FileSeek $9 0 END $1
  FileClose $9

  ${If} $1 == "${PLUGIN_SIZE}"
    StrCpy $0 "ok"
  ${Else}
    StrCpy $0 "bad"
  ${EndIf}
FunctionEnd

Function OpenPluginFolder
  ExecShell "open" "$TargetDir\${BUNDLE_DIR}"
FunctionEnd

; ---------------------------------------------------------------------------
;  Удаление
; ---------------------------------------------------------------------------
Function un.onInit
  ; Тот же 64-битный вид реестра, что и в установщике, иначе удалятор
  ; не найдёт записанный путь к папке плагина.
  SetRegView 64
  ; Язык удалятора берём из реестра (его записал установщик).
  !insertmacro MUI_UNGETLANGUAGE
FunctionEnd

Section "Uninstall"
  SetShellVarContext all
  SetRegView 64

  ; Папку берём из реестра: удалятор может быть запущен из любого места,
  ; а $INSTDIR внутри удалятора — это папка самого бандла.
  ReadRegStr $0 HKLM "${PRODUCT_DIR_REGKEY}" "Vst3Dir"
  ${If} $0 == ""
    StrCpy $0 "$INSTDIR\.."
  ${EndIf}

  ; Порядок важен: сначала файлы внутри бандла, затем пустые каталоги.
  Delete "$0\${BUNDLE_DIR}\Contents\x86_64-win\${BUNDLE_DIR}"
  Delete "$0\${BUNDLE_DIR}\preview.png"
  Delete "$0\${BUNDLE_DIR}\Documentation\README.ru.txt"
  Delete "$0\${BUNDLE_DIR}\Documentation\README.en.txt"

  ; Если файл плагина остался (занят DAW) — честно сообщаем, а не молчим.
  IfFileExists "$0\${BUNDLE_DIR}\Contents\x86_64-win\${BUNDLE_DIR}" 0 +2
    MessageBox MB_ICONEXCLAMATION "$(UNINST_LOCKED)"

  RMDir "$0\${BUNDLE_DIR}\Contents\x86_64-win"
  RMDir "$0\${BUNDLE_DIR}\Contents"
  RMDir "$0\${BUNDLE_DIR}\Documentation"

  ; Удалятор удаляет сам себя через временную копию — это делает сам NSIS.
  Delete "$0\${BUNDLE_DIR}\uninstall.exe"

  ; Сам бандл и общую папку VST3 (её трогать нельзя — там чужие плагины).
  RMDir "$0\${BUNDLE_DIR}"

  ; Ярлыки удаляем по маске, а не по именам: имена берутся из LangString
  ; и зависят от языка, а язык удалятора может отличаться от языка установки.
  ; Папка наша, поэтому *.lnk здесь безопасно.
  Delete "$SMPROGRAMS\${PRODUCT_NAME}\*.lnk"
  RMDir  "$SMPROGRAMS\${PRODUCT_NAME}"

  DeleteRegKey HKLM "${PRODUCT_UNINST_KEY}"
  DeleteRegKey HKLM "${PRODUCT_DIR_REGKEY}"

  ; Уборка следов установщиков, которые писали в 32-битное представление
  ; реестра (первые сборки до перехода на SetRegView 64). Без этого ключи
  ; остаются в HKLM\SOFTWARE\WOW6432Node навсегда.
  SetRegView 32
  DeleteRegKey HKLM "${PRODUCT_UNINST_KEY}"
  DeleteRegKey HKLM "${PRODUCT_DIR_REGKEY}"
  SetRegView 64
SectionEnd
