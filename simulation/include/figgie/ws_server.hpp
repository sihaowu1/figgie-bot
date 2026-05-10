#pragma once

#include <cstdint>
#include <iosfwd>
#include <string>

#include "figgie/config.hpp"

namespace figgie {

enum class WsServerMode {
    PlayerLockstep,  // /figgie endpoint, one lockstep round, exits on completion.
    Spectator,       // /spectator endpoint, runs bots internally, accepts repeated rounds.
};

struct WsServerConfig {
    GameConfig game{};
    std::string host = "0.0.0.0";
    int port = 9001;
    std::int64_t tick_ms = 100;
    WsServerMode mode = WsServerMode::PlayerLockstep;
};

class WsServer {
public:
    explicit WsServer(WsServerConfig config);

    // Blocks until the lockstep round completes, the spectator loop is
    // interrupted, or listening fails.
    bool run(std::ostream& log);

private:
    WsServerConfig config_;
};

}  // namespace figgie
