"use strict";

let modulePromise;
let scorer = null;
let stopRequested = false;
const progressBatchSize = 4096;

async function loadScorer() {
  if (!modulePromise) {
    importScripts(new URL("pbb709_scoring.js", self.location.href).href);
    modulePromise = self.PBB709Module({
      locateFile: path => new URL(path, self.location.href).href
    });
  }
  return modulePromise;
}

async function initialize(config) {
  const module = await loadScorer();
  const encoder = new TextEncoder();
  const teamBytes = encoder.encode(config.team);
  const prefixBytes = encoder.encode(config.prefix);
  const suffixBytes = encoder.encode(config.suffix);
  const chars = Array.from(config.charset);
  const charBytes = chars.map(char => encoder.encode(char));
  const width = charBytes[0].length;
  if (charBytes.some(bytes => bytes.length !== width))
    throw new Error("字符集每个字符的 UTF-8 字节宽度必须相同。");

  const nameLength = prefixBytes.length + width * config.length + suffixBytes.length;
  if (nameLength > 252) throw new Error("名字总字节数超过原生评分缓冲区限制。");

  const teamPointer = module._malloc(teamBytes.length + 1);
  const namePointer = module._malloc(nameLength + 1);
  const thresholdsPointer = module._malloc(5 * Int32Array.BYTES_PER_ELEMENT);
  const scoresPointer = module._malloc(5 * Int32Array.BYTES_PER_ELEMENT);
  if (!teamPointer || !namePointer || !thresholdsPointer || !scoresPointer)
    throw new Error("WebAssembly 内存分配失败。");

  module.HEAPU8.set(teamBytes, teamPointer);
  module.HEAPU8[teamPointer + teamBytes.length] = 0;
  const variableStart = prefixBytes.length;
  module.HEAPU8.set(prefixBytes, namePointer);
  module.HEAPU8.set(suffixBytes, namePointer + variableStart + width * config.length);
  module.HEAPU8[namePointer + nameLength] = 0;
  if (module._pbb_init(teamPointer) !== 1)
    throw new Error("原生评分核心初始化失败。");
  module.HEAP32.set(config.thresholds, thresholdsPointer >> 2);

  scorer = {
    module,
    config,
    chars,
    charBytes,
    width,
    variableStart,
    nameLength,
    teamPointer,
    namePointer,
    thresholdsPointer,
    scoresPointer
  };
  self.postMessage({type: "ready"});
}

function decodeIndex(index, base, length) {
  const digits = Array(length).fill(0);
  for (let pos = length - 1; pos >= 0; pos -= 1) {
    digits[pos] = Number(index % BigInt(base));
    index /= BigInt(base);
  }
  return digits;
}

function incrementDigits(digits, base) {
  for (let pos = digits.length - 1; pos >= 0; pos -= 1) {
    digits[pos] += 1;
    if (digits[pos] < base) return;
    digits[pos] = 0;
  }
}

async function executeJob(job) {
  const state = scorer;
  const {module, config, chars, charBytes, width} = state;
  const jobStart = BigInt(job.start);
  const end = BigInt(job.end);
  const variablePointer = state.namePointer + state.variableStart;
  const jobLength = Number(end - jobStart);
  if (!Number.isSafeInteger(jobLength) || jobLength < 1)
    throw new Error("Worker 收到无效的候选范围。");
  let processed = 0;
  const digits = decodeIndex(jobStart, chars.length, config.length);
  let batchProcessed = 0;
  const batchCounts = [0, 0, 0, 0, 0];
  let batchMatches = [];

  stopRequested = false;

  const postProgress = () => {
    self.postMessage({
      type: "progress",
      jobId: job.id,
      processed: batchProcessed,
      counts: batchCounts,
      matches: batchMatches,
      nextIndex: (jobStart + BigInt(processed)).toString()
    });
    batchProcessed = 0;
    batchCounts.fill(0);
    batchMatches = [];
  };

  while (processed < jobLength && !stopRequested) {
    for (let pos = 0; pos < digits.length; pos += 1) {
      const bytes = charBytes[digits[pos]];
      const offset = variablePointer + pos * width;
      for (let byte = 0; byte < width; byte += 1)
        module.HEAPU8[offset + byte] = bytes[byte];
    }

    const outcome = module._pbb_score(
      state.namePointer,
      state.nameLength,
      config.familyMask,
      state.thresholdsPointer,
      state.scoresPointer
    );
    if (outcome < 0) throw new Error("原生评分核心拒绝候选名字。");

    const matched = (outcome & 2) !== 0;
    const values = matched ? [] : null;
    for (let family = 0; family < 5; family += 1) {
      if ((config.familyMask & (1 << family)) === 0) continue;
      const score = module.HEAP32[(state.scoresPointer >> 2) + family];
      if (matched) values.push(score);
      if ((outcome & 1) !== 0 && score >= config.thresholds[family])
        batchCounts[family] += 1;
    }

    if (matched) {
      let candidate = config.prefix;
      for (const digit of digits) candidate += chars[digit];
      candidate += config.suffix;
      batchMatches.push(`${candidate}@${config.team} ${values.join(" ")}`);
    }

    processed += 1;
    batchProcessed += 1;
    if (processed < jobLength) incrementDigits(digits, chars.length);

    if (batchProcessed >= progressBatchSize) {
      postProgress();
      await new Promise(resolve => setTimeout(resolve, 0));
    }
  }

  if (batchProcessed > 0) postProgress();
  self.postMessage({
    type: stopRequested ? "job-paused" : "job-complete",
    jobId: job.id,
    nextIndex: (jobStart + BigInt(processed)).toString(),
    end: end.toString()
  });
}

self.onmessage = event => {
  const message = event.data;
  if (message?.type === "stop") {
    stopRequested = true;
    return;
  }
  if (message?.type === "init") {
    initialize(message.config).catch(error => {
      self.postMessage({type: "error", message: error instanceof Error ? error.message : String(error)});
    });
    return;
  }
  if (message?.type === "job") {
    if (!scorer) {
      self.postMessage({type: "error", message: "评分核心尚未初始化。"});
      return;
    }
    executeJob(message).catch(error => {
      self.postMessage({type: "error", message: error instanceof Error ? error.message : String(error)});
    });
  }
};
