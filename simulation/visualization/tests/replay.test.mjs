import assert from "node:assert/strict";
import { describe, it } from "node:test";

import { sampleRound } from "../src/sampleRound.js";
import {
  buildTimeline,
  computeStateAt,
  nextTimelineTime,
  snapToNearestTick,
  stepByTick,
  visibleEventsForViewer
} from "../src/replay.js";

describe("Figgie replay model", () => {
  it("builds a discrete timeline from event times and round boundaries", () => {
    assert.deepEqual(buildTimeline(sampleRound), [
      0,
      100,
      150,
      200,
      250,
      300,
      400,
      500,
      600,
      650,
      700,
      1300,
      1600,
      30000
    ]);
  });

  it("reconstructs the order book before and after a trade", () => {
    const beforeTrade = computeStateAt(sampleRound, 300, 0);
    assert.deepEqual(
      beforeTrade.activeQuotes.map((quote) => [quote.id, quote.side, quote.suit, quote.price]),
      [
        [2, "offer", "hearts", 8],
        [4, "offer", "diamonds", 7],
        [3, "bid", "spades", 6]
      ]
    );

    const afterTrade = computeStateAt(sampleRound, 400, 0);
    assert.equal(afterTrade.activeQuotes.length, 0);
    assert.equal(afterTrade.trades.length, 1);
    assert.equal(afterTrade.players[2].cash, 342);
    assert.equal(afterTrade.players[2].inventory.hearts, 3);
    assert.equal(afterTrade.players[1].cash, 358);
    assert.equal(afterTrade.players[1].inventory.hearts, 0);
  });

  it("steps through event boundaries instead of arbitrary wall-clock frames", () => {
    assert.equal(nextTimelineTime(sampleRound, 150, 1), 200);
    assert.equal(nextTimelineTime(sampleRound, 150, -1), 100);
    assert.equal(nextTimelineTime(sampleRound, 30000, 1), 30000);
  });

  it("snaps manual scrubber changes to configured simulation ticks", () => {
    assert.equal(snapToNearestTick(sampleRound, 126), 150);
    assert.equal(snapToNearestTick(sampleRound, -20), 0);
    assert.equal(snapToNearestTick(sampleRound, 30020), 30000);
  });

  it("steps by one configured tick at a time, independent of event boundaries", () => {
    // sampleRound.config.tickMs is 50; events live at 0/100/150/200/...
    assert.equal(stepByTick(sampleRound, 150, 1), 200);
    assert.equal(stepByTick(sampleRound, 150, -1), 100);
    // Snaps off-grid times before stepping.
    assert.equal(stepByTick(sampleRound, 126, 1), 200);
    assert.equal(stepByTick(sampleRound, 126, -1), 100);
    // Clamps at round boundaries.
    assert.equal(stepByTick(sampleRound, 0, -1), 0);
    assert.equal(stepByTick(sampleRound, 30000, 1), 30000);
  });

  it("keeps private hand events scoped to the selected viewer", () => {
    const state = computeStateAt(sampleRound, 0, 0);
    const visibleForPlayer0 = visibleEventsForViewer(state.visibleEvents, 0);
    const privateDeals = visibleForPlayer0.filter((event) => event.type === "PrivateHandDealt");

    assert.equal(privateDeals.length, 1);
    assert.equal(privateDeals[0].playerId, 0);
  });
});
