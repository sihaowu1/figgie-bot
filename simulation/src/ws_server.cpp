#include "figgie/ws_server.hpp"

#include <App.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <queue>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "figgie/agent.hpp"
#include "figgie/agent_factory.hpp"
#include "figgie/player_profile.hpp"
#include "figgie/server.hpp"
#include "figgie/wire_json.hpp"

namespace figgie {
namespace {

using json = nlohmann::json;

class StreamCoordinator;
class SpectatorCoordinator;

struct PerSocketData {
    StreamCoordinator*    stream    = nullptr;
    SpectatorCoordinator* spectator = nullptr;
    PlayerId              player_id = -1;
    std::size_t           last_event_index = 0;
};

using Ws = uWS::WebSocket<false, true, PerSocketData>;

std::optional<int> parse_int(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    int out = 0;
    const char* first = text.data();
    const char* last  = text.data() + text.size();
    auto [ptr, ec] = std::from_chars(first, last, out);
    if (ec != std::errc{} || ptr != last) {
        return std::nullopt;
    }
    return out;
}

void send_json(Ws* ws, const json& message) {
    if (!ws) return;
    const std::string payload = message.dump();
    ws->send(payload, uWS::OpCode::TEXT);
}

json error_message(std::string reason) {
    return json{{"type", "error"}, {"reason", std::move(reason)}};
}

// Tie-breaking wake event for the DES scheduler (shared by spectator).
struct WakeEvent {
    std::int64_t  time_ms;
    std::uint64_t tiebreaker;
    std::size_t   agent_index;
    bool operator<(const WakeEvent& other) const noexcept {
        if (time_ms != other.time_ms) return time_ms > other.time_ms;
        return tiebreaker > other.tiebreaker;
    }
};

constexpr std::uint64_t kSchedulerSeedMixer = 0x9E3779B97F4A7C15ULL;

// ---------------------------------------------------------------------------
// StreamCoordinator: real-time streaming /figgie endpoint. Players connect,
// send "ready", and once everyone is ready the round starts. Commands are
// processed immediately on arrival (stamped with wall-clock elapsed since
// round start); event deltas are pushed back. A single us_timer fires at
// round_length_ms (wall-clock) to settle.
// ---------------------------------------------------------------------------

enum class StreamPhase { Lobby, Streaming, Done };

struct StreamSlot {
    Ws* socket = nullptr;
    bool ready  = false;
    bool active = false;
};

class StreamCoordinator {
public:
    StreamCoordinator(WsServerConfig config, std::ostream& log)
        : config_(std::move(config)),
          server_(config_.game),
          log_(log),
          slots_(static_cast<std::size_t>(config_.game.num_players)) {}

    void create_timer() {
        auto* loop = reinterpret_cast<us_loop_t*>(uWS::Loop::get());
        end_timer_ = us_create_timer(loop, 0, sizeof(StreamCoordinator*));
        StreamCoordinator* self = this;
        std::memcpy(us_timer_ext(end_timer_), &self, sizeof(self));
    }

    void close_timer() {
        if (end_timer_) {
            us_timer_close(end_timer_);
            end_timer_ = nullptr;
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

    bool listened() const noexcept { return listen_socket_ != nullptr; }

    std::optional<PlayerId> reserve_player(std::optional<int> requested) {
        if (phase_ != StreamPhase::Lobby) return std::nullopt;

        const std::optional<PlayerId> assigned = assign_player(requested);
        if (!assigned.has_value()) return std::nullopt;

        StreamSlot& slot = slots_[static_cast<std::size_t>(*assigned)];
        slot.active = true;
        slot.ready  = false;
        return assigned;
    }

    void on_open(Ws* ws) {
        auto* data = ws->getUserData();
        data->stream = this;
        if (!valid_player(data->player_id)) {
            send_json(ws, error_message("socket has no reserved player"));
            ws->end(1008, "no player slot");
            return;
        }
        StreamSlot& slot = slots_[static_cast<std::size_t>(data->player_id)];
        slot.socket = ws;
        slot.ready  = false;
        slot.active = true;
        data->last_event_index = 0;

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
        if (type == "ready")   { handle_ready(player_id); return; }
        if (type == "command") { handle_command(player_id, payload); return; }
        send_json(ws, error_message("unknown message type"));
    }

    void on_close(Ws* ws) {
        const PlayerId player_id = ws->getUserData()->player_id;
        if (!valid_player(player_id)) return;
        StreamSlot& slot = slots_[static_cast<std::size_t>(player_id)];
        if (slot.socket == ws) {
            slot.socket = nullptr;
            slot.ready  = false;
            if (phase_ == StreamPhase::Lobby) slot.active = false;
        }
    }

private:
    static void on_end_timer(us_timer_t* timer) {
        StreamCoordinator* self = nullptr;
        std::memcpy(&self, us_timer_ext(timer), sizeof(self));
        if (self) self->finish_round();
    }

    bool valid_player(PlayerId player_id) const noexcept {
        return player_id >= 0 && player_id < config_.game.num_players;
    }

    std::optional<PlayerId> assign_player(std::optional<int> requested) const {
        if (requested.has_value()) {
            if (!valid_player(*requested)) return std::nullopt;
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
        return std::all_of(slots_.begin(), slots_.end(), [](const StreamSlot& s) {
            return s.socket != nullptr && s.active && s.ready;
        });
    }

    std::int64_t wall_clock_elapsed_ms() const {
        const auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            now - round_start_clock_).count();
    }

    void handle_ready(PlayerId player_id) {
        if (phase_ != StreamPhase::Lobby) {
            send_json(slots_[static_cast<std::size_t>(player_id)].socket,
                      error_message("ready is only valid before the round starts"));
            return;
        }
        slots_[static_cast<std::size_t>(player_id)].ready = true;
        if (all_players_ready()) start_round();
    }

    void handle_command(PlayerId player_id, const json& payload) {
        StreamSlot& slot = slots_[static_cast<std::size_t>(player_id)];
        if (phase_ != StreamPhase::Streaming) {
            send_json(slot.socket, error_message("command received outside an active round"));
            return;
        }
        if (!payload.contains("command") || payload.at("command").is_null()) {
            // Explicit no-op; nothing to do.
            return;
        }
        Command command;
        try {
            command = payload.at("command").get<Command>();
        } catch (const std::exception& ex) {
            send_json(slot.socket, error_message(std::string("invalid command: ") + ex.what()));
            return;
        }
        command.player_id       = player_id;
        command.submitted_at_ms = wall_clock_elapsed_ms();
        command.sequence_number = 0;
        server_.schedule_command(command);
        while (server_.has_pending_commands() && !server_.is_round_over()) {
            server_.process_next_command();
        }
        server_.match_crossing_quotes();
        broadcast_events();
        if (server_.is_round_over()) finish_round();
    }

    void start_round() {
        phase_ = StreamPhase::Streaming;
        server_.start_round();
        round_start_clock_ = std::chrono::steady_clock::now();

        for (PlayerId id = 0; id < config_.game.num_players; ++id) {
            StreamSlot& slot = slots_[static_cast<std::size_t>(id)];
            if (!slot.socket) continue;
            PlayerView view = server_.view_for(id);
            send_json(slot.socket, json{
                {"type", "round_start"},
                {"player_id", id},
                {"your_hand", view.own_inventory},
                {"num_players", config_.game.num_players},
                {"now_ms", server_.now_ms()},
            });
        }
        broadcast_events();
        arm_end_timer();
    }

    void arm_end_timer() {
        if (!end_timer_) return;
        const int delay_ms = static_cast<int>(
            std::max<std::int64_t>(1, config_.game.round_length_ms));
        us_timer_set(end_timer_, &StreamCoordinator::on_end_timer, delay_ms, 0);
    }

    void broadcast_events() {
        const auto& log = server_.current_state().event_log;
        const std::size_t total = log.size();
        for (std::size_t idx = 0; idx < slots_.size(); ++idx) {
            StreamSlot& slot = slots_[idx];
            if (!slot.socket) continue;
            auto* data = slot.socket->getUserData();
            if (data->last_event_index >= total) continue;
            json events = json::array();
            for (std::size_t i = data->last_event_index; i < total; ++i) {
                const auto& ev = log[i];
                if (ev.is_public) {
                    events.push_back(ev);
                } else if (ev.type == EventType::PrivateHandDealt &&
                           ev.player_id.has_value() &&
                           *ev.player_id == static_cast<PlayerId>(idx)) {
                    events.push_back(ev);
                }
            }
            data->last_event_index = total;
            send_json(slot.socket, json{
                {"type", "events"},
                {"now_ms", server_.now_ms()},
                {"events", std::move(events)},
            });
        }
    }

    void finish_round() {
        if (phase_ != StreamPhase::Streaming) return;
        phase_ = StreamPhase::Done;
        if (end_timer_) us_timer_set(end_timer_, &StreamCoordinator::on_end_timer, 0, 0);

        server_.run_until_end();
        broadcast_events();
        RoundResult result = server_.settle_round();

        const json message{{"type", "round_end"}, {"result", result}};
        for (StreamSlot& slot : slots_) {
            if (slot.socket) {
                send_json(slot.socket, message);
                slot.socket->end(1000, "round complete");
            }
            slot.active = false;
            slot.ready  = false;
            slot.socket = nullptr;
        }
        if (listen_socket_) {
            us_listen_socket_close(0, listen_socket_);
            listen_socket_ = nullptr;
        }
    }

    WsServerConfig                 config_;
    GameServer                     server_;
    std::ostream&                  log_;
    std::vector<StreamSlot>        slots_;
    StreamPhase                    phase_ = StreamPhase::Lobby;
    us_timer_t*                    end_timer_ = nullptr;
    us_listen_socket_t*            listen_socket_ = nullptr;
    std::chrono::steady_clock::time_point round_start_clock_{};
};

// ---------------------------------------------------------------------------
// SpectatorCoordinator: runs bots internally as a discrete event simulation
// and broadcasts the full event log to read-only watchers. Each agent is a
// PlayerProfile with its own LatencyModel; one us_timer is rearmed to the
// next wake event's wall-clock delta. A second us_timer enforces
// round_length_ms.
// ---------------------------------------------------------------------------

class SpectatorCoordinator {
public:
    SpectatorCoordinator(WsServerConfig config, std::ostream& log)
        : config_(std::move(config)), log_(log) {}

    void create_timer() {
        auto* loop = reinterpret_cast<us_loop_t*>(uWS::Loop::get());
        wake_timer_ = us_create_timer(loop, 0, sizeof(SpectatorCoordinator*));
        SpectatorCoordinator* self = this;
        std::memcpy(us_timer_ext(wake_timer_), &self, sizeof(self));
        end_timer_  = us_create_timer(loop, 0, sizeof(SpectatorCoordinator*));
        std::memcpy(us_timer_ext(end_timer_), &self, sizeof(self));
    }

    void close_timer() {
        if (wake_timer_) { us_timer_close(wake_timer_); wake_timer_ = nullptr; }
        if (end_timer_)  { us_timer_close(end_timer_);  end_timer_  = nullptr; }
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

    bool listened() const noexcept { return listen_socket_ != nullptr; }

    void on_open(Ws* ws) {
        auto* data = ws->getUserData();
        data->spectator = this;
        data->last_event_index = 0;
        sockets_.insert(ws);

        send_json(ws, hello_message());
        if (running_) {
            send_json(ws, round_start_cached_);
            broadcast_events_to(ws);
        }
    }

    void on_close(Ws* ws) {
        sockets_.erase(ws);
        if (sockets_.empty() && running_) stop_round("all spectators disconnected");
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
        if (type == "configure_round") { handle_configure(ws, payload); return; }
        if (type == "start_round")     { handle_start(ws);              return; }
        send_json(ws, error_message("unknown message type"));
    }

private:
    static void on_wake_timer(us_timer_t* timer) {
        SpectatorCoordinator* self = nullptr;
        std::memcpy(&self, us_timer_ext(timer), sizeof(self));
        if (self) self->fire_next_wake();
    }
    static void on_end_timer(us_timer_t* timer) {
        SpectatorCoordinator* self = nullptr;
        std::memcpy(&self, us_timer_ext(timer), sizeof(self));
        if (self) self->finish_round();
    }

    json hello_message() const {
        json agents = json::array();
        for (const auto& kind : available_agent_kinds()) agents.push_back(kind);
        return json{
            {"type", "spectator_hello"},
            {"available_agents", agents},
            {"default_config", default_config_json()},
        };
    }

    json default_config_json() const {
        return json{
            {"num_players",     config_.game.num_players},
            {"starting_cash",   config_.game.starting_cash},
            {"pot_size",        config_.game.pot_size},
            {"round_length_ms", config_.game.round_length_ms},
            {"seed",            config_.game.seed},
        };
    }

    void handle_configure(Ws* ws, const json& payload) {
        if (running_) {
            send_json(ws, error_message("a round is already in progress"));
            return;
        }
        GameConfig game = config_.game;
        if (payload.contains("config") && payload.at("config").is_object()) {
            const auto& c = payload.at("config");
            game.num_players     = c.value("num_players",     game.num_players);
            game.starting_cash   = c.value("starting_cash",   game.starting_cash);
            game.pot_size        = c.value("pot_size",        game.pot_size);
            game.round_length_ms = c.value("round_length_ms", game.round_length_ms);
            game.seed            = c.value("seed",            game.seed);
        }
        if (game.num_players <= 0) {
            send_json(ws, error_message("invalid round config"));
            return;
        }
        std::vector<std::string> kinds(static_cast<std::size_t>(game.num_players), "chaos");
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
        std::vector<PlayerProfile> profiles;
        profiles.reserve(kinds.size());
        try {
            for (std::size_t i = 0; i < kinds.size(); ++i) {
                profiles.push_back(PlayerProfile{
                    make_agent(kinds[i], static_cast<PlayerId>(i), game.seed),
                    exponential_latency(100.0),
                });
            }
        } catch (const std::exception& ex) {
            send_json(ws, error_message(std::string("agent factory: ") + ex.what()));
            return;
        }
        pending_game_     = game;
        pending_profiles_ = std::move(profiles);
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
        server_       = std::make_unique<GameServer>(pending_game_);
        profiles_     = std::move(pending_profiles_);
        last_seen_    = std::vector<std::size_t>(profiles_.size(), 0);
        active_game_  = pending_game_;
        configured_   = false;
        running_      = true;
        rng_.seed(active_game_.seed ^ kSchedulerSeedMixer);
        wakes_ = {};

        server_->start_round();
        round_start_clock_ = std::chrono::steady_clock::now();

        for (Ws* s : sockets_) s->getUserData()->last_event_index = 0;

        round_start_cached_ = build_round_start_frame();
        broadcast(round_start_cached_);
        broadcast_events();

        for (std::size_t i = 0; i < profiles_.size(); ++i) {
            std::int64_t delay = std::max<std::int64_t>(1, profiles_[i].latency(rng_));
            wakes_.push({delay, rng_(), i});
        }
        arm_wake_timer();
        arm_end_timer();
    }

    json build_round_start_frame() const {
        const GameState& s = server_->current_state();
        json agents = json::array();
        for (std::size_t i = 0; i < profiles_.size(); ++i) {
            agents.push_back(json{
                {"slot", static_cast<int>(i)},
                {"name", profiles_[i].agent->name()},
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
            }},
        };
    }

    std::int64_t wall_clock_elapsed_ms() const {
        const auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            now - round_start_clock_).count();
    }

    void arm_wake_timer() {
        if (!wake_timer_ || !running_) return;
        // Drop any wakes past the round end.
        while (!wakes_.empty() &&
               wakes_.top().time_ms > active_game_.round_length_ms) {
            wakes_.pop();
        }
        if (wakes_.empty()) {
            us_timer_set(wake_timer_, &SpectatorCoordinator::on_wake_timer, 0, 0);
            return;
        }
        const std::int64_t next_t = wakes_.top().time_ms;
        const std::int64_t delay  = std::max<std::int64_t>(
            1, next_t - wall_clock_elapsed_ms());
        us_timer_set(wake_timer_, &SpectatorCoordinator::on_wake_timer,
                     static_cast<int>(delay), 0);
    }

    void arm_end_timer() {
        if (!end_timer_) return;
        const int delay = static_cast<int>(
            std::max<std::int64_t>(1, active_game_.round_length_ms));
        us_timer_set(end_timer_, &SpectatorCoordinator::on_end_timer, delay, 0);
    }

    void fire_next_wake() {
        if (!running_ || !server_) return;
        if (wakes_.empty() || wakes_.top().time_ms > active_game_.round_length_ms) {
            return;
        }
        WakeEvent w = wakes_.top();
        wakes_.pop();

        PlayerProfile& p = profiles_[w.agent_index];
        PlayerView view = server_->view_for(p.agent->player_id());
        view.now_ms = w.time_ms;
        view.time_remaining_ms =
            std::max<std::int64_t>(0, active_game_.round_length_ms - w.time_ms);

        std::vector<Event> recent;
        if (last_seen_[w.agent_index] < view.recent_public_events.size()) {
            recent.assign(view.recent_public_events.begin() +
                          static_cast<std::ptrdiff_t>(last_seen_[w.agent_index]),
                          view.recent_public_events.end());
        }
        last_seen_[w.agent_index] = view.recent_public_events.size();

        auto maybe = p.agent->choose_next_command(view, recent);
        if (maybe) {
            Command c = *maybe;
            c.player_id       = p.agent->player_id();
            c.submitted_at_ms = std::max(c.submitted_at_ms, w.time_ms);
            c.sequence_number = 0;
            server_->schedule_command(c);
        }
        while (server_->has_pending_commands() && !server_->is_round_over()) {
            server_->process_next_command();
        }
        server_->match_crossing_quotes();

        broadcast_events();

        if (server_->is_round_over()) {
            finish_round();
            return;
        }

        std::int64_t next =
            w.time_ms + std::max<std::int64_t>(1, p.latency(rng_));
        if (next <= active_game_.round_length_ms) {
            wakes_.push({next, rng_(), w.agent_index});
        }
        arm_wake_timer();
    }

    void finish_round() {
        if (!server_ || !running_) return;
        if (wake_timer_) us_timer_set(wake_timer_, &SpectatorCoordinator::on_wake_timer, 0, 0);
        if (end_timer_)  us_timer_set(end_timer_,  &SpectatorCoordinator::on_end_timer,  0, 0);

        server_->run_until_end();
        broadcast_events();
        RoundResult result = server_->settle_round();
        broadcast(json{{"type", "round_end"}, {"result", result}});

        running_  = false;
        profiles_.clear();
        last_seen_.clear();
        wakes_ = {};
        server_.reset();
        round_start_cached_ = json::object();
    }

    void stop_round(std::string_view reason) {
        if (!running_) return;
        log_ << "Spectator: stopping round (" << reason << ")\n";
        if (wake_timer_) us_timer_set(wake_timer_, &SpectatorCoordinator::on_wake_timer, 0, 0);
        if (end_timer_)  us_timer_set(end_timer_,  &SpectatorCoordinator::on_end_timer,  0, 0);
        running_  = false;
        profiles_.clear();
        last_seen_.clear();
        wakes_ = {};
        server_.reset();
        round_start_cached_ = json::object();
    }

    void broadcast_events() {
        if (!server_) return;
        const auto& log = server_->current_state().event_log;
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
                {"type",    "events"},
                {"now_ms",  server_->now_ms()},
                {"events",  std::move(events)},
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
            {"type",   "events"},
            {"now_ms", server_->now_ms()},
            {"events", std::move(events)},
        });
    }

    void broadcast(const json& message) {
        for (Ws* ws : sockets_) send_json(ws, message);
    }

    WsServerConfig                  config_;
    std::ostream&                   log_;
    std::unordered_set<Ws*>         sockets_;
    us_timer_t*                     wake_timer_    = nullptr;
    us_timer_t*                     end_timer_     = nullptr;
    us_listen_socket_t*             listen_socket_ = nullptr;

    bool                            configured_ = false;
    bool                            running_    = false;
    GameConfig                      pending_game_{};
    std::vector<PlayerProfile>      pending_profiles_;

    GameConfig                      active_game_{};
    std::unique_ptr<GameServer>     server_;
    std::vector<PlayerProfile>      profiles_;
    std::vector<std::size_t>        last_seen_;
    std::priority_queue<WakeEvent>  wakes_;
    std::mt19937_64                 rng_{0};
    std::chrono::steady_clock::time_point round_start_clock_{};
    json                            round_start_cached_ = json::object();
};

}  // namespace

WsServer::WsServer(WsServerConfig config)
    : config_(std::move(config)) {}

bool WsServer::run(std::ostream& log) {
    if (config_.game.num_players <= 0) {
        throw std::invalid_argument("WsServer: num_players must be positive");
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

    StreamCoordinator coordinator(config_, log);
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
