#!/usr/bin/env bash
# Точное воспроизведение Linux-джобов CI в Docker (нужен запущенный Docker):
#   ubuntu 24.04, g++ 13 (libstdc++ 13), системные pugixml 1.14/zlib/gtest —
#   как на runner'е GitHub Actions.
#
# Это важнее локальной сборки MSYS2: там другие версии системных библиотек,
# и часть ошибок CI видна только здесь (пример: присваивание std::string
# pugi::xml_attribute работает с pugixml 1.15+, а системный 1.14 из Ubuntu
# 24.04 его не имеет — прогон CI 49517944520).
#
# Запуск из корня репозитория:
#   docker run --rm -v "<путь_к_репозиторию>:/src" -w /src ubuntu:24.04 bash /src/tools/ci-repro.sh
#
# Собирает ядро+CLI+тесты дважды (без графического приложения — Qt в образе нет):
#   Debug   — флаги пресета core-only; аналог джобы «Core (GCC, -Werror)»;
#   Release — флаги пресета release; аналог джобы «Linux (AppImage)»: на -O3
#             GCC 13 даёт дополнительные предупреждения (пример: ложный
#             -Warray-bounds на vector::insert в ssirSequences.cpp).
# Полные логи: temp/ci-repro.log (папка temp/ в .gitignore).
set -o pipefail
export DEBIAN_FRONTEND=noninteractive
mkdir -p temp
: > temp/ci-repro.log

apt-get update -qq || { echo "APT UPDATE FAILED"; exit 1; }
apt-get install -y -qq git ninja-build cmake g++ ccache pkg-config \
    libudev-dev libzip-dev libgtest-dev libpugixml-dev nlohmann-json3-dev zlib1g-dev >/dev/null \
    || { echo "APT INSTALL FAILED"; exit 1; }

echo "--- compiler: $(g++ --version | head -1)"
echo "--- cmake:    $(cmake --version | head -1)"

build_and_test() {
    local build_dir=$1
    local build_type=$2
    local label=$3
    echo "--- $label: configure ($build_type)"
    rm -rf "$build_dir"
    if ! cmake -S . -B "$build_dir" -G Ninja \
            -DCMAKE_BUILD_TYPE="$build_type" \
            -DHARMONY_BUILD_APP=OFF \
            -DHARMONY_WARNINGS_AS_ERRORS=ON > /tmp/conf.log 2>&1; then
        echo "$label: CONFIGURE FAILED:"
        tail -30 /tmp/conf.log
        return 1
    fi
    tail -2 /tmp/conf.log
    echo "--- $label: build"
    if ! cmake --build "$build_dir" -j "$(nproc)" 2>&1 | tee -a temp/ci-repro.log | tail -40; then
        echo "$label: BUILD FAILED (полный лог: temp/ci-repro.log)"
        return 1
    fi
    echo "--- $label: tests"
    if ! ctest --test-dir "$build_dir" --output-on-failure -j "$(nproc)" 2>&1 | tee -a temp/ci-repro.log | tail -20; then
        echo "$label: TESTS FAILED (полный лог: temp/ci-repro.log)"
        return 1
    fi
    echo "--- $label: OK"
    return 0
}

rc=0
build_and_test build/core-linux13 Debug "core-only (Debug)" || rc=1
build_and_test build/core-linux13-rel Release "release без приложения (Release)" || rc=1
exit "$rc"