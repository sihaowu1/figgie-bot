#include "figgie/wire_json.hpp"

#include <array>
#include <optional>
#include <stdexcept>
#include <string>

namespace figgie {
namespace {

using json = nlohmann::json;

json suit_array_to_json(const SuitArray& value) {
    json out = json::array();
    for (int count : value) {
        out.push_back(count);
    }
    return out;
}

SuitArray suit_array_from_json(const json& j) {
    if (!j.is_array() || j.size() != static_cast<std::size_t>(kNumSuits)) {
        throw std::invalid_argument("SuitArray must be an array of four counts");
    }
    SuitArray out{};
    for (int i = 0; i < kNumSuits; ++i) {
        out[static_cast<std::size_t>(i)] = j.at(static_cast<std::size_t>(i)).get<int>();
    }
    return out;
}

Suit suit_from_json(const json& j) {
    Suit out = Suit::Hearts;
    if (j.is_string() && parse_suit(j.get<std::string>(), out)) {
        return out;
    }
    if (j.is_number_integer()) {
        return index_to_suit(j.get<int>());
    }
    throw std::invalid_argument("invalid suit");
}

template <typename T>
void put_optional(json& j, const char* key, const std::optional<T>& value) {
    if (value.has_value()) {
        j[key] = *value;
    } else {
        j[key] = nullptr;
    }
}

void put_optional_suit(json& j, const char* key, const std::optional<Suit>& value) {
    if (value.has_value()) {
        j[key] = suit_to_string(*value);
    } else {
        j[key] = nullptr;
    }
}

void put_optional_suit_array(json& j, const char* key, const std::optional<SuitArray>& value) {
    if (value.has_value()) {
        j[key] = suit_array_to_json(*value);
    } else {
        j[key] = nullptr;
    }
}

template <typename T>
std::optional<T> get_optional(const json& j, const char* key) {
    if (!j.contains(key) || j.at(key).is_null()) {
        return std::nullopt;
    }
    return j.at(key).get<T>();
}

std::optional<Suit> get_optional_suit(const json& j, const char* key) {
    if (!j.contains(key) || j.at(key).is_null()) {
        return std::nullopt;
    }
    return suit_from_json(j.at(key));
}

std::optional<SuitArray> get_optional_suit_array(const json& j, const char* key) {
    if (!j.contains(key) || j.at(key).is_null()) {
        return std::nullopt;
    }
    return suit_array_from_json(j.at(key));
}

CommandType command_type_from_json(const json& j) {
    CommandType out = CommandType::Wait;
    if (j.is_string() && parse_command_type(j.get<std::string>(), out)) {
        return out;
    }
    if (j.is_number_integer()) {
        const int raw = j.get<int>();
        if (raw >= static_cast<int>(CommandType::PlaceBid) &&
            raw <= static_cast<int>(CommandType::Wait)) {
            return static_cast<CommandType>(raw);
        }
    }
    throw std::invalid_argument("invalid command type");
}

EventType event_type_from_json(const json& j) {
    EventType out = EventType::RoundStarted;
    if (j.is_string() && parse_event_type(j.get<std::string>(), out)) {
        return out;
    }
    if (j.is_number_integer()) {
        const int raw = j.get<int>();
        if (raw >= static_cast<int>(EventType::RoundStarted) &&
            raw <= static_cast<int>(EventType::SettlementPaid)) {
            return static_cast<EventType>(raw);
        }
    }
    throw std::invalid_argument("invalid event type");
}

QuoteSide quote_side_from_json(const json& j) {
    QuoteSide out = QuoteSide::Bid;
    if (j.is_string() && parse_quote_side(j.get<std::string>(), out)) {
        return out;
    }
    if (j.is_number_integer()) {
        const int raw = j.get<int>();
        if (raw >= static_cast<int>(QuoteSide::Bid) &&
            raw <= static_cast<int>(QuoteSide::Offer)) {
            return static_cast<QuoteSide>(raw);
        }
    }
    throw std::invalid_argument("invalid quote side");
}

}  // namespace

std::string_view quote_side_to_string(QuoteSide side) noexcept {
    switch (side) {
        case QuoteSide::Bid:   return "bid";
        case QuoteSide::Offer: return "offer";
    }
    return "?";
}

bool parse_quote_side(std::string_view text, QuoteSide& out) noexcept {
    if (text == "bid" || text == "Bid") {
        out = QuoteSide::Bid;
        return true;
    }
    if (text == "offer" || text == "Offer") {
        out = QuoteSide::Offer;
        return true;
    }
    return false;
}

bool parse_command_type(std::string_view text, CommandType& out) noexcept {
    if (text == "PlaceBid" || text == "place_bid" || text == "placeBid") {
        out = CommandType::PlaceBid;
        return true;
    }
    if (text == "PlaceOffer" || text == "place_offer" || text == "placeOffer") {
        out = CommandType::PlaceOffer;
        return true;
    }
    if (text == "AcceptBid" || text == "accept_bid" || text == "acceptBid") {
        out = CommandType::AcceptBid;
        return true;
    }
    if (text == "AcceptOffer" || text == "accept_offer" || text == "acceptOffer") {
        out = CommandType::AcceptOffer;
        return true;
    }
    if (text == "CancelQuote" || text == "cancel_quote" || text == "cancelQuote") {
        out = CommandType::CancelQuote;
        return true;
    }
    if (text == "Wait" || text == "wait") {
        out = CommandType::Wait;
        return true;
    }
    return false;
}

bool parse_event_type(std::string_view text, EventType& out) noexcept {
    if (text == "RoundStarted")     { out = EventType::RoundStarted; return true; }
    if (text == "PrivateHandDealt") { out = EventType::PrivateHandDealt; return true; }
    if (text == "BidPlaced")        { out = EventType::BidPlaced; return true; }
    if (text == "OfferPlaced")      { out = EventType::OfferPlaced; return true; }
    if (text == "QuoteCancelled")   { out = EventType::QuoteCancelled; return true; }
    if (text == "TradeExecuted")    { out = EventType::TradeExecuted; return true; }
    if (text == "QuotesCleared")    { out = EventType::QuotesCleared; return true; }
    if (text == "CommandRejected")  { out = EventType::CommandRejected; return true; }
    if (text == "RoundEnded")       { out = EventType::RoundEnded; return true; }
    if (text == "SettlementPaid")   { out = EventType::SettlementPaid; return true; }
    return false;
}

void to_json(json& j, const GameConfig& value) {
    j = json{
        {"num_players", value.num_players},
        {"starting_cash", value.starting_cash},
        {"pot_size", value.pot_size},
        {"round_length_ms", value.round_length_ms},
        {"seed", value.seed},
    };
}

void from_json(const json& j, GameConfig& value) {
    value.num_players = j.value("num_players", value.num_players);
    value.starting_cash = j.value("starting_cash", value.starting_cash);
    value.pot_size = j.value("pot_size", value.pot_size);
    value.round_length_ms = j.value("round_length_ms", value.round_length_ms);
    value.seed = j.value("seed", value.seed);
}

void to_json(json& j, const DeckConfig& value) {
    j = json{{"counts", suit_array_to_json(value.counts)}};
}

void from_json(const json& j, DeckConfig& value) {
    value.counts = suit_array_from_json(j.at("counts"));
}

void to_json(json& j, const Quote& value) {
    j = json{
        {"id", value.id},
        {"player_id", value.player_id},
        {"suit", suit_to_string(value.suit)},
        {"side", quote_side_to_string(value.side)},
        {"price", value.price},
        {"submitted_at_ms", value.submitted_at_ms},
        {"sequence_number", value.sequence_number},
        {"active", value.active},
    };
}

void from_json(const json& j, Quote& value) {
    value.id = j.at("id").get<QuoteId>();
    value.player_id = j.at("player_id").get<PlayerId>();
    value.suit = suit_from_json(j.at("suit"));
    value.side = quote_side_from_json(j.at("side"));
    value.price = j.at("price").get<int>();
    value.submitted_at_ms = j.at("submitted_at_ms").get<std::int64_t>();
    value.sequence_number = j.at("sequence_number").get<std::uint64_t>();
    value.active = j.at("active").get<bool>();
}

void to_json(json& j, const Trade& value) {
    j = json{
        {"quote_id", value.quote_id},
        {"suit", suit_to_string(value.suit)},
        {"price", value.price},
        {"buyer", value.buyer},
        {"seller", value.seller},
        {"time_ms", value.time_ms},
    };
}

void from_json(const json& j, Trade& value) {
    value.quote_id = j.at("quote_id").get<QuoteId>();
    value.suit = suit_from_json(j.at("suit"));
    value.price = j.at("price").get<int>();
    value.buyer = j.at("buyer").get<PlayerId>();
    value.seller = j.at("seller").get<PlayerId>();
    value.time_ms = j.at("time_ms").get<std::int64_t>();
}

void to_json(json& j, const Command& value) {
    j = json{
        {"player_id", value.player_id},
        {"type", command_type_to_string(value.type)},
        {"price", value.price},
        {"submitted_at_ms", value.submitted_at_ms},
        {"sequence_number", value.sequence_number},
    };
    put_optional_suit(j, "suit", value.suit);
    put_optional(j, "quote_id", value.quote_id);
}

void from_json(const json& j, Command& value) {
    value.player_id = j.value("player_id", value.player_id);
    value.type = command_type_from_json(j.at("type"));
    value.suit = get_optional_suit(j, "suit");
    value.price = j.value("price", value.price);
    value.quote_id = get_optional<QuoteId>(j, "quote_id");
    value.submitted_at_ms = j.value("submitted_at_ms", value.submitted_at_ms);
    value.sequence_number = j.value("sequence_number", value.sequence_number);
}

void to_json(json& j, const Event& value) {
    j = json{
        {"id", value.id},
        {"time_ms", value.time_ms},
        {"type", event_type_to_string(value.type)},
        {"reason", value.reason},
        {"is_public", value.is_public},
    };
    put_optional(j, "player_id", value.player_id);
    put_optional_suit(j, "suit", value.suit);
    put_optional(j, "price", value.price);
    put_optional(j, "quote_id", value.quote_id);
    put_optional(j, "buyer", value.buyer);
    put_optional(j, "seller", value.seller);
    put_optional_suit_array(j, "dealt_hand", value.dealt_hand);
    put_optional(j, "cash_delta", value.cash_delta);
}

void from_json(const json& j, Event& value) {
    value.id = j.at("id").get<EventId>();
    value.time_ms = j.at("time_ms").get<std::int64_t>();
    value.type = event_type_from_json(j.at("type"));
    value.player_id = get_optional<PlayerId>(j, "player_id");
    value.suit = get_optional_suit(j, "suit");
    value.price = get_optional<int>(j, "price");
    value.quote_id = get_optional<QuoteId>(j, "quote_id");
    value.buyer = get_optional<PlayerId>(j, "buyer");
    value.seller = get_optional<PlayerId>(j, "seller");
    value.reason = j.value("reason", std::string{});
    value.is_public = j.value("is_public", true);
    value.dealt_hand = get_optional_suit_array(j, "dealt_hand");
    value.cash_delta = get_optional<int>(j, "cash_delta");
}

void to_json(json& j, const PlayerView& value) {
    j = json{
        {"self", value.self},
        {"now_ms", value.now_ms},
        {"round_length_ms", value.round_length_ms},
        {"time_remaining_ms", value.time_remaining_ms},
        {"cash", value.cash},
        {"own_inventory", suit_array_to_json(value.own_inventory)},
        {"active_bids", value.active_bids},
        {"active_offers", value.active_offers},
        {"public_trade_history", value.public_trade_history},
        {"recent_public_events", value.recent_public_events},
        {"public_config", value.public_config},
    };
}

void from_json(const json& j, PlayerView& value) {
    value.self = j.at("self").get<PlayerId>();
    value.now_ms = j.at("now_ms").get<std::int64_t>();
    value.round_length_ms = j.at("round_length_ms").get<std::int64_t>();
    value.time_remaining_ms = j.at("time_remaining_ms").get<std::int64_t>();
    value.cash = j.at("cash").get<int>();
    value.own_inventory = suit_array_from_json(j.at("own_inventory"));
    value.active_bids = j.at("active_bids").get<std::vector<Quote>>();
    value.active_offers = j.at("active_offers").get<std::vector<Quote>>();
    value.public_trade_history = j.at("public_trade_history").get<std::vector<Trade>>();
    value.recent_public_events = j.at("recent_public_events").get<std::vector<Event>>();
    value.public_config = j.at("public_config").get<GameConfig>();
}

void to_json(json& j, const RoundResult& value) {
    json final_inventory = json::array();
    for (const auto& inventory : value.final_inventory) {
        final_inventory.push_back(suit_array_to_json(inventory));
    }
    j = json{
        {"final_cash", value.final_cash},
        {"profit", value.profit},
        {"final_inventory", final_inventory},
        {"goal_suit", suit_to_string(value.goal_suit)},
        {"deck_config", value.deck_config},
        {"trade_history", value.trade_history},
        {"event_log", value.event_log},
    };
}

void from_json(const json& j, RoundResult& value) {
    value.final_cash = j.at("final_cash").get<std::vector<int>>();
    value.profit = j.at("profit").get<std::vector<int>>();
    value.final_inventory.clear();
    for (const auto& item : j.at("final_inventory")) {
        value.final_inventory.push_back(suit_array_from_json(item));
    }
    value.goal_suit = suit_from_json(j.at("goal_suit"));
    value.deck_config = j.at("deck_config").get<DeckConfig>();
    value.trade_history = j.at("trade_history").get<std::vector<Trade>>();
    value.event_log = j.at("event_log").get<std::vector<Event>>();
}

}  // namespace figgie
