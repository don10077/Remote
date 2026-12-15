@echo off
chcp 65001 >nul
setlocal EnableExtensions

rem ===========================================================================
rem  Сборка Harmony под Windows одной командой: build.cmd (или двойной щелчок).
rem
rem  Что делает:
rem    1. находит MSYS2 и добавляет его в PATH только для этого запуска;
rem    2. если чего-то не хватает (компилятор, CMake, Ninja, Qt 6, GoogleTest) -
rem       обновляет MSYS2 (pacman -Syu) и ставит недостающие пакеты;
rem    3. проверяет ядро с -Werror (пресет core-only + тесты, аналог джобы CI
rem       «Core (GCC, -Werror)»);
rem    4. настраивает отдельную сборку UCRT64 (пресет release, как в CI);
rem    5. обновляет переводы (tools\updateTranslations.py);
rem    6. собирает Release и прогоняет тесты;
rem    7. прогоняет точное воспроизведение CI в Docker (ubuntu 24.04 + g++ 13,
rem       tools\ci-repro.sh; 10-20 минут). Пропускается, если Docker не запущен,
rem       или с параметром nodocker (build.cmd nodocker);
rem    8. кладёт harmony.exe со всеми DLL в dist\win - оттуда он запускается
rem       без MSYS2 и его можно копировать на другой компьютер;
rem    9. с параметром installer (build.cmd installer) ещё и собирает установщик
rem       dist\Harmony-<версия>-setup.exe (NSIS ставится через pacman сам).
rem
rem  Путь к MSYS2 можно переопределить переменной окружения MSYS2_ROOT.
rem ===========================================================================

if not defined MSYS2_ROOT set "MSYS2_ROOT=D:\Install\MSYS2"
set "PRESET=win-release"
set "BUILD_DIR=build\ucrt64\%PRESET%"
set "DIST=dist\win"
set "NSIS_PACKAGE=mingw-w64-ucrt-x86_64-nsis"
set "PACKAGES=mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-clang mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-qt6-base mingw-w64-ucrt-x86_64-qt6-svg mingw-w64-ucrt-x86_64-qt6-translations mingw-w64-ucrt-x86_64-gtest mingw-w64-ucrt-x86_64-pugixml mingw-w64-ucrt-x86_64-libzip mingw-w64-ucrt-x86_64-libusb mingw-w64-ucrt-x86_64-pkgconf"

set "UCRT=%MSYS2_ROOT%\ucrt64"
set "PATH=%UCRT%\bin;%MSYS2_ROOT%\usr\bin;%PATH%"

rem Работаем из папки, где лежит этот файл, откуда бы его ни запустили.
cd /d "%~dp0"

if not exist "%MSYS2_ROOT%\usr\bin\pacman.exe" (
    echo [ошибка] MSYS2 не найден в "%MSYS2_ROOT%".
    echo          Установите MSYS2 или задайте путь: set MSYS2_ROOT=C:\msys64
    goto :fail
)

rem --- 1. Проверка инструментов --------------------------------------------
set "MISSING="
if not exist "%UCRT%\include\zip.h" set "MISSING=1"
if not exist "%UCRT%\lib\pkgconfig\libusb-1.0.pc" set "MISSING=1"
if not exist "%UCRT%\bin\libusb-1.0.dll" set "MISSING=1"
if not exist "%UCRT%\bin\pkg-config.exe" set "MISSING=1"
if not exist "%UCRT%\bin\g++.exe"   set "MISSING=1"
if not exist "%UCRT%\bin\clang++.exe" set "MISSING=1"
if not exist "%UCRT%\bin\cmake.exe" set "MISSING=1"
if not exist "%UCRT%\bin\ninja.exe" set "MISSING=1"
if not exist "%UCRT%\lib\cmake\Qt6Widgets\Qt6WidgetsConfig.cmake" set "MISSING=1"
if not exist "%UCRT%\lib\cmake\Qt6Svg\Qt6SvgConfig.cmake"           set "MISSING=1"
if not exist "%UCRT%\lib\cmake\GTest\GTestConfig.cmake"           set "MISSING=1"
rem Переводы стандартных кнопок Qt («Да», «Нет», «Отмена»).
if not exist "%UCRT%\share\qt6\translations\qtbase_ru.qm"         set "MISSING=1"
if not exist "%UCRT%\lib\cmake\pugixml\pugixml-config.cmake"     set "MISSING=1"

if defined MISSING (
    call :pacman_update
    if errorlevel 1 goto :fail
    echo --- Установка недостающих пакетов MSYS2 ---
    "%MSYS2_ROOT%\usr\bin\pacman.exe" -S --needed --noconfirm %PACKAGES%
    if errorlevel 1 (
        echo [ошибка] pacman не смог установить пакеты.
        goto :fail
    )
)

rem --- 2. Локальные пресеты (путь к тулчейну) ------------------------------
if not exist "CMakeUserPresets.json" (
    copy /Y "CMakeUserPresets.json.example" "CMakeUserPresets.json" >nul
)

rem --- Проверка зависимостей CI для Linux/macOS до долгой компиляции --------
set "PYTHON="
python --version >nul 2>&1 && set "PYTHON=python"
if not defined PYTHON py -3 --version >nul 2>&1 && set "PYTHON=py -3"
if not defined PYTHON (
    echo [ошибка] Для проверки пакетов CI нужен Python 3. Установите Python и повторите сборку.
    goto :fail
)
echo --- Проверка Qt для Linux и macOS ---
%PYTHON% -m unittest discover -s tests -p test_check_ci_qt.py
if errorlevel 1 goto :fail
%PYTHON% tools\checkCiQt.py
if errorlevel 1 goto :fail

rem --- Проверка ядра с -Werror (аналог джобы CI «Core (GCC, -Werror)») ------
rem Пресет core-only: ядро, CLI и тесты без Qt, предупреждения как ошибки.
rem Отдельная инкрементальная сборка: повторные запуски быстрые, а ошибки
rem компиляции ядра видны до долгой сборки приложения.
echo --- Проверка core-only (-Werror) ---
"%UCRT%\bin\cmake.exe" --preset core-only -B "build\ucrt64\core-only" -DCMAKE_C_COMPILER="%UCRT%/bin/gcc.exe" -DCMAKE_CXX_COMPILER="%UCRT%/bin/g++.exe" -DCMAKE_MAKE_PROGRAM="%UCRT%/bin/ninja.exe"
if errorlevel 1 goto :fail
"%UCRT%\bin\cmake.exe" --build "build\ucrt64\core-only"
if errorlevel 1 goto :fail
"%UCRT%\bin\ctest.exe" --test-dir "build\ucrt64\core-only" --output-on-failure --no-tests=error
if errorlevel 1 goto :fail

rem --- 3. Настройка UCRT64 ------------------------------------------------
rem Отдельный каталог не смешивает новую сборку с прежней MinGW64.
rem Явные пути также учитывают MSYS2_ROOT без правки локальных пресетов.
echo --- Настройка сборки UCRT64 ---
"%UCRT%\bin\cmake.exe" --preset release -B "%BUILD_DIR%" -DCMAKE_C_COMPILER="%UCRT%/bin/gcc.exe" -DCMAKE_CXX_COMPILER="%UCRT%/bin/g++.exe" -DCMAKE_MAKE_PROGRAM="%UCRT%/bin/ninja.exe"
if errorlevel 1 goto :fail

rem --- 4. Переводы ------------------------------------------------------------
rem Новые строки tr() попадают в harmony_ru.ts пустыми (type="unfinished"),
rem готовые переводы сохраняются. Python уже найден для проверки пакетов CI.
echo --- Переводы ---
%PYTHON% tools\updateTranslations.py
if errorlevel 1 echo [предупреждение] updateTranslations.py завершился с ошибкой, harmony_ru.ts мог не обновиться.

:build
rem --- 5. Сборка и тесты ---------------------------------------------------
echo --- Сборка ---
"%UCRT%\bin\cmake.exe" --build "%BUILD_DIR%"
if errorlevel 1 goto :fail

rem GCC и Clang диагностируют разные предупреждения. Отдельный каталог сохраняет
rem обе инкрементальные сборки; Clang проверяет приложение, CLI и тестовые цели.
echo --- Дополнительная сборка Clang ---
"%UCRT%\bin\cmake.exe" --preset release-clang -B "build\ucrt64\win-clang" -DCMAKE_C_COMPILER="%UCRT%/bin/clang.exe" -DCMAKE_CXX_COMPILER="%UCRT%/bin/clang++.exe" -DCMAKE_MAKE_PROGRAM="%UCRT%/bin/ninja.exe"
if errorlevel 1 goto :fail
"%UCRT%\bin\cmake.exe" --build "build\ucrt64\win-clang" -- -k 0
if errorlevel 1 goto :fail

echo --- Тесты ---
"%UCRT%\bin\ctest.exe" --test-dir "%BUILD_DIR%" --output-on-failure --no-tests=error
if errorlevel 1 goto :fail

rem --- Проверка CI в Docker (tools\ci-repro.sh) ------------------------------
rem Точная среда CI: ubuntu 24.04, g++ 13 и системный pugixml 1.14 - то, чего
rem нет в MSYS2. Ловит ошибки сборки, невидимые локальной проверкой (пример:
rem присваивание std::string pugi::xml_attribute, прогон CI 49517944520).
rem Занимает 10-20 минут. Пропускается, если Docker не найден или не запущен,
rem либо с параметром nodocker (build.cmd nodocker).
set "SKIP_DOCKER=0"
if /i "%~1"=="nodocker" set "SKIP_DOCKER=1"
if "%SKIP_DOCKER%"=="1" goto :docker_done
where docker >nul 2>&1
if errorlevel 1 (
    echo [пропуск] Docker не найден в PATH - проверка CI в контейнере пропущена.
    goto :docker_done
)
docker info >nul 2>&1
if errorlevel 1 (
    echo [пропуск] Docker не запущен - проверка CI в контейнере пропущена.
    goto :docker_done
)
echo --- Проверка CI в Docker (10-20 минут) ---
docker run --rm -v "%CD%:/src" -w /src ubuntu:24.04 bash /src/tools/ci-repro.sh
if errorlevel 1 goto :fail
:docker_done

rem --- 6. Раскладка в dist -------------------------------------------------
echo --- Копирование в %DIST% ---
set "MSYSTEM=UCRT64"
set "CHERE_INVOKING=1"
"%MSYS2_ROOT%\usr\bin\bash.exe" -lc "bash tools/deploy-win.sh '%BUILD_DIR:\=/%/app/harmony.exe' '%DIST:\=/%' '%BUILD_DIR:\=/%/cli/harmony-cli.exe'"
if errorlevel 1 (
    echo [ошибка] Не удалось скопировать в %DIST%.
    echo          Если harmony.exe сейчас запущен - закройте его и повторите.
    goto :fail
)

rem --- 7. Установщик (build.cmd installer) -------------------------------------
if /i not "%~1"=="installer" goto :done
if not exist "%UCRT%\bin\makensis.exe" (
    call :pacman_update
    if errorlevel 1 goto :fail
    echo --- Установка NSIS ---
    "%MSYS2_ROOT%\usr\bin\pacman.exe" -S --needed --noconfirm %NSIS_PACKAGE%
    if errorlevel 1 goto :fail
)
echo --- Установщик ---
"%MSYS2_ROOT%\usr\bin\bash.exe" -lc "bash tools/make-installer-win.sh '%BUILD_DIR:\=/%' '%DIST:\=/%' dist"
if errorlevel 1 goto :fail

:done
echo.
echo [готово] %DIST%\harmony.exe
if /i "%~1"=="installer" echo [готово] установщик в папке dist
call :maybe_pause
exit /b 0

:fail
echo.
echo [ошибка] Сборка не удалась, подробности выше.
call :maybe_pause
exit /b 1

rem Полное обновление MSYS2 перед установкой: -S без -Syu даёт частичное
rem обновление (новые пакеты при старых библиотеках), которое MSYS2 не поддерживает.
rem Если обновилось ядро (pacman, msys2-runtime), первый проход на этом
rem заканчивается и закрывает процессы MSYS2; второй проход ставит остальное.
:pacman_update
echo --- Обновление MSYS2 (pacman -Syu) ---
"%MSYS2_ROOT%\usr\bin\pacman.exe" -Syu --noconfirm
"%MSYS2_ROOT%\usr\bin\pacman.exe" -Syu --noconfirm
if errorlevel 1 (
    echo [ошибка] pacman -Syu не смог обновить MSYS2.
    echo          Закройте все окна MSYS2 и запустите build.cmd ещё раз.
    echo          Если не поможет - обновите вручную в окне MSYS2: pacman -Syu
    exit /b 1
)
exit /b 0

rem Пауза, чтобы окно не закрылось сразу, если файл запущен двойным щелчком.
:maybe_pause
echo %cmdcmdline% | findstr /i /c:"%~nx0" >nul && pause
exit /b 0
