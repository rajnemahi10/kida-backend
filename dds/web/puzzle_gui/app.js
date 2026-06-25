const state = {
  setup: null,
  moves: [],
  response: null,
  busy: false,
  puzzleIndex: null,
  loadedPuzzle: null,
};

const sample = {
  target: 8,
  trump: "S",
  startMode: "leader",
  leader: "N",
  openingPlayer: "W",
  openingCard: "HQ",
  north: "AQ85.AK976.5.J87",
  east: "JT.QJ5432.Q9.KQ9",
  south: "972..JT863.A6432",
  west: "K643.T8.AK742.T5",
};

const playerNames = ["N", "E", "S", "W"];
const handKeys = {
  N: "north",
  E: "east",
  S: "south",
  W: "west",
};

const suitOrder = ["S", "H", "D", "C"];
const API_BASE = (window.KIDA_API_BASE || "").replace(/\/+$/, "");

function byId(id) {
  return document.getElementById(id);
}

function apiUrl(path) {
  return `${API_BASE}${path}`;
}

function formatPuzzleLabel(entry) {
  const start = entry.has_start_card ? `opening ${entry.start_side}` : `lead ${entry.start_side}`;
  return `Puzzle ${String(entry.puzzle).padStart(3, "0")} · ${entry.trump} · target ${entry.target_tricks} · ${start}`;
}

function suitClass(card) {
  return card.startsWith("H") || card.startsWith("D") ? "red-suit" : "";
}

function parseHandText(handText) {
  const suits = handText.split(".");
  const cards = [];
  suitOrder.forEach((suit, index) => {
    const holding = suits[index] || "";
    for (const rank of holding) {
      cards.push(`${suit}${rank}`);
    }
  });
  return cards;
}

function computeRemainingHands(setup, history) {
  const hands = {
    N: parseHandText(setup.north),
    E: parseHandText(setup.east),
    S: parseHandText(setup.south),
    W: parseHandText(setup.west),
  };

  if (setup.startMode === "opening" && setup.openingPlayer && setup.openingCard) {
    removeCardFromHand(hands[setup.openingPlayer], setup.openingCard);
  }

  for (const move of history || []) {
    removeCardFromHand(hands[move.player], move.card);
  }

  return hands;
}

function removeCardFromHand(cards, card) {
  const index = cards.indexOf(card);
  if (index >= 0) {
    cards.splice(index, 1);
  }
}

function computeCurrentTrick(setup, history) {
  const trick = [];

  if (setup.startMode === "opening" && setup.openingPlayer && setup.openingCard) {
    trick.push({ player: setup.openingPlayer, card: setup.openingCard });
  }

  for (const move of history || []) {
    trick.push({ player: move.player, card: move.card });
    if (trick.length === 4) {
      trick.length = 0;
    }
  }

  return trick;
}

function determineTrickWinner(trick, trump) {
  if (!trick.length) {
    return null;
  }

  let best = trick[0];
  let trumpPlayed = best.card.startsWith(trump);

  for (let i = 1; i < trick.length; i += 1) {
    const current = trick[i];
    const bestSuit = best.card[0];
    const bestRank = currentRankValue(best.card.slice(1));
    const suit = current.card[0];
    const rank = currentRankValue(current.card.slice(1));

    if (suit === trump) {
      if (!trumpPlayed || rank > bestRank) {
        best = current;
        trumpPlayed = true;
      }
    } else if (!trumpPlayed && suit === bestSuit && rank > bestRank) {
      best = current;
    }
  }

  return best.player;
}

function currentRankValue(rankText) {
  const rank = rankText.toUpperCase();
  if (/^[2-9]$/.test(rank)) {
    return Number(rank);
  }
  if (rank === "T") return 10;
  if (rank === "J") return 11;
  if (rank === "Q") return 12;
  if (rank === "K") return 13;
  if (rank === "A") return 14;
  return 0;
}

function computeLastTrickWinner(setup, history) {
  let trick = [];
  let lastWinner = null;

  if (setup.startMode === "opening" && setup.openingPlayer && setup.openingCard) {
    trick.push({ player: setup.openingPlayer, card: setup.openingCard });
  }

  for (const move of history || []) {
    trick.push({ player: move.player, card: move.card });
    if (trick.length === 4) {
      lastWinner = determineTrickWinner(trick, setup.trump);
      trick = [];
    }
  }

  return lastWinner;
}

function setStartModeVisibility() {
  const opening = byId("startMode").value === "opening";
  byId("leaderWrap").classList.toggle("hidden", opening);
  byId("openingPlayerWrap").classList.toggle("hidden", !opening);
  byId("openingCardWrap").classList.toggle("hidden", !opening);
}

function readSetup() {
  return {
    target: Number(byId("target").value),
    trump: byId("trump").value,
    startMode: byId("startMode").value,
    leader: byId("leader").value,
    openingPlayer: byId("openingPlayer").value,
    openingCard: byId("openingCard").value.trim(),
    north: byId("north").value.trim(),
    east: byId("east").value.trim(),
    south: byId("south").value.trim(),
    west: byId("west").value.trim(),
  };
}

function showError(message) {
  const errorBox = byId("errorBox");
  errorBox.textContent = message;
  errorBox.classList.remove("hidden");
}

function hideError() {
  byId("errorBox").classList.add("hidden");
}

function setBusy(busy) {
  state.busy = busy;
  byId("loadPosition").disabled = busy;
  byId("playManual").disabled = busy;
  byId("undoMove").disabled = busy || state.moves.length === 0;
  byId("manualMove").disabled = busy;

  for (const button of document.querySelectorAll("#legalCards .card-button")) {
    button.disabled = busy;
  }
}

function writeSetup(setup) {
  byId("target").value = setup.target;
  byId("trump").value = setup.trump;
  byId("startMode").value = setup.startMode;
  byId("leader").value = setup.leader;
  byId("openingPlayer").value = setup.openingPlayer;
  byId("openingCard").value = setup.openingCard;
  byId("north").value = setup.north;
  byId("east").value = setup.east;
  byId("south").value = setup.south;
  byId("west").value = setup.west;
  setStartModeVisibility();
}

function renderPuzzleMeta() {
  const meta = byId("puzzleMeta");
  if (!state.loadedPuzzle) {
    meta.className = "pill warn";
    meta.textContent = "No puzzle loaded";
    return;
  }

  const { summary } = state.loadedPuzzle;
  meta.className = "pill ok";
  meta.textContent = `Level ${summary.level} · Puzzle ${String(summary.puzzle).padStart(3, "0")} · ${summary.trump}`;
}

function updatePuzzleSelect() {
  const level = Number(byId("puzzleLevel").value);
  const entries = state.puzzleIndex?.puzzles_by_level?.[level] || [];
  const select = byId("puzzleSelect");
  select.innerHTML = "";

  for (const entry of entries) {
    const option = document.createElement("option");
    option.value = String(entry.puzzle);
    option.textContent = formatPuzzleLabel(entry);
    select.appendChild(option);
  }
}

async function loadPuzzleIndex() {
  const response = await fetch(apiUrl("/api/puzzles"));
  const data = await response.json();
  if (data.status !== "ok") {
    throw new Error(data.message || "Could not load puzzles");
  }
  state.puzzleIndex = data;

  const levelSelect = byId("puzzleLevel");
  levelSelect.innerHTML = "";
  for (const level of data.levels || []) {
    const option = document.createElement("option");
    option.value = String(level);
    option.textContent = `Level ${level}`;
    levelSelect.appendChild(option);
  }
  updatePuzzleSelect();
}

async function loadSelectedPuzzle() {
  if (!state.puzzleIndex) {
    return;
  }

  const level = Number(byId("puzzleLevel").value);
  const puzzle = Number(byId("puzzleSelect").value);
  hideError();
  setBusy(true);

  try {
    const response = await fetch(apiUrl(`/api/puzzle?level=${level}&puzzle=${puzzle}`));
    const data = await response.json();
    if (data.status !== "ok") {
      throw new Error(data.message || "Could not load puzzle");
    }

    state.loadedPuzzle = data;
    renderPuzzleMeta();
    writeSetup(data.setup);
    state.setup = data.setup;
    state.moves = [];
    state.response = null;
    await analyse();
  } catch (error) {
    showError(error instanceof Error ? error.message : "Could not load puzzle");
  } finally {
    setBusy(false);
  }
}

async function analyse(options = {}) {
  if (!state.setup) {
    return;
  }

  hideError();
  setBusy(true);

  try {
    const response = await fetch(apiUrl("/api/analyse"), {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        setup: state.setup,
        moves: state.moves,
      }),
    });

    const rawText = await response.text();
    let data;
    try {
      data = JSON.parse(rawText);
    } catch (parseError) {
      throw new Error(
        response.ok
          ? `Server returned invalid JSON: ${rawText || "(empty response)"}`
          : `Request failed (${response.status}): ${rawText || response.statusText}`,
      );
    }

    if (data.status !== "ok") {
      if (options.revertOnError) {
        state.moves.pop();
      }
      showError(data.message || `Analysis failed (${response.status})`);
      return;
    }

    state.response = data;
    renderState();
  } catch (error) {
    if (options.revertOnError) {
      state.moves.pop();
    }
    showError(error instanceof Error ? error.message : "Analysis failed");
  } finally {
    setBusy(false);
  }
}

function attemptMove(cardText) {
  if (state.busy || !state.setup || !state.response?.analysis || state.response?.result?.finished) {
    return;
  }

  const move = cardText.trim().toUpperCase();
  if (!move) {
    return;
  }

  state.moves.push(move);
  analyse({ revertOnError: true });
}

function badge(label, cls) {
  const span = document.createElement("span");
  span.className = `badge ${cls}`;
  span.textContent = label;
  return span;
}

function renderState() {
  const data = state.response;
  if (!data) {
    return;
  }

  const { result, analysis, history } = data;
  byId("statusTitle").textContent = result.finished
    ? "Play complete"
    : `Ready for ${analysis.player} to play`;

  const badgeRow = byId("badgeRow");
  badgeRow.innerHTML = "";
  badgeRow.appendChild(
    badge(result.smartPlay ? "Smart play still valid" : "Smart play failed", result.smartPlay ? "ok" : "fail"),
  );
  badgeRow.appendChild(
    badge(result.targetReached ? "Target reached" : "Target not reached yet", result.targetReached ? "ok" : "warn"),
  );
  badgeRow.appendChild(
    badge(result.finished ? "Finished" : "In progress", result.finished ? "ok" : "warn"),
  );

  byId("currentPlayer").textContent = result.finished ? "-" : analysis.player;
  byId("currentSide").textContent = result.finished ? "-" : analysis.side;
  byId("scoreLine").textContent = `NS ${result.nsTricks} / EW ${result.ewTricks}`;
  byId("bestLine").textContent = result.finished
    ? `Final NS ${result.nsTricks} / EW ${result.ewTricks}`
    : `NS ${analysis.bestNsTotal} / EW ${analysis.bestEwTotal}`;

  renderBoard(data);
  renderCardList(byId("optimalCards"), analysis.optimalCards, "pill ok");
  byId("optimalReason").textContent = analysis.summaryReason || "No explanation available.";
  if (analysis.wrapperActive) {
    renderCardList(byId("wrapperCards"), analysis.wrapperCards, "pill wrapper");
    byId("wrapperReason").textContent = analysis.wrapperReason || "Wrapper active for the side to play.";
  } else {
    renderCardList(byId("wrapperCards"), [], "pill wrapper");
    byId("wrapperReason").textContent = "Wrapper is inactive for this position.";
  }
  renderMoveButtons(byId("legalCards"), analysis.legalCards, analysis.optimalCards, analysis.wrapperCards);
  renderTrickBuckets(analysis);
  renderEvaluations(analysis.evaluations);
  renderHistory(history);
}

function renderBoard(data) {
  const { analysis, history, result } = data;
  const setup = state.setup;
  const remainingHands = computeRemainingHands(setup, history);
  const optimalSet = new Set(analysis.optimalCards || []);
  const currentPlayer = result.finished ? null : analysis.player;

  renderSeat(byId("boardNorth"), remainingHands.N, currentPlayer === "N", optimalSet);
  renderSeat(byId("boardEast"), remainingHands.E, currentPlayer === "E", optimalSet);
  renderSeat(byId("boardSouth"), remainingHands.S, currentPlayer === "S", optimalSet);
  renderSeat(byId("boardWest"), remainingHands.W, currentPlayer === "W", optimalSet);

  byId("boardTrump").textContent = `Trump: ${setup.trump}`;
  byId("boardTarget").textContent = `Target: ${setup.target}`;
  byId("boardTricks").textContent = `Tricks: NS ${result.nsTricks} / EW ${result.ewTricks}`;
  const lastWinner = computeLastTrickWinner(setup, history);
  byId("lastWinner").textContent = `Last winner: ${lastWinner || "-"}`;

  renderCurrentTrick(computeCurrentTrick(setup, history));
}

function renderSeat(container, cards, isCurrentPlayer, optimalSet) {
  container.innerHTML = "";
  if (!cards.length) {
    const empty = document.createElement("span");
    empty.className = "table-card empty-card";
    empty.textContent = "Empty";
    container.appendChild(empty);
    return;
  }

  for (const card of cards) {
    const chip = document.createElement("span");
    const classes = ["table-card", suitClass(card)];
    if (isCurrentPlayer) {
      classes.push("current-player");
    }
    if (isCurrentPlayer && optimalSet.has(card)) {
      classes.push("optimal");
    }
    chip.className = classes.filter(Boolean).join(" ");
    chip.textContent = card;
    container.appendChild(chip);
  }
}

function renderCurrentTrick(trick) {
  const container = byId("currentTrick");
  container.innerHTML = "";

  for (const player of playerNames) {
    const slot = document.createElement("div");
    slot.className = "trick-slot";
    const item = trick.find((entry) => entry.player === player);
    slot.innerHTML = `<div class="seat-label">${player}</div>`;

    const card = document.createElement("span");
    card.className = `table-card ${item ? suitClass(item.card) : "empty-card"}`.trim();
    card.textContent = item ? item.card : "—";
    slot.appendChild(card);
    container.appendChild(slot);
  }
}

function renderCardList(container, cards, cls) {
  container.innerHTML = "";
  if (!cards || cards.length === 0) {
    const empty = document.createElement("span");
    empty.className = "pill warn";
    empty.textContent = "(none)";
    container.appendChild(empty);
    return;
  }

  for (const card of cards) {
    const pill = document.createElement("span");
    pill.className = cls;
    pill.textContent = card;
    container.appendChild(pill);
  }
}

function renderMoveButtons(container, cards, optimalCards, wrapperCards) {
  container.innerHTML = "";
  if (!cards || cards.length === 0) {
    const empty = document.createElement("span");
    empty.className = "pill warn";
    empty.textContent = "No legal cards";
    container.appendChild(empty);
    return;
  }

  const optimalSet = new Set(optimalCards || []);
  const wrapperSet = new Set(wrapperCards || []);
  for (const card of cards) {
    const button = document.createElement("button");
    button.type = "button";
    button.className = `card-button ${optimalSet.has(card) ? "optimal" : ""} ${wrapperSet.has(card) ? "wrapper-legal" : ""}`.trim();
    button.textContent = card;
    button.disabled = state.busy;
    button.addEventListener("click", () => attemptMove(card));
    container.appendChild(button);
  }
}

function renderTrickBuckets(analysis) {
  const body = byId("trickBucketBody");
  body.innerHTML = "";

  const evaluations = analysis?.evaluations || [];
  if (!evaluations.length) {
    const row = document.createElement("tr");
    row.innerHTML = `<td colspan="2" class="mini-table-empty">No cards to evaluate</td>`;
    body.appendChild(row);
    return;
  }

  const grouped = new Map();
  for (const item of evaluations) {
    const total = item.currentSideTotal;
    if (!grouped.has(total)) {
      grouped.set(total, []);
    }
    grouped.get(total).push(item);
  }

  const totals = Array.from(grouped.keys()).sort((a, b) => b - a);
  for (const total of totals) {
    const row = document.createElement("tr");
    const items = grouped.get(total) || [];
    const cardHtml = items
      .map((item) => {
        const classes = ["mini-card-chip"];
        if (item.optimal) {
          classes.push("optimal");
        }
        if (item.wrapperLegal) {
          classes.push("wrapper");
        }
        if (item.forceProof) {
          classes.push("force-proof");
        }
        return `<span class="${classes.join(" ")}">${item.card}</span>`;
      })
      .join("");

    row.innerHTML = `
      <td class="trick-total-cell">${total}</td>
      <td><div class="mini-card-row">${cardHtml}</div></td>
    `;
    body.appendChild(row);
  }
}

function renderEvaluations(evaluations) {
  const body = byId("evaluationBody");
  body.innerHTML = "";

  for (const item of evaluations || []) {
    const row = document.createElement("tr");
    row.className = item.optimal ? "evaluation-row-optimal" : "";
    row.innerHTML = `
      <td>${item.currentSideTotal}</td>
      <td>${item.card}</td>
      <td>${item.optimal ? "Yes" : "No"}</td>
      <td>${item.wrapperLegal ? "Yes" : "No"}</td>
      <td>${item.wrapperSplitWins ?? 0}</td>
      <td>${item.nsTotal}</td>
      <td>${item.ewTotal}</td>
      <td>${item.currentSideTotal}</td>
    `;
    body.appendChild(row);
  }
}

function renderHistory(history) {
  const body = byId("historyBody");
  body.innerHTML = "";

  for (let i = 0; i < history.length; i += 1) {
    const item = history[i];
    const row = document.createElement("tr");
    row.innerHTML = `
      <td>${i + 1}</td>
      <td>${item.player}</td>
      <td>${item.card}</td>
      <td>${item.optimal ? "Yes" : "No"}</td>
      <td>${(item.optimalCardsAtTurn || []).join(" ")}</td>
      <td>${item.wrapperActive ? (item.wrapperCardsAtTurn || []).join(" ") : "—"}</td>
      <td>${item.reason || ""}</td>
    `;
    body.appendChild(row);
  }
}

function loadPosition() {
  state.setup = readSetup();
  state.moves = [];
  state.response = null;
  state.loadedPuzzle = null;
  renderPuzzleMeta();
  hideError();
  analyse();
}

function clearAll() {
  writeSetup({
    target: 8,
    trump: "S",
    startMode: "leader",
    leader: "N",
    openingPlayer: "N",
    openingCard: "",
    north: "",
    east: "",
    south: "",
    west: "",
  });
  state.setup = null;
  state.moves = [];
  state.response = null;
  state.loadedPuzzle = null;
  renderPuzzleMeta();
  byId("badgeRow").innerHTML = "";
  byId("statusTitle").textContent = "Waiting for a position";
  byId("currentPlayer").textContent = "-";
  byId("currentSide").textContent = "-";
  byId("scoreLine").textContent = "NS 0 / EW 0";
  byId("bestLine").textContent = "-";
  byId("boardNorth").innerHTML = "";
  byId("boardEast").innerHTML = "";
  byId("boardSouth").innerHTML = "";
  byId("boardWest").innerHTML = "";
  byId("currentTrick").innerHTML = "";
  byId("boardTrump").textContent = "Trump: -";
  byId("boardTarget").textContent = "Target: -";
  byId("boardTricks").textContent = "Tricks: NS 0 / EW 0";
  byId("lastWinner").textContent = "Last winner: -";
  byId("optimalCards").innerHTML = "";
  byId("optimalReason").textContent = "Load a position to see why these cards are optimal.";
  byId("wrapperCards").innerHTML = "";
  byId("wrapperReason").textContent = "The partnership wrapper will appear here.";
  byId("legalCards").innerHTML = "";
  byId("trickBucketBody").innerHTML = `<tr><td colspan="2" class="mini-table-empty">Load a position</td></tr>`;
  byId("evaluationBody").innerHTML = "";
  byId("historyBody").innerHTML = "";
  hideError();
  setBusy(false);
}

function playManual() {
  const move = byId("manualMove").value.trim().toUpperCase();
  if (!move) {
    return;
  }
  byId("manualMove").value = "";
  attemptMove(move);
}

function undoMove() {
  if (state.busy || state.moves.length === 0) {
    return;
  }
  state.moves.pop();
  analyse();
}

document.addEventListener("DOMContentLoaded", () => {
  writeSetup(sample);
  byId("startMode").addEventListener("change", setStartModeVisibility);
  byId("puzzleLevel").addEventListener("change", updatePuzzleSelect);
  byId("loadPuzzle").addEventListener("click", loadSelectedPuzzle);
  byId("loadPosition").addEventListener("click", loadPosition);
  byId("clearAll").addEventListener("click", clearAll);
  byId("sampleDeal").addEventListener("click", () => {
    state.loadedPuzzle = null;
    renderPuzzleMeta();
    writeSetup(sample);
  });
  byId("playManual").addEventListener("click", playManual);
  byId("undoMove").addEventListener("click", undoMove);
  byId("manualMove").addEventListener("keydown", (event) => {
    if (event.key === "Enter") {
      playManual();
    }
  });
  setStartModeVisibility();
  renderPuzzleMeta();
  setBusy(false);
  loadPuzzleIndex().catch((error) => {
    showError(error instanceof Error ? error.message : "Could not load puzzle index");
  });
});
