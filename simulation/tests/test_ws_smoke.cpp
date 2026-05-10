#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "figgie/ws_server.hpp"
#include "test_util.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
using SockLen = int;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
using SockLen = socklen_t;
#endif

using namespace figgie;

namespace {

class SocketRuntime {
public:
    SocketRuntime() {
#ifdef _WIN32
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
            throw std::runtime_error("WSAStartup failed");
        }
#endif
    }

    ~SocketRuntime() {
#ifdef _WIN32
        WSACleanup();
#endif
    }
};

void close_socket(SocketHandle socket) {
    if (socket == kInvalidSocket) {
        return;
    }
#ifdef _WIN32
    closesocket(socket);
#else
    close(socket);
#endif
}

void send_all(SocketHandle socket, const std::string& data) {
    const char* cursor = data.data();
    std::size_t remaining = data.size();
    while (remaining > 0) {
        const int sent = send(socket, cursor, static_cast<int>(remaining), 0);
        if (sent <= 0) {
            throw std::runtime_error("socket send failed");
        }
        cursor += sent;
        remaining -= static_cast<std::size_t>(sent);
    }
}

void recv_exact(SocketHandle socket, char* out, std::size_t size) {
    std::size_t received = 0;
    while (received < size) {
        const int chunk = recv(socket, out + received, static_cast<int>(size - received), 0);
        if (chunk <= 0) {
            throw std::runtime_error("socket recv failed");
        }
        received += static_cast<std::size_t>(chunk);
    }
}

SocketHandle make_socket() {
    SocketHandle socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == kInvalidSocket) {
        throw std::runtime_error("socket creation failed");
    }
    return socket;
}

int reserve_ephemeral_port() {
    SocketHandle socket = make_socket();
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(socket, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close_socket(socket);
        throw std::runtime_error("bind ephemeral port failed");
    }
    SockLen len = sizeof(addr);
    if (getsockname(socket, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        close_socket(socket);
        throw std::runtime_error("getsockname failed");
    }
    const int port = ntohs(addr.sin_port);
    close_socket(socket);
    return port;
}

SocketHandle connect_with_retry(int port) {
    for (int attempt = 0; attempt < 100; ++attempt) {
        SocketHandle socket = make_socket();
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(port));
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (connect(socket, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            return socket;
        }
        close_socket(socket);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    throw std::runtime_error("connect retry exhausted");
}

void websocket_handshake(SocketHandle socket, int port, int player_id) {
    std::ostringstream request;
    request << "GET /figgie?player=" << player_id << " HTTP/1.1\r\n"
            << "Host: 127.0.0.1:" << port << "\r\n"
            << "Upgrade: websocket\r\n"
            << "Connection: Upgrade\r\n"
            << "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
            << "Sec-WebSocket-Version: 13\r\n"
            << "\r\n";
    send_all(socket, request.str());

    std::string response;
    char ch = '\0';
    while (response.find("\r\n\r\n") == std::string::npos) {
        recv_exact(socket, &ch, 1);
        response.push_back(ch);
        if (response.size() > 4096) {
            throw std::runtime_error("handshake response too large");
        }
    }
    if (response.find(" 101 ") == std::string::npos) {
        throw std::runtime_error("websocket upgrade failed: " + response);
    }
}

void send_text_frame(SocketHandle socket, const std::string& payload) {
    std::string frame;
    frame.push_back(static_cast<char>(0x81));
    const std::array<unsigned char, 4> mask = {0x12, 0x34, 0x56, 0x78};
    if (payload.size() <= 125) {
        frame.push_back(static_cast<char>(0x80 | payload.size()));
    } else if (payload.size() <= 65535) {
        frame.push_back(static_cast<char>(0x80 | 126));
        frame.push_back(static_cast<char>((payload.size() >> 8) & 0xff));
        frame.push_back(static_cast<char>(payload.size() & 0xff));
    } else {
        throw std::runtime_error("test payload unexpectedly large");
    }
    for (unsigned char byte : mask) {
        frame.push_back(static_cast<char>(byte));
    }
    for (std::size_t i = 0; i < payload.size(); ++i) {
        frame.push_back(static_cast<char>(
            static_cast<unsigned char>(payload[i]) ^ mask[i % mask.size()]));
    }
    send_all(socket, frame);
}

std::optional<std::string> read_text_frame(SocketHandle socket) {
    unsigned char header[2]{};
    recv_exact(socket, reinterpret_cast<char*>(header), sizeof(header));
    const unsigned char opcode = header[0] & 0x0f;
    uint64_t length = header[1] & 0x7f;
    if (length == 126) {
        unsigned char extended[2]{};
        recv_exact(socket, reinterpret_cast<char*>(extended), sizeof(extended));
        length = (static_cast<uint64_t>(extended[0]) << 8) | extended[1];
    } else if (length == 127) {
        unsigned char extended[8]{};
        recv_exact(socket, reinterpret_cast<char*>(extended), sizeof(extended));
        length = 0;
        for (unsigned char byte : extended) {
            length = (length << 8) | byte;
        }
    }

    std::array<unsigned char, 4> mask{};
    const bool masked = (header[1] & 0x80) != 0;
    if (masked) {
        recv_exact(socket, reinterpret_cast<char*>(mask.data()), mask.size());
    }

    std::string payload(length, '\0');
    if (length > 0) {
        recv_exact(socket, payload.data(), static_cast<std::size_t>(length));
    }
    if (masked) {
        for (std::size_t i = 0; i < payload.size(); ++i) {
            payload[i] = static_cast<char>(
                static_cast<unsigned char>(payload[i]) ^ mask[i % mask.size()]);
        }
    }

    if (opcode == 0x8) {
        return std::nullopt;
    }
    if (opcode != 0x1) {
        throw std::runtime_error("unexpected websocket opcode");
    }
    return payload;
}

void run_noop_agent(int port, int player_id, std::array<bool, 4>& completed) {
    SocketHandle socket = connect_with_retry(port);
    try {
        websocket_handshake(socket, port, player_id);

        auto hello = read_text_frame(socket);
        FIGGIE_REQUIRE(hello.has_value());
        FIGGIE_REQUIRE_EQ(nlohmann::json::parse(*hello).at("type").get<std::string>(), "hello");

        send_text_frame(socket, R"({"type":"ready"})");

        bool saw_round_end = false;
        while (auto frame = read_text_frame(socket)) {
            nlohmann::json message = nlohmann::json::parse(*frame);
            const std::string type = message.at("type").get<std::string>();
            if (type == "round_start") {
                continue;
            }
            if (type == "tick") {
                nlohmann::json command{
                    {"type", "command"},
                    {"t", message.at("t").get<std::int64_t>()},
                    {"command", nullptr},
                };
                send_text_frame(socket, command.dump());
                continue;
            }
            if (type == "round_end") {
                const auto& result = message.at("result");
                FIGGIE_REQUIRE_EQ(result.at("final_cash").get<std::vector<int>>().size(),
                                  static_cast<std::size_t>(4));
                saw_round_end = true;
                break;
            }
            if (type == "error") {
                throw std::runtime_error("server error: " + message.at("reason").get<std::string>());
            }
        }
        FIGGIE_REQUIRE(saw_round_end);
        completed[static_cast<std::size_t>(player_id)] = true;
    } catch (...) {
        close_socket(socket);
        throw;
    }
    close_socket(socket);
}

}  // namespace

FIGGIE_TEST_CASE("WebSocket server completes one no-op lockstep round") {
    SocketRuntime runtime;
    const int port = reserve_ephemeral_port();

    WsServerConfig config;
    config.game.num_players = 4;
    config.game.round_length_ms = 20;
    config.game.seed = 42;
    config.host = "127.0.0.1";
    config.port = port;
    config.tick_ms = 10;

    std::ostringstream log;
    WsServer server(config);
    bool server_ok = false;
    std::thread server_thread([&]() {
        server_ok = server.run(log);
    });

    std::array<bool, 4> completed{};
    std::vector<std::exception_ptr> errors(4);
    std::vector<std::thread> clients;
    for (int player = 0; player < 4; ++player) {
        clients.emplace_back([&, player]() {
            try {
                run_noop_agent(port, player, completed);
            } catch (...) {
                errors[static_cast<std::size_t>(player)] = std::current_exception();
            }
        });
    }

    for (auto& client : clients) {
        client.join();
    }
    server_thread.join();

    for (const auto& error : errors) {
        if (error) {
            std::rethrow_exception(error);
        }
    }
    FIGGIE_REQUIRE(server_ok);
    for (bool done : completed) {
        FIGGIE_REQUIRE(done);
    }
}

FIGGIE_TEST_MAIN()
