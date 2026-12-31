# Figgie Bot

A from-scratch simulator, Bayesian bot and reinforcement-learning bot for [Jane Street's Figgie](https://www.figgie.com/). Implemented as a discrete-event open-outcry exchange in C++ with a live browser UI.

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
└── bot/                 The two strong bots: BayesBot and RlBot
    ├── src/             BayesBot (bayes_bot.cpp), RlBot (rl_bot.cpp)
    ├── src/rl/          Network, features, PPO learner, trained weights
    ├── tools/           train_rl, the self-contained C++ trainer
    ├── tests/           Posterior, gradient, legality and strength tests
    └── benchmarks/      Benchmarks against the reference bots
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

# One round with the trained RL bot in seat 0
./figgie_sim --bots-demo --agent 0=rl --agent 1=bayes --agent 2=naive --agent 3=sell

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

## The reinforcement-learning bot

`RlBot` (`--agent N=rl`) keeps BayesBot's beliefs but replaces its hand-written trading rules with a small neural network trained by PPO. Everything, training included, is plain C++ with no ML dependency, and the trained weights are compiled into the binary.

**What it sees.** For each suit: its cards, BayesBot's goal probability and card values, the best quotes on each side, how many cards opponents provably hold, and what they have been bidding, offering and paying. Plus its cash, the time left and how active the table is. All of it comes from `PlayerView`.

**What it can do.** Wait, or in any suit: take the best offer, hit the best bid, cancel its own quote, or quote at one of 16 prices from \$1 to \$30. Illegal actions are masked out, so the engine never rejects its commands.

**One network, four suits.** The same network (about 26,000 weights) scores each suit from that suit's features, its same-color partner's, and a symmetric mix of the other two. Renaming the suits therefore cannot change its play, and it never has to learn the same thing four times.

**How it learns.** Two training-only tricks make the signal clean enough to learn in minutes. The reward for each decision is the change in what the bot would be paid if the round settled right then; these add up to final profit minus a constant, so they speed up learning without changing the goal. And the critic, which only grades decisions, is shown the true goal suit and every hand. The playing network never is: a test checks that before any trading its goal prediction is no better than exact Bayes on its own hand.

**Training.** 6.9M decisions over 85,000 rounds, 22 minutes on a laptop CPU (Core Ultra 7 155U). Opponents were a random mix of all the bots here, current self-play and older snapshots of itself.

### Results

Average profit per round and win rate over 5,000 rounds per lineup, on seeds never used in training or checkpoint selection. Each bot plays the same seat in the same rounds. The pot is \$200, so an average player makes \$50 at a 4-player table and \$40 at a 5-player one. A win is finishing the round with the highest profit at the table, with ties split, so an average player wins 25% of rounds with 4 players and 20% with 5.

| Opponents | BayesBot profit | RlBot profit | Gain (95% CI) | BayesBot win rate | RlBot win rate |
|---|---|---|---|---|---|
| 3 naive | 84.0 | 118.9 | +34.9 ± 1.6 | 75.6% | 91.8% |
| 2 naive, 1 sell | 90.6 | 112.0 | +21.4 ± 1.5 | 77.8% | 89.1% |
| 3 sell | 92.4 | 118.4 | +26.0 ± 1.1 | 75.1% | 95.7% |
| 3 bayes | 50.0 | 86.3 | +36.4 ± 1.4 | 23.8% | 43.5% |
| 2 bayes, 1 rl | 39.4 | 77.5 | +38.0 ± 1.4 | 20.1% | 37.8% |
| 3 rl | 7.9 | 50.6 | +42.8 ± 1.4 | 9.6% | 26.0% |
| bayes, naive, sell (30 s rounds) | 52.8 | 101.8 | +49.0 ± 2.8 | 38.9% | 70.7% |
| *naive, sell, chaos* | 90.9 | 204.2 | +113.3 ± 2.2 | 71.1% | 92.7% |
| *3 chaos* | 106.8 | 390.2 | +283.3 ± 2.5 | 60.0% | 99.9% |
| *bayes, naive, chaos (random latency)* | 66.1 | 189.5 | +123.4 ± 2.1 | 41.3% | 81.9% |
| *bayes, naive, sell, chaos (5 players)* | 53.9 | 171.9 | +118.0 ± 2.1 | 40.6% | 79.8% |

Read the *ChaosBot* rows with care. ChaosBot accepts any offer it can afford, and RlBot found that out: it sells ChaosBot cards for \$25-30. That is legal but says little about trading skill; the other rows are the fair comparison.

RlBot has only ever played the bots in this repo, so these results say nothing about how it would do against people.

### Retraining

```bash
# From the build directory. Writes last.ckpt (resumable) and best.ckpt.
./bot_build/train_rl --out ../../bot/runs/my-run --iters 170 --rounds 500 --lr 1e-3 --threads 5

# Compile a checkpoint into the bot, then rebuild and compare it with BayesBot
./bot_build/train_rl --export ../../bot/runs/my-run/best.ckpt --to ../../bot/src/rl/rl_weights.inc
cmake --build . && ./bot_build/rl_benchmark --rounds 5000
```

Changing the feature or action layout, or `--hidden`, requires retraining.

## The reference bots

The simulation ships three simpler agents that serve as opponents and baselines:

- **NaiveBot** — the hand-only Bayesian. Computes the same $\prod_s \binom{N_s}{h_s}$ probabilities from its dealt hand, values cards at $10 \cdot P(\text{goal})$, and trades with a fixed edge. It never updates on market activity, so it's exactly the baseline BayesBot has to beat.
- **SellBot** — a pure seller. Keeps an ask price per suit, raises it after each sale, and slowly lowers it when nothing sells. It never buys; it exists to keep offers flowing.
- **ChaosBot** — random noise. Each tick it lists every legal action (bid, offer, accept, cancel), picks one uniformly, and picks random prices. Useful for stress-testing the engine and as a floor for performance.

## Roadmap

- Give ChaosBot a price limit when it accepts quotes, then retrain RlBot without that exploit.
- Automated tuning of BayesBot's evidence weights.
- Hook the bot to the real Figgie game via a browser extension. 