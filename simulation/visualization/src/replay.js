export const SUITS = ["hearts", "diamonds", "clubs", "spades"];

export const SUIT_LABELS = {
  hearts: "Hearts",
  diamonds: "Diamonds",
  clubs: "Clubs",
  spades: "Spades"
};

export const SUIT_SHORT_LABELS = {
  hearts: "H",
  diamonds: "D",
  clubs: "C",
  spades: "S"
};

export function clampTime(round, timeMs) {
  const roundLengthMs = round?.config?.roundLengthMs ?? round?.config?.round_length_ms ?? 0;
  const numericTime = Number.isFinite(Number(timeMs)) ? Number(timeMs) : 0;
  return Math.max(0, Math.min(roundLengthMs, numericTime));
}

export function buildTimeline(round) {
  const roundLengthMs = round?.config?.roundLengthMs ?? round?.config?.round_length_ms ?? 0;
  const eventTimes = (round?.events ?? []).map((event) => eventTime(event));
  return [...new Set([0, ...eventTimes, roundLengthMs])].sort((a, b) => a - b);
}

export function snapToNearestTick(round, timeMs) {
  const tickMs = round?.config?.tickMs ?? round?.config?.tick_ms;
  const clamped = clampTime(round, timeMs);
  if (!tickMs || tickMs <= 0) {
    return clamped;
  }
  return clampTime(round, Math.round(clamped / tickMs) * tickMs);
}

export function nextTimelineTime(round, currentTimeMs, direction = 1) {
  const timeline = buildTimeline(round);
  const clamped = clampTime(round, currentTimeMs);
  if (direction >= 0) {
    return timeline.find((timeMs) => timeMs > clamped) ?? timeline[timeline.length - 1] ?? clamped;
  }
  return [...timeline].reverse().find((timeMs) => timeMs < clamped) ?? timeline[0] ?? clamped;
}

export function stepByTick(round, currentTimeMs, direction = 1) {
  const tickMs = round?.config?.tickMs ?? round?.config?.tick_ms ?? 0;
  const snapped = snapToNearestTick(round, currentTimeMs);
  if (!tickMs || tickMs <= 0) {
    return clampTime(round, snapped + (direction >= 0 ? 1 : -1));
  }
  return clampTime(round, snapped + (direction >= 0 ? tickMs : -tickMs));
}

export function computeStateAt(round, requestedTimeMs, viewerId = 0) {
  const timeMs = clampTime(round, requestedTimeMs);
  const state = initialState(round, timeMs, viewerId);
  const events = [...(round.events ?? [])].sort(compareEvents);

  for (const event of events) {
    if (eventTime(event) > timeMs) {
      break;
    }
    applyEvent(state, event);
  }

  state.activeQuotes.sort(compareQuotes);
  state.trades.sort((a, b) => a.timeMs - b.timeMs || a.quoteId - b.quoteId);
  return state;
}

export function formatTime(ms) {
  const totalSeconds = Math.floor(ms / 1000);
  const minutes = Math.floor(totalSeconds / 60);
  const seconds = totalSeconds % 60;
  const hundredths = Math.floor((ms % 1000) / 10);
  return `${minutes}:${String(seconds).padStart(2, "0")}.${String(hundredths).padStart(2, "0")}`;
}

export function describeEvent(event) {
  const type = eventType(event);
  const player = eventPlayerId(event);
  const suit = eventSuit(event);
  const price = eventPrice(event);
  const quoteId = eventQuoteId(event);

  switch (type) {
    case "RoundStarted":
      return "Round started";
    case "PrivateHandDealt":
      return `Player ${player} receives a private hand`;
    case "BidPlaced":
      return `Player ${player} bids ${price} on ${SUIT_LABELS[suit] ?? suit} (#${quoteId})`;
    case "OfferPlaced":
      return `Player ${player} offers ${SUIT_LABELS[suit] ?? suit} at ${price} (#${quoteId})`;
    case "QuoteCancelled":
      return `Player ${player} cancels quote #${quoteId}`;
    case "TradeExecuted":
      return `Player ${eventBuyer(event)} buys ${SUIT_LABELS[suit] ?? suit} from Player ${eventSeller(event)} at ${price}`;
    case "QuotesCleared":
      return "All quotes cleared after trade";
    case "CommandRejected":
      return `Player ${player} rejected: ${event.reason ?? "invalid command"}`;
    case "RoundEnded":
      return "Round ended";
    case "SettlementPaid":
      return `Player ${player} settlement ${eventCashDelta(event)}`;
    default:
      return type;
  }
}

export function visibleEventsForViewer(events, viewerId) {
  return events.filter((event) => {
    if (event.public === true || event.is_public === true) {
      return true;
    }
    if (eventType(event) !== "PrivateHandDealt") {
      return true;
    }
    return eventPlayerId(event) === viewerId;
  });
}

function initialState(round, timeMs, viewerId) {
  const startingCash = round?.config?.startingCash ?? round?.config?.starting_cash ?? 0;
  const players = (round?.players ?? []).map((player) => ({
    ...player,
    startingCash,
    cash: startingCash,
    inventory: emptyHand(),
    profit: 0
  }));

  for (const deal of round?.initialHands ?? []) {
    const player = players.find((candidate) => candidate.id === deal.playerId);
    if (player) {
      player.inventory = normalizeHand(deal.hand);
    }
  }

  return {
    timeMs,
    viewerId,
    players,
    activeQuotes: [],
    visibleEvents: [],
    trades: [],
    roundStarted: false,
    roundEnded: false
  };
}

function applyEvent(state, event) {
  state.visibleEvents.push(event);

  switch (eventType(event)) {
    case "RoundStarted":
      state.roundStarted = true;
      break;
    case "PrivateHandDealt":
      applyPrivateHand(state, event);
      break;
    case "BidPlaced":
      addQuote(state, event, "bid");
      break;
    case "OfferPlaced":
      addQuote(state, event, "offer");
      break;
    case "QuoteCancelled":
      removeQuote(state, eventQuoteId(event));
      break;
    case "TradeExecuted":
      applyTrade(state, event);
      break;
    case "QuotesCleared":
      state.activeQuotes = [];
      break;
    case "RoundEnded":
      state.roundEnded = true;
      break;
    case "SettlementPaid":
      applySettlement(state, event);
      break;
  }

  for (const player of state.players) {
    player.profit = player.cash - player.startingCash;
  }
}

function applyPrivateHand(state, event) {
  const player = state.players.find((candidate) => candidate.id === eventPlayerId(event));
  if (!player) {
    return;
  }
  const dealtHand = event.dealtHand ?? event.dealt_hand;
  if (dealtHand) {
    player.inventory = normalizeHand(dealtHand);
  }
}

function addQuote(state, event, side) {
  state.activeQuotes.push({
    id: eventQuoteId(event),
    playerId: eventPlayerId(event),
    suit: eventSuit(event),
    side,
    price: eventPrice(event),
    timeMs: eventTime(event)
  });
}

function removeQuote(state, quoteId) {
  state.activeQuotes = state.activeQuotes.filter((quote) => quote.id !== quoteId);
}

function applyTrade(state, event) {
  const quote = state.activeQuotes.find((candidate) => candidate.id === eventQuoteId(event));
  const suit = eventSuit(event) ?? quote?.suit;
  const price = eventPrice(event) ?? quote?.price ?? 0;
  const buyerId = eventBuyer(event);
  const sellerId = eventSeller(event);
  const buyer = state.players.find((player) => player.id === buyerId);
  const seller = state.players.find((player) => player.id === sellerId);

  if (buyer && seller && suit) {
    buyer.cash -= price;
    seller.cash += price;
    buyer.inventory[suit] += 1;
    seller.inventory[suit] -= 1;
  }

  state.trades.push({
    quoteId: eventQuoteId(event),
    suit,
    price,
    buyer: buyerId,
    seller: sellerId,
    timeMs: eventTime(event)
  });
}

function applySettlement(state, event) {
  const player = state.players.find((candidate) => candidate.id === eventPlayerId(event));
  if (player) {
    player.cash += eventCashDelta(event) ?? 0;
  }
}

function compareEvents(left, right) {
  return eventTime(left) - eventTime(right) || eventId(left) - eventId(right);
}

function compareQuotes(left, right) {
  if (left.suit !== right.suit) {
    return SUITS.indexOf(left.suit) - SUITS.indexOf(right.suit);
  }
  if (left.side !== right.side) {
    return left.side === "bid" ? -1 : 1;
  }
  const priceSort = left.side === "bid" ? right.price - left.price : left.price - right.price;
  return priceSort || left.timeMs - right.timeMs || left.id - right.id;
}

function normalizeHand(hand) {
  const normalized = emptyHand();
  if (Array.isArray(hand)) {
    SUITS.forEach((suit, index) => {
      normalized[suit] = hand[index] ?? 0;
    });
    return normalized;
  }
  for (const suit of SUITS) {
    normalized[suit] = hand?.[suit] ?? 0;
  }
  return normalized;
}

function emptyHand() {
  return Object.fromEntries(SUITS.map((suit) => [suit, 0]));
}

function eventId(event) {
  return event.id ?? 0;
}

function eventTime(event) {
  return event.timeMs ?? event.time_ms ?? 0;
}

function eventType(event) {
  return event.type;
}

function eventPlayerId(event) {
  return event.playerId ?? event.player_id;
}

function eventSuit(event) {
  return event.suit;
}

function eventPrice(event) {
  return event.price;
}

function eventQuoteId(event) {
  return event.quoteId ?? event.quote_id;
}

function eventBuyer(event) {
  return event.buyer;
}

function eventSeller(event) {
  return event.seller;
}

function eventCashDelta(event) {
  return event.cashDelta ?? event.cash_delta;
}
