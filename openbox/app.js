const tools = {
  diy: {
    name: "to-diy",
    title: "名字转 DIY",
    fields: [
      { key: "names", label: "名字列表", type: "textarea", value: "", help: "每行一个名字或组合；同队成员可用 + 连接。" },
      { key: "old", label: "旧版 +diy 格式", type: "checkbox" },
      { key: "minions", label: "召唤物 DIY", type: "checkbox" },
      { key: "details", label: "附加属性与技能详情", type: "checkbox", checked: true },
    ],
  },
  namer: {
    name: "namer-pf",
    title: "批量评分与技能榜",
    fields: [
      { key: "names", label: "名字组合", type: "textarea", value: "", help: "每行一组；每组可用 + 连接名字。" },
      { key: "rounds", label: "模拟场数", type: "number", value: 10000, min: 1, step: 1 },
      { key: "keepRq", label: "不低估短号（keep-rq）", type: "checkbox" },
      { key: "skillBoard", label: "同时生成技能榜", type: "checkbox" },
      { key: "skillBoardToml", label: "技能榜阈值 TOML", type: "textarea", value: "", help: "默认加载仓库自带的 score_now.toml；也可导入自定义文件。" },
    ],
  },
  batch: {
    name: "cqd / cqp",
    title: "批量胜率",
    fields: [
      { key: "targets", label: "靶子列表或带权靶子 TOML", type: "textarea", value: "", help: "默认每行一个靶子组；单行成员用 + 连接。启用带权选项时输入 targets TOML。" },
      { key: "players", label: "选手列表", type: "textarea", value: "", help: "每行一个选手组。默认用 + 分隔组员；可选择 ++ 分隔。" },
      { key: "rounds", label: "每组模拟场数", type: "number", value: 1000, min: 1, step: 1 },
      { key: "targetFactor", label: "靶子输入为带权 TOML", type: "checkbox" },
      { key: "targetDoublePlus", label: "靶子组用 ++ 分隔", type: "checkbox" },
      { key: "playerDoublePlus", label: "选手组用 ++ 分隔", type: "checkbox" },
      { key: "keepRq", label: "不低估短号（keep-rq）", type: "checkbox" },
      { key: "showMatchups", label: "输出每组胜率明细", type: "checkbox", checked: true },
    ],
  },
  pair: {
    name: "pair",
    title: "选手与队友配队",
    fields: [
      { key: "targets", label: "靶子列表或带权靶子 TOML", type: "textarea", value: "", help: "每行一个靶子组；带权时使用 Openbox targets TOML 格式。" },
      { key: "players", label: "选手列表", type: "textarea", value: "", help: "每行一个选手组。" },
      { key: "teammates", label: "队友列表或带权队友 TOML", type: "textarea", value: "", help: "每行一个队友组；带权时使用 Openbox teammate TOML 格式。" },
      { key: "rounds", label: "每个组合模拟场数", type: "number", value: 1000, min: 1, step: 1 },
      { key: "head", label: "计入总分的 Top 数", type: "number", value: 4, min: 1, step: 1 },
      { key: "targetFactor", label: "靶子列表为带权 TOML", type: "checkbox" },
      { key: "teammateFactor", label: "队友列表为带权 TOML", type: "checkbox" },
      { key: "playerDoublePlus", label: "选手组用 ++ 分隔", type: "checkbox" },
      { key: "teammateDoublePlus", label: "队友组用 ++ 分隔", type: "checkbox" },
      { key: "keepRq", label: "不低估短号（keep-rq）", type: "checkbox" },
      { key: "detailMode", label: "队友明细", type: "select", value: "every", options: [["none", "不显示 cqp"], ["every", "每组 cqp"], ["top", "有效 cqp"]] },
    ],
  },
  base: {
    name: "base",
    title: "查看原始属性与技能槽",
    fields: [{ key: "name", label: "单个原始名字", type: "text", value: "" }],
  },
  ds4: {
    name: "DS4",
    title: "DS4 单人 / SP1 评分",
    fields: [
      { key: "names", label: "名字列表", type: "textarea", value: "", help: "每行一个名字；当前开放与原版一致的单人和 SP1 本地评分。" },
      { key: "mode", label: "评分模式", type: "select", value: "bc", options: ["bc", "fz", "wc", "fs", "pj", "pp", "pd", "qp", "qd", "cqd"].map((item) => [item, item]) },
      { key: "minimum", label: "最低分数", type: "number", value: 0, step: "any" },
    ],
  },
  filter: {
    name: "filter",
    title: "按属性与技能筛选",
    fields: [
      { key: "names", label: "待筛选名字", type: "textarea", value: "" },
      { key: "conditions", label: "条件（每行一项）", type: "textarea", value: "addr-def=90", help: "沿用 CLI 语法，例如 addr-def=90、skill-fire=64、skills-ice=32；负阈值表示小于该值。" },
    ],
  },
};

const elements = {
  tabs: document.querySelector("#toolTabs"),
  form: document.querySelector("#toolForm"),
  toolName: document.querySelector("#toolName"),
  toolTitle: document.querySelector("#toolTitle"),
  state: document.querySelector("#engineState"),
  run: document.querySelector("#runButton"),
  stop: document.querySelector("#stopButton"),
  download: document.querySelector("#downloadButton"),
  clear: document.querySelector("#clearButton"),
  progress: document.querySelector("#progressBar"),
  status: document.querySelector("#resultStatus"),
  text: document.querySelector("#resultText"),
  cards: document.querySelector("#resultCards"),
  tableWrap: document.querySelector("#resultTableWrap"),
  table: document.querySelector("#resultTable"),
};

let currentTool = localStorage.getItem("openbox-tool") || "diy";
let currentView = localStorage.getItem("openbox-view") || "text";
let worker = null;
let workerReady = false;
let skillBoardDefault = "";
let lastOutput = "";
let activeRun = 0;

function make(tag, properties = {}, children = []) {
  const node = document.createElement(tag);
  for (const [key, value] of Object.entries(properties)) {
    if (key === "text") node.textContent = value;
    else if (key === "className") node.className = value;
    else if (key.startsWith("data-")) node.setAttribute(key, value);
    else if (key === "checked" || key === "disabled" || key === "hidden") node[key] = value;
    else node[key] = value;
  }
  for (const child of children) node.append(child);
  return node;
}

function splitCsvRow(line) {
  const cells = [];
  let value = "";
  let quoted = false;
  for (let index = 0; index < line.length; index += 1) {
    const char = line[index];
    if (char === '"') {
      if (quoted && line[index + 1] === '"') {
        value += '"';
        index += 1;
      } else {
        quoted = !quoted;
      }
    } else if (char === "," && !quoted) {
      cells.push(value);
      value = "";
    } else {
      value += char;
    }
  }
  if (quoted) throw new Error("CSV 中存在未闭合的双引号");
  cells.push(value);
  return cells;
}

function renderCsv(source, settings) {
  const rows = source.replace(/^\uFEFF/u, "").split(/\r?\n/u)
    .map((line) => line.trimEnd()).filter((line) => line.trim() !== "").map(splitCsvRow);
  const start = Math.max(1, Number(settings.start.value) || 1);
  const column = Math.max(1, Number(settings.column.value) || 1) - 1;
  const mode = settings.alternate.value;
  return rows.slice(start - 1).filter((_, index) => mode === "all" || (mode === "odd" ? index % 2 === 0 : index % 2 === 1))
    .map((row) => row[column]?.trim() ?? "").filter(Boolean).join("\n");
}

function appendFileControls(field, textarea) {
  const row = make("div", { className: "file-row" });
  const button = make("button", { type: "button", className: "secondary", text: "从文件导入" });
  const input = make("input", { type: "file", className: "file-input", accept: ".txt,.csv,.toml,text/plain,text/csv,application/toml" });
  const status = make("span", { className: "file-status", text: "支持 TXT / CSV / TOML" });
  const options = make("div", { className: "csv-options", hidden: true });
  const start = make("input", { type: "number", min: "1", step: "1", value: "1", inputMode: "numeric" });
  const column = make("input", { type: "number", min: "1", step: "1", value: "1", inputMode: "numeric" });
  const alternate = make("select");
  for (const [value, label] of [["all", "每行"], ["odd", "奇数行"], ["even", "偶数行"]]) alternate.append(make("option", { value, text: label }));
  const labels = [
    make("label", {}, [document.createTextNode("从第 N 行开始"), start]),
    make("label", {}, [document.createTextNode("提取第 N 列"), column]),
    make("label", {}, [document.createTextNode("选择记录"), alternate]),
  ];
  options.append(...labels);
  let source = "";
  let isCsv = false;
  const updateCsv = () => {
    try {
      if (isCsv) textarea.value = renderCsv(source, { start, column, alternate });
      status.textContent = isCsv ? `CSV 已提取 ${textarea.value.split(/\r?\n/u).filter(Boolean).length} 行` : "文件内容已导入，可继续编辑";
      status.classList.remove("error-message");
    } catch (error) {
      status.textContent = error.message;
      status.classList.add("error-message");
    }
  };
  for (const control of [start, column, alternate]) control.addEventListener("change", updateCsv);
  button.addEventListener("click", () => input.click());
  input.addEventListener("change", async () => {
    const file = input.files?.[0];
    if (!file) return;
    try {
      source = await file.text();
      isCsv = /\.csv$/iu.test(file.name);
      options.hidden = !isCsv;
      if (isCsv) {
        updateCsv();
      } else {
        textarea.value = source.replace(/^\uFEFF/u, "");
        status.textContent = `${file.name} 已导入`;
        status.classList.remove("error-message");
      }
    } catch (error) {
      status.textContent = `读取文件失败：${error.message}`;
      status.classList.add("error-message");
    }
  });
  row.append(button, input, status);
  field.append(row, options);
}

function renderField(definition) {
  const field = make("div", { className: definition.type === "checkbox" ? "checkbox-field" : "field" });
  let control;
  if (definition.type === "textarea") {
    control = make("textarea", { name: definition.key, rows: "6", placeholder: definition.placeholder || "" });
    control.value = definition.value || "";
    appendFileControls(field, control);
  } else if (definition.type === "select") {
    control = make("select", { name: definition.key });
    for (const [value, label] of definition.options) control.append(make("option", { value, text: label }));
    control.value = definition.value;
  } else if (definition.type === "checkbox") {
    control = make("input", { name: definition.key, type: "checkbox", checked: Boolean(definition.checked) });
    field.append(control, make("label", { htmlFor: definition.key, text: definition.label }));
    control.id = definition.key;
    control.addEventListener("change", () => {
      if (definition.key === "old" && control.checked) elements.form.elements.minions.checked = false;
      if (definition.key === "minions" && control.checked) elements.form.elements.old.checked = false;
    });
    return field;
  } else {
    control = make("input", { type: definition.type, name: definition.key, value: definition.value ?? "", min: definition.min ?? "", step: definition.step ?? "1" });
    if (definition.type === "number") control.inputMode = definition.step === "any" ? "decimal" : "numeric";
  }
  if (definition.type !== "checkbox") {
    control.id = definition.key;
    field.append(make("label", { htmlFor: definition.key, text: definition.label }), control);
  }
  if (definition.help) field.append(make("small", { className: "field-help", text: definition.help }));
  return field;
}

function renderTool(toolId) {
  currentTool = toolId;
  localStorage.setItem("openbox-tool", toolId);
  const tool = tools[toolId];
  elements.tabs.replaceChildren();
  for (const [id, value] of Object.entries(tools)) {
    const button = make("button", {
      type: "button",
      role: "tab",
      text: value.name,
      "data-tool": id,
      "aria-selected": String(id === toolId),
    });
    button.addEventListener("click", () => renderTool(id));
    elements.tabs.append(button);
  }
  elements.toolName.textContent = tool.name;
  elements.toolTitle.textContent = tool.title;
  elements.form.replaceChildren(...tool.fields.map(renderField));
  if (toolId === "namer") {
    const toml = elements.form.elements.skillBoardToml;
    toml.value = skillBoardDefault || "";
  }
  elements.run.disabled = !workerReady;
}

function setView(view) {
  currentView = view;
  localStorage.setItem("openbox-view", view);
  for (const button of document.querySelectorAll("[data-view]")) {
    button.setAttribute("aria-pressed", String(button.dataset.view === view));
  }
  renderOutput();
}

function renderOutput() {
  const lines = lastOutput.split(/\r?\n/u);
  elements.text.hidden = currentView !== "text";
  elements.cards.hidden = currentView !== "cards";
  elements.tableWrap.hidden = currentView !== "table";
  if (currentView === "cards") {
    elements.cards.replaceChildren(...lines.filter(Boolean).map((line) => make("div", { className: "result-card", text: line })));
  } else if (currentView === "table") {
    elements.table.replaceChildren(...lines.filter(Boolean).map((line, index) => {
      const row = make("tr");
      row.append(make("td", { text: String(index + 1) }), make("td", { text: line }));
      return row;
    }));
  }
}

function collectForm() {
  const values = {};
  for (const definition of tools[currentTool].fields) {
    const control = elements.form.elements[definition.key];
    values[definition.key] = definition.type === "checkbox" ? control.checked : control.value;
    if (definition.type === "textarea" && !String(values[definition.key]).trim()) {
      throw new Error(`${definition.label}不能为空`);
    }
  }
  return values;
}

function setBusy(isBusy) {
  elements.run.disabled = isBusy || !workerReady;
  elements.stop.disabled = !isBusy;
  elements.download.disabled = isBusy || !lastOutput;
}

function resetWorker() {
  worker?.terminate();
  worker = null;
  workerReady = false;
  startWorker();
}

function startWorker() {
  worker = new Worker(new URL("./worker.js", import.meta.url), { type: "module" });
  worker.addEventListener("message", (event) => {
    const data = event.data || {};
    if (data.type === "loading") {
      elements.state.textContent = "正在加载 WASM…";
    } else if (data.type === "ready") {
      workerReady = true;
      skillBoardDefault = data.skillBoard || "";
      elements.state.textContent = "计算内核就绪";
      elements.state.classList.remove("error");
      elements.run.disabled = false;
      if (currentTool === "namer") elements.form.elements.skillBoardToml.value = skillBoardDefault;
    } else if (data.type === "started") {
      elements.status.textContent = "正在本地计算…需要时可停止。";
      elements.progress.removeAttribute("value");
    } else if (data.type === "done") {
      lastOutput = String(data.output ?? "");
      elements.text.textContent = lastOutput;
      elements.status.textContent = lastOutput ? "计算完成。" : "计算完成，没有符合条件的结果。";
      elements.progress.value = 1;
      setBusy(false);
      renderOutput();
    } else if (data.type === "error") {
      elements.status.textContent = `计算失败：${data.message}`;
      elements.status.classList.add("error-message");
      elements.progress.value = 0;
      setBusy(false);
    }
  });
  worker.addEventListener("error", (event) => {
    elements.state.textContent = `计算内核错误：${event.message}`;
    elements.state.classList.add("error");
    setBusy(false);
  });
}

elements.run.addEventListener("click", () => {
  try {
    const values = collectForm();
    const runId = ++activeRun;
    elements.status.classList.remove("error-message");
    elements.progress.value = 0;
    elements.download.disabled = true;
    setBusy(true);
    worker.postMessage({ type: "run", payload: { tool: currentTool, values, runId } });
  } catch (error) {
    elements.status.textContent = error.message;
    elements.status.classList.add("error-message");
  }
});

elements.stop.addEventListener("click", () => {
  if (worker) {
    worker.terminate();
    worker = null;
    workerReady = false;
  }
  elements.status.textContent = "已停止；当前任务的未完成结果已丢弃。";
  elements.progress.value = 0;
  setBusy(false);
  startWorker();
});

elements.download.addEventListener("click", () => {
  const blob = new Blob([lastOutput], { type: "text/plain;charset=utf-8" });
  const url = URL.createObjectURL(blob);
  const link = make("a", { href: url, download: `openbox-${currentTool}.txt` });
  link.click();
  URL.revokeObjectURL(url);
});

elements.clear.addEventListener("click", () => {
  lastOutput = "";
  elements.text.textContent = "";
  elements.status.textContent = "结果已清空。";
  elements.progress.value = 0;
  setBusy(false);
  renderOutput();
});

for (const button of document.querySelectorAll("[data-view]")) button.addEventListener("click", () => setView(button.dataset.view));
document.querySelector("#themeToggle").addEventListener("click", () => {
  const theme = document.documentElement.dataset.theme === "light" ? "dark" : "light";
  document.documentElement.dataset.theme = theme;
  localStorage.setItem("openbox-theme", theme);
});

const savedTheme = localStorage.getItem("openbox-theme");
if (savedTheme) document.documentElement.dataset.theme = savedTheme;
renderTool(tools[currentTool] ? currentTool : "diy");
setView(["text", "cards", "table"].includes(currentView) ? currentView : "text");
startWorker();
if ("serviceWorker" in navigator && location.protocol !== "file:") {
  navigator.serviceWorker.register("./sw.js").catch((error) => {
    console.warn("离线缓存注册失败：", error);
  });
}
