import {
  SUITS,
  SUIT_LABELS,
  SUIT_SHORT_LABELS,
  buildTimeline,
  computeStateAt,
  describeEvent,
  formatTime,
  nextTimelineTime,
  snapToNearestTick,
  stepByTick
} from "./replay.js";
import {
  createSpectatorClient,
  createEmptyRound,
  latestEventTime
} from "./wsClient.js";

const DEFAULT_URL = `ws://${location.hostname || "127.0.0.1"}:9001/spectator`;
const DEFAULT_NUM_SLOTS = 5;

const app = document.querySelector("#app");

const ui = {
  url: DEFAULT_URL,
  status: "disconnected",
  screen: "lobby",                    // "lobby" | "live"
  availableAgents: ["chaos", "sell", "naive"],
  defaultConfig: {
    num_players: DEFAULT_NUM_SLOTS,
    starting_cash: 350,
    pot_size: 200,
    round_length_ms: 30000,
    seed: 42,
    tick_ms: 100
  },
  slotKinds: Array.from({ length: DEFAULT_NUM_SLOTS }, (_, i) =>
    ["chaos", "sell", "naive", "chaos", "sell"][i] ?? "chaos"
  ),
  numSlots: DEFAULT_NUM_SLOTS,
  seedInput: 42,
  roundLengthInput: 30000,
  tickMsInput: 100,
  timeMs: 0,
  followLive: true,
  playing: false,
  speedMs: 250,
  roundResult: null,
  errorMessage: null
};

let round = createEmptyRound();
let playbackTimer = null;

const client = createSpectatorClient(DEFAULT_URL, {
  onHello: (msg) => {
    ui.availableAgents = msg.available_agents?.length ? msg.available_agents : ui.availableAgents;
    ui.defaultConfig = { ...ui.defaultConfig, ...(msg.default_config ?? {}) };
    if (ui.defaultConfig.num_players && ui.defaultConfig.num_players !== ui.numSlots) {
      ui.numSlots = ui.defaultConfig.num_players;
      ui.slotKinds = Array.from({ length: ui.numSlots }, (_, i) =>
        ui.slotKinds[i] ?? ui.availableAgents[i % ui.availableAgents.length]
      );
    }
    ui.seedInput = ui.defaultConfig.seed ?? ui.seedInput;
    ui.roundLengthInput = ui.defaultConfig.round_length_ms ?? ui.roundLengthInput;
    ui.tickMsInput = ui.defaultConfig.tick_ms ?? ui.tickMsInput;
    render();
  },
  onRoundConfigured: () => {
    client.startRound();
  },
  onRoundStart: (_msg, updatedRound) => {
    round = updatedRound;
    ui.screen = "live";
    ui.timeMs = 0;
    ui.followLive = true;
    ui.playing = true;
    ui.roundResult = null;
    ui.errorMessage = null;
    updatePlayback();
    render();
  },
  onEvents: (_msg, updatedRound) => {
    round = updatedRound;
    if (ui.followLive) {
      ui.timeMs = latestEventTime(round);
    }
    render();
  },
  onRoundEnd: (msg) => {
    ui.roundResult = msg.result ?? null;
    ui.playing = false;
    updatePlayback();
    render();
  },
  onError: (err) => {
    ui.errorMessage = formatError(err);
    render();
  },
  onStatus: (status) => {
    ui.status = status;
    render();
  }
});

client.connect();

render();

function render() {
  app.innerHTML = ui.screen === "lobby" ? renderLobby() : renderLive();
  bindEvents();
}

// ---------------------------------------------------------------------------
// Lobby
// ---------------------------------------------------------------------------

function renderLobby() {
  const slotRows = ui.slotKinds.map((kind, idx) => `
    <div class="slot-row">
      <span class="slot-id">Slot ${idx}</span>
      <select data-slot="${idx}" class="slot-kind">
        ${ui.availableAgents.map((option) => `
          <option value="${option}" ${option === kind ? "selected" : ""}>${option}</option>
        `).join("")}
      </select>
      <span class="slot-name-preview">${previewAgentName(kind, idx)}</span>
    </div>
  `).join("");

  const isOpen = ui.status === "open";
  const startHint = isOpen
    ? ""
    : `<p class="muted">Waiting for the spectator server. Start it with
       <code>figgie_sim --spectator --port 9001 --num-players ${ui.numSlots}</code>
       and then click <strong>Reconnect</strong>.</p>`;

  return `
    <header class="topbar">
      <div>
        <p class="eyebrow">Figgie spectator</p>
        <h1>Test viewer</h1>
      </div>
      <div class="round-meta">
        <span>WS ${escapeHtml(ui.url)}</span>
        <span class="status ${isOpen ? "ok" : "warn"}">Status: ${ui.status}</span>
        <button type="button" id="reconnect" class="ghost">Reconnect</button>
      </div>
    </header>

    <main class="lobby-layout">
      <section class="panel lobby-config">
        <h2>Round configuration</h2>
        ${ui.errorMessage ? `<p class="error">${escapeHtml(ui.errorMessage)}</p>` : ""}
        ${startHint}
        <div class="config-grid">
          <label>Number of slots
            <input id="num-slots" type="number" min="2" max="8" value="${ui.numSlots}">
          </label>
          <label>Round length (ms)
            <input id="round-length" type="number" min="1000" step="1000" value="${ui.roundLengthInput}">
          </label>
          <label>Tick (ms)
            <input id="tick-ms" type="number" min="10" step="10" value="${ui.tickMsInput}">
          </label>
          <label>Seed
            <input id="seed-input" type="number" value="${ui.seedInput}">
          </label>
        </div>
        <div class="slot-list">
          <h3>Agents</h3>
          ${slotRows}
        </div>
        <div class="lobby-actions">
          <button type="button" id="start-round" class="primary" ${isOpen ? "" : "disabled"}>
            Start round
          </button>
        </div>
      </section>
    </main>
  `;
}

function previewAgentName(kind, idx) {
  return `${kind}:${idx}`;
}

// ---------------------------------------------------------------------------
// Live
// ---------------------------------------------------------------------------

function renderLive() {
  const tipMs = latestEventTime(round);
  const roundLengthMs = round.config.roundLengthMs || tipMs || 1;
  const state = computeStateAt(round, ui.timeMs);
  const goalSuit = round.goalSuit;
  const players = round.players ?? [];

  const playerCards = players.map((meta) => {
    const live = state.players.find((p) => p.id === meta.id);
    const cash = live?.cash ?? round.config.startingCash ?? 0;
    const profit = live?.profit ?? 0;
    const inventory = live?.inventory ?? emptyInventory();
    return `
      <article class="agent-card">
        <header>
          <strong>${escapeHtml(meta.name ?? `slot:${meta.id}`)}</strong>
          <span class="agent-kind">${escapeHtml(meta.kind ?? "?")}</span>
        </header>
        <div class="agent-cash">
          <span>Cash</span>
          <strong>$${cash}</strong>
          <small class="${profit >= 0 ? "positive" : "negative"}">
            ${profit >= 0 ? "+" : ""}${profit}
          </small>
        </div>
        <div class="agent-hand">
          ${SUITS.map((suit) => `
            <div class="hand-cell ${suit}">
              <span class="suit-letter">${SUIT_SHORT_LABELS[suit]}</span>
              <strong>${inventory[suit] ?? 0}</strong>
            </div>
          `).join("")}
        </div>
      </article>
    `;
  }).join("");

  const timeline = buildTimeline({
    config: { roundLengthMs, tickMs: round.config.tickMs },
    events: round.events
  });

  return `
    <header class="topbar">
      <div>
        <p class="eyebrow">Figgie spectator</p>
        <h1>${escapeHtml(round.title || "Live round")}</h1>
      </div>
      <div class="round-meta">
        <span class="goal-suit ${goalSuit ?? ""}">
          Goal suit: <strong>${goalSuit ? SUIT_LABELS[goalSuit] : "—"}</strong>
        </span>
        <span>${ui.roundResult ? "Round ended" : "Live"}</span>
        <span>Status: ${ui.status}</span>
        <button type="button" id="back-to-lobby" class="ghost">New round</button>
      </div>
    </header>

    <main class="live-layout">
      <section class="agents-grid">
        ${playerCards}
      </section>

      <section class="market-column">
        <div class="market-header">
          <div>
            <p class="eyebrow">Exchange</p>
            <h2>Order books</h2>
          </div>
          <div class="clock-card">
            <span>${formatTime(state.timeMs)}</span>
            <small>${formatTime(tipMs)} buffered</small>
          </div>
        </div>
        <div class="market-grid">
          ${SUITS.map((suit) => marketTemplate(suit, state.activeQuotes, goalSuit)).join("")}
        </div>
        <div class="trade-strip">
          <h3>Trades</h3>
          <div class="trade-list">
            ${state.trades.length === 0
              ? `<p class="muted">No trades yet.</p>`
              : state.trades.slice(-10).reverse().map(tradeTemplate).join("")}
          </div>
        </div>
      </section>

      <aside class="panel sidebar">
        <h2>Event tape</h2>
        <div class="event-tape">
          ${eventTapeTemplate(state.visibleEvents)}
        </div>
        ${ui.roundResult ? renderResultPanel(ui.roundResult) : ""}
      </aside>
    </main>

    <footer class="timeline-dock">
      <div class="timeline-row">
        <button type="button" id="play-toggle" class="primary">${ui.playing ? "Pause" : "Play"}</button>
        <button type="button" id="prev-event">Prev event</button>
        <button type="button" id="step-back">Step back</button>
        <button type="button" id="step-forward">Step forward</button>
        <button type="button" id="next-event">Next event</button>
        <button type="button" id="jump-live" class="${ui.followLive ? "active" : ""}">Jump to live</button>
        <div class="time-readout">
          <strong>${formatTime(state.timeMs)}</strong>
          <span>of ${formatTime(roundLengthMs)}</span>
        </div>
      </div>
      <div class="range-wrap">
        <input
          id="time-slider"
          type="range"
          min="0"
          max="${roundLengthMs}"
          step="${round.config.tickMs || 50}"
          value="${state.timeMs}"
          aria-label="Replay time"
        >
        <div class="range-markers">
          ${timeline.map((timeMs) => markerTemplate(timeMs, roundLengthMs)).join("")}
        </div>
      </div>
    </footer>
  `;
}

function emptyInventory() {
  return Object.fromEntries(SUITS.map((suit) => [suit, 0]));
}

function marketTemplate(suit, quotes, goalSuit) {
  const suitQuotes = quotes.filter((quote) => quote.suit === suit);
  const bids = suitQuotes.filter((quote) => quote.side === "bid");
  const offers = suitQuotes.filter((quote) => quote.side === "offer");
  const bestBid = bids[0];
  const bestOffer = offers[0];
  const isGoal = goalSuit === suit;

  return `
    <article class="market-card ${suit} ${isGoal ? "goal" : ""}">
      <div class="market-card-head">
        <span class="suit-badge">${SUIT_SHORT_LABELS[suit]}</span>
        <h3>${SUIT_LABELS[suit]}${isGoal ? " ★" : ""}</h3>
      </div>
      <div class="spread">
        <div>
          <span>Best bid</span>
          <strong>${bestBid ? `$${bestBid.price}` : "--"}</strong>
          <small>${bestBid ? `slot ${bestBid.playerId} #${bestBid.id}` : "empty"}</small>
        </div>
        <div>
          <span>Best offer</span>
          <strong>${bestOffer ? `$${bestOffer.price}` : "--"}</strong>
          <small>${bestOffer ? `slot ${bestOffer.playerId} #${bestOffer.id}` : "empty"}</small>
        </div>
      </div>
      <div class="book-depth">
        ${quoteStackTemplate("Bids", bids)}
        ${quoteStackTemplate("Offers", offers)}
      </div>
    </article>
  `;
}

function quoteStackTemplate(label, quotes) {
  return `
    <div>
      <span>${label}</span>
      <div class="quote-stack">
        ${quotes.length === 0 ? `<p class="muted">No quotes</p>` : quotes.map((quote) => `
          <p class="quote-row">
            <strong>$${quote.price}</strong>
            <span>slot ${quote.playerId}</span>
          </p>
        `).join("")}
      </div>
    </div>
  `;
}

function tradeTemplate(trade) {
  return `
    <article class="trade-pill">
      <strong>${SUIT_LABELS[trade.suit] ?? trade.suit}</strong>
      <span>$${trade.price}</span>
      <small>slot ${trade.buyer} ← slot ${trade.seller} @ ${formatTime(trade.timeMs)}</small>
    </article>
  `;
}

function eventTapeTemplate(events) {
  const visibleEvents = events.slice(-16).reverse();
  if (visibleEvents.length === 0) {
    return `<p class="muted">No events yet.</p>`;
  }
  return visibleEvents.map((event) => `
    <article class="event-row ${event.type}">
      <time>${formatTime(event.timeMs ?? event.time_ms ?? 0)}</time>
      <p>${describeWithNames(event)}</p>
    </article>
  `).join("");
}

function nameForSlot(id) {
  if (id == null) return "?";
  const meta = (round.players ?? []).find((p) => p.id === id);
  return meta?.name ?? `slot ${id}`;
}

function describeWithNames(event) {
  const baseline = describeEvent(event);
  return baseline
    .replace(/Player (\d+)/g, (_, idStr) => nameForSlot(Number(idStr)));
}

function renderResultPanel(result) {
  const cash = result.final_cash ?? [];
  const profit = result.profit ?? [];
  const inv = result.final_inventory ?? [];
  const players = round.players ?? [];

  const rows = players.map((meta) => {
    const idx = meta.id;
    return `
      <li>
        <strong>${escapeHtml(meta.name)}</strong>
        cash $${cash[idx] ?? "?"} (${(profit[idx] ?? 0) >= 0 ? "+" : ""}${profit[idx] ?? 0})
        <small>${SUITS.map((s, k) => `${SUIT_SHORT_LABELS[s]}:${(inv[idx]?.[k]) ?? 0}`).join(" ")}</small>
      </li>
    `;
  }).join("");

  return `
    <div class="result-panel">
      <h3>Final settlement</h3>
      <ul>${rows}</ul>
    </div>
  `;
}

function markerTemplate(timeMs, roundLengthMs) {
  const left = roundLengthMs === 0 ? 0 : (timeMs / roundLengthMs) * 100;
  return `<span style="left: ${left}%;" title="${formatTime(timeMs)}"></span>`;
}

function formatError(err) {
  if (!err) return "Unknown error";
  if (typeof err === "string") return err;
  if (err.message) return err.message;
  // Browser WebSocket error events have no useful properties — surface a
  // helpful message that points at the most likely cause.
  if (typeof Event !== "undefined" && err instanceof Event && err.type === "error") {
    return `Could not connect to ${ui.url}. Is the spectator server running? ` +
           `Start it with: figgie_sim --spectator --port 9001 --num-players ${ui.numSlots}`;
  }
  return String(err);
}

function escapeHtml(text) {
  return String(text)
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;")
    .replace(/'/g, "&#39;");
}

// ---------------------------------------------------------------------------
// Event binding
// ---------------------------------------------------------------------------

function bindEvents() {
  if (ui.screen === "lobby") {
    bindLobbyEvents();
  } else {
    bindLiveEvents();
  }
}

function bindLobbyEvents() {
  document.querySelector("#num-slots")?.addEventListener("change", (event) => {
    let n = Number(event.target.value);
    if (!Number.isFinite(n)) n = ui.numSlots;
    n = Math.max(2, Math.min(8, Math.round(n)));
    ui.numSlots = n;
    ui.slotKinds = Array.from({ length: n }, (_, i) =>
      ui.slotKinds[i] ?? ui.availableAgents[i % ui.availableAgents.length]
    );
    render();
  });
  document.querySelector("#round-length")?.addEventListener("change", (event) => {
    ui.roundLengthInput = Number(event.target.value) || ui.roundLengthInput;
  });
  document.querySelector("#tick-ms")?.addEventListener("change", (event) => {
    ui.tickMsInput = Number(event.target.value) || ui.tickMsInput;
  });
  document.querySelector("#seed-input")?.addEventListener("change", (event) => {
    ui.seedInput = Number(event.target.value) || ui.seedInput;
  });
  document.querySelectorAll(".slot-kind").forEach((el) => {
    el.addEventListener("change", (event) => {
      const slot = Number(event.target.dataset.slot);
      ui.slotKinds[slot] = event.target.value;
      render();
    });
  });
  document.querySelector("#reconnect")?.addEventListener("click", () => {
    ui.errorMessage = null;
    render();
    client.connect();
  });
  document.querySelector("#start-round")?.addEventListener("click", () => {
    ui.errorMessage = null;
    client.configureRound({
      agents: ui.slotKinds.map((kind, slot) => ({ slot, kind })),
      config: {
        num_players: ui.numSlots,
        starting_cash: ui.defaultConfig.starting_cash,
        pot_size: ui.defaultConfig.pot_size,
        round_length_ms: ui.roundLengthInput,
        tick_ms: ui.tickMsInput,
        seed: ui.seedInput
      }
    });
  });
}

function bindLiveEvents() {
  document.querySelector("#play-toggle")?.addEventListener("click", () => {
    ui.playing = !ui.playing;
    if (ui.playing && ui.timeMs >= latestEventTime(round)) {
      ui.followLive = true;
    }
    updatePlayback();
    render();
  });
  document.querySelector("#step-back")?.addEventListener("click", () => {
    ui.playing = false;
    ui.followLive = false;
    updatePlayback();
    ui.timeMs = stepByTick(round, ui.timeMs, -1);
    render();
  });
  document.querySelector("#step-forward")?.addEventListener("click", () => {
    ui.playing = false;
    ui.followLive = false;
    updatePlayback();
    ui.timeMs = stepByTick(round, ui.timeMs, 1);
    render();
  });
  document.querySelector("#prev-event")?.addEventListener("click", () => {
    ui.playing = false;
    ui.followLive = false;
    updatePlayback();
    ui.timeMs = nextTimelineTime(round, ui.timeMs, -1);
    render();
  });
  document.querySelector("#next-event")?.addEventListener("click", () => {
    ui.playing = false;
    ui.followLive = false;
    updatePlayback();
    ui.timeMs = nextTimelineTime(round, ui.timeMs, 1);
    render();
  });
  document.querySelector("#jump-live")?.addEventListener("click", () => {
    ui.timeMs = latestEventTime(round);
    ui.followLive = true;
    render();
  });
  document.querySelector("#time-slider")?.addEventListener("input", (event) => {
    ui.playing = false;
    ui.followLive = false;
    updatePlayback();
    ui.timeMs = snapToNearestTick(round, Number(event.target.value));
    render();
  });
  document.querySelector("#back-to-lobby")?.addEventListener("click", () => {
    ui.screen = "lobby";
    ui.playing = false;
    ui.followLive = false;
    updatePlayback();
    render();
  });
}

function updatePlayback() {
  if (playbackTimer) {
    clearInterval(playbackTimer);
    playbackTimer = null;
  }
  if (!ui.playing) return;
  playbackTimer = setInterval(() => {
    const tip = latestEventTime(round);
    if (ui.followLive) {
      ui.timeMs = tip;
      render();
      return;
    }
    const next = nextTimelineTime(round, ui.timeMs, 1);
    if (next <= ui.timeMs) {
      ui.followLive = true;
      ui.timeMs = tip;
    } else {
      ui.timeMs = next;
    }
    render();
  }, ui.speedMs);
}
