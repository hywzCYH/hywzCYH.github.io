"use strict";

let modulePromise;
let stopRequested = false;

async function loadScorer() {
  if (!modulePromise) {
    importScripts(new URL("pbb709_scoring.js", self.location.href).href);
    modulePromise = self.PBB709Module({
      locateFile: path => new URL(path, self.location.href).href
    });
  }
  return modulePromise;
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

function writeUtf8(module, pointer, bytes, terminate = false) {
  module.HEAPU8.set(bytes, pointer);
  if (terminate) module.HEAPU8[pointer + bytes.length] = 0;
}

async function run(config) {
  stopRequested = false;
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
  if (prefixBytes.length + suffixBytes.length + width * config.length > 252)
    throw new Error("名字总字节数超过原生评分缓冲区限制。");

  const teamPointer = module._malloc(teamBytes.length + 1);
  const namePointer = module._malloc(253);
  const thresholdsPointer = module._malloc(5 * Int32Array.BYTES_PER_ELEMENT);
  const scoresPointer = module._malloc(5 * Int32Array.BYTES_PER_ELEMENT);
  if (!teamPointer || !namePointer || !thresholdsPointer || !scoresPointer)
    throw new Error("WebAssembly 内存分配失败。");

  try {
    writeUtf8(module, teamPointer, teamBytes, true);
    const initialized = module._pbb_init(teamPointer);
    if (initialized !== 1) throw new Error("原生评分核心初始化失败。");
    module.HEAP32.set(config.thresholds, thresholdsPointer >> 2);

    const base = BigInt(chars.length);
    const total = base ** BigInt(config.length);
    const first = BigInt(config.start);
    const end = first + BigInt(config.count);
    if (end > total) throw new Error("起始序号与候选数量超出字符集可表示范围。");

    let cursor = first;
    let digits = decodeIndex(first, chars.length, config.length);
    let processed = 0n;
    while (cursor < end && !stopRequested) {
      const batch = [];
      for (let i = 0; i < 128 && cursor < end && !stopRequested; i += 1) {
        let variable = "";
        for (const digit of digits) variable += chars[digit];
        const candidate = config.prefix + variable + config.suffix;
        const candidateBytes = encoder.encode(candidate);
        writeUtf8(module, namePointer, candidateBytes, true);
        const outcome = module._pbb_score(
          namePointer,
          candidateBytes.length,
          config.familyMask,
          thresholdsPointer,
          scoresPointer
        );
        if (outcome < 0) throw new Error("原生评分核心拒绝候选名字。");
        if ((outcome & 2) !== 0) {
          const scores = [];
          for (let family = 0; family < 5; family += 1) {
            if ((config.familyMask & (1 << family)) !== 0)
              scores.push(module.HEAP32[(scoresPointer >> 2) + family]);
          }
          batch.push(`${candidate}@${config.team} ${scores.join(" ")}`);
        }
        cursor += 1n;
        processed += 1n;
        if (cursor < end) incrementDigits(digits, chars.length);
      }

      self.postMessage({
        type: "progress",
        processed: processed.toString(),
        matches: batch
      });
      await new Promise(resolve => setTimeout(resolve, 0));
    }

    self.postMessage({
      type: stopRequested ? "stopped" : "complete",
      processed: processed.toString()
    });
  } finally {
    module._free(scoresPointer);
    module._free(thresholdsPointer);
    module._free(namePointer);
    module._free(teamPointer);
  }
}

self.onmessage = event => {
  if (event.data?.type === "stop") {
    stopRequested = true;
    return;
  }
  if (event.data?.type !== "run") return;
  run(event.data.config).catch(error => {
    self.postMessage({type: "error", message: error instanceof Error ? error.message : String(error)});
  });
};
