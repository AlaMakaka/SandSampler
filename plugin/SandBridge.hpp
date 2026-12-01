// SandBridge — локальный HTTP-мост для управления плагином извне.
//
// Зачем: хост (AI Music Studio) не отдаёт параметры плагина через VST3 —
// в его списке только MIDI-CC, поэтому «Pitch» и прочие ручки недоступны
// ни из MCP, ни через автоматизацию хоста. Собственный мост даёт полный
// доступ: список ручек, их значения, загрузка сэмпла, чтение библиотеки.
//
// Как работает:
//   * слушает только 127.0.0.1 (наружу не видно);
//   * принимает простые GET-запросы, разбирает query;
//   * передаёт команду обработчику, который живёт в коде интерфейса,
//     и возвращает его JSON-ответ;
//   * поток-сервер отдельный, обработчик вызывается из него; интерфейс
//     должен сам позаботиться о потокобезопасности (см. SandUI.cpp).
//
// Ограничения (осознанные):
//   * один запрос за соединение, без keep-alive — curl и скрипты это любят;
//   * однопоточная обработка: команды редкие, гонок «много клиентов» нет;
//   * нет авторизации, потому что интерфейс слушает петлевой адрес.

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <cctype>
#include <cstdlib>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace sand {

// Пара «ключ=значение» из строки запроса.
using BridgeQuery = std::vector<std::pair<std::string, std::string>>;

// Обработчик: путь ("/state") и параметры запроса, возвращает JSON-текст.
using BridgeHandler = std::function<std::string(const std::string&, const BridgeQuery&)>;

// Декодирование %XX и '+' в строке запроса.
inline std::string bridgeUrlDecode(const std::string& in)
{
    std::string out;
    out.reserve(in.size());

    for (size_t i = 0; i < in.size(); ++i) {
        const char c = in[i];

        if (c == '+') {
            out.push_back(' ');
        } else if (c == '%' && i + 2 < in.size()) {
            const auto hex = [](char ch) -> int {
                if (ch >= '0' && ch <= '9') return ch - '0';
                if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
                if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
                return -1;
            };

            const int hi = hex(in[i + 1]);
            const int lo = hex(in[i + 2]);

            if (hi >= 0 && lo >= 0) {
                out.push_back((char)((hi << 4) | lo));
                i += 2;
            } else {
                out.push_back(c);
            }
        } else {
            out.push_back(c);
        }
    }

    return out;
}

// Экранирование строки для JSON: без этого Windows-пути ломают ответ.
inline std::string bridgeJsonEscape(const std::string& in)
{
    std::string out;
    out.reserve(in.size() + 8);

    for (const char c : in) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if ((unsigned char)c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned char)c);
                out += buf;
            } else {
                out.push_back(c);
            }
        }
    }

    return out;
}

// Поиск значения в разобранном запросе.
inline std::string bridgeGet(const BridgeQuery& q, const std::string& key, const std::string& fallback = std::string())
{
    for (const auto& kv : q) {
        if (kv.first == key)
            return kv.second;
    }

    return fallback;
}

class Bridge
{
public:
    Bridge() = default;

    ~Bridge() { stop(); }

    Bridge(const Bridge&) = delete;
    Bridge& operator=(const Bridge&) = delete;

    // Запуск на первом свободном порту из диапазона [firstPort, firstPort+tries).
    // Возвращает false, если не удалось занять ни один порт.
    bool start(const int firstPort, BridgeHandler handler, const int tries = 12)
    {
        if (fRunning.load())
            return true;

        static std::atomic<bool> wsaReady { false };

        if (!wsaReady.exchange(true)) {
            WSADATA data;

            if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
                wsaReady.store(false);
                return false;
            }
        }

        fHandler = std::move(handler);

        for (int i = 0; i < tries; ++i) {
            const int port = firstPort + i;

            if (!bindAndListen(port))
                continue;

            fPort.store(port);
            fRunning.store(true);
            fThread = std::thread([this] { serveLoop(); });
            return true;
        }

        return false;
    }

    void stop()
    {
        if (!fRunning.exchange(false))
            return;

        // Соединение-«будильник» выводит accept() из ожидания.
        if (fListen != INVALID_SOCKET) {
            SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

            if (s != INVALID_SOCKET) {
                sockaddr_in addr {};
                addr.sin_family = AF_INET;
                addr.sin_port = htons((u_short)fPort.load());
                addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                ::connect(s, (sockaddr*)&addr, sizeof(addr));
                ::closesocket(s);
            }
        }

        if (fThread.joinable())
            fThread.join();

        if (fListen != INVALID_SOCKET) {
            ::closesocket(fListen);
            fListen = INVALID_SOCKET;
        }
    }

    bool running() const { return fRunning.load(); }

    int port() const { return fPort.load(); }

private:
    bool bindAndListen(const int port)
    {
        const SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

        if (s == INVALID_SOCKET)
            return false;

        // SO_EXCLUSIVEADDRUSE: не даём другому процессу сесть на тот же порт.
        BOOL exclusive = TRUE;
        ::setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&exclusive, sizeof(exclusive));

        sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons((u_short)port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        if (::bind(s, (sockaddr*)&addr, sizeof(addr)) != 0 || ::listen(s, 8) != 0) {
            ::closesocket(s);
            return false;
        }

        fListen = s;
        return true;
    }

    void serveLoop()
    {
        while (fRunning.load()) {
            const SOCKET client = ::accept(fListen, nullptr, nullptr);

            if (client == INVALID_SOCKET)
                break;

            handleClient(client);
            ::closesocket(client);
        }
    }

    void handleClient(const SOCKET client)
    {
        // Таймаут, чтобы «зависший» клиент не блокировал сервер навсегда.
        DWORD timeout = 3000;
        ::setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));
        ::setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeout, sizeof(timeout));

        std::string request;
        char buffer[2048];

        while (request.find("\r\n\r\n") == std::string::npos && request.size() < 16384) {
            const int n = ::recv(client, buffer, sizeof(buffer), 0);

            if (n <= 0)
                break;

            request.append(buffer, (size_t)n);
        }

        std::string body = "{\"ok\":false,\"error\":\"bad request\"}";
        std::string status = "400 Bad Request";

        const size_t lineEnd = request.find("\r\n");
        const std::string firstLine = request.substr(0, lineEnd == std::string::npos ? request.size() : lineEnd);

        // Формат строки: "GET /state?x=1 HTTP/1.1"
        const size_t sp1 = firstLine.find(' ');
        const size_t sp2 = sp1 == std::string::npos ? std::string::npos : firstLine.find(' ', sp1 + 1);

        if (sp1 != std::string::npos && sp2 != std::string::npos) {
            const std::string target = firstLine.substr(sp1 + 1, sp2 - sp1 - 1);
            const size_t qpos = target.find('?');
            const std::string path = bridgeUrlDecode(target.substr(0, qpos));

            BridgeQuery query;

            if (qpos != std::string::npos) {
                const std::string raw = target.substr(qpos + 1);
                size_t start = 0;

                while (start <= raw.size()) {
                    const size_t amp = raw.find('&', start);
                    const std::string pair = raw.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
                    const size_t eq = pair.find('=');

                    if (!pair.empty()) {
                        if (eq == std::string::npos)
                            query.emplace_back(bridgeUrlDecode(pair), std::string());
                        else
                            query.emplace_back(bridgeUrlDecode(pair.substr(0, eq)),
                                               bridgeUrlDecode(pair.substr(eq + 1)));
                    }

                    if (amp == std::string::npos)
                        break;

                    start = amp + 1;
                }
            }

            if (fHandler) {
                body = fHandler(path, query);
                status = "200 OK";
            }
        }

        char header[256];
        std::snprintf(header, sizeof(header),
                      "HTTP/1.1 %s\r\n"
                      "Content-Type: application/json; charset=utf-8\r\n"
                      "Content-Length: %u\r\n"
                      "Cache-Control: no-store\r\n"
                      "Connection: close\r\n\r\n",
                      status.c_str(), (unsigned)body.size());

        ::send(client, header, (int)std::strlen(header), 0);
        ::send(client, body.data(), (int)body.size(), 0);
    }

    BridgeHandler fHandler;
    std::thread fThread;
    std::atomic<bool> fRunning { false };
    std::atomic<int> fPort { 0 };
    SOCKET fListen = INVALID_SOCKET;
};

} // namespace sand
