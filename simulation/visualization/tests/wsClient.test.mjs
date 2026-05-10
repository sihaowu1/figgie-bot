import assert from "node:assert/strict";
import { describe, it } from "node:test";

import {
  createEmptyRound,
  applyRoundStart,
  appendEvents,
  latestEventTime
} from "../src/wsClient.js";
import { computeStateAt } from "../src/replay.js";

describe("Spectator wsClient", () => {
  it("builds a replayable round from streamed messages", () => {
    const round = createEmptyRound();

    applyRoundStart(round, {
      type: "round_start",
      goal_suit: "spades",
      deck_config: { counts: [12, 10, 10, 8] },
      agents: [
        { slot: 0, name: "chaos:0" },
        { slot: 1, name: "sell:1" },
        { slot: 2, name: "naive:2" }
      ],
      config: {
        num_players: 3,
        starting_cash: 350,
        pot_size: 200,
        round_length_ms: 30000,
        seed: 42,
        tick_ms: 100
      }
    });

    assert.equal(round.goalSuit, "spades");
    assert.equal(round.players.length, 3);
    assert.equal(round.players[0].name, "chaos:0");
    assert.equal(round.players[0].kind, "chaos");
    assert.equal(round.config.startingCash, 350);
    assert.equal(round.config.tickMs, 100);

    appendEvents(round, [
      { id: 1, time_ms: 0, type: "RoundStarted", is_public: true },
      {
        id: 2,
        time_ms: 0,
        type: "PrivateHandDealt",
        player_id: 0,
        dealt_hand: [3, 2, 2, 1],
        is_public: false
      },
      {
        id: 3,
        time_ms: 0,
        type: "PrivateHandDealt",
        player_id: 1,
        dealt_hand: [1, 4, 2, 2],
        is_public: false
      },
      {
        id: 4,
        time_ms: 0,
        type: "PrivateHandDealt",
        player_id: 2,
        dealt_hand: [2, 1, 3, 3],
        is_public: false
      }
    ]);

    appendEvents(round, [
      {
        id: 5,
        time_ms: 200,
        type: "BidPlaced",
        player_id: 0,
        suit: "hearts",
        price: 5,
        quote_id: 1
      }
    ]);

    assert.equal(round.events.length, 5);
    assert.equal(latestEventTime(round), 200);

    const stateAtZero = computeStateAt(round, 0);
    assert.equal(stateAtZero.players.length, 3);
    assert.deepEqual(stateAtZero.players[0].inventory, {
      hearts: 3,
      diamonds: 2,
      clubs: 2,
      spades: 1
    });

    const stateAfterBid = computeStateAt(round, 200);
    assert.equal(stateAfterBid.activeQuotes.length, 1);
    assert.equal(stateAfterBid.activeQuotes[0].suit, "hearts");
    assert.equal(stateAfterBid.activeQuotes[0].price, 5);
    assert.equal(stateAfterBid.activeQuotes[0].playerId, 0);
  });
});
