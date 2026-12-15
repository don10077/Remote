# transport — связь с пультом.
#
# Harmony 900 подключается к ПК как USB-Ethernet и доступен по адресу 169.254.1.2:
# конфигурация читается и пишется командами по TCP (порт 3074).

add_library(harmony_transport
    src/concordTransfer.cpp
    src/usbNetLink.cpp
    src/linkFactory.cpp
    src/remoteServices.cpp
    src/tcpChannel.cpp
    src/winUsbChannel.cpp
    src/usbnet.cpp
    src/harmonyHidReader.cpp
    src/hidChannel.cpp
    src/fileProtocolReader.cpp
    src/hubConfigReader.cpp
)
add_library(harmony::transport ALIAS harmony_transport)

target_include_directories(harmony_transport
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(harmony_transport PUBLIC harmony::core)
target_link_libraries(harmony_transport PRIVATE hidapi::hidapi)
target_link_libraries(harmony_transport PRIVATE harmony_concord harmony_zip pugixml::pugixml)
# Конфигурация Harmony Hub (порт 8088) приходит в JSON.
target_link_libraries(harmony_transport PRIVATE nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(harmony_transport PRIVATE ws2_32)
endif()

# Прямой USB-канал (libusb) — необязательный: нужен, когда на Windows пульт привязан к
# WinUSB и сетевого драйвера USBLAN нет. Без libusb собирается только TCP-путь.
# Для универсальной сборки macOS канал не включаем: libusb из Homebrew только native
# (arm64), x86_64-срез не слинкуется (прогон CI 49517944520, джоба macOS); прямой
# USB-канал — сценарий Windows. Решение должно совпадать с third_party/libconcord.
find_package(PkgConfig QUIET)
set(HARMONY_SKIP_LIBUSB OFF)
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    list(LENGTH CMAKE_OSX_ARCHITECTURES HARMONY_OSX_ARCH_COUNT)
    if(HARMONY_OSX_ARCH_COUNT GREATER 1)
        set(HARMONY_SKIP_LIBUSB ON)
    endif()
endif()
if(PkgConfig_FOUND AND NOT HARMONY_SKIP_LIBUSB)
    pkg_check_modules(TRANSPORT_LIBUSB IMPORTED_TARGET GLOBAL libusb-1.0)
endif()
if(TRANSPORT_LIBUSB_FOUND)
    target_compile_definitions(harmony_transport PRIVATE HARMONY_HAVE_USBNET_LINK=1)
    target_link_libraries(harmony_transport PRIVATE PkgConfig::TRANSPORT_LIBUSB)
endif()

target_compile_features(harmony_transport PUBLIC cxx_std_23)
harmony_set_warnings(harmony_transport)
