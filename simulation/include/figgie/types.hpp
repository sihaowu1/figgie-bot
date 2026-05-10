#pragma once

#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace figgie {

using PlayerId = int;
using QuoteId = std::uint64_t;
using EventId = std::uint64_t;

inline constexpr int kNumSuits = 4;

enum class Suit : int {
    Hearts = 0,
    Diamonds = 1,
    Clubs = 2,
    Spades = 3,
};

enum class Color : int {
    Red = 0,
    Black = 1,
};

enum class QuoteSide : int {
    Bid = 0,
    Offer = 1,
};

enum class CommandType : int {
    PlaceBid,
    PlaceOffer,
    AcceptBid,
    AcceptOffer,
    CancelQuote,
    Wait,
};

enum class EventType : int {
    RoundStarted,
    PrivateHandDealt,
    BidPlaced,
    OfferPlaced,
    QuoteCancelled,
    TradeExecuted,
    QuotesCleared,
    CommandRejected,
    RoundEnded,
    SettlementPaid,
};

constexpr int suit_to_index(Suit s) noexcept {
    return static_cast<int>(s);
}

constexpr Suit index_to_suit(int i) {
    if (i < 0 || i >= kNumSuits) {
        throw std::out_of_range("index_to_suit: index out of range");
    }
    return static_cast<Suit>(i);
}

constexpr Color suit_color(Suit s) noexcept {
    switch (s) {
        case Suit::Hearts:
        case Suit::Diamonds:
            return Color::Red;
        case Suit::Clubs:
        case Suit::Spades:
            return Color::Black;
    }
    return Color::Red;
}

constexpr Suit same_color_partner(Suit s) noexcept {
    switch (s) {
        case Suit::Hearts:   return Suit::Diamonds;
        case Suit::Diamonds: return Suit::Hearts;
        case Suit::Clubs:    return Suit::Spades;
        case Suit::Spades:   return Suit::Clubs;
    }
    return Suit::Hearts;
}

inline std::string_view suit_to_string(Suit s) noexcept {
    switch (s) {
        case Suit::Hearts:   return "hearts";
        case Suit::Diamonds: return "diamonds";
        case Suit::Clubs:    return "clubs";
        case Suit::Spades:   return "spades";
    }
    return "?";
}

inline bool parse_suit(std::string_view text, Suit& out) noexcept {
    if (text == "hearts" || text == "h" || text == "H")    { out = Suit::Hearts;   return true; }
    if (text == "diamonds" || text == "d" || text == "D")  { out = Suit::Diamonds; return true; }
    if (text == "clubs" || text == "c" || text == "C")     { out = Suit::Clubs;    return true; }
    if (text == "spades" || text == "s" || text == "S")    { out = Suit::Spades;   return true; }
    return false;
}

inline std::string_view command_type_to_string(CommandType t) noexcept {
    switch (t) {
        case CommandType::PlaceBid:    return "PlaceBid";
        case CommandType::PlaceOffer:  return "PlaceOffer";
        case CommandType::AcceptBid:   return "AcceptBid";
        case CommandType::AcceptOffer: return "AcceptOffer";
        case CommandType::CancelQuote: return "CancelQuote";
        case CommandType::Wait:        return "Wait";
    }
    return "?";
}

inline std::string_view event_type_to_string(EventType t) noexcept {
    switch (t) {
        case EventType::RoundStarted:     return "RoundStarted";
        case EventType::PrivateHandDealt: return "PrivateHandDealt";
        case EventType::BidPlaced:        return "BidPlaced";
        case EventType::OfferPlaced:      return "OfferPlaced";
        case EventType::QuoteCancelled:   return "QuoteCancelled";
        case EventType::TradeExecuted:    return "TradeExecuted";
        case EventType::QuotesCleared:    return "QuotesCleared";
        case EventType::CommandRejected:  return "CommandRejected";
        case EventType::RoundEnded:       return "RoundEnded";
        case EventType::SettlementPaid:   return "SettlementPaid";
    }
    return "?";
}

using SuitArray = std::array<int, kNumSuits>;

}  // namespace figgie
