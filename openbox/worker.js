import init, {
  namer_pf,
  openbox_base,
  openbox_batch_rate,
  openbox_default_skill_board,
  openbox_ds4_score,
  openbox_filter_names,
  openbox_namer_pf_skill_board,
  openbox_pair,
  openbox_to_diy,
} from "./pkg/tswn_wasm.js";

let wasmReady = false;

function messageOf(error) {
  if (typeof error === "string") return error;
  if (error && typeof error.message === "string") return error.message;
  if (error && typeof error === "object" && typeof error.message === "string") return error.message;
  try { return JSON.stringify(error); } catch { return String(error); }
}

function nonEmptyLines(raw) {
  return raw.split(/\r?\n/u).map((line) => line.trim()).filter(Boolean);
}

function namerText(results) {
  return results.map((item) => {
    const scores = item.modes.map((mode, index) => `${mode}:${Number(item.scores[index]).toFixed(2)}`).join("  ");
    return `${item.group.join("+")}  ${scores}  sum:${Number(item.total_score).toFixed(2)}`;
  }).join("\n");
}

async function ensureWasm() {
  if (wasmReady) return;
  await init();
  wasmReady = true;
  postMessage({ type: "ready", skillBoard: openbox_default_skill_board() });
}

async function run(payload) {
  const { tool, values } = payload;
  const text = (key) => String(values[key] ?? "");
  const bool = (key) => Boolean(values[key]);
  const number = (key, fallback = 1) => {
    const value = Number(values[key]);
    if (!Number.isSafeInteger(value) || value < 1) throw new Error(`${key} 必须是大于 0 的整数`);
    return value || fallback;
  };

  if (tool === "diy") {
    return openbox_to_diy(text("names"), bool("old"), bool("minions"), bool("details"));
  }
  if (tool === "namer") {
    if (bool("skillBoard")) {
      const results = openbox_namer_pf_skill_board(text("names"), number("rounds", 10000), bool("keepRq"), text("skillBoardToml"));
      return results.map((item) => {
        const scores = item.modes.map((mode, index) => `${mode}:${Number(item.scores[index]).toFixed(2)}`).join("  ");
        const board = item.skill_board.map((line) => `${line.title}:${Number(line.score).toFixed(2)}`).join(", ");
        return `${item.label}  ${scores}  sum:${Number(item.total_score).toFixed(2)}${board ? `  | ${board}` : ""}`;
      }).join("\n");
    }
    return namerText(namer_pf(text("names"), number("rounds", 10000), ["pp", "pd", "qp", "qd", "sum"], bool("keepRq"), 1));
  }
  if (tool === "batch") {
    return openbox_batch_rate(
      text("targets"),
      text("players"),
      number("rounds", 1000),
      bool("targetFactor"),
      bool("targetDoublePlus"),
      bool("playerDoublePlus"),
      bool("keepRq"),
      bool("showMatchups"),
    );
  }
  if (tool === "pair") {
    return openbox_pair(
      text("targets"),
      text("players"),
      text("teammates"),
      number("rounds", 1000),
      number("head", 4),
      bool("targetFactor"),
      bool("playerDoublePlus"),
      bool("teammateDoublePlus"),
      bool("teammateFactor"),
      bool("keepRq"),
      text("detailMode") || "every",
    );
  }
  if (tool === "base") {
    return openbox_base(text("name"));
  }
  if (tool === "filter") {
    const conditions = nonEmptyLines(text("conditions"));
    return openbox_filter_names(text("names"), conditions).join("\n");
  }
  if (tool === "ds4") {
    const mode = text("mode");
    const minimum = Number(values.minimum ?? 0);
    if (!Number.isFinite(minimum)) throw new Error("最低分必须是有效数字");
    const results = [];
    for (const name of nonEmptyLines(text("names"))) {
      const score = openbox_ds4_score(name, mode);
      if (score.score >= minimum) {
        results.push(`${name}  ${mode}:${Number(score.score).toFixed(2)}${score.potential == null ? "" : `  potential:${Number(score.potential).toFixed(2)}`}`);
      }
    }
    return results.join("\n");
  }
  throw new Error(`未知工具：${tool}`);
}

postMessage({ type: "loading" });
ensureWasm().catch((error) => postMessage({ type: "error", message: messageOf(error) }));

self.addEventListener("message", async (event) => {
  if (event.data?.type !== "run") return;
  try {
    await ensureWasm();
    postMessage({ type: "started" });
    const output = await run(event.data.payload);
    postMessage({ type: "done", output });
  } catch (error) {
    postMessage({ type: "error", message: messageOf(error) });
  }
});
