#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <memory>

#include "figgie/agent_factory.hpp"
#include "figgie/config.hpp"
#include "figgie/round_runner.hpp"
#include "figgie/server.hpp"
#include "figgie/tournament.hpp"
#include "figgie/ws_server.hpp"

namespace {

struct CliArgs {
    int rounds = 100;
    std::uint64_t seed = 42;
    std::int64_t round_ms = 30000;
    int num_players = 4;
    bool scripted_demo = false;
    bool bots_demo = false;
    bool serve = false;
    bool spectator = false;
    bool verbose = false;
    std::int64_t tick_ms = 100;
    std::string host = "0.0.0.0";
    int port = 9001;
    // Per-slot agent kind overrides ("chaos", "sell", "naive").
    std::unordered_map<int, std::string> agent_overrides;
};

bool parse_int(const char* s, int& out) {
    if (!s) return false;
    try { out = std::stoi(s); return true; } catch (...) { return false; }
}
bool parse_uint64(const char* s, std::uint64_t& out) {
    if (!s) return false;
    try { out = std::stoull(s); return true; } catch (...) { return false; }
}
bool parse_int64(const char* s, std::int64_t& out) {
    if (!s) return false;
    try { out = std::stoll(s); return true; } catch (...) { return false; }
}

void print_usage() {
    std::cout <<
        "Usage: figgie_sim [options]\n"
        "  --rounds <N>          number of rounds in the tournament (default 100)\n"
        "  --seed <N>            RNG seed (default 42)\n"
        "  --round-ms <N>        round length in milliseconds (default 30000)\n"
        "  --num-players <N>     number of players (default 4)\n"
        "  --scripted-demo       run a single deterministic scripted demo round\n"
        "  --bots-demo           run one round driven by internal agents\n"
        "  --serve               run a lockstep WebSocket round server (/figgie)\n"
        "  --spectator           run the spectator WebSocket server (/spectator)\n"
        "  --host <HOST>         WebSocket bind host for --serve (default 0.0.0.0)\n"
        "  --port <PORT>         WebSocket bind port for --serve (default 9001)\n"
        "  --tick-ms <N>         agent poll interval (default 100)\n"
        "  --agent SLOT=KIND     assign agent KIND (chaos|sell|naive) to player SLOT;\n"
        "                        repeatable. Defaults fill missing slots.\n"
        "  --verbose             print every event in the demo log\n"
        "  -h, --help            print this help and exit\n";
}

bool parse_agent_assignment(const char* s,
                            std::unordered_map<int, std::string>& out) {
    if (!s) return false;
    std::string_view text(s);
    auto eq = text.find('=');
    if (eq == std::string_view::npos) return false;
    int slot = 0;
    try { slot = std::stoi(std::string(text.substr(0, eq))); } catch (...) { return false; }
    std::string kind(text.substr(eq + 1));
    if (kind.empty()) return false;
    out[slot] = std::move(kind);
    return true;
}

bool parse_args(int argc, char** argv, CliArgs& out) {
    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        auto next = [&](int& i_ref) -> const char* {
            return (i_ref + 1 < argc) ? argv[++i_ref] : nullptr;
        };
        if (a == "-h" || a == "--help") { print_usage(); std::exit(0); }
        else if (a == "--rounds")        { if (!parse_int(next(i), out.rounds))        return false; }
        else if (a == "--seed")          { if (!parse_uint64(next(i), out.seed))       return false; }
        else if (a == "--round-ms")      { if (!parse_int64(next(i), out.round_ms))    return false; }
        else if (a == "--num-players")   { if (!parse_int(next(i), out.num_players))   return false; }
        else if (a == "--scripted-demo") { out.scripted_demo = true; }
        else if (a == "--bots-demo")     { out.bots_demo = true; }
        else if (a == "--serve")         { out.serve = true; }
        else if (a == "--spectator")     { out.spectator = true; }
        else if (a == "--host")          { const char* v = next(i); if (!v) return false; out.host = v; }
        else if (a == "--port")          { if (!parse_int(next(i), out.port))           return false; }
        else if (a == "--tick-ms")       { if (!parse_int64(next(i), out.tick_ms))     return false; }
        else if (a == "--agent")         { if (!parse_agent_assignment(next(i), out.agent_overrides)) return false; }
        else if (a == "--verbose")       { out.verbose = true; }
        else { std::cerr << "Unknown argument: " << a << "\n"; return false; }
    }
    return true;
}

std::string event_summary(const figgie::Event& ev) {
    std::ostringstream os;
    os << "[t=" << ev.time_ms << " id=" << ev.id << "] "
       << figgie::event_type_to_string(ev.type);
    if (ev.player_id)  os << " player=" << *ev.player_id;
    if (ev.suit)       os << " suit=" << figgie::suit_to_string(*ev.suit);
    if (ev.price)      os << " price=" << *ev.price;
    if (ev.quote_id)   os << " quote=" << *ev.quote_id;
    if (ev.buyer)      os << " buyer=" << *ev.buyer;
    if (ev.seller)     os << " seller=" << *ev.seller;
    if (ev.cash_delta) os << " cash_delta=" << *ev.cash_delta;
    if (!ev.reason.empty()) os << " reason=\"" << ev.reason << "\"";
    return os.str();
}

void print_config(const figgie::GameConfig& c) {
    std::cout << "Config:\n"
              << "  num_players    = " << c.num_players << "\n"
              << "  starting_cash  = " << c.starting_cash << "\n"
              << "  pot_size       = " << c.pot_size << "\n"
              << "  round_length_ms= " << c.round_length_ms << "\n"
              << "  seed           = " << c.seed << "\n";
}

int run_tournament_mode(const CliArgs& args) {
    figgie::GameConfig config;
    config.num_players = args.num_players;
    config.round_length_ms = args.round_ms;
    config.seed = args.seed;

    print_config(config);
    std::cout << "Running " << args.rounds << " rounds...\n";

    auto result = figgie::run_tournament(config, args.rounds);

    std::cout << "Rounds completed: " << result.num_rounds << "\n";
    std::cout << "Total trades:     " << result.total_trades << "\n";
    std::cout << "Total rejections: " << result.total_rejections << "\n";
    std::cout << "Average profit by player:\n";
    for (std::size_t i = 0; i < result.average_profit_by_player.size(); ++i) {
        std::cout << "  player " << i
                  << " avg=" << result.average_profit_by_player[i]
                  << " stddev=" << result.stddev_profit_by_player[i] << "\n";
    }
    std::cout << "Seed: " << config.seed << "\n";
    return 0;
}

std::vector<figgie::Command> build_demo_script() {
    using namespace figgie;
    std::vector<Command> cmds;

    auto cmd = [](PlayerId p, CommandType t, std::int64_t ms,
                  std::optional<Suit> suit = std::nullopt,
                  int price = 0,
                  std::optional<QuoteId> qid = std::nullopt) {
        Command c;
        c.player_id = p;
        c.type = t;
        c.suit = suit;
        c.price = price;
        c.quote_id = qid;
        c.submitted_at_ms = ms;
        c.sequence_number = 0;
        return c;
    };

    // The demo exercises bids, offers, accepts, cancels, and rejections.
    cmds.push_back(cmd(0, CommandType::PlaceBid,    100, Suit::Hearts,   5));   // quote 1
    cmds.push_back(cmd(1, CommandType::PlaceOffer,  150, Suit::Hearts,   8));   // quote 2 (no auto-cross)
    cmds.push_back(cmd(2, CommandType::PlaceBid,    200, Suit::Spades,   6));   // quote 3
    cmds.push_back(cmd(3, CommandType::PlaceOffer,  250, Suit::Diamonds, 7));   // quote 4
    cmds.push_back(cmd(0, CommandType::CancelQuote, 300, std::nullopt,   0, QuoteId{1}));
    cmds.push_back(cmd(2, CommandType::AcceptOffer, 400, std::nullopt,   0, QuoteId{2}));   // quotes cleared
    cmds.push_back(cmd(0, CommandType::AcceptBid,   500, std::nullopt,   0, QuoteId{3}));   // rejected: cleared
    cmds.push_back(cmd(0, CommandType::PlaceBid,    600, Suit::Clubs,   10));
    cmds.push_back(cmd(0, CommandType::PlaceOffer,  650, Suit::Hearts, -1));    // rejected: negative price
    cmds.push_back(cmd(1, CommandType::PlaceBid,    700, Suit::Clubs,    9));
    return cmds;
}

int run_scripted_demo(const CliArgs& args) {
    figgie::GameConfig config;
    config.num_players = args.num_players;
    config.round_length_ms = args.round_ms;
    config.seed = args.seed;

    print_config(config);
    std::cout << "\n--- Scripted demo round ---\n";

    auto cmds = build_demo_script();
    auto result = figgie::run_scripted_round(config, cmds);

    std::cout << "Goal suit: " << figgie::suit_to_string(result.goal_suit) << "\n";
    std::cout << "Deck config:";
    for (int i = 0; i < figgie::kNumSuits; ++i) {
        std::cout << " " << figgie::suit_to_string(figgie::index_to_suit(i))
                  << "=" << result.deck_config.counts[i];
    }
    std::cout << "\n";

    std::cout << "\nEvent log (" << result.event_log.size() << " events):\n";
    for (const auto& ev : result.event_log) {
        std::cout << "  " << event_summary(ev) << "\n";
    }

    std::cout << "\nTrades (" << result.trade_history.size() << "):\n";
    for (const auto& t : result.trade_history) {
        std::cout << "  t=" << t.time_ms
                  << " suit=" << figgie::suit_to_string(t.suit)
                  << " price=" << t.price
                  << " buyer=" << t.buyer << " seller=" << t.seller
                  << " quote=" << t.quote_id << "\n";
    }

    std::cout << "\nFinal settlement:\n";
    for (std::size_t i = 0; i < result.final_cash.size(); ++i) {
        std::cout << "  player " << i
                  << " cash=" << result.final_cash[i]
                  << " profit=" << result.profit[i]
                  << " inventory=[";
        for (int s = 0; s < figgie::kNumSuits; ++s) {
            std::cout << (s == 0 ? "" : ",")
                      << figgie::suit_to_string(figgie::index_to_suit(s)).substr(0, 1)
                      << ":" << result.final_inventory[i][s];
        }
        std::cout << "]\n";
    }
    return 0;
}

// Default agent kind for slot when no --agent override is given.
// The first four slots match the legacy bots-demo lineup; further slots
// fill with chaos/sell to keep an agent in every seat.
const char* default_agent_kind(int slot) {
    static const char* defaults[] = {"chaos", "naive", "sell", "chaos", "sell", "chaos", "naive", "sell"};
    if (slot >= 0 && slot < static_cast<int>(sizeof(defaults) / sizeof(defaults[0]))) {
        return defaults[slot];
    }
    return "chaos";
}

std::vector<std::string> resolve_agent_kinds(const CliArgs& args, int num_players) {
    std::vector<std::string> kinds(static_cast<std::size_t>(num_players));
    for (int i = 0; i < num_players; ++i) {
        auto it = args.agent_overrides.find(i);
        kinds[static_cast<std::size_t>(i)] =
            (it != args.agent_overrides.end()) ? it->second : default_agent_kind(i);
    }
    return kinds;
}

int run_bots_demo(const CliArgs& args) {
    figgie::GameConfig config;
    config.num_players = args.num_players > 0 ? args.num_players : 4;
    config.round_length_ms = args.round_ms;
    config.seed = args.seed;

    print_config(config);
    std::cout << "\n--- Bots demo round ---\n";

    auto kinds = resolve_agent_kinds(args, config.num_players);
    std::vector<std::unique_ptr<figgie::Agent>> agents;
    agents.reserve(kinds.size());
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        agents.push_back(figgie::make_agent(kinds[i],
                                            static_cast<figgie::PlayerId>(i),
                                            args.seed));
    }

    std::cout << "Players:";
    for (std::size_t i = 0; i < agents.size(); ++i) {
        std::cout << " " << i << "=" << agents[i]->name();
    }
    std::cout << "\n\n";

    auto result = figgie::run_round(config, agents, args.tick_ms);

    std::cout << "Goal suit: " << figgie::suit_to_string(result.goal_suit) << "\n";
    std::cout << "Deck config:";
    for (int i = 0; i < figgie::kNumSuits; ++i) {
        std::cout << " " << figgie::suit_to_string(figgie::index_to_suit(i))
                  << "=" << result.deck_config.counts[i];
    }
    std::cout << "\n";

    if (args.verbose) {
        std::cout << "\nEvent log (" << result.event_log.size() << " events):\n";
        for (const auto& ev : result.event_log) {
            std::cout << "  " << event_summary(ev) << "\n";
        }
    } else {
        std::cout << "\nEvent log: " << result.event_log.size()
                  << " events (use --verbose to print)\n";
    }

    std::cout << "\nTrades (" << result.trade_history.size() << "):\n";
    for (const auto& t : result.trade_history) {
        std::cout << "  t=" << t.time_ms
                  << " suit=" << figgie::suit_to_string(t.suit)
                  << " price=" << t.price
                  << " buyer=" << t.buyer << " seller=" << t.seller
                  << " quote=" << t.quote_id << "\n";
    }

    int rejections = 0;
    for (const auto& ev : result.event_log) {
        if (ev.type == figgie::EventType::CommandRejected) ++rejections;
    }
    std::cout << "\nCommand rejections: " << rejections << "\n";

    std::cout << "\nFinal settlement:\n";
    for (std::size_t i = 0; i < result.final_cash.size(); ++i) {
        std::cout << "  slot " << i << " (kind=" << kinds[i] << ")"
                  << " cash=" << result.final_cash[i]
                  << " profit=" << result.profit[i]
                  << " inventory=[";
        for (int s = 0; s < figgie::kNumSuits; ++s) {
            std::cout << (s == 0 ? "" : ",")
                      << figgie::suit_to_string(figgie::index_to_suit(s)).substr(0, 1)
                      << ":" << result.final_inventory[i][s];
        }
        std::cout << "]\n";
    }
    return 0;
}

int run_ws_server(const CliArgs& args) {
    figgie::GameConfig config;
    config.num_players = args.num_players;
    config.round_length_ms = args.round_ms;
    config.seed = args.seed;

    figgie::WsServerConfig server_config;
    server_config.game = config;
    server_config.host = args.host;
    server_config.port = args.port;
    server_config.tick_ms = args.tick_ms;
    server_config.mode = args.spectator
        ? figgie::WsServerMode::Spectator
        : figgie::WsServerMode::PlayerLockstep;

    print_config(config);
    std::cout << "Tick interval: " << server_config.tick_ms << " ms\n";
    if (server_config.mode == figgie::WsServerMode::Spectator) {
        std::cout << "Mode: spectator (/spectator endpoint)\n";
    } else {
        std::cout << "Mode: player lockstep (/figgie endpoint)\n";
    }
    figgie::WsServer server(server_config);
    return server.run(std::cout) ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    CliArgs args;
    if (!parse_args(argc, argv, args)) {
        print_usage();
        return 1;
    }
    if (args.scripted_demo) {
        return run_scripted_demo(args);
    }
    if (args.bots_demo) {
        return run_bots_demo(args);
    }
    if (args.serve || args.spectator) {
        return run_ws_server(args);
    }
    return run_tournament_mode(args);
}
