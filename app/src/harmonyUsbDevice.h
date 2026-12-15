#pragma once

#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <cwchar>

namespace harmony::usb {
/// Список только присутствующих устройств. Не выбираем первое из нескольких пультов.
struct Device {
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    SP_DEVINFO_DATA data{};
    wchar_t id[MAX_DEVICE_ID_LEN]{};
    bool direct = false;

    Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    ~Device() {
        if (set != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(set);
    }

    /// @return Найден единственный включённый Harmony USBLAN (900/1000/1100).
    bool find() {
        constexpr wchar_t prefix[] = L"USB\\VID_046D&PID_C11F\\";
        if (set == INVALID_HANDLE_VALUE) return false;
        SP_DEVINFO_DATA entry{};
        entry.cbSize = sizeof(entry);
        for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &entry); ++i) {
            wchar_t instance[MAX_DEVICE_ID_LEN]{};
            if (!SetupDiGetDeviceInstanceIdW(set, &entry, instance, MAX_DEVICE_ID_LEN, nullptr)) return false;
            if (_wcsnicmp(instance, prefix, sizeof(prefix) / sizeof(wchar_t) - 1) != 0) continue;
            if (*id) return false;
            data = entry;
            wcscpy_s(id, MAX_DEVICE_ID_LEN, instance);
        }
        if (GetLastError() != ERROR_NO_MORE_ITEMS || !*id) return false;
        ULONG status = 0, problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, data.DevInst, 0) != CR_SUCCESS ||
            problem == CM_PROB_DISABLED) return false;
        wchar_t service[256]{};
        if (SetupDiGetDeviceRegistryPropertyW(set, &data, SPDRP_SERVICE, nullptr,
                reinterpret_cast<BYTE*>(service), sizeof(service), nullptr)) {
            direct = _wcsicmp(service, L"WinUSB") == 0;
        } else if (GetLastError() != ERROR_INVALID_DATA) {
            return false;
        }
        return true;
    }
};
} // namespace harmony::usb
