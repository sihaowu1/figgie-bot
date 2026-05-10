# Figgie Visualization

A live spectator UI for the Figgie simulator. Connects to the C++ server's
`/spectator` WebSocket endpoint, lets you fill agent slots from the
browser, then watches a server-driven round in real time with full
visibility (every agent's hand and the goal suit).

The bottom playback bar lets you scrub, step, pause, and jump back to live
within the buffered round.

## Run

1. Start the spectator server (from `simulation/`):

   ```sh
   ./build/figgie_sim --spectator --num-players 5 --round-ms 30000 --tick-ms 100
   ```

   The server listens on `ws://0.0.0.0:9001/spectator`. Override with
   `--host` and `--port`. You can also seed default agent assignments with
   `--agent SLOT=KIND` (kinds: `chaos`, `sell`, `naive`); the UI can pick
   different ones at start time.

2. In `simulation/visualization`, serve the static UI:

   ```sh
   npm run serve
   ```

3. Open `http://localhost:4173`. The lobby lets you choose agents per slot
   (5 by default) and tweak round length / tick / seed before pressing
   **Start round**.

## Test

```sh
npm test
```

Covers the replay reducer, discrete-timeline stepping, tick snapping,
trade reconstruction, and the spectator WebSocket frame handling.

## Structure

- `index.html` mounts the UI.
- `src/wsClient.js` wraps the spectator WebSocket and buffers events into
  a `round` object replay.js can consume.
- `src/replay.js` is the pure replay reducer (order books, hands, cash,
  trades, event tape) at any time.
- `src/app.js` renders the lobby and live screens, wires playback
  controls, and connects to the server.
- `src/styles.css` is the trading-screen layout (lobby + live + playback).
- `src/sampleRound.js` is retained as a fixture for unit tests.

## Wire protocol (spectator)

Server → client:

- `spectator_hello`: `{available_agents, default_config}`
- `round_configured`: ack of `configure_round`
- `round_start`: `{goal_suit, deck_config, agents:[{slot,name}], config}`
- `events`: `{t, events:[Event…]}` — strict superset of the engine's
  event_log, including all `PrivateHandDealt`.
- `round_end`: `{result: RoundResult}`

Client → server:

- `configure_round`: `{agents:[{slot,kind}], config}`
- `start_round`

Event field names are snake_case (`time_ms`, `player_id`, `dealt_hand`).
The replay reducer also accepts the camelCase variants used by the
test fixture.
