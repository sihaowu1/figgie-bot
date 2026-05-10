#pragma once

#include <string_view>

#include <nlohmann/json.hpp>

#include "figgie/command.hpp"
#include "figgie/config.hpp"
#include "figgie/deck.hpp"
#include "figgie/event.hpp"
#include "figgie/player_view.hpp"
#include "figgie/quote.hpp"
#include "figgie/settlement.hpp"
#include "figgie/trade.hpp"
#include "figgie/types.hpp"

namespace figgie {

std::string_view quote_side_to_string(QuoteSide side) noexcept;
bool parse_quote_side(std::string_view text, QuoteSide& out) noexcept;

bool parse_command_type(std::string_view text, CommandType& out) noexcept;
bool parse_event_type(std::string_view text, EventType& out) noexcept;

void to_json(nlohmann::json& j, const GameConfig& value);
void from_json(const nlohmann::json& j, GameConfig& value);

void to_json(nlohmann::json& j, const DeckConfig& value);
void from_json(const nlohmann::json& j, DeckConfig& value);

void to_json(nlohmann::json& j, const Quote& value);
void from_json(const nlohmann::json& j, Quote& value);

void to_json(nlohmann::json& j, const Trade& value);
void from_json(const nlohmann::json& j, Trade& value);

void to_json(nlohmann::json& j, const Command& value);
void from_json(const nlohmann::json& j, Command& value);

void to_json(nlohmann::json& j, const Event& value);
void from_json(const nlohmann::json& j, Event& value);

void to_json(nlohmann::json& j, const PlayerView& value);
void from_json(const nlohmann::json& j, PlayerView& value);

void to_json(nlohmann::json& j, const RoundResult& value);
void from_json(const nlohmann::json& j, RoundResult& value);

}  // namespace figgie
