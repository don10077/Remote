/**
 * @file winUsbChannel.cpp
 * @brief Канал до пульта напрямую по USB (libusb), когда сетевого драйвера USBLAN нет.
 *
 * Обёртка над пользовательским Ethernet/ARP/DHCP/TCP-стеком libconcord (`usbnet_link.*`):
 * он говорит с пультом bulk-передачами libusb и поднимает поверх них тот же TCP-протокол
 * порта 3074, что и обычное соединение через драйвер Logitech USBLAN. Поэтому выше
 * (`UsbNetLink`) ничего не меняется — канал просто отдаёт байты.
 */

#include "harmony/transport/channel.h"

#ifdef HARMONY_HAVE_USBNET_LINK

#include "usbnet_link.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace harmony::transport {

namespace {

/// Сколько каналов используют общий линк (UsbNetLink_Open закрывает предыдущий).
/// FTP держит управляющее и data-соединение одновременно — второй open не должен
/// рвать первое; линк закрывается с разрывом последнего канала.
int g_linkUsers = 0;

/// Канал поверх прямого USB-соединения (libusb): один TCP-поток к порту протокола.
class WinUsbChannel final : public Channel {
public:
    explicit WinUsbChannel(int connection) : connection_(connection) {}
    ~WinUsbChannel() override {
        if (connection_ >= 0) {
            UsbNetLink_Disconnect(connection_);
            connection_ = -1;
        }
        if (g_linkUsers > 0 && --g_linkUsers == 0) {
            UsbNetLink_Close();
        }
    }

    WinUsbChannel(const WinUsbChannel&) = delete;
    WinUsbChannel& operator=(const WinUsbChannel&) = delete;

    Result<void> send(std::span<const std::uint8_t> bytes) override {
        if (connection_ < 0) {
            return makeError(ErrorCode::Io, "the USB connection to the remote is closed (sending)");
        }
        if (UsbNetLink_Send(connection_, bytes.data(), static_cast<unsigned>(bytes.size())) != 0) {
            return makeError(ErrorCode::Io, "connection to the remote lost over USB (sending)");
        }
        return {};
    }

    Result<std::vector<std::uint8_t>> receive(std::size_t count, std::chrono::milliseconds timeout) override {
        std::vector<std::uint8_t> out(count);
        std::size_t got = 0;
        while (got < count) {
            // UsbNetLink_Recv отдаёт одну порцию («push»); на входе — вместимость, на выходе
            // число прочитанных байт. Как у сокета: 0 байт — пульт закрыл соединение.
            unsigned int chunk = static_cast<unsigned>(count - got);
            const int result = UsbNetLink_Recv(connection_, out.data() + got, chunk,
                                               static_cast<unsigned>(timeout.count()));
            if (result != 0) {
                return makeError(ErrorCode::Io, "connection to the remote lost over USB (receiving)");
            }
            if (chunk == 0) {
                return makeError(ErrorCode::Io, "the remote closed the USB connection (receiving)");
            }
            got += chunk;
        }
        return out;
    }

private:
    int connection_;
};

} // namespace

Result<std::unique_ptr<Channel>> connectWinUsb(std::uint16_t port) {
    // Пульт, который только что подключили или перезапустили, не сразу отвечает: он ждёт
    // адрес по DHCP/ARP. Ждём его до 15 с; обычно адрес уже есть и открытие мгновенное.
    constexpr unsigned kOpenTimeoutMs = 15000;
    constexpr unsigned kConnectTimeoutMs = 10000;

    if (g_linkUsers == 0) {
        if (UsbNetLink_Open(kOpenTimeoutMs) != 0) {
            return makeError(ErrorCode::Io, "the remote is not reachable over direct USB (WinUSB/libusb)");
        }
    }
    const int connection = UsbNetLink_Connect(port, kConnectTimeoutMs);
    if (connection < 0) {
        if (g_linkUsers == 0) {
            UsbNetLink_Close();
        }
        return makeError(ErrorCode::Io, "the remote did not accept a USB connection (direct USB)");
    }
    ++g_linkUsers;
    return std::unique_ptr<Channel>(std::make_unique<WinUsbChannel>(connection));
}

} // namespace harmony::transport

#endif // HARMONY_HAVE_USBNET_LINK
