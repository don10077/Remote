/**
 * @file remoteServices.cpp
 * @brief Служба настроек (HTTP, порт 80) и консоль (telnet, порт 23) Harmony 900.
 */

#include "harmony/transport/remoteServices.h"

#include "harmony/transport/usbnet.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace harmony::transport {

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::chrono::milliseconds kConnectTimeout{3000};
constexpr std::chrono::milliseconds kHttpTimeout{5000};

/// Подключение: через фабрику (тесты), иначе прямой USB, иначе TCP.
Result<std::unique_ptr<Channel>> open(const ChannelFactory& factory, const std::string& host, std::uint16_t port) {
    if (factory) {
        return factory();
    }
#ifdef HARMONY_HAVE_USBNET_LINK
    // Прямой USB первым: пульт на WinUSB сетевого адаптера не имеет, и TCP к 169.254.1.2
    // висел бы до таймаута. Порядок тот же, что у UsbNetLink::openChannel.
    if (auto usb = connectWinUsb(port)) {
        return usb;
    }
#endif
    return connectTcp(host, port, kConnectTimeout);
}

Result<void> sendText(Channel& channel, std::string_view text) {
    return channel.send({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

std::string trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(first, last - first + 1));
}

/// Предел ответа службы настроек: настоящие ответы — сотни байт; больше — сбой, память не тратим.
constexpr std::size_t kMaxHttpResponse = 1024U * 1024U;
/// Предел заголовков ответа.
constexpr std::size_t kMaxHttpHeaders = 16U * 1024U;

/**
 * @brief Значение Content-Length из заголовков ответа.
 * @param headers Заголовки до пустой строки, без неё.
 * @return Длина тела; nullopt — заголовка нет или значение не число.
 */
std::optional<std::size_t> contentLength(std::string_view headers) {
    constexpr std::string_view kName = "content-length:";
    std::size_t lineStart = 0;
    while (lineStart < headers.size()) {
        auto lineEnd = headers.find("\r\n", lineStart);
        if (lineEnd == std::string_view::npos) {
            lineEnd = headers.size();
        }
        const std::string_view line = headers.substr(lineStart, lineEnd - lineStart);
        lineStart = lineEnd + 2;
        if (line.size() < kName.size() ||
            !std::ranges::equal(line.substr(0, kName.size()), kName, [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == b;
            })) {
            continue;
        }
        const std::string value = trim(line.substr(kName.size()));
        if (value.empty() || !std::ranges::all_of(value, [](char c) { return c >= '0' && c <= '9'; }) ||
            value.size() > 12) {
            return std::nullopt;
        }
        return static_cast<std::size_t>(std::stoull(value));
    }
    return std::nullopt;
}

/**
 * @brief Ответ HTTP целиком: заголовки, затем тело.
 *
 * Тело читается по Content-Length — ровно столько байт, без ожидания, пока сервер закроет
 * соединение. Без Content-Length (и без заголовков вообще, так тоже бывает) — до закрытия
 * соединения или паузы @p timeout. Ответ больше kMaxHttpResponse — ошибка.
 * @return Текст ответа; пустой — сервер ничего не прислал.
 */
Result<std::string> readHttpResponse(Channel& channel, std::chrono::milliseconds timeout) {
    std::string out;
    std::optional<std::size_t> bodyStart;
    while (!bodyStart) {
        auto byte = channel.receive(1, timeout);
        if (!byte) {
            return out; // закрыто до конца заголовков: разбирают то, что есть
        }
        out.push_back(static_cast<char>((*byte)[0]));
        if (out.ends_with("\r\n\r\n")) {
            bodyStart = out.size();
        } else if (out.size() > kMaxHttpHeaders) {
            return makeError(ErrorCode::Remote, "the remote sent too long a response header");
        }
    }
    if (const auto length = contentLength(std::string_view(out).substr(0, *bodyStart - 4))) {
        if (*length > kMaxHttpResponse - out.size()) {
            return makeError(ErrorCode::Remote, "the remote sent too large a response: %1 bytes",
                             {std::to_string(*length)});
        }
        if (*length > 0) {
            auto body = channel.receive(*length, timeout);
            if (!body) {
                return makeError(ErrorCode::Remote, "the remote sent an incomplete response");
            }
            out.append(body->begin(), body->end());
        }
        return out;
    }
    while (auto byte = channel.receive(1, timeout)) {
        out.push_back(static_cast<char>((*byte)[0]));
        if (out.size() > kMaxHttpResponse) {
            return makeError(ErrorCode::Remote, "the remote sent too large a response: over %1 bytes",
                             {std::to_string(kMaxHttpResponse)});
        }
    }
    return out;
}

/// Код ответа HTTP («HTTP/1.0 404 …» → 404); 0 — ответ без строки статуса (так тоже бывает).
int httpStatus(std::string_view response) {
    if (!response.starts_with("HTTP/")) {
        return 0;
    }
    const auto space = response.find(' ');
    if (space == std::string_view::npos || space + 4 > response.size()) {
        return 0;
    }
    int code = 0;
    for (std::size_t i = space + 1; i < space + 4; ++i) {
        if (response[i] < '0' || response[i] > '9') {
            return 0;
        }
        code = code * 10 + (response[i] - '0');
    }
    return code;
}

// --- канал событий (HAO) -----------------------------------------------------------

/// Что отправляет собственный интерфейс пульта перед сопряжением Z-Wave (afterglow rf_pairing.py).
constexpr std::string_view kReadyForRf = "<Event><Payload><Name>RF:ReadyForRF</Name></Payload></Event>";
constexpr std::string_view kAddReceiver =
    "<Event><Payload><Name>RF:AddReceiver</Name><Params></Params></Payload></Event>";
/// Предел одного сообщения канала событий: настоящие — сотни байт.
constexpr std::size_t kMaxEvent = 64U * 1024U;
/// Сколько ждать подтверждения готовности перед включением сопряжения.
constexpr std::chrono::milliseconds kReadyWait{500};

Result<void> sendEvent(Channel& channel, std::string_view message) {
    std::string framed(message);
    framed.push_back('\0');
    return sendText(channel, framed);
}

/// Одно сообщение канала событий до '\0'; nullopt — время вышло или канал закрыт.
std::optional<std::string> readEvent(Channel& channel, Clock::time_point deadline) {
    std::string event;
    while (Clock::now() < deadline) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
        auto byte = channel.receive(1, left);
        if (!byte) {
            return std::nullopt;
        }
        if ((*byte)[0] == 0) {
            return event;
        }
        event.push_back(static_cast<char>((*byte)[0]));
        if (event.size() > kMaxEvent) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

/// Имя события из `<Name>…</Name>`; пусто — поля нет.
std::string_view eventName(std::string_view event) {
    constexpr std::string_view open = "<Name>";
    constexpr std::string_view close = "</Name>";
    const auto start = event.find(open);
    if (start == std::string_view::npos) {
        return {};
    }
    const auto end = event.find(close, start + open.size());
    if (end == std::string_view::npos) {
        return {};
    }
    return event.substr(start + open.size(), end - start - open.size());
}

// --- telnet ------------------------------------------------------------------------

constexpr std::uint8_t kIac = 255;
constexpr std::uint8_t kDont = 254;
constexpr std::uint8_t kDo = 253;
constexpr std::uint8_t kWont = 252;
constexpr std::uint8_t kWill = 251;
constexpr std::uint8_t kSb = 250;
constexpr std::uint8_t kSe = 240;

/**
 * @brief Сессия telnet: на все предложения сервера отвечаем отказом,
 *        и дальше идёт обычный построчный текст.
 */
class TelnetSession {
public:
    explicit TelnetSession(Channel& channel) : channel_(channel) {}

    /// Читает текст, пока в нём не появится одна из строк @p needles или не истечёт время.
    std::string readUntil(std::initializer_list<std::string_view> needles, Clock::time_point deadline) {
        std::string text;
        for (;;) {
            const auto byte = next(deadline);
            if (!byte) {
                return text;
            }
            text.push_back(static_cast<char>(*byte));
            for (const auto needle : needles) {
                if (text.ends_with(needle)) {
                    return text;
                }
            }
        }
    }

    Result<void> sendLine(std::string_view line) { return sendText(channel_, std::string(line) + "\r\n"); }

private:
    /// Следующий байт данных; служебные команды обрабатываются по пути.
    std::optional<std::uint8_t> next(Clock::time_point deadline) {
        for (;;) {
            const auto byte = raw(deadline);
            if (!byte || *byte != kIac) {
                return byte;
            }
            const auto verb = raw(deadline);
            if (!verb) {
                return std::nullopt;
            }
            if (*verb == kIac) {
                return kIac; // экранированный 0xFF — это данные
            }
            if (*verb == kDo || *verb == kDont || *verb == kWill || *verb == kWont) {
                const auto option = raw(deadline);
                if (!option) {
                    return std::nullopt;
                }
                if (*verb == kDo || *verb == kWill) {
                    const std::array<std::uint8_t, 3> refuse = {kIac, *verb == kDo ? kWont : kDont, *option};
                    (void)channel_.send(refuse);
                }
            } else if (*verb == kSb) {
                // Подпереговоры — пропускаем до IAC SE.
                std::uint8_t previous = 0;
                for (;;) {
                    const auto skipped = raw(deadline);
                    if (!skipped) {
                        return std::nullopt;
                    }
                    if (previous == kIac && *skipped == kSe) {
                        break;
                    }
                    previous = *skipped;
                }
            }
        }
    }

    std::optional<std::uint8_t> raw(Clock::time_point deadline) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
        if (left.count() <= 0) {
            return std::nullopt;
        }
        auto byte = channel_.receive(1, left);
        return byte ? std::optional((*byte)[0]) : std::nullopt;
    }

    Channel& channel_;
};

/// Признак конца вывода команды. В команде он записан двумя частями: эхо строки
/// от сервера не содержит его целиком, и чтение не останавливается раньше времени.
constexpr std::string_view kMarker = "__harmony_done__";
constexpr std::string_view kMarkerCommand = "echo \"__harmony\"\"_done__\"";

} // namespace

std::string settingValue(std::string_view response) {
    const auto open = response.find("<Value>");
    const auto close = response.find("</Value>");
    if (open != std::string_view::npos && close != std::string_view::npos && close > open) {
        return trim(response.substr(open + 7, close - open - 7));
    }
    if (const auto body = response.find("\r\n\r\n"); response.starts_with("HTTP/") && body != std::string_view::npos) {
        return trim(response.substr(body + 4));
    }
    return trim(response);
}

Result<std::string> readRemoteSetting(const std::string& host, std::string_view endpoint,
                                      const ChannelFactory& factory) {
    auto channel = open(factory, host, kSettingsPort);
    if (!channel) {
        return std::unexpected(std::move(channel.error()));
    }
    if (auto sent = sendText(**channel, "GET " + std::string(endpoint) + " HTTP/1.0\r\n\r\n"); !sent) {
        return std::unexpected(std::move(sent.error()));
    }
    auto read = readHttpResponse(**channel, kHttpTimeout);
    if (!read) {
        return std::unexpected(std::move(read.error()));
    }
    const std::string& response = *read;
    if (response.empty()) {
        return makeError(ErrorCode::Remote, "the remote did not answer the settings request %1", {std::string(endpoint)});
    }
    if (const int status = httpStatus(response); status >= 400) {
        return makeError(ErrorCode::Remote, "the remote refused the setting %1 (HTTP %2)",
                         {std::string(endpoint), std::to_string(status)});
    }
    return settingValue(response);
}

Result<void> writeRemoteSetting(const std::string& host, std::string_view endpoint, std::string_view value,
                                const ChannelFactory& factory) {
    auto channel = open(factory, host, kSettingsPort);
    if (!channel) {
        return std::unexpected(std::move(channel.error()));
    }
    // Тело — голое значение: обёртку <Event> пульт сохранил бы как значение.
    const std::string request = "POST " + std::string(endpoint) +
                                " HTTP/1.0\r\nContent-Type: text/plain\r\nContent-Length: " +
                                std::to_string(value.size()) + "\r\n\r\n" + std::string(value);
    if (auto sent = sendText(**channel, request); !sent) {
        return sent;
    }
    auto read = readHttpResponse(**channel, kHttpTimeout);
    if (!read) {
        return std::unexpected(std::move(read.error()));
    }
    const int status = httpStatus(*read);
    if (status >= 400) {
        return makeError(ErrorCode::Remote, "the remote refused the setting %1 (HTTP %2)",
                         {std::string(endpoint), std::to_string(status)});
    }
    // Без строки статуса неизвестно, принял ли пульт значение: считать это успехом нельзя.
    if (status == 0) {
        return makeError(ErrorCode::Remote, "the remote did not confirm the setting %1", {std::string(endpoint)});
    }
    return {};
}

Result<bool> startExtenderPairing(const std::string& host, std::chrono::milliseconds wait,
                                  const ChannelFactory& factory) {
    auto channel = open(factory, host, kEventPort);
    if (!channel) {
        return std::unexpected(std::move(channel.error()));
    }
    if (auto sent = sendEvent(**channel, kReadyForRf); !sent) {
        return std::unexpected(std::move(sent.error()));
    }
    // Пульт отвечает на готовность событием (netmgr_app_ready), и окно сопряжения открывается
    // после него: сообщения не должны идти вплотную (afterglow rf_pairing.py). Ответ не
    // обязателен — если его нет, через kReadyWait уходит включение.
    static_cast<void>(readEvent(**channel, Clock::now() + kReadyWait));
    if (auto sent = sendEvent(**channel, kAddReceiver); !sent) {
        return std::unexpected(std::move(sent.error()));
    }

    const auto deadline = Clock::now() + wait;
    while (Clock::now() < deadline) {
        const auto event = readEvent(**channel, deadline);
        if (!event) {
            break;
        }
        if (eventName(*event) == "NewReceiversFound") {
            return true;
        }
    }
    return false;
}

Result<std::vector<std::string>> exchangeRemoteEvent(const std::string& host, std::string_view event,
                                                      std::chrono::milliseconds listen, const ChannelFactory& factory) {
    auto channel = open(factory, host, kEventPort);
    if (!channel) {
        return std::unexpected(std::move(channel.error()));
    }
    if (!event.empty()) {
        if (auto sent = sendEvent(**channel, event); !sent) {
            return std::unexpected(std::move(sent.error()));
        }
    }
    std::vector<std::string> events;
    const auto deadline = Clock::now() + listen;
    while (Clock::now() < deadline) {
        auto message = readEvent(**channel, deadline);
        if (!message) {
            break; // закрыли или время: что пришло, то и отдаём
        }
        events.push_back(std::move(*message));
    }
    return events;
}

Result<RemoteResource> downloadRemoteResource(const std::string& host, std::string_view path,
                                              std::chrono::milliseconds timeout, const ChannelFactory& factory) {
    auto channel = open(factory, host, kSettingsPort);
    if (!channel) {
        return std::unexpected(std::move(channel.error()));
    }
    if (auto sent = sendText(**channel, "GET " + std::string(path) + " HTTP/1.0\r\n\r\n"); !sent) {
        return std::unexpected(std::move(sent.error()));
    }
    auto response = readHttpResponse(**channel, timeout);
    if (!response) {
        return std::unexpected(std::move(response.error()));
    }
    // Заголовки и тело разделены первым пустым переводом строки; тело — байты как есть.
    RemoteResource resource;
    resource.status = httpStatus(*response);
    const auto split = response->find("\r\n\r\n");
    resource.body = split == std::string::npos ? std::move(*response) : response->substr(split + 4);
    return resource;
}

// --- FTP (порт 21) -------------------------------------------------------------------

/// Один ответ FTP: строки до строки «NNN ␠» (многострочные «NNN-» дочитываются).
Result<std::string> ftpReply(Channel& channel, Clock::time_point deadline) {
    std::string reply;
    for (;;) {
        std::string line;
        while (Clock::now() < deadline) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
            auto byte = channel.receive(1, left);
            if (!byte) {
                return makeError(ErrorCode::Io, "the remote closed the FTP connection");
            }
            if ((*byte)[0] == '\n') {
                break;
            }
            line.push_back(static_cast<char>((*byte)[0]));
        }
        std::erase(line, '\r');
        reply += line + "\n";
        if (line.size() >= 4 && line[3] == ' ') {
            break; // конечная строка ответа
        }
        if (line.size() < 4 || line[3] != '-') {
            return makeError(ErrorCode::Remote, "the FTP reply is not understood: %1", {line});
        }
    }
    return reply;
}

/// Код первого ответа FTP («220 …» → 220).
int ftpCode(std::string_view reply) {
    int code = 0;
    for (std::size_t i = 0; i < reply.size() && i < 3 && reply[i] >= '0' && reply[i] <= '9'; ++i) {
        code = code * 10 + (reply[i] - '0');
    }
    return code;
}

/// Порт данных из пассивного ответа FTP («227 … (h1,h2,h3,h4,p1,p2)»).
Result<std::uint16_t> ftpPassivePort(std::string_view pasv) {
    const auto openBracket = pasv.find('(');
    const auto closeBracket = pasv.find(')');
    if (openBracket == std::string_view::npos || closeBracket == std::string_view::npos || closeBracket < openBracket) {
        return makeError(ErrorCode::Remote, "the passive answer has no address: %1", {std::string(pasv)});
    }
    const std::string_view inside = pasv.substr(openBracket + 1, closeBracket - openBracket - 1);
    unsigned parts[6] = {0};
    std::size_t filled = 0;
    std::size_t at = 0;
    while (filled < 6) {
        const auto comma = inside.find(',', at);
        const std::string_view field = inside.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
        bool digits = !field.empty();
        unsigned value = 0;
        for (const auto ch : field) {
            if (ch < '0' || ch > '9') {
                digits = false;
                break;
            }
            value = value * 10 + static_cast<unsigned>(ch - '0');
        }
        if (!digits || value > 255) {
            return makeError(ErrorCode::Remote, "the passive answer is not understood: %1", {std::string(pasv)});
        }
        parts[filled++] = value;
        if (comma == std::string_view::npos) {
            break;
        }
        at = comma + 1;
    }
    return static_cast<std::uint16_t>(parts[4] * 256 + parts[5]);
}

Result<std::string> downloadRemoteFileFtp(const std::string& host, std::string_view path,
                                          std::chrono::milliseconds timeout, const ChannelFactory& factory) {
    auto control = open(factory, host, 21);
    if (!control) {
        return std::unexpected(std::move(control.error()));
    }
    Channel& c = **control;
    const auto deadline = Clock::now() + timeout;

    // Отправить команду и прочитать ответ; при коде не из @p ok — ошибка с кодом и текстом.
    auto command = [&](std::string_view text, std::initializer_list<int> ok) -> Result<std::string> {
        if (auto sent = sendText(c, std::string(text) + "\r\n"); !sent) {
            return std::unexpected(std::move(sent.error()));
        }
        auto reply = ftpReply(c, deadline);
        if (!reply) {
            return std::unexpected(makeError(ErrorCode::Io,
                                             "the remote closed the connection while answering «%1»",
                                             {std::string(text)}));
        }
        const int code = ftpCode(*reply);
        const bool good = std::ranges::find(ok, code) != ok.end();
        if (!good) {
            return makeError(ErrorCode::Remote, "the remote answered %1 to «%2»",
                             {std::to_string(code), std::string(text)});
        }
        return reply;
    };

    auto greeting = ftpReply(c, deadline);
    if (!greeting) {
        return std::unexpected(makeError(ErrorCode::Io, "the remote closed the connection at the FTP greeting"));
    }
    if (ftpCode(*greeting) != 220) {
        return makeError(ErrorCode::Remote, "the remote did not greet on FTP: %1", {*greeting});
    }
    // Кто пустит: гость, затем учётная запись консоли. 230 — вход без пароля, 331 — со спросом.
    bool loggedIn = false;
    for (const auto& credentials : {std::pair<std::string, std::string>{"anonymous", "harmony@"},
                                    std::pair<std::string, std::string>{kTelnetUser, kTelnetPassword}}) {
        auto user = command("USER " + credentials.first, {230, 331});
        if (!user) {
            continue;
        }
        if (ftpCode(*user) == 230) {
            loggedIn = true;
            break;
        }
        if (command("PASS " + credentials.second, {230}).has_value()) {
            loggedIn = true;
            break;
        }
    }
    if (!loggedIn) {
        return makeError(ErrorCode::Remote, "the remote's FTP server refused both accounts");
    }
    if (!command("TYPE I", {200}).has_value()) {
        return makeError(ErrorCode::Remote, "the remote refused binary mode");
    }

    // Размер знаешь заранее — тело читается ровно до него, без ожидания закрытия.
    auto sizeReply = command("SIZE " + std::string(path), {213});
    if (!sizeReply) {
        return std::unexpected(std::move(sizeReply.error()));
    }
    std::uint64_t size = 0;
    // В ответе «213 123» код и число разделены пробелом; считаем только то,
    // что стоит после первого пробела, иначе код 213 слипается с размером.
    const auto space = sizeReply->find(' ');
    if (space != std::string::npos) {
        for (const auto ch : sizeReply->substr(space + 1)) {
            if (ch >= '0' && ch <= '9') {
                size = size * 10 + static_cast<unsigned>(ch - '0');
            }
        }
    }
    auto pasv = command("PASV", {227});
    if (!pasv) {
        return std::unexpected(std::move(pasv.error()));
    }
    // «227 … (h1,h2,h3,h4,p1,p2)» — порт данных p1·256+p2; адрес пульта и так known.
    auto dataPort = ftpPassivePort(*pasv);
    if (!dataPort) {
        return std::unexpected(std::move(dataPort.error()));
    }

    std::string body;
    body.reserve(static_cast<std::size_t>(size));
    {
        auto data = open({}, host, *dataPort);
        if (!data) {
            return std::unexpected(std::move(data.error()));
        }
        if (!command("RETR " + std::string(path), {150}).has_value()) {
            return makeError(ErrorCode::Remote, "the remote did not open the file for reading");
        }
        while (body.size() < size) {
            const auto want = static_cast<std::size_t>(std::min<std::uint64_t>(64U * 1024U, size - body.size()));
            auto chunk = (*data)->receive(want, timeout);
            if (!chunk) {
                return std::unexpected(makeError(ErrorCode::Io,
                                                 "the data connection ended after %1 of %2 bytes",
                                                 {std::to_string(body.size()), std::to_string(size)}));
            }
            body.append(chunk->begin(), chunk->end());
        }
    } // выход из области закрывает соединение данных — сигнал конца передачи
    // Конец передачи сервер сообщает сам: 226 «transfer complete» на управляющем канале.
    auto finish = ftpReply(c, deadline);
    if (!finish) {
        return std::unexpected(makeError(ErrorCode::Io,
                                         "the remote closed the connection while reporting the transfer end"));
    }
    if (ftpCode(*finish) != 226 && ftpCode(*finish) != 250) {
        return makeError(ErrorCode::Remote, "the remote did not confirm the transfer end");
    }
    return body;
}

Result<void> uploadRemoteFileFtp(const std::string& host, std::string_view path,
                                 std::span<const std::uint8_t> body,
                                 std::chrono::milliseconds timeout, const ChannelFactory& factory) {
    auto control = open(factory, host, 21);
    if (!control) {
        return std::unexpected(std::move(control.error()));
    }
    Channel& c = **control;
    const auto deadline = Clock::now() + timeout;

    auto command = [&](std::string_view text, std::initializer_list<int> ok) -> Result<std::string> {
        if (auto sent = sendText(c, std::string(text) + "\r\n"); !sent) {
            return std::unexpected(std::move(sent.error()));
        }
        auto reply = ftpReply(c, deadline);
        if (!reply) {
            return std::unexpected(makeError(ErrorCode::Io,
                                             "the remote closed the connection while answering «%1»",
                                             {std::string(text)}));
        }
        const int code = ftpCode(*reply);
        const bool good = std::ranges::find(ok, code) != ok.end();
        if (!good) {
            return makeError(ErrorCode::Remote, "the remote answered %1 to «%2»",
                             {std::to_string(code), std::string(text)});
        }
        return reply;
    };

    auto greeting = ftpReply(c, deadline);
    if (!greeting) {
        return std::unexpected(makeError(ErrorCode::Io, "the remote closed the connection at the FTP greeting"));
    }
    if (ftpCode(*greeting) != 220) {
        return makeError(ErrorCode::Remote, "the remote did not greet on FTP: %1", {*greeting});
    }
    bool loggedIn = false;
    for (const auto& credentials : {std::pair<std::string, std::string>{"anonymous", "harmony@"},
                                    std::pair<std::string, std::string>{kTelnetUser, kTelnetPassword}}) {
        auto user = command("USER " + credentials.first, {230, 331});
        if (!user) {
            continue;
        }
        if (ftpCode(*user) == 230) {
            loggedIn = true;
            break;
        }
        if (command("PASS " + credentials.second, {230}).has_value()) {
            loggedIn = true;
            break;
        }
    }
    if (!loggedIn) {
        return makeError(ErrorCode::Remote, "the remote's FTP server refused both accounts");
    }
    if (auto type = command("TYPE I", {200}); !type) {
        return std::unexpected(std::move(type.error()));
    }

    auto pasv = command("PASV", {227});
    if (!pasv) {
        return std::unexpected(std::move(pasv.error()));
    }
    auto dataPort = ftpPassivePort(*pasv);
    if (!dataPort) {
        return std::unexpected(std::move(dataPort.error()));
    }

    {
        auto data = open({}, host, *dataPort);
        if (!data) {
            return std::unexpected(std::move(data.error()));
        }
        if (auto store = command("STOR " + std::string(path), {125, 150}); !store) {
            return std::unexpected(std::move(store.error()));
        }
        if (auto sent = (*data)->send(body); !sent) {
            return std::unexpected(std::move(sent.error()));
        }
    } // выход из области закрывает соединение данных — сигнал конца передачи

    auto finish = ftpReply(c, deadline);
    if (!finish) {
        return std::unexpected(makeError(ErrorCode::Io,
                                         "the remote closed the connection while reporting the transfer end"));
    }
    if (ftpCode(*finish) != 226 && ftpCode(*finish) != 250) {
        return makeError(ErrorCode::Remote, "the remote did not confirm the transfer end");
    }
    return {};
}

Result<std::string> runRemoteShell(const std::string& host, std::string_view command,
                                   std::chrono::milliseconds timeout, const ChannelFactory& factory) {
    auto channel = open(factory, host, kTelnetPort);
    if (!channel) {
        return std::unexpected(std::move(channel.error()));
    }
    TelnetSession session(**channel);
    const auto loginDeadline = Clock::now() + std::chrono::seconds(10);
    if (session.readUntil({"ogin: ", "ogin:"}, loginDeadline).find("ogin:") == std::string::npos) {
        return makeError(ErrorCode::Remote, "the remote console did not ask for a login");
    }
    (void)session.sendLine(kTelnetUser);
    session.readUntil({"assword:", "assword: "}, loginDeadline);
    (void)session.sendLine(kTelnetPassword);
    const std::string banner = session.readUntil({"# ", "$ ", "ogin:"}, loginDeadline);
    std::string lowered = banner;
    std::ranges::transform(lowered, lowered.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lowered.find("incorrect") != std::string::npos || banner.ends_with("ogin:") ||
        !(banner.ends_with("# ") || banner.ends_with("$ "))) {
        return makeError(ErrorCode::Remote, "the remote console refused the login");
    }

    if (auto sent = session.sendLine(std::string(command) + "; " + std::string(kMarkerCommand)); !sent) {
        return std::unexpected(std::move(sent.error()));
    }
    std::string output = session.readUntil({kMarker}, Clock::now() + timeout);
    if (getenv("HARMONY_SHELL_DEBUG") != nullptr) { // временная диагностика выгрузки
        std::string hex;
        for (std::size_t i = 0; i < output.size() && i < 400; ++i) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "%02x ", static_cast<unsigned char>(output[i]));
            hex += buf;
        }
        std::fprintf(stderr, "RAW[%zu]: %s\nTAIL: %s\n", output.size(), hex.c_str(),
                     output.substr(output.size() > 60 ? output.size() - 60 : 0).c_str());
    }
    const bool complete = output.ends_with(kMarker);
    if (complete) {
        output.resize(output.size() - kMarker.size());
    }
    // Первая строка — эхо нашей команды.
    if (const auto eol = output.find('\n'); eol != std::string::npos &&
                                            output.substr(0, eol).find(kMarkerCommand) != std::string::npos) {
        output.erase(0, eol + 1);
    }
    if (getenv("HARMONY_SHELL_DEBUG") != nullptr) {
        std::fprintf(stderr, "AFTER-ECHO[%zu]: ", output.size());
        for (auto ch : output) {
            std::fprintf(stderr, "%02x ", static_cast<unsigned char>(ch));
        }
        std::fputc('\n', stderr);
    }
    std::erase(output, '\r');
    if (getenv("HARMONY_SHELL_DEBUG") != nullptr) {
        std::fprintf(stderr, "AFTER-ERASE[%zu]: ", output.size());
        for (auto ch : output) {
            std::fprintf(stderr, "%02x ", static_cast<unsigned char>(ch));
        }
        std::fputc('\n', stderr);
    }
    while (!output.empty() && output.back() == '\n') {
        output.pop_back();
    }
    (void)session.sendLine("exit");
    // Без признака конца вывод обрезан: отдавать его как полный результат нельзя.
    if (!complete) {
        return makeError(ErrorCode::Remote, "the remote console did not finish the command in %1 s",
                         {std::to_string(std::chrono::duration_cast<std::chrono::seconds>(timeout).count())});
    }
    return output;
}

Result<std::string> readRemoteLog(const std::string& host, const ChannelFactory& factory) {
    return runRemoteShell(host, "sloginfo", std::chrono::seconds(30), factory);
}

Result<void> resetRemote(const std::string& host, const ChannelFactory& factory) {
    auto channel = open(factory, host, usbnet::kPort);
    if (!channel) {
        return std::unexpected(std::move(channel.error()));
    }
    auto bytes = usbnet::encode(usbnet::Packet{.command = usbnet::Command::ZReset, .request = true,
                                               .status = 0, .params = {}, .lengthCodes = {}});
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    if (auto sent = (*channel)->send(*bytes); !sent) {
        return std::unexpected(std::move(sent.error()));
    }
    // Ответа на ZReset может и не быть: пульт уходит в перезапуск сразу.
    return {};
}

} // namespace harmony::transport
