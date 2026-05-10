// Spectator WebSocket client. Connects to the C++ simulator's /spectator
// endpoint, buffers the streamed events into a `round` object compatible
// with replay.js, and emits typed callbacks for UI state transitions.
//
// Usage:
//   const client = createSpectatorClient("ws://127.0.0.1:9001/spectator", {
//     onHello, onRoundStart, onEvents, onRoundEnd, onError, onStatus
//   });
//   client.configureRound({ agents, config });
//   client.startRound();
//
// The factory returns the same `round` object across the lifetime of a
// round so the caller can pass it directly to replay.js's computeStateAt.

import { SUITS } from "./replay.js";

export const SUIT_FROM_INDEX = SUITS;  // [hearts, diamonds, clubs, spades]

export function createEmptyRound() {
  return {
    title: "Live spectator",
    config: {
      numPlayers: 0,
      startingCash: 0,
      potSize: 0,
      roundLengthMs: 0,
      tickMs: 100,
      seed: 0
    },
    goalSuit: null,
    deckConfig: null,
    players: [],
    initialHands: [],
    events: []
  };
}

export function applyRoundStart(round, message) {
  const cfg = message.config ?? {};
  round.title = "Live spectator";
  round.config = {
    numPlayers: cfg.num_players ?? 0,
    startingCash: cfg.starting_cash ?? 0,
    potSize: cfg.pot_size ?? 0,
    roundLengthMs: cfg.round_length_ms ?? 0,
    tickMs: cfg.tick_ms ?? 100,
    seed: cfg.seed ?? 0
  };
  round.goalSuit = message.goal_suit ?? null;
  round.deckConfig = message.deck_config ?? null;
  round.players = (message.agents ?? []).map((agent) => ({
    id: agent.slot,
    name: agent.name,
    kind: deriveKindFromName(agent.name)
  }));
  round.initialHands = [];
  round.events = [];
  return round;
}

export function appendEvents(round, events) {
  for (const event of events) {
    round.events.push(event);
  }
  return round;
}

export function latestEventTime(round) {
  if (!round.events.length) return 0;
  let max = 0;
  for (const event of round.events) {
    const t = event.time_ms ?? event.timeMs ?? 0;
    if (t > max) max = t;
  }
  return max;
}

function deriveKindFromName(name) {
  if (!name) return "?";
  const colon = name.indexOf(":");
  return colon === -1 ? name : name.substring(0, colon);
}

const noop = () => {};

export function createSpectatorClient(url, callbacks = {}) {
  const handlers = {
    onHello: callbacks.onHello ?? noop,
    onRoundConfigured: callbacks.onRoundConfigured ?? noop,
    onRoundStart: callbacks.onRoundStart ?? noop,
    onEvents: callbacks.onEvents ?? noop,
    onRoundEnd: callbacks.onRoundEnd ?? noop,
    onError: callbacks.onError ?? noop,
    onStatus: callbacks.onStatus ?? noop
  };

  const round = createEmptyRound();
  let socket = null;

  function connect() {
    if (socket && (socket.readyState === 0 || socket.readyState === 1)) {
      // Already connecting or open — tear it down so we can retry cleanly.
      try { socket.close(); } catch (_err) { /* ignore */ }
    }
    handlers.onStatus("connecting");
    const WS = typeof WebSocket !== "undefined" ? WebSocket : globalThis.WebSocket;
    if (!WS) {
      handlers.onError(new Error("WebSocket is not available in this environment"));
      return;
    }
    socket = new WS(url);
    socket.addEventListener("open", () => handlers.onStatus("open"));
    socket.addEventListener("close", () => handlers.onStatus("closed"));
    socket.addEventListener("error", (err) => handlers.onError(err));
    socket.addEventListener("message", (event) => handleMessage(event.data));
  }

  function handleMessage(rawData) {
    let payload;
    try {
      payload = JSON.parse(rawData);
    } catch (err) {
      handlers.onError(err);
      return;
    }
    switch (payload.type) {
      case "spectator_hello":
        handlers.onHello(payload, round);
        break;
      case "round_configured":
        handlers.onRoundConfigured(payload, round);
        break;
      case "round_start":
        applyRoundStart(round, payload);
        handlers.onRoundStart(payload, round);
        break;
      case "events":
        appendEvents(round, payload.events ?? []);
        handlers.onEvents(payload, round);
        break;
      case "round_end":
        handlers.onRoundEnd(payload, round);
        break;
      case "error":
        handlers.onError(new Error(payload.reason ?? "server error"));
        break;
      default:
        handlers.onError(new Error("unknown message type: " + payload.type));
    }
  }

  function send(message) {
    if (!socket || socket.readyState !== 1) {
      handlers.onError(new Error("websocket not open"));
      return;
    }
    socket.send(JSON.stringify(message));
  }

  function configureRound(spec) {
    send({ type: "configure_round", agents: spec.agents, config: spec.config });
  }

  function startRound() {
    send({ type: "start_round" });
  }

  function close() {
    if (socket) socket.close();
  }

  return { connect, configureRound, startRound, close, round, handleMessage };
}
