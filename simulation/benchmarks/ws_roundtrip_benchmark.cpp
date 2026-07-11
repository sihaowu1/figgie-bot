// WebSocket round-trip benchmark: bot -> uWebSockets server -> bot.
//
// Starts the real WsServer (streaming /figgie endpoint) in-process, connects
// four raw-socket clients over loopback (same client as test_ws_smoke, plus
// TCP_NODELAY), and has player 0 alternate place_bid / cancel_quote commands.
// One round trip = client writes the command frame, the server parses the
// JSON, runs the command through the engine and matcher, serializes the
// event delta, and the client reads the events frame back off the wire.
// The RTT stamp is taken as soon as the frame arrives, before the client
// parses it, so client-side JSON parsing is excluded.
//
// Players 1-3 are connected no-op bots: they receive every broadcast (as in
// a real game) but never send, so the measured path includes the fan-out to
// all four sockets. The run paces itself against round_length_ms and shuts
// down cleanly when the server ends the round.

#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "figgie/ws_server.hpp"

#include "bench_util.hpp"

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
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
using SockLen = socklen_t;
#endif

using namespace figgie;
using bench::Clock;
using json = nlohmann::json;

namespace {

// --- raw socket helpers (same protocol handling as test_ws_smoke) ---------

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
    if (socket == kInvalidSocket) return;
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
        if (sent <= 0) throw std::runtime_error("socket send failed");
        cursor += sent;
        remaining -= static_cast<std::size_t>(sent);
    }
}

void recv_exact(SocketHandle socket, char* out, std::size_t size) {
    std::size_t received = 0;
    while (received < size) {
        const int chunk =
            recv(socket, out + received, static_cast<int>(size - received), 0);
        if (chunk <= 0) throw std::runtime_error("socket recv failed");
        received += static_cast<std::size_t>(chunk);
    }
}

SocketHandle make_socket() {
    SocketHandle socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == kInvalidSocket) {
        throw std::runtime_error("socket creation failed");
    }
    const int one = 1;
    setsockopt(socket, IPPROTO_TCP, TCP_NODELAY,
               reinterpret_cast<const char*>(&one), sizeof(one));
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
        throw std::runtime_error("payload unexpectedly large");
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

    if (opcode == 0x8) return std::nullopt;  // close frame
    if (opcode != 0x1) throw std::runtime_error("unexpected websocket opcode");
    return payload;
}

// --- benchmark ------------------------------------------------------------

constexpr std::int64_t kRoundLengthMs = 15'000;
// Stop measuring well before the round-end timer so shutdown is clean.
constexpr std::int64_t kMeasureBudgetMs = 10'000;
constexpr std::size_t kMaxRoundTrips = 50'000;

// No-op bot: reads (and discards) every broadcast until the server closes
// the socket at round end.
void run_drainer(SocketHandle socket) {
    try {
        while (read_text_frame(socket).has_value()) {
        }
    } catch (const std::exception&) {
        // Socket torn down at round end; expected.
    }
}

struct RttResults {
    std::vector<std::int64_t> bid_ns;
    std::vector<std::int64_t> cancel_ns;
    std::size_t skipped = 0;
};

RttResults run_measuring_bot(SocketHandle socket) {
    RttResults results;
    results.bid_ns.reserve(kMaxRoundTrips);
    results.cancel_ns.reserve(kMaxRoundTrips);

    // round_start, then the initial events delta (deal events).
    for (int i = 0; i < 2; ++i) {
        auto frame = read_text_frame(socket);
        if (!frame) throw std::runtime_error("connection closed before round start");
    }

    const std::string bid_payload =
        R"({"type":"command","command":{"type":"place_bid","suit":"spades","price":1}})";

    const auto bench_start = Clock::now();
    for (std::size_t i = 0; i < kMaxRoundTrips; ++i) {
        const auto elapsed_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() -
                                                                  bench_start)
                .count();
        if (elapsed_ms > kMeasureBudgetMs) break;

        // Leg 1: place_bid -> events frame carrying BidPlaced.
        const auto t0 = Clock::now();
        send_text_frame(socket, bid_payload);
        auto frame = read_text_frame(socket);
        const auto t1 = Clock::now();
        if (!frame) break;

        json message = json::parse(*frame);
        if (message.at("type") != "events") {
            if (message.at("type") == "round_end") break;
            ++results.skipped;
            continue;
        }
        std::optional<std::int64_t> quote_id;
        for (const auto& ev : message.at("events")) {
            if (ev.at("type") == "BidPlaced" && ev.contains("quote_id")) {
                quote_id = ev.at("quote_id").get<std::int64_t>();
            }
        }
        if (!quote_id) throw std::runtime_error("bid was not acknowledged");
        results.bid_ns.push_back(bench::elapsed_ns(t0, t1));

        // Leg 2: cancel_quote -> events frame carrying QuoteCancelled.
        json cancel{{"type", "command"},
                    {"command",
                     {{"type", "cancel_quote"}, {"quote_id", *quote_id}}}};
        const std::string cancel_payload = cancel.dump();
        const auto t2 = Clock::now();
        send_text_frame(socket, cancel_payload);
        frame = read_text_frame(socket);
        const auto t3 = Clock::now();
        if (!frame) break;

        message = json::parse(*frame);
        if (message.at("type") != "events") {
            if (message.at("type") == "round_end") break;
            ++results.skipped;
            continue;
        }
        results.cancel_ns.push_back(bench::elapsed_ns(t2, t3));
    }

    // Drain until the server ends the round and closes the socket.
    try {
        while (read_text_frame(socket).has_value()) {
        }
    } catch (const std::exception&) {
    }
    return results;
}

}  // namespace

int main() {
    SocketRuntime runtime;
    const int port = reserve_ephemeral_port();

    WsServerConfig config;
    config.game.num_players = 4;
    config.game.round_length_ms = kRoundLengthMs;
    config.game.seed = 42;
    config.host = "127.0.0.1";
    config.port = port;

    std::printf("== Figgie uWebSockets round-trip benchmark ==\n");
    std::printf("loopback, 4 connected players (3 passive receivers), "
                "TCP_NODELAY, text JSON frames\n\n");

    std::ostringstream server_log;
    WsServer server(config);
    std::thread server_thread([&]() { server.run(server_log); });

    std::vector<SocketHandle> sockets;
    try {
        for (int player = 0; player < 4; ++player) {
            SocketHandle socket = connect_with_retry(port);
            websocket_handshake(socket, port, player);
            auto hello = read_text_frame(socket);
            if (!hello || json::parse(*hello).at("type") != "hello") {
                throw std::runtime_error("bad hello");
            }
            sockets.push_back(socket);
        }

        std::vector<std::thread> drainers;
        for (int player = 1; player < 4; ++player) {
            drainers.emplace_back(run_drainer, sockets[static_cast<std::size_t>(player)]);
        }

        // All ready: the round starts when the last ready arrives.
        for (int player = 0; player < 4; ++player) {
            send_text_frame(sockets[static_cast<std::size_t>(player)],
                            R"({"type":"ready"})");
        }

        RttResults results = run_measuring_bot(sockets[0]);

        for (auto& t : drainers) t.join();
        server_thread.join();

        std::printf("round trip = send command frame -> server parses JSON, "
                    "runs engine + matcher,\nbroadcasts event delta to all 4 "
                    "sockets -> measuring client receives its frame\n\n");
        bench::report("place_bid round trip", results.bid_ns);
        bench::report("cancel_quote round trip", results.cancel_ns);
        if (results.skipped != 0) {
            std::printf("    skipped %zu non-events frames\n", results.skipped);
        }
        const std::size_t total =
            results.bid_ns.size() + results.cancel_ns.size();
        std::printf("    total measured round trips: %zu\n", total);
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "benchmark failed: %s\nserver log:\n%s\n",
                     ex.what(), server_log.str().c_str());
        for (SocketHandle s : sockets) close_socket(s);
        std::exit(1);
    }

    for (SocketHandle s : sockets) close_socket(s);
    return 0;
}
