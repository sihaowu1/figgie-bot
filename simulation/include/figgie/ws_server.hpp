#pragma once

#include <iosfwd>
#include <string>

#include "figgie/config.hpp"

namespace figgie {

enum class WsServerMode {
    PlayerStream,    // /figgie endpoint: real-time streaming round, one round per listen.
    Spectator,       // /spectator endpoint: bots run internally, accepts repeated rounds.
};

struct WsServerConfig {
    GameConfig game{};
    std::string host = "0.0.0.0";
    int port = 9001;
    WsServerMode mode = WsServerMode::PlayerStream;
};

class WsServer {
public:
    explicit WsServer(WsServerConfig config);

    // Blocks until the streaming round completes, the spectator loop is
    // interrupted, or listening fails.
    bool run(std::ostream& log);

private:
    WsServerConfig config_;
};

}  // namespace figgie
