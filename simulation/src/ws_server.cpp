#include "figgie/ws_server.hpp"

#include <App.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "figgie/agent.hpp"
#include "figgie/agent_factory.hpp"
#include "figgie/server.hpp"
#include "figgie/wire_json.hpp"

namespace figgie {
namespace {

using json = nlohmann::json;

class RoundCoordinator;
class SpectatorCoordinator;

struct PerSocketData {
    RoundCoordinator* coordinator = nullptr;
    SpectatorCoordinator* spectator = nullptr;
    PlayerId player_id = -1;
    std::size_t last_event_index = 0;
};

using Ws = uWS::WebSocket<false, true, PerSocketData>;

enum class Phase {
    Lobby,
    InTick,
    Settling,
    Done,
};

struct PlayerSlot {
    Ws* socket = nullptr;
    bool ready = false;
    bool active = false;
    std::size_t last_seen = 0;
    bool responded = false;
    std::optional<Command> pending_command;
};

std::optional<int> parse_int(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    int out = 0;
    const char* first = text.data();
    const char* last = text.data() + text.size();
    auto [ptr, ec] = std::from_chars(first, last, out);
    if (ec != std::errc{} || ptr != last) {
        return std::nullopt;
    }
    return out;
}

void send_json(Ws* ws, const json& message) {
    if (!ws) {
        return;
    }
    const std::string payload = message.dump();
    ws->send(payload, uWS::OpCode::TEXT);
}

json error_message(std::string reason) {
    return json{{"type", "error"}, {"reason", std::move(reason)}};
}

class RoundCoordinator {
public:
    RoundCoordinator(WsServerConfig config, std::ostream& log)
        : config_(std::move(config)),
          server_(config_.game),
          log_(log),
          slots_(static_cast<std::size_t>(config_.game.num_players)) {}

    void create_timer() {
        auto* loop = reinterpret_cast<us_loop_t*>(uWS::Loop::get());
        timer_ = us_create_timer(loop, 0, sizeof(RoundCoordinator*));
        RoundCoordinator* self = this;
        std::memcpy(us_timer_ext(timer_), &self, sizeof(self));
    }

    void close_timer() {
        if (timer_) {
            us_timer_close(timer_);
            timer_ = nullptr;
        }
    }

    void on_listen(us_listen_socket_t* listen_socket) {
        listen_socket_ = listen_socket;
        if (!listen_socket_) {
            log_ << "Failed to listen on " << config_.host << ":" << config_.port << "\n";
            return;
        }
        log_ << "Figgie WebSocket server listening on ws://" << config_.host
             << ":" << config_.port << "/figgie\n";
    }

    bool listened() const noexcept {
        return listen_socket_ != nullptr;
    }

    std::optional<PlayerId> reserve_player(std::optional<int> requested) {
        if (phase_ != Phase::Lobby) {
            return std::nullopt;
        }

        const std::optional<PlayerId> assigned = assign_player(requested);
        if (!assigned.has_value()) {
            return std::nullopt;
        }

        PlayerSlot& slot = slots_[static_cast<std::size_t>(*assigned)];
        slot.active = true;
        slot.ready = false;
        slot.responded = false;
        slot.pending_command.reset();
        return assigned;
    }

    void on_open(Ws* ws) {
        auto* data = ws->getUserData();
        data->coordinator = this;
        if (!valid_player(data->player_id)) {
            send_json(ws, error_message("socket has no reserved player"));
            ws->end(1008, "no player slot");
            return;
        }

        PlayerSlot& slot = slots_[static_cast<std::size_t>(data->player_id)];
        slot.socket = ws;
        slot.ready = false;
        slot.active = true;
        slot.last_seen = 0;
        slot.responded = false;
        slot.pending_command.reset();

        send_json(ws, json{
            {"type", "hello"},
            {"player_id", data->player_id},
            {"public_config", config_.game},
        });
    }

    void on_message(Ws* ws, std::string_view message, uWS::OpCode op_code) {
        if (op_code != uWS::OpCode::TEXT) {
            send_json(ws, error_message("only text JSON messages are supported"));
            return;
        }

        const PlayerId player_id = ws->getUserData()->player_id;
        if (!valid_player(player_id)) {
            send_json(ws, error_message("socket has no assigned player"));
            return;
        }

        json payload;
        try {
            payload = json::parse(message);
        } catch (const std::exception& ex) {
            send_json(ws, error_message(std::string("invalid JSON: ") + ex.what()));
            return;
        }

        const std::string type = payload.value("type", "");
        if (type == "ready") {
            handle_ready(player_id);
            return;
        }
        if (type == "command") {
            handle_command(player_id, payload);
            return;
        }
        send_json(ws, error_message("unknown message type"));
    }

    void on_close(Ws* ws) {
        const PlayerId player_id = ws->getUserData()->player_id;
        if (!valid_player(player_id)) {
            return;
        }

        PlayerSlot& slot = slots_[static_cast<std::size_t>(player_id)];
        if (slot.socket == ws) {
            slot.socket = nullptr;
            slot.ready = false;
            slot.responded = true;
            slot.pending_command.reset();
            if (phase_ == Phase::Lobby) {
                slot.active = false;
            }
        }

        if (phase_ == Phase::InTick && all_active_players_responded()) {
            close_tick();
        }
    }

private:
    static void on_timer(us_timer_t* timer) {
        RoundCoordinator* self = nullptr;
        std::memcpy(&self, us_timer_ext(timer), sizeof(self));
        if (self) {
            self->close_tick();
        }
    }

    bool valid_player(PlayerId player_id) const noexcept {
        return player_id >= 0 && player_id < config_.game.num_players;
    }

    std::optional<PlayerId> assign_player(std::optional<int> requested) const {
        if (requested.has_value()) {
            if (!valid_player(*requested)) {
                return std::nullopt;
            }
            const auto index = static_cast<std::size_t>(*requested);
            if (slots_[index].socket != nullptr || slots_[index].active) {
                return std::nullopt;
            }
            return *requested;
        }

        for (PlayerId id = 0; id < config_.game.num_players; ++id) {
            const auto index = static_cast<std::size_t>(id);
            if (slots_[index].socket == nullptr && !slots_[index].active) {
                return id;
            }
        }
        return std::nullopt;
    }

    bool all_players_ready() const {
        return std::all_of(slots_.begin(), slots_.end(), [](const PlayerSlot& slot) {
            return slot.socket != nullptr && slot.active && slot.ready;
        });
    }

    bool all_active_players_responded() const {
        return std::all_of(slots_.begin(), slots_.end(), [](const PlayerSlot& slot) {
            return !slot.active || slot.socket == nullptr || slot.responded;
        });
    }

    void handle_ready(PlayerId player_id) {
        if (phase_ != Phase::Lobby) {
            send_json(slots_[static_cast<std::size_t>(player_id)].socket,
                      error_message("ready is only valid before the round starts"));
            return;
        }
        slots_[static_cast<std::size_t>(player_id)].ready = true;
        if (all_players_ready()) {
            start_round();
        }
    }

    void handle_command(PlayerId player_id, const json& payload) {
        PlayerSlot& slot = slots_[static_cast<std::size_t>(player_id)];
        if (phase_ != Phase::InTick) {
            send_json(slot.socket, error_message("command received outside an active tick"));
            return;
        }
        const std::int64_t t = payload.value("t", std::int64_t{-1});
        if (t != current_tick_ms_) {
            send_json(slot.socket, error_message("command tick does not match current tick"));
            return;
        }
        if (slot.responded) {
            send_json(slot.socket, error_message("duplicate command for tick"));
            return;
        }

        slot.responded = true;
        slot.pending_command.reset();
        if (payload.contains("command") && !payload.at("command").is_null()) {
            try {
                Command command = payload.at("command").get<Command>();
                command.player_id = player_id;
                command.submitted_at_ms = current_tick_ms_;
                command.sequence_number = 0;
                slot.pending_command = command;
            } catch (const std::exception& ex) {
                send_json(slot.socket, error_message(std::string("invalid command: ") + ex.what()));
                slot.pending_command.reset();
            }
        }

        if (all_active_players_responded()) {
            close_tick();
        }
    }

    void start_round() {
        phase_ = Phase::InTick;
        server_.start_round();

        for (PlayerId id = 0; id < config_.game.num_players; ++id) {
            PlayerSlot& slot = slots_[static_cast<std::size_t>(id)];
            PlayerView view = server_.view_for(id);
            send_json(slot.socket, json{
                {"type", "round_start"},
                {"player_id", id},
                {"your_hand", view.own_inventory},
                {"num_players", config_.game.num_players},
            });
        }

        current_tick_ms_ = 0;
        begin_tick();
    }

    void begin_tick() {
        phase_ = Phase::InTick;
        for (PlayerId id = 0; id < config_.game.num_players; ++id) {
            PlayerSlot& slot = slots_[static_cast<std::size_t>(id)];
            slot.responded = !slot.active || slot.socket == nullptr;
            slot.pending_command.reset();
            if (!slot.active || slot.socket == nullptr) {
                continue;
            }

            PlayerView view = server_.view_for(id);
            std::vector<Event> recent;
            if (slot.last_seen < view.recent_public_events.size()) {
                recent.assign(view.recent_public_events.begin() + static_cast<std::ptrdiff_t>(slot.last_seen),
                              view.recent_public_events.end());
            }
            slot.last_seen = view.recent_public_events.size();

            send_json(slot.socket, json{
                {"type", "tick"},
                {"t", current_tick_ms_},
                {"view", view},
                {"recent_events", recent},
            });
        }

        if (all_active_players_responded()) {
            close_tick();
            return;
        }
        arm_tick_deadline();
    }

    void arm_tick_deadline() {
        if (!timer_) {
            return;
        }
        const int delay_ms = static_cast<int>(std::max<std::int64_t>(1, config_.tick_ms));
        us_timer_set(timer_, &RoundCoordinator::on_timer, delay_ms, 0);
    }

    void disarm_tick_deadline() {
        if (timer_) {
            us_timer_set(timer_, &RoundCoordinator::on_timer, 0, 0);
        }
    }

    void close_tick() {
        if (phase_ != Phase::InTick) {
            return;
        }
        disarm_tick_deadline();

        for (PlayerId id = 0; id < config_.game.num_players; ++id) {
            PlayerSlot& slot = slots_[static_cast<std::size_t>(id)];
            if (!slot.pending_command.has_value()) {
                continue;
            }
            server_.schedule_command(*slot.pending_command);
            slot.pending_command.reset();
        }

        while (server_.has_pending_commands() && !server_.is_round_over()) {
            server_.process_next_command();
        }
        server_.match_crossing_quotes();

        if (server_.is_round_over() ||
            current_tick_ms_ + config_.tick_ms > config_.game.round_length_ms) {
            settle_round();
            return;
        }

        current_tick_ms_ += config_.tick_ms;
        begin_tick();
    }

    void settle_round() {
        phase_ = Phase::Settling;
        server_.run_until_end();
        RoundResult result = server_.settle_round();

        const json message{
            {"type", "round_end"},
            {"result", result},
        };
        for (PlayerSlot& slot : slots_) {
            if (slot.socket) {
                send_json(slot.socket, message);
                slot.socket->end(1000, "round complete");
            }
            slot.active = false;
            slot.ready = false;
            slot.responded = true;
        }

        if (listen_socket_) {
            us_listen_socket_close(0, listen_socket_);
            listen_socket_ = nullptr;
        }
        phase_ = Phase::Done;
    }

    WsServerConfig config_;
    GameServer server_;
    std::ostream& log_;
    std::vector<PlayerSlot> slots_;
    Phase phase_ = Phase::Lobby;
    std::int64_t current_tick_ms_ = 0;
    us_timer_t* timer_ = nullptr;
    us_listen_socket_t* listen_socket_ = nullptr;
};

// ---------------------------------------------------------------------------
// Spectator: runs bots internally and broadcasts a strict superset of the
// engine's event log to read-only watchers. Connecting clients can configure
// per-slot agents and start/restart rounds without dropping the connection.
// ---------------------------------------------------------------------------

class SpectatorCoordinator {
public:
    SpectatorCoordinator(WsServerConfig config, std::ostream& log)
        : config_(std::move(config)), log_(log) {}

    void create_timer() {
        auto* loop = reinterpret_cast<us_loop_t*>(uWS::Loop::get());
        timer_ = us_create_timer(loop, 0, sizeof(SpectatorCoordinator*));
        SpectatorCoordinator* self = this;
        std::memcpy(us_timer_ext(timer_), &self, sizeof(self));
    }

    void close_timer() {
        if (timer_) {
            us_timer_close(timer_);
            timer_ = nullptr;
        }
    }

    void on_listen(us_listen_socket_t* listen_socket) {
        listen_socket_ = listen_socket;
        if (!listen_socket_) {
            log_ << "Failed to listen on " << config_.host << ":" << config_.port << "\n";
            return;
        }
        log_ << "Figgie spectator server listening on ws://" << config_.host
             << ":" << config_.port << "/spectator\n";
    }

    bool listened() const noexcept {
        return listen_socket_ != nullptr;
    }

    void on_open(Ws* ws) {
        auto* data = ws->getUserData();
        data->spectator = this;
        data->last_event_index = 0;
        sockets_.insert(ws);

        send_json(ws, hello_message());

        if (running_) {
            // Catch the late joiner up: replay round_start + all events so far.
            send_json(ws, round_start_message());
            broadcast_events_to(ws);
        }
    }

    void on_close(Ws* ws) {
        sockets_.erase(ws);
        if (sockets_.empty() && running_) {
            stop_round("all spectators disconnected");
        }
    }

    void on_message(Ws* ws, std::string_view message, uWS::OpCode op_code) {
        if (op_code != uWS::OpCode::TEXT) {
            send_json(ws, error_message("only text JSON messages are supported"));
            return;
        }

        json payload;
        try {
            payload = json::parse(message);
        } catch (const std::exception& ex) {
            send_json(ws, error_message(std::string("invalid JSON: ") + ex.what()));
            return;
        }

        const std::string type = payload.value("type", "");
        if (type == "configure_round") {
            handle_configure(ws, payload);
            return;
        }
        if (type == "start_round") {
            handle_start(ws);
            return;
        }
        send_json(ws, error_message("unknown message type"));
    }

private:
    static void on_timer(us_timer_t* timer) {
        SpectatorCoordinator* self = nullptr;
        std::memcpy(&self, us_timer_ext(timer), sizeof(self));
        if (self) {
            self->advance_tick();
        }
    }

    json hello_message() const {
        json agents = json::array();
        for (const auto& kind : available_agent_kinds()) {
            agents.push_back(kind);
        }
        return json{
            {"type", "spectator_hello"},
            {"available_agents", agents},
            {"default_config", default_config_json()},
        };
    }

    json default_config_json() const {
        return json{
            {"num_players", config_.game.num_players},
            {"starting_cash", config_.game.starting_cash},
            {"pot_size", config_.game.pot_size},
            {"round_length_ms", config_.game.round_length_ms},
            {"seed", config_.game.seed},
            {"tick_ms", config_.tick_ms},
        };
    }

    void handle_configure(Ws* ws, const json& payload) {
        if (running_) {
            send_json(ws, error_message("a round is already in progress"));
            return;
        }

        GameConfig game = config_.game;
        std::int64_t tick_ms = config_.tick_ms;
        if (payload.contains("config") && payload.at("config").is_object()) {
            const auto& c = payload.at("config");
            game.num_players    = c.value("num_players",    game.num_players);
            game.starting_cash  = c.value("starting_cash",  game.starting_cash);
            game.pot_size       = c.value("pot_size",       game.pot_size);
            game.round_length_ms = c.value("round_length_ms", game.round_length_ms);
            game.seed           = c.value("seed",           game.seed);
            tick_ms             = c.value("tick_ms",        tick_ms);
        }
        if (game.num_players <= 0 || tick_ms <= 0) {
            send_json(ws, error_message("invalid round config"));
            return;
        }

        std::vector<std::string> kinds(static_cast<std::size_t>(game.num_players));
        for (std::size_t i = 0; i < kinds.size(); ++i) {
            kinds[i] = "chaos";  // sensible default, overridden below
        }
        if (payload.contains("agents") && payload.at("agents").is_array()) {
            for (const auto& entry : payload.at("agents")) {
                const int slot = entry.value("slot", -1);
                const std::string kind = entry.value("kind", "");
                if (slot < 0 || slot >= game.num_players) {
                    send_json(ws, error_message("agent slot out of range"));
                    return;
                }
                kinds[static_cast<std::size_t>(slot)] = kind;
            }
        }

        std::vector<std::unique_ptr<Agent>> agents;
        agents.reserve(kinds.size());
        try {
            for (std::size_t i = 0; i < kinds.size(); ++i) {
                agents.push_back(make_agent(kinds[i],
                                            static_cast<PlayerId>(i),
                                            game.seed));
            }
        } catch (const std::exception& ex) {
            send_json(ws, error_message(std::string("agent factory: ") + ex.what()));
            return;
        }

        pending_game_     = game;
        pending_tick_ms_  = tick_ms;
        pending_agents_   = std::move(agents);
        configured_       = true;

        send_json(ws, json{{"type", "round_configured"}});
    }

    void handle_start(Ws* ws) {
        if (running_) {
            send_json(ws, error_message("a round is already in progress"));
            return;
        }
        if (!configured_) {
            send_json(ws, error_message("call configure_round before start_round"));
            return;
        }

        server_      = std::make_unique<GameServer>(pending_game_);
        agents_      = std::move(pending_agents_);
        last_seen_   = std::vector<std::size_t>(agents_.size(), 0);
        active_game_ = pending_game_;
        active_tick_ms_ = pending_tick_ms_;
        configured_  = false;
        running_     = true;
        current_t_   = 0;

        server_->start_round();

        // Each socket starts the new round at event index 0.
        for (Ws* ws : sockets_) {
            ws->getUserData()->last_event_index = 0;
        }

        // Cache the round_start frame (used for late joiners).
        round_start_cached_ = build_round_start_frame();
        broadcast(round_start_cached_);

        // Initial event delta (RoundStarted + all PrivateHandDealt).
        broadcast_events();

        arm_tick();
    }

    json build_round_start_frame() const {
        const GameState& s = server_->current_state();
        json agents = json::array();
        for (std::size_t i = 0; i < agents_.size(); ++i) {
            agents.push_back(json{
                {"slot", static_cast<int>(i)},
                {"name", agents_[i]->name()},
            });
        }
        return json{
            {"type", "round_start"},
            {"goal_suit", suit_to_string(s.goal_suit)},
            {"deck_config", s.deck_config},
            {"agents", agents},
            {"config", json{
                {"num_players",     active_game_.num_players},
                {"starting_cash",   active_game_.starting_cash},
                {"pot_size",        active_game_.pot_size},
                {"round_length_ms", active_game_.round_length_ms},
                {"seed",            active_game_.seed},
                {"tick_ms",         active_tick_ms_},
            }},
        };
    }

    void advance_tick() {
        if (!running_ || !server_) {
            return;
        }

        // Each agent picks one optional command per tick. Bots see only their
        // own PlayerView, identical to run_round() in round_runner.cpp.
        for (std::size_t i = 0; i < agents_.size(); ++i) {
            Agent& agent = *agents_[i];
            PlayerView view = server_->view_for(agent.player_id());

            std::vector<Event> recent;
            if (last_seen_[i] < view.recent_public_events.size()) {
                recent.assign(view.recent_public_events.begin() +
                              static_cast<std::ptrdiff_t>(last_seen_[i]),
                              view.recent_public_events.end());
            }
            last_seen_[i] = view.recent_public_events.size();

            auto maybe = agent.choose_next_command(view, recent);
            if (!maybe) continue;
            Command c = *maybe;
            c.player_id = agent.player_id();
            c.submitted_at_ms = std::max(c.submitted_at_ms, current_t_);
            c.sequence_number = 0;
            server_->schedule_command(c);
        }

        while (server_->has_pending_commands() && !server_->is_round_over()) {
            server_->process_next_command();
        }
        server_->match_crossing_quotes();

        broadcast_events();

        if (server_->is_round_over() ||
            current_t_ + active_tick_ms_ > active_game_.round_length_ms) {
            finish_round();
            return;
        }

        current_t_ += active_tick_ms_;
        arm_tick();
    }

    void finish_round() {
        if (!server_) {
            return;
        }
        server_->run_until_end();
        broadcast_events();  // capture any RoundEnded / SettlementPaid events.

        RoundResult result = server_->settle_round();
        broadcast(json{{"type", "round_end"}, {"result", result}});

        running_ = false;
        agents_.clear();
        last_seen_.clear();
        server_.reset();
        round_start_cached_ = json::object();
        // Keep the listen socket open for the next round.
    }

    void stop_round(std::string_view reason) {
        if (!running_) return;
        log_ << "Spectator: stopping round (" << reason << ")\n";
        running_ = false;
        agents_.clear();
        last_seen_.clear();
        server_.reset();
        round_start_cached_ = json::object();
    }

    void arm_tick() {
        if (!timer_) return;
        const int delay_ms = static_cast<int>(std::max<std::int64_t>(1, active_tick_ms_));
        us_timer_set(timer_, &SpectatorCoordinator::on_timer, delay_ms, 0);
    }

    void broadcast_events() {
        if (!server_) return;
        const auto& log = server_->current_state().event_log;
        if (log.empty()) return;
        // Find the smallest cursor across sockets so we never re-serialize
        // events already sent to every spectator.
        const std::size_t total = log.size();

        for (Ws* ws : sockets_) {
            auto* data = ws->getUserData();
            if (data->last_event_index >= total) continue;
            json events = json::array();
            for (std::size_t i = data->last_event_index; i < total; ++i) {
                events.push_back(log[i]);
            }
            data->last_event_index = total;
            send_json(ws, json{
                {"type", "events"},
                {"t", server_->now_ms()},
                {"events", std::move(events)},
            });
        }
    }

    void broadcast_events_to(Ws* ws) {
        if (!server_) return;
        const auto& log = server_->current_state().event_log;
        const std::size_t total = log.size();
        auto* data = ws->getUserData();
        if (data->last_event_index >= total) return;
        json events = json::array();
        for (std::size_t i = data->last_event_index; i < total; ++i) {
            events.push_back(log[i]);
        }
        data->last_event_index = total;
        send_json(ws, json{
            {"type", "events"},
            {"t", server_->now_ms()},
            {"events", std::move(events)},
        });
    }

    json round_start_message() const {
        return round_start_cached_;
    }

    void broadcast(const json& message) {
        for (Ws* ws : sockets_) {
            send_json(ws, message);
        }
    }

    WsServerConfig                       config_;
    std::ostream&                        log_;
    std::unordered_set<Ws*>              sockets_;
    us_timer_t*                          timer_ = nullptr;
    us_listen_socket_t*                  listen_socket_ = nullptr;

    bool                                 configured_ = false;
    bool                                 running_    = false;
    GameConfig                           pending_game_{};
    std::int64_t                         pending_tick_ms_ = 100;
    std::vector<std::unique_ptr<Agent>>  pending_agents_;

    GameConfig                           active_game_{};
    std::int64_t                         active_tick_ms_ = 100;
    std::int64_t                         current_t_ = 0;
    std::unique_ptr<GameServer>          server_;
    std::vector<std::unique_ptr<Agent>>  agents_;
    std::vector<std::size_t>             last_seen_;
    json                                 round_start_cached_ = json::object();
};

}  // namespace

WsServer::WsServer(WsServerConfig config)
    : config_(std::move(config)) {}

bool WsServer::run(std::ostream& log) {
    if (config_.game.num_players <= 0) {
        throw std::invalid_argument("WsServer: num_players must be positive");
    }
    if (config_.tick_ms <= 0) {
        throw std::invalid_argument("WsServer: tick_ms must be positive");
    }
    if (config_.port < 0 || config_.port > 65535) {
        throw std::invalid_argument("WsServer: port must be in [0, 65535]");
    }

    if (config_.mode == WsServerMode::Spectator) {
        SpectatorCoordinator spectator(config_, log);
        spectator.create_timer();

        uWS::App app;
        app.ws<PerSocketData>("/spectator", {
            .compression = uWS::DISABLED,
            .maxPayloadLength = 256 * 1024,
            .idleTimeout = 0,
            .upgrade = [](auto* res, auto* req, auto* context) {
                res->template upgrade<PerSocketData>(
                    {nullptr, nullptr, -1, 0},
                    req->getHeader("sec-websocket-key"),
                    req->getHeader("sec-websocket-protocol"),
                    req->getHeader("sec-websocket-extensions"),
                    context
                );
            },
            .open = [&spectator](Ws* ws) {
                spectator.on_open(ws);
            },
            .message = [&spectator](Ws* ws, std::string_view message, uWS::OpCode op_code) {
                spectator.on_message(ws, message, op_code);
            },
            .close = [&spectator](Ws* ws, int /*code*/, std::string_view /*message*/) {
                spectator.on_close(ws);
            },
        }).get("/", [](auto* res, auto* /*req*/) {
            res->writeHeader("content-type", "text/plain")
                ->end("figgie spectator endpoint: /spectator\n");
        }).listen(config_.host, config_.port, [&spectator](auto* listen_socket) {
            spectator.on_listen(listen_socket);
        });

        if (!spectator.listened()) {
            spectator.close_timer();
            return false;
        }

        app.run();
        spectator.close_timer();
        return true;
    }

    RoundCoordinator coordinator(config_, log);
    coordinator.create_timer();

    uWS::App app;

    app.ws<PerSocketData>("/figgie", {
        .compression = uWS::DISABLED,
        .maxPayloadLength = 64 * 1024,
        .idleTimeout = 0,
        .upgrade = [&coordinator](auto* res, auto* req, auto* context) {
            std::optional<int> requested;
            const std::string_view player_query = req->getQuery("player");
            if (!player_query.empty()) {
                requested = parse_int(player_query);
                if (!requested.has_value()) {
                    res->writeStatus("400 Bad Request")->end("invalid player query parameter");
                    return;
                }
            }

            const std::optional<PlayerId> assigned = coordinator.reserve_player(requested);
            if (!assigned.has_value()) {
                res->writeStatus("403 Forbidden")->end("no player slot available");
                return;
            }

            res->template upgrade<PerSocketData>(
                {&coordinator, nullptr, *assigned, 0},
                req->getHeader("sec-websocket-key"),
                req->getHeader("sec-websocket-protocol"),
                req->getHeader("sec-websocket-extensions"),
                context
            );
        },
        .open = [&coordinator](Ws* ws) {
            coordinator.on_open(ws);
        },
        .message = [&coordinator](Ws* ws, std::string_view message, uWS::OpCode op_code) {
            coordinator.on_message(ws, message, op_code);
        },
        .close = [&coordinator](Ws* ws, int /*code*/, std::string_view /*message*/) {
            coordinator.on_close(ws);
        },
    }).get("/", [](auto* res, auto* /*req*/) {
        res->writeHeader("content-type", "text/plain")
            ->end("figgie websocket endpoint: /figgie?player=N\n");
    }).listen(config_.host, config_.port, [&coordinator](auto* listen_socket) {
        coordinator.on_listen(listen_socket);
    });

    if (!coordinator.listened()) {
        coordinator.close_timer();
        return false;
    }

    app.run();
    coordinator.close_timer();
    return true;
}

}  // namespace figgie
