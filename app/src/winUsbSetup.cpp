/** @file Отдельный процесс с правами администратора. Использует только системный winusb.inf. */
#include "harmonyUsbDevice.h"
#include <newdev.h>
#include <shellapi.h>

namespace {
using harmony::usb::Device;
constexpr GUID usbClass{0x88bae032, 0x5a81, 0x49f0, {0xbc,0x3d,0xa4,0xff,0x13,0x82,0x16,0xd6}};
constexpr wchar_t usbClassText[] = L"{88BAE032-5A81-49F0-BC3D-A4FF138216D6}";

/// @return Код Windows или 0 для системной записи WinUSB вне зависимости от языка ОС.
DWORD selectDriver(HDEVINFO set, SP_DEVINFO_DATA* device, SP_DRVINFO_DATA_W& driver) {
    SP_DEVINSTALL_PARAMS_W params{};
    params.cbSize = sizeof(params);
    if (!SetupDiGetDeviceInstallParamsW(set, device, &params)) return GetLastError();
    params.Flags |= DI_ENUMSINGLEINF;
    params.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
    const auto length = GetSystemWindowsDirectoryW(params.DriverPath, MAX_PATH);
    if (!length || length >= MAX_PATH || wcscat_s(params.DriverPath, MAX_PATH, L"\\INF\\winusb.inf"))
        return ERROR_BAD_PATHNAME;
    if (!SetupDiSetDeviceInstallParamsW(set, device, &params) ||
        !SetupDiBuildDriverInfoList(set, device, SPDIT_CLASSDRIVER)) return GetLastError();
    driver.cbSize = sizeof(driver);
    for (DWORD index = 0; SetupDiEnumDriverInfoW(set, device, SPDIT_CLASSDRIVER, index, &driver); ++index) {
        alignas(SP_DRVINFO_DETAIL_DATA_W) BYTE bytes[16384]{};
        auto* detail = reinterpret_cast<SP_DRVINFO_DETAIL_DATA_W*>(bytes);
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDriverInfoDetailW(set, device, &driver, detail, sizeof(bytes)-4, nullptr)) continue;
        for (auto* id = detail->HardwareID; *id; id += wcslen(id) + 1)
            if (_wcsicmp(id, L"USB\\MS_COMP_WINUSB") == 0) return ERROR_SUCCESS;
    }
    return ERROR_NOT_FOUND;
}

/// @param remote Единственный повторно проверенный пульт.
/// @return Код установки. При ошибке возвращаем прежний класс устройства.
DWORD install(Device& remote) {
    // Проверяем наличие универсальной записи до изменения класса пульта.
    const auto list = SetupDiCreateDeviceInfoList(&usbClass, nullptr);
    if (list == INVALID_HANDLE_VALUE) return GetLastError();
    SP_DRVINFO_DATA_W driver{};
    DWORD error = selectDriver(list, nullptr, driver);
    SetupDiDestroyDeviceInfoList(list);
    if (error) return error;

    wchar_t original[64]{};
    DWORD size = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(remote.set, &remote.data, SPDRP_CLASSGUID, nullptr,
            reinterpret_cast<BYTE*>(original), sizeof(original), &size)) {
        if (GetLastError() != ERROR_INVALID_DATA) return GetLastError();
        size = 0;
    }
    const bool change = _wcsicmp(original, usbClassText) != 0;
    if (change && !SetupDiSetDeviceRegistryPropertyW(remote.set, &remote.data, SPDRP_CLASSGUID,
            reinterpret_cast<const BYTE*>(usbClassText), sizeof(usbClassText))) return GetLastError();
    remote.data.ClassGuid = usbClass;
    driver = {};
    error = selectDriver(remote.set, &remote.data, driver);
    BOOL reboot = FALSE;
    if (!error && (!SetupDiSetSelectedDriverW(remote.set, &remote.data, &driver) ||
        !DiInstallDevice(nullptr, remote.set, &remote.data, &driver, 0, &reboot))) error = GetLastError();
    if (error && change && !SetupDiSetDeviceRegistryPropertyW(remote.set, &remote.data, SPDRP_CLASSGUID,
            size ? reinterpret_cast<const BYTE*>(original) : nullptr, size)) return GetLastError();
    return error ? error : (reboot ? ERROR_SUCCESS_REBOOT_REQUIRED : ERROR_SUCCESS);
}

/// @return Результат установки или отката для конкретного экземпляра, выбранного приложением.
DWORD run(int count, wchar_t** args) {
    Device remote;
    if (count == 3 && wcscmp(args[1], L"--setup") == 0) {
        if (!remote.find() || remote.direct) return 0;
        if (MessageBoxW(nullptr, args[2], L"Harmony", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES)
            return ERROR_CANCELLED;
        return install(remote);
    }
    if (count != 3 || !remote.find() || _wcsicmp(args[2], remote.id)) return ERROR_NO_SUCH_DEVINST;
    if (!remote.direct && !wcscmp(args[1], L"--install")) return install(remote);
    if (remote.direct && !wcscmp(args[1], L"--rollback")) {
        BOOL reboot = FALSE;
        if (!DiRollbackDriver(remote.set, &remote.data, nullptr, 0, &reboot)) return GetLastError();
        return reboot ? ERROR_SUCCESS_REBOOT_REQUIRED : ERROR_SUCCESS;
    }
    return ERROR_INVALID_PARAMETER;
}
} // namespace

/// @return Код Win32 для установщика или приложения.
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    int count = 0;
    auto** args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return static_cast<int>(GetLastError());
    const auto result = run(count, args);
    LocalFree(args);
    return static_cast<int>(result);
}
