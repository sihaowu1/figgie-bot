# Figgie Sim

A self-contained, deterministic, single-threaded C++20 simulator for Jane
Street's Figgie. The simulator models the game as an authoritative
exchange-style server: clients submit timestamped commands, the server owns
the true game state, validates and executes legal commands, maintains a
per-suit order book, and emits a public/private event stream. The clock is
fake discrete-event time in milliseconds, so simulations are reproducible
and fast.

## How to build

```
mkdir build
cd build
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64
cmake ..
cmake --build .
```

## How to run tests

```
ctest --output-on-failure
```

## How to run the simulator

```
./figgie_sim --rounds 100 --seed 42 --round-ms 30000
./figgie_sim --scripted-demo --seed 42 --round-ms 30000
./figgie_sim --bots-demo --seed 42 --round-ms 5000
./figgie_sim --bots-demo --num-players 5 --agent 0=chaos --agent 1=sell --agent 2=naive --agent 3=chaos --agent 4=sell
./figgie_sim --serve --port 9001 --num-players 4 --round-ms 30000 --tick-ms 100
./figgie_sim --spectator --port 9001 --num-players 5 --round-ms 30000 --tick-ms 100
```

`--serve` runs one lockstep WebSocket round at `/figgie?player=N`. Start
one client per player and send `{"type":"ready"}` from each connection to
begin the round. For a quick manual smoke test, install Python's
`websockets` package and run four clients:

```
python clients/example_client.py --player 0
python clients/example_client.py --player 1
python clients/example_client.py --player 2
python clients/example_client.py --player 3
```

`--spectator` runs the bot-driven WebSocket server at `/spectator`. Bots
play each other inside the server; connected clients are read-only
viewers that pick which agent fills each slot. The listen socket stays
open between rounds, so a client can configure a fresh round after one
ends without reconnecting. The browser visualization (below) is the
primary client.

## How to run the visualization

The visualization is a live spectator UI that drives `--spectator` and
shows every agent's hand and the goal suit (test viewer — full
visibility).

1. Start the spectator server from `simulation/`:
  ```
   ./build/figgie_sim --spectator --num-players 5 --round-ms 30000 --tick-ms 100
  ```
   Optional `--agent SLOT=KIND` flags pre-fill the lobby's defaults; the
   UI can still override them.
2. Serve the static UI from `simulation/visualization/`:
  ```
   cd visualization
   npm run serve
  ```
3. Open `http://localhost:4173`. The lobby has 5 slots (configurable),
  each with a dropdown for `chaos`, `sell`, or `naive`, plus seed /
   round-length / tick inputs. Click **Start round** and the live screen
   shows every agent's hand, the goal suit, the four order books, the
   trade strip, the event tape, and a bottom playback bar that scrubs
   through buffered events. **Jump to live** re-engages auto-follow as
   new ticks arrive. Click **New round** to return to the lobby and
   start another round on the same connection.

Run the visualization's focused tests with:

```
npm test
```

## CLI flags

- `--rounds N`   number of rounds in the tournament (default 100)
- `--seed N`   RNG seed (default 42)
- `--round-ms N`   round length in milliseconds (default 30000)
- `--num-players N`   players per round (default 4)
- `--scripted-demo`   run one deterministic demo round and print the event log
- `--bots-demo`   run one round driven by internal agents
- `--serve`   run one lockstep WebSocket round server (`/figgie`)
- `--spectator`   run the bot-driven spectator server (`/spectator`)
- `--host HOST`   bind host for `--serve` / `--spectator` (default `0.0.0.0`)
- `--port N`   bind port for `--serve` / `--spectator` (default 9001)
- `--tick-ms N`   agent poll interval (default 100)
- `--agent SLOT=KIND`   assign agent KIND (`chaos`, `sell`, `naive`, `bayes`, `rl`)
to player SLOT; repeatable. Applies to `--bots-demo` and to the
default config exposed by `--spectator`. Unset slots fill from a
default lineup (chaos, naive, sell, chaos, sell, …).
- `--verbose`   print every event in the demo log

## WebSocket protocol

There are two endpoints, exposed by the same binary in different modes.

### `/figgie` (lockstep player endpoint, `--serve`)

The lockstep transport preserves the simulator's per-player model. The
server owns the authoritative `GameState`, sends each connected agent a
filtered `PlayerView` on a fixed fake-time tick, waits until all active
players reply or the tick deadline expires, then schedules the returned
commands in `player_id` order. Missing or late commands are no-ops.

Server messages:

- `hello`: `{ "type": "hello", "player_id": 0, "public_config": {...} }`
- `round_start`: `{ "type": "round_start", "player_id": 0, "your_hand": [..], "num_players": 4 }`
- `tick`: `{ "type": "tick", "t": 100, "view": {...}, "recent_events": [...] }`
- `round_end`: `{ "type": "round_end", "result": {...} }`
- `error`: `{ "type": "error", "reason": "..." }`

Client messages:

- `ready`: `{ "type": "ready" }`
- `command`: `{ "type": "command", "t": 100, "command": null }`
- `command`: `{ "type": "command", "t": 100, "command": { "type": "PlaceBid", "suit": "hearts", "price": 5 } }`

Command types are `PlaceBid`, `PlaceOffer`, `AcceptBid`, `AcceptOffer`,
`CancelQuote`, and `Wait`. `PlaceBid`/`PlaceOffer` use `suit` and `price`;
`AcceptBid`/`AcceptOffer`/`CancelQuote` use `quote_id`.

### `/spectator` (bot-driven test viewer, `--spectator`)

The spectator transport runs all bots inside the server and broadcasts a
strict superset of the engine's `event_log` (every event, including each
player's `PrivateHandDealt`) to read-only viewers. There is no player
slot — clients configure which agent kind fills each slot, then watch.

Server messages:

- `spectator_hello`: `{ "type": "spectator_hello", "available_agents": ["chaos", "sell", "naive", "bayes", "rl"], "default_config": { "num_players": 5, "round_length_ms": 30000, "tick_ms": 100, "seed": 42, "starting_cash": 350, "pot_size": 200 } }`
- `round_configured`: `{ "type": "round_configured" }` (ack)
- `round_start`: `{ "type": "round_start", "goal_suit": "spades", "deck_config": {"counts":[12,10,10,8]}, "agents": [{"slot":0,"name":"chaos:0"},...], "config": {...} }`
- `events`: `{ "type": "events", "t": 100, "events": [Event, ...] }` — only events newer than this socket's cursor; includes private events (full visibility).
- `round_end`: `{ "type": "round_end", "result": {...} }` — full `RoundResult` (final cash, profit, inventory, deck config, goal suit, trade history, event log).
- `error`: `{ "type": "error", "reason": "..." }`

Client messages:

- `configure_round`: `{ "type": "configure_round", "agents": [{"slot":0,"kind":"chaos"}, ...], "config": { "num_players": 5, "round_length_ms": 30000, "tick_ms": 100, "seed": 42 } }`
- `start_round`: `{ "type": "start_round" }`

After `round_end`, the connection stays open. A new `configure_round` +
`start_round` pair starts a fresh round on the same socket. Late joiners
that connect mid-round receive a `round_start` snapshot followed by a
single `events` frame replaying everything emitted so far.

## How to interact with the code

- `Engine` (`include/figgie/engine.hpp`, `src/engine.cpp`) applies a single
`Command` to a `GameState` and returns the emitted `Event`s. It validates
ownership, cash, suit, price, self-trade, and round-state preconditions.
- `GameServer` (`include/figgie/server.hpp`, `src/server.cpp`) owns the
authoritative `GameState`, the discrete-event command queue, and the
round lifecycle (start, run, settle).
- `OrderBook` (`include/figgie/order_book.hpp`, `src/order_book.cpp`)
stores per-suit bid and offer books with strict price-time priority and
deterministic sequence-number tie-breaking. Crossing quotes do not
auto-match — Figgie trades happen by accepting a specific quote.
- `PlayerView` (`include/figgie/player_view.hpp`) is the safe public/private
projection of the state for clients. Agents only ever see a `PlayerView` —
never the hidden `GameState`, the deck configuration, or other players'
hands.
- `Agent` (`include/figgie/agent.hpp`) is the abstract interface. Three
concrete strategies live under `include/figgie/agents/`:
  - `ChaosBot` — randomized agent that picks a legal action uniformly each
  tick (place/accept/cancel/wait); deterministic given its seed.
  - `NaiveBot` — Bayesian inference over the 12 valid deck configs, weighted
  by the multivariate-hypergeometric likelihood of its own hand. Trades
  against `fair = 10 * P(suit is goal)` with a configurable edge.
  - `SellBot` — sells its own inventory, raising the per-suit ask after a
  fill and lowering it after a quiet period.

Two stronger agents live in `../bot`: `BayesBot` (`bayes`) and `RlBot`
(`rl`). See the top-level `README.md`.
- `make_agent(kind, slot, seed_mix)` (`include/figgie/agent_factory.hpp`)
is the name-keyed factory shared by `--bots-demo`, `--spectator`, and
the visualization's lobby.
- `run_round(config, agents, tick_ms)` (in `round_runner.cpp`) drives all
agents on a tick clock and feeds each one a `PlayerView` plus the public
events emitted since the last poll.

## Roadmap

`--serve` (lockstep player) still runs one round per process. The
spectator path (`--spectator`) supports multiple sequential rounds on a
single connection. Future work can add authentication, TLS, real-time
mode, and a server-side replay of saved rounds.