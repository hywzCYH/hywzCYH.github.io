/* ABCP5 duo → 130 维特征：逐语句复刻 predict_mech.cpp 的
 *   Name(load_team/load_shadowname/load_name/upgrade/get_43)、build、cpy、
 *   split_duo_line、extract_feature、normalize_duo_input_line。
 *
 * 口径来源（本轮用户提供的原版工具包）：
 *   ABCP55_README.txt / predict_mech.cpp / match_old.cpp / result_process4.cpp
 * 模式：team（默认同队加成）/ no-team / cross，对应
 *   enable_team_upgrade && (enable_cross_team_upgrade || X.clan_name == Y.clan_name)
 *
 * 输出 130 = 2 × ROLE_FEATURES(65)，float 向量；前后处理见 abcp5.html。
 * 已用从 predict_mech.cpp 抽取的 C++ golden harness 逐号验证（见交付文档）。
 * 无外部依赖，浏览器 / Node / iOS Safari 均可运行。
 */
(function (root) {
  'use strict';

  var N = 256, M = 128, K = 64, SKILL_CNT = 40, ROLE_FEATURES = 65;
  var INPUT_DIM = ROLE_FEATURES * 2;
  var SKILL_PARA = [1, 1, 1, 0.5, 0.75, 0.75, 1, 1, 0.75, 0.5, 1, 1, 1, 0.75, 1, 0.75,
                    0.2, 1, 0.75, 0.5, 0.3, 0.75, 0.75, 0.3, 0.75];
  var enc = (typeof TextEncoder !== 'undefined') ? new TextEncoder() : null;
  function utf8(s) {
    if (enc) return enc.encode(s);
    var out = [];
    for (var i = 0; i < s.length; i++) {
      var c = s.charCodeAt(i);
      if (c < 0x80) out.push(c);
      else if (c < 0x800) out.push(0xc0 | (c >> 6), 0x80 | (c & 63));
      else out.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
    }
    return new Uint8Array(out);
  }
  function byteStr(buf, start, len) {
    var s = '';
    if (len < 0) len = 0;
    for (var i = 0; i < len; i++) s += String.fromCharCode(buf[start + i] & 255);
    return s;
  }
  function byteStrCmp(a, b) {
    var n = Math.min(a.length, b.length);
    for (var i = 0; i < n; i++) {
      var d = a.charCodeAt(i) - b.charCodeAt(i);
      if (d) return d;
    }
    return a.length - b.length;
  }
  function median3(x, y, z) {
    return x < y ? (x < z ? (y < z ? y : z) : x) : (y < z ? (x < z ? x : z) : y);
  }
  function isTrimChar(c) {
    return c === 32 || c === 9 || c === 13 || c === 10 || c === 0 || c === 43;
  }
  function normalizeRange(s, l, r) {
    while (l <= r && isTrimChar(s[l])) l++;
    while (l <= r && isTrimChar(s[r])) r--;
    return l <= r ? [l, r] : null;
  }
  function isNumberToken(s) {
    return !!s && /^[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?$/.test(s);
  }
  /* normalize_duo_input_line：剥离旧 "score duo" 的分数 token */
  function normalizeDuoInputLine(line) {
    var s = String(line).replace(/^[\s\u000b\u000c]+|[\s\u000b\u000c]+$/g, '');
    if (!s) return '';
    var m = /^(\S+)\s*([\s\S]*)$/.exec(s);
    if (!m) return s;
    var first = m[1], rest = m[2].replace(/^\s+|\s+$/g, '');
    if (isNumberToken(first) && rest.indexOf('+') !== -1 && rest.indexOf('@') !== -1) return rest;
    return s;
  }
  function decayAffectedSkill(sk) {
    return sk === 9 || sk === 15 || sk === 16 || sk === 23 || sk === 24;
  }

  /* ===================== struct Name ===================== */
  function Name() {
    this.ual = new Uint8Array(N);
    this.val = new Uint8Array(N);
    this.valBase = new Uint8Array(N);
    this.nameBase = new Uint8Array(M);
    this.rawNameBase = new Uint8Array(M);
    this.nameBonus = new Uint8Array(M);
    this.freq = new Uint8Array(16);
    this.freqq = new Uint8Array(16);
    this.skill = new Uint8Array(SKILL_CNT);
    this.p = 0; this.q = 0; this.qLen = -1; this.last = -1;
    this.cfz = 0;
    this.shadowi = new Float64Array(9);
    this.x = new Float64Array(72);
    this.freq14 = false; this.freq15 = false;
    this.nameIsTeam = false; this.isTestEx = false;
    this.playerName = ''; this.clanName = '';
  }
  Name.prototype.clone = function () {
    var n = new Name();
    n.ual.set(this.ual); n.val.set(this.val); n.valBase.set(this.valBase);
    n.nameBase.set(this.nameBase); n.rawNameBase.set(this.rawNameBase); n.nameBonus.set(this.nameBonus);
    n.freq.set(this.freq); n.freqq.set(this.freqq); n.skill.set(this.skill);
    n.p = this.p; n.q = this.q; n.qLen = this.qLen; n.last = this.last;
    n.cfz = this.cfz; n.shadowi.set(this.shadowi); n.x.set(this.x);
    n.freq14 = this.freq14; n.freq15 = this.freq15;
    n.nameIsTeam = this.nameIsTeam; n.isTestEx = this.isTestEx;
    n.playerName = this.playerName; n.clanName = this.clanName;
    return n;
  };
  Name.prototype.m = function () {
    this.p = (this.p + 1) & 255;
    this.q = (this.q + this.val[this.p]) & 255;
    var t = this.val[this.p]; this.val[this.p] = this.val[this.q]; this.val[this.q] = t;
    return this.val[(this.val[this.p] + this.val[this.q]) & 255];
  };
  Name.prototype.gen = function () {
    var u = this.m();
    return ((u << 8) | this.m()) % SKILL_CNT;
  };
  /* load_team：密钥序列 [0, team[0..tLen-1]] 循环 256 次 */
  Name.prototype.loadTeam = function (bytes) {
    var tLen = bytes.length;
    for (var i = 0; i < N; i++) this.valBase[i] = i;
    var s = 0, j = tLen;
    for (i = 0; i < N; i++, j++) {
      var ch = (j === tLen) ? 0 : bytes[j];
      s = (s + ch + this.valBase[i]) & 255;
      var t = this.valBase[s]; this.valBase[s] = this.valBase[i]; this.valBase[i] = t;
      if (j === tLen) j = -1;
    }
  };
  /* 两轮 KSA：s 每轮归零，密钥序列 [0, name[0..tLen-1]] 循环 */
  Name.prototype.ksaName = function (bytes) {
    var tLen = bytes.length;
    for (var round = 0; round < 2; round++) {
      var s = 0, j = tLen;
      for (var i = 0; i < N; i++, j++) {
        var ch = (j === tLen) ? 0 : bytes[j];
        s = (s + ch + this.val[i]) & 255;
        var t = this.val[s]; this.val[s] = this.val[i]; this.val[i] = t;
        if (j === tLen) j = -1;
      }
    }
  };
  Name.prototype.collectNameBase = function () {
    for (var i = 0; i < N; i++) this.ual[i] = (this.val[i] * 181 + 160) & 255;
    var q = -1;
    for (i = 0; i < N; i++) {
      if (this.ual[i] >= 89 && this.ual[i] < 217) {
        q++;
        if (q < M) this.nameBase[q] = this.ual[i] & 63;
      }
    }
    this.qLen = q;
  };
  Name.prototype.loadShadowName = function (bytes) {
    this.val.set(this.valBase);
    this.ksaName(bytes);
    this.collectNameBase();
    var nb = this.nameBase;
    this.shadowi.fill(0);
    this.shadowi[0] = 36 + median3(nb[10], nb[11], nb[12]);
    this.shadowi[1] = 36 + median3(nb[13], nb[14], nb[15]);
    this.shadowi[2] = 36 + median3(nb[16], nb[17], nb[18]);
    this.shadowi[3] = 36 + median3(nb[19], nb[20], nb[21]);
    this.shadowi[4] = 36 + median3(nb[22], nb[23], nb[24]);
    this.shadowi[5] = 36 + median3(nb[25], nb[26], nb[27]);
    this.shadowi[6] = 36 + median3(nb[28], nb[29], nb[30]);
    var first10 = Array.from(nb.slice(0, 10)).sort(function (a, b) { return a - b; });
    // C++ 里 (154+...) 与 (min-10) 都是 int，/2 为整数除法（向零截断）
    this.shadowi[7] = Math.trunc((154 + first10[3] + first10[4] + first10[5] + first10[6]) / 2);
    this.shadowi[8] = (Math.trunc((Math.min(nb[64], nb[65], nb[66], nb[67]) - 10) / 2) + 36) * 2;
  };
  Name.prototype.loadName = function (bytes) {
    this.last = -1;
    this.val.set(this.valBase);
    this.ksaName(bytes);
    this.collectNameBase();
    this.rawNameBase.set(this.nameBase);
    this.nameBonus.set(this.nameBase);
    var a = this.nameBase;
    for (var i = 0; i < SKILL_CNT; i++) this.skill[i] = i;
    this.freq.fill(0); this.freqq.fill(0); this.p = 0; this.q = 0;
    var s = 0;
    for (var round = 0; round < 2; round++) {
      for (i = 0; i < SKILL_CNT; i++) {
        s = (s + this.gen() + this.skill[i]) % SKILL_CNT;
        var t = this.skill[s]; this.skill[s] = this.skill[i]; this.skill[i] = t;
      }
    }
    this.freq14 = false; this.freq15 = false;
    for (i = 0; i < K; i += 4) {
      var p = Math.min(a[64 + i], a[65 + i], a[66 + i], a[67 + i]);
      var slot = i / 4;
      if (p > 10 && this.skill[slot] < 35) {
        if (this.skill[slot] < 25) this.last = slot;
        if (i === 56) this.freq14 = true;
        if (i === 60) this.freq15 = true;
      }
    }
  };
  /* upgrade：Rust PlayerBuild::upgrade 复刻（严格大于才写、基于 raw 数组对齐） */
  Name.prototype.upgrade = function (other) {
    if (this.isTestEx) return;
    var i;
    for (i = 7; i < M; i++) {
      if (other.rawNameBase[i - 1] === this.rawNameBase[i] &&
          other.rawNameBase[i] > this.nameBase[i]) this.nameBase[i] = other.rawNameBase[i];
    }
    if (this.playerName === this.clanName) {
      for (i = 5; i < M; i++) {
        if (other.rawNameBase[i - 2] === this.rawNameBase[i] &&
            other.rawNameBase[i] > this.nameBase[i]) this.nameBase[i] = other.rawNameBase[i];
      }
    }
    this.nameBonus.set(this.nameBase);
  };
  /* get_43：65 维角色特征（x[0..64]） */
  Name.prototype.get43 = function () {
    var baseProps = Array.from(this.nameBase.slice(0, 10)).sort(function (a, b) { return a - b; });
    var bonusProps = Array.from(this.nameBonus.slice(0, 10)).sort(function (a, b) { return a - b; });
    var nb = this.nameBonus, x = this.x;
    x.fill(0);
    x[0] = 154 + bonusProps[3] + bonusProps[4] + bonusProps[5] + bonusProps[6];
    var idx = 10;
    for (var i = 1; i <= 7; i++, idx += 3) x[i] = 36 + median3(nb[idx], nb[idx + 1], nb[idx + 2]);
    this.cfz = (((x[1] - x[2] + x[3] + x[5] - x[6]) * 2 + x[4] + x[7]) - 144) /
               Math.min(x[0], 300.0) * 300;
    var levels = new Int32Array(SKILL_CNT);
    var boosted = new Array(SKILL_CNT);
    for (i = 0; i < SKILL_CNT; i++) boosted[i] = false;
    var slotSkillKeys = new Int32Array(16); slotSkillKeys.fill(-1);
    for (var slot = 0, offset = K; slot < 16; slot++, offset += 4) {
      var small = Math.min(this.nameBase[offset], this.nameBase[offset + 1],
                           this.nameBase[offset + 2], this.nameBase[offset + 3]);
      var key = this.skill[slot];
      if (small <= 10 || key >= 35) continue;
      levels[key] = small - 10;
      boosted[key] = Math.min(this.rawNameBase[offset], this.rawNameBase[offset + 1],
                             this.rawNameBase[offset + 2], this.rawNameBase[offset + 3]) <= 10;
      slotSkillKeys[slot] = key;
    }
    var tailActiveSkill = -1, tailActiveBase = 0;
    var tail14Skill = slotSkillKeys[14], tail14Base = tail14Skill >= 0 ? levels[tail14Skill] : 0, tail14Bonus = 0;
    var tail15Skill = slotSkillKeys[15], tail15Base = tail15Skill >= 0 ? levels[tail15Skill] : 0, tail15Bonus = 0;
    for (var pos = SKILL_CNT - 1; pos >= 0; pos--) {
      var pk = this.skill[pos];
      if (pk >= 25 || levels[pk] === 0 || boosted[pk]) continue;
      tailActiveSkill = pk; tailActiveBase = levels[pk];
      levels[pk] *= 2; boosted[pk] = true;
      break;
    }
    for (slot = 14; slot <= 15; slot++) {
      var sk = slotSkillKeys[slot];
      if (sk < 0 || levels[sk] === 0 || boosted[sk]) continue;
      var base = levels[sk];
      var j0 = slot === 14 ? 60 : 62;
      var amount = Math.min(Math.min(this.nameBase[j0], this.nameBase[j0 + 1]), base);
      levels[sk] += amount; boosted[sk] = true;
      if (slot === 14) tail14Bonus = amount; else tail15Bonus = amount;
    }
    for (i = 0; i < 16; i++) this.freq[i] = this.freqq[i] = levels[this.skill[i]] & 255;
    var zd = 1, kill = 1;
    for (var k = 0; k < 16; k++) {
      var s = this.skill[k], f = this.freqq[k];
      if (s < 25) {
        x[s + 8] = zd * f;
        zd *= 1 - f * SKILL_PARA[s] / 128;
      } else if (s === 31 || s === 32) {
        if (f >= 64) { this.freqq[k] = f = 64; }
        x[s + 8] = kill * f;
        kill *= 1 - f * 0.8 / 128;
      } else x[s + 8] = f;
    }
    if (x[37] <= 60) x[37] = x[37] * x[37] / 60;
    else x[37] = x[37] * 2 - 60;
    if (x[42] > 0) x[43] = 1;
    if (x[37] > 0) { x[44] = x[26]; x[26] = 0; }
    if (x[32] > 0) for (i = 0; i <= 8; i++) x[45 + i] = this.shadowi[i];
    if (x[31] > 0) {
      x[54] = tailActiveSkill + 1;
      x[55] = tailActiveBase;
      x[56] = decayAffectedSkill(tailActiveSkill) ? 1 : 0;
      x[57] = tail14Skill + 1;
      x[58] = tail14Base;
      x[59] = tail14Bonus;
      x[60] = decayAffectedSkill(tail14Skill) ? 1 : 0;
      x[61] = tail15Skill + 1;
      x[62] = tail15Base;
      x[63] = tail15Bonus;
      x[64] = decayAffectedSkill(tail15Skill) ? 1 : 0;
    }
  };

  /* ===================== 全局：NAME_ALL / build_cache ===================== */
  var NAME_ALL = new Uint8Array(N * 2);
  var buildCache = new Map();
  function build(s, l, r) {
    var nr = normalizeRange(s, l, r);
    if (!nr) return new Name();                       // name_initial（全 0）
    l = nr[0]; r = nr[1];
    var p = -1;
    for (var i = l; i <= r; i++) if (s[i] === 64) p = i;   // '@'
    if (p <= l || p >= r) return new Name();
    var key = byteStr(s, l, r - l + 1);
    if (buildCache.has(key)) return buildCache.get(key).clone();
    var x = new Name(), y = new Name();
    var teamBytes = new Uint8Array(r - p);
    for (i = p + 1; i <= r; i++) teamBytes[i - p - 1] = s[i];
    x.loadTeam(teamBytes);
    y.valBase.set(x.valBase);
    var nameBytes = new Uint8Array(p - l);
    for (i = l; i < p; i++) nameBytes[i - l] = s[i];
    x.loadName(nameBytes);
    var shadowBytes = new Uint8Array(nameBytes.length + 7);
    shadowBytes.set(nameBytes);
    var suffix = utf8('?shadow');
    shadowBytes.set(suffix, nameBytes.length);
    y.loadShadowName(shadowBytes);
    x.playerName = byteStr(nameBytes, 0, nameBytes.length);
    x.clanName = byteStr(s, p + 1, r - p);
    x.nameIsTeam = (x.playerName === x.clanName);
    x.isTestEx = false;
    x.shadowi.set(y.shadowi);
    if (buildCache.size >= 200000) buildCache.clear();
    buildCache.set(key, x.clone());
    return x.clone();
  }
  function splitDuoLine(line) {
    if (!line.length || line.length >= N * 2) return null;
    NAME_ALL.fill(0);
    NAME_ALL.set(line);
    var ll = 0, rr = line.length - 1;
    var nr = normalizeRange(NAME_ALL, ll, rr);
    if (!nr) return null;
    ll = nr[0]; rr = nr[1];
    var p = -1;
    for (var i = ll; i <= rr; i++) if (NAME_ALL[i] === 43) p = i;   // '+'
    if (p <= ll || p >= rr) return null;
    var leftL = ll, leftR = p - 1, rightL = p + 1, rightR = rr;
    var nl = normalizeRange(NAME_ALL, leftL, leftR), nr2 = normalizeRange(NAME_ALL, rightL, rightR);
    if (!nl || !nr2) return null;
    var leftAt = false, rightAt = false;
    for (i = nl[0]; i <= nl[1]; i++) if (NAME_ALL[i] === 64) leftAt = true;
    for (i = nr2[0]; i <= nr2[1]; i++) if (NAME_ALL[i] === 64) rightAt = true;
    if (!leftAt || !rightAt) return null;
    return { ll: ll, p: p, rr: rr };
  }
  function idKey(z) {
    return (z.clanName === '' || z.clanName === z.playerName)
      ? z.playerName : z.playerName + '@' + z.clanName;
  }

  /* ===================== extract_feature ===================== */
  var modes = {
    team: { upgrade: true, cross: false },
    'no-team': { upgrade: false, cross: false },
    cross: { upgrade: true, cross: true }
  };
  function extractFeature(duo, mode) {
    var cfg = modes[mode] || modes.team;
    var feat = new Float32Array(INPUT_DIM);
    var line = utf8(duo);
    var sp = splitDuoLine(line);
    if (!sp) return null;
    var X = build(NAME_ALL, sp.ll, sp.p - 1);
    var Y = build(NAME_ALL, sp.p + 1, sp.rr);
    if (cfg.upgrade && (cfg.cross || X.clanName === Y.clanName)) {
      var left = X, right = Y;
      if (byteStrCmp(idKey(left), idKey(right)) > 0) { var t = left; left = right; right = t; }
      left.upgrade(right);
      right.upgrade(left);
    }
    X.get43(); Y.get43();
    var leftName = byteStr(NAME_ALL, sp.ll, sp.p - sp.ll);
    var rightName = byteStr(NAME_ALL, sp.p + 1, sp.rr - sp.p);
    if (X.cfz > Y.cfz || (X.cfz === Y.cfz && byteStrCmp(leftName, rightName) > 0)) {
      var t2 = X; X = Y; Y = t2;
    }
    for (var i = 0; i < ROLE_FEATURES; i++) {
      feat[i] = Math.fround(X.x[i]);
      feat[i + ROLE_FEATURES] = Math.fround(Y.x[i]);
    }
    return feat;
  }

  /* ===================== 对外 API ===================== */
  var currentMode = 'team';
  function setOptions(o) {
    if (o && o.mode && modes[o.mode]) currentMode = o.mode;
    if (o && o.clearCache) buildCache.clear();
  }
  function getOptions() { return { mode: currentMode, cacheSize: buildCache.size }; }
  function parseDuoLine(line) {
    var s = normalizeDuoInputLine(String(line).replace(/\r/g, ''));
    if (!s) return null;
    var lineBytes = utf8(s);
    var sp = splitDuoLine(lineBytes);
    if (!sp) return null;
    return { a: byteStr(NAME_ALL, sp.ll, sp.p - sp.ll),
             b: byteStr(NAME_ALL, sp.p + 1, sp.rr - sp.p), label: s };
  }
  function duoToRaw(line, opts) {
    var mode = (opts && opts.mode) || currentMode;
    var s = normalizeDuoInputLine(String(line).replace(/\r/g, ''));
    if (!s) return null;
    var feat = extractFeature(s, mode);
    if (!feat) return null;
    return { raw: feat, label: s, warnings: [], names: [s], calibrated: true };
  }

  var api = {
    FEATURES: INPUT_DIM, PER: ROLE_FEATURES, CALIBRATED: true,
    MODES: Object.keys(modes),
    Name: Name, build: build, extractFeature: extractFeature,
    splitDuoLine: splitDuoLine, normalizeDuoInputLine: normalizeDuoInputLine,
    normalizeRange: normalizeRange, byteStr: byteStr, byteStrCmp: byteStrCmp,
    parseDuoLine: parseDuoLine, duoToRaw: duoToRaw,
    setOptions: setOptions, getOptions: getOptions, clearCache: function () { buildCache.clear(); }
  };
  root.ABCP5_DUO = api;
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
})(typeof globalThis !== 'undefined' ? globalThis : this);
