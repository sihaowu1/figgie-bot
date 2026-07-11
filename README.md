# Figgie Bot

A from-scratch simulator and Bayesian bot for [Jane Street's Figgie](https://www.figgie.com/). Implemented as a discrete-event open-outcry exchange in C++ with a live browser UI.

## Repository structure

```
figgie-bot/
├── simulation/          The exchange itself
│   ├── src/             Engine, order book, server, tournament runner
│   ├── src/agents/      Reference bots: ChaosBot, SellBot, NaiveBot
│   ├── include/figgie/  Public headers
│   ├── tests/           GoogleTest suites (engine, book, settlement, wire format, ...)
│   ├── benchmarks/      Order-book and WebSocket round-trip benchmarks
│   └── visualization/   Browser spectator UI (static JS)
└── bot/                 The Bayesian inference bot (BayesBot)
    ├── src/             Belief tracking and trading logic
    ├── tests/           Posterior-correctness test
    └── benchmarks/      1000-game benchmark against the reference bots
```

## Getting started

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

Detailed CLI flags, the full WebSocket protocol, and a code tour live in [`simulation/GUIDE.md`](simulation/GUIDE.md).

## Architecture

The simulator is split into a small number of pieces with one clear owner of the truth:

```
┌────────────┐   commands     ┌──────────────────────┐   events    ┌──────────────┐
│  Agents /  │ ────────────▶ │  GameServer + Engine │ ──────────▶ │  Spectators  │
│  Bots (WS) │ ◀──── views ─ │  (authoritative)     │             │  (browser)   │
└────────────┘                └──────────────────────┘             └──────────────┘
                                       │
                                       ▼
                              per-suit OrderBook
```

**The engine owns the game.** `Engine` is the only code that mutates game state. It takes one `Command` at a time (place bid, place offer, accept, cancel), checks every rule — do you own the card, can you afford the price, is the quote still live, are you trading with yourself — and either applies it and emits `Event`s, or rejects it. Bots never touch state directly.

**Time is simulated.** `GameServer` runs on a fake millisecond clock and processes commands strictly in `(timestamp, sequence number)` order. Nothing depends on wall-clock time or thread scheduling, so the same seed produces the exact same event log every run, and a 100-round tournament finishes in well under a second. This also makes bugs replayable: any interesting round can be re-run bit-for-bit from its seed.

**Bots see only what a real player would.** Each agent receives a `PlayerView`: its own hand and cash, the live quotes, the trade history, and the clock. The hidden deck and other players' hands are never in the view, so a bot can't cheat even by accident. Spectator connections get the full stream (including deals) for the browser UI.

**One order book per suit.** Each suit keeps two doubly-linked lists — bids and offers — sorted best-first by price, then by arrival time. Because the engine processes commands in time order, a new quote is always the newest at its price, so insertion is a constant-time splice at the tail of its price level (a small `price → tail` index finds the spot). A `QuoteId → node` map makes lookup and cancellation constant time too, and nodes are recycled through a free list instead of being reallocated after each trade. The earlier design re-sorted an array on every insert; the linked-list version produces byte-identical ordering while doing constant work on the common path.

**Two WebSocket endpoints, one binary.** `/figgie` serves bot clients in lockstep (the server ticks, each bot answers with at most one command), and `/spectator` serves read-only viewers. The browser UI connects as a spectator, buffers the event stream, and lets you scrub back and forth through the round.

## The Bayesian inference bot

`BayesBot` (in `bot/`) plays by maintaining a probability for each way the deck could be, updating it on everything it observes, and trading when the market's price disagrees with its own valuation.

**The setup.** A Figgie deck has 40 cards: one suit has 12, one has 8, and two have 10. The goal suit is the same-color partner of the 12-card suit, and it's what makes cards valuable — at the end of the round each goal-suit card pays $10, and whoever holds the most of them wins the rest of the pot. There are exactly 12 possible deck arrangements, so the bot's whole belief state is 12 numbers: the probability of each arrangement.

**Evidence from its own hand.** The probability of being dealt hand $h$ from a deck with suit counts $N$ is proportional to $\prod_s \binom{N_s}{h_s}$ — the number of ways to pick your cards of each suit out of that deck. If you were dealt 7 spades, decks with 12 spades are far more likely than decks with 8. This alone already gives a useful estimate, and it's all the simulation's `NaiveBot` uses.

**Evidence from prices.** Other players also know their own hands, so their behavior leaks information. When someone bids high on a suit, decks where that suit is the goal become a bit more likely; when someone offers a suit cheaply, they become less likely. Each observation moves the log-probability of the matching decks by `strength × (price − anchor) / scale`, clipped so that no single quote, and no pile of quotes, can overwhelm the hand evidence. The updates are deliberately one-sided where the action is voluntary: a low bid is not evidence *against* a suit (bidding at all shows interest), and trades are read from the side that placed the resting quote — someone paying up through an offer signals buying conviction, someone dumping into a bid signals selling conviction.

**Evidence from card counting.** If a player sells three spades, they must have been dealt at least three (minus any they bought — the bot tracks both). These per-player lower bounds rule out deals: under each of the 12 deck arrangements, the bot computes the fraction of possible deals consistent with every bound, using a dynamic program that splits each suit's unseen cards across opponents. An arrangement in which the observed selling is nearly impossible gets its probability cut accordingly.

**Putting it together.** The three evidence sources are kept as separate log-weight vectors and summed, so each can be recomputed or clipped independently, then normalized into a final probability for each arrangement. Summing over the arrangements that share a goal suit gives $P(\text{suit } s \text{ is the goal})$.

**From probabilities to prices.** The base value of a card is its expected payout, $10 \cdot P(s \text{ is goal})$. On top of that the bot values the majority bonus: it estimates how many goal cards its strongest opponent holds (from the card-counting bounds), models its chance of winning the majority as a smooth step function of its own holding, and adds `pot × P(goal) × (win chance with one more card − win chance now)` to the buy value. Concentrating a suit is worth more than the per-card payout suggests — and the same term (run in reverse) makes it reluctant to sell its last few cards of a likely goal suit.

**Trading.** Each tick the bot takes the best available deal first: buy from any offer priced below its buy value minus a required edge, or sell to any bid above its sell value plus the edge. If nothing is mispriced, it occasionally places its own quotes — a bid just under its value for the most-likely goal suit, an offer just above its value for the owned suit least likely to be the goal — skipping sides where it already has an equal-or-better quote working.

## The reference bots

The simulation ships three simpler agents that serve as opponents and baselines:

- **NaiveBot** — the hand-only Bayesian. Computes the same $\prod_s \binom{N_s}{h_s}$ probabilities from its dealt hand, values cards at $10 \cdot P(\text{goal})$, and trades with a fixed edge. It never updates on market activity, so it's exactly the baseline BayesBot has to beat.
- **SellBot** — a pure seller. Keeps an ask price per suit, raises it after each sale, and slowly lowers it when nothing sells. It never buys; it exists to keep offers flowing.
- **ChaosBot** — random noise. Each tick it lists every legal action (bid, offer, accept, cancel), picks one uniformly, and picks random prices. Useful for stress-testing the engine and as a floor for performance.

## Roadmap

- RL-trained agent with self-play against the reference bots.
- Automated tuning of BayesBot's evidence weights.
- Hook the bot to the real Figgie game via a browser extension. 