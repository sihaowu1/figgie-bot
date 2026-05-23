# Figgie Bot

A from-scratch simulator and Bayesian bot for [Jane Street's Figgie](https://www.figgie.com/). Implemented as a discrete-event open-outcry exchange in C++ with a live browser UI. 

## Under the hood

- **Authoritative exchange engine.** A C++20 server owns the game state and a per-suit order book with strict price-time priority and deterministic sequence-number tie-breaks. Clients submit timestamped commands and receive a filtered `PlayerView` — they never see hidden state.
- **Deterministic, reproducible runs.** Fake-time discrete-event clock in milliseconds. Same seed → identical event log, every time. Tournaments of 100+ rounds finish in well under a second.
- **Lockstep WebSocket protocol.** Two endpoints from one binary: `/figgie` for per-player bot clients (lockstep tick model), `/spectator` for read-only viewers that see the full event stream including private hand deals.
- **Live browser visualization.** A static JS spectator UI drives the server, scrubs through buffered events, and renders every hand, the goal suit, all four books, the trade strip, and the event tape in real time.
- **Three reference agents.** `ChaosBot` (random-legal baseline), `SellBot` (inventory-driven offers), and `NaiveBot` — a Bayesian agent that posteriors over the 12 valid deck configurations using the multivariate-hypergeometric likelihood of its own hand, then trades against `fair = 10 · P(suit is goal)` with a configurable edge.
- **Tested.** 12 GoogleTest suites covering the engine, order book, settlement, trades, quotes, timing, JSON wire format, and a WebSocket smoke test; focused JS tests for the spectator client.

## Architecture

```
┌────────────┐   commands     ┌──────────────────────┐   events    ┌──────────────┐
│  Agents /  │ ────────────▶ │  GameServer + Engine │ ──────────▶ │  Spectators  │
│  Bots (WS) │ ◀──── views ─ │  (authoritative)     │             │  (browser)   │
└────────────┘                └──────────────────────┘             └──────────────┘
                                       │
                                       ▼
                              per-suit OrderBook
                              (price-time priority)
```

- `Engine` validates and applies one `Command` at a time, enforcing ownership, cash, suit, price, self-trade, and lifecycle invariants.
- `GameServer` owns the discrete-event command queue and the round lifecycle (start → run → settle).
- `PlayerView` is the safe public/private projection handed to each agent. Bots never see the hidden deck or other players' hands.
- `run_round` drives all agents on a tick clock and feeds each one the events emitted since its last poll.

## Quick start

```bash
# Build (C++20, CMake)
cd simulation && mkdir build && cd build && cmake .. && cmake --build .

# Run a 100-round bot tournament
./figgie_sim --rounds 100 --seed 42

# Launch the spectator server + browser UI
./figgie_sim --spectator --num-players 5 --round-ms 30000
cd ../visualization && npm run serve   # open http://localhost:4173

# Tests
ctest --output-on-failure
```

Detailed CLI flags, the full WebSocket protocol, and a code-tour live in [`simulation/GUIDE.md`](simulation/GUIDE.md).

## Roadmap

- RL-trained agent with self-play against the reference bots.
- Bot with bayesian optimization