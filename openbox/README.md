# Openbox Web

这是 Openbox 浏览器版静态站点源码。计算复用 `tswn_core`、`tswn_openbox_backend` 和 `tswn_ds4`，不改动基础评分/战斗算法；所有输入均在本地 Worker 内处理。

## 构建

站点已包含运行所需的 `pkg/`，可直接部署。若要重建计算内核，需要检出 `shenjackyuanjie/tswn-core` 中包含 Openbox Web WASM 接口的源码，并在该仓库根目录运行：

```bash
python3 scripts/build_wasm.py --release --output-dir /tmp/openbox-web-build
cp -a /tmp/openbox-web-build/pkg /path/to/hywzCYH.github.io/openbox/pkg
```

`wasm-bindgen-cli` 版本需与 `tswn-core/Cargo.lock` 中锁定的版本一致。使用静态 HTTP 服务打开本目录（不要用 `file://`）：

```bash
python3 -m http.server 8000 --directory openbox
```

然后访问 `http://localhost:8000`。`pkg/` 是构建产物，不应手工编辑；部署时需要与 HTML、CSS、JavaScript 一起发布。GitHub Pages 可直接提供仓库中的 `openbox/` 子目录，资源使用相对路径。

> 版本口径：当前 `pkg/tswn_wasm_bg.wasm` 内仍带有 `crates/tswn_wasm/src/openbox.rs` 的构建路径，而上游 `shenjackyuanjie/tswn-core` 的 main 分支（90c5abf, 2026-12-31）已无该文件，最新公开版本为 `tswn_core 0.9.0` / `tswn_wasm 0.7.0` / `tswn_openbox 0.6.0` / `tswn_openbox_backend 0.5.6` / `tswn_ds4 0.2.3`。因此本站点沿用现有 `pkg/`（已含全部 `openbox_*` 导出），只维护前端与新增网页；如需重建内核，须先取得含 `openbox.rs` 的上游源码/分支，再用 `scripts/build_wasm.py --release` 与锁定的 `wasm-bindgen-cli` 版本重建。

## 工具与兼容性

- 页面包含 `to-diy`、`namer-pf`、`cqd/cqp`、`pair`、`base`、`DS4` 和 CLI `filter`。
- `cqd/cqp`、`pair`、DIY、属性筛选及技能榜调用 Openbox 共享后端；评分模式调用现有 API。
- 停止会终止专用 Worker，丢弃当前未完成任务，再创建新 Worker；内核会重新初始化。
- TXT、CSV、TOML 可通过文件导入；CSV 支持选择列、起始行和奇偶行。浏览器安全模型不允许网页直接读取桌面路径。
- DS4 浏览器接口目前包含 `bc/fz/wc/fs/pj` 单人评分和 `pp/pd/qp/qd/cqd` SP1 评分。
- `abcp5.html` 用本地 `ort117/`（ONNX Runtime Web 1.17.1，非 threaded，无 SharedArrayBuffer 依赖）在浏览器内跑仓库 `abcp/model4.onnx`；`scale.txt` 的 262 个数值结构为 `[y_std, y_mean, x_mean(130), x_std(130)]`，与 ONNX 内 `mean`/`std` initializer 逐值一致，并被 `abcp5.exe` 的 `InferenceStats::load_from_text` 读入 262 个 float 印证。前后处理已固化并经 exe 反汇编证实：输入 `(raw-x_mean)/x_std`（`|std|<1e-12` 置 1.0）、`Predictor::predict_batch` 输出 `out*y_std+y_mean`；结果按 `{score:.0f} {组合名}` 降序写 `result.txt` 并生成 `result_without_score.txt`，`sieve` 作分数下限。输入需要 130 个原始特征值 + 可选组合名；**「名字 → 130 维特征」由 `abcp5.exe` 内的 `extract_feature`/`Name::get_43`/`build` 完成**，exe 输入为每行一个 duo（可带首行数量或旧 `score duo` 行），调用参数 `model4.onnx input.txt scale.txt thread_count [min_score] [output.txt] [--team-upgrade|--no-team-upgrade|--cross-team-upgrade]`。exe 自带完整 COFF 符号表可复刻该编码；页面对纯名字行明确报错，不猜测编码。仓库 `abcp/` 现已补齐 `onnxruntime.dll`（实测 ORT 1.24.2，仅导出 `OrtGetApiBase`，向下提供 API 17 表），四件套齐全可在 Windows x64 本机直接运行 exe 生成对拍样本；DLL 自身还依赖 VC++ 2015-2022 运行库（MSVCP140/VCRUNTIME140 等，系统常见）。
- `DataStructure4.html` 是 `Data_Structure4.0` 评分算法层的单文件复刻（11 套 1124 项系数、46 维特征、SP2 门控与潜力搜索、SP1 技能筛选），逐号评分与本仓库 `pkg/` 的 WASM 参考实现一致。
- 输出可以下载为文本文件；用户选择的工具、主题和结果视图保存在本机 `localStorage`，输入内容不持久化。
- Safari/iOS 可在 Worker/WASM 支持的设备上使用；首次打开需要下载 WASM 文件。服务工作线程（v3）在 HTTPS 或 localhost 下预缓存页面、`pkg/` WASM、`abcp5.html`、`DataStructure4.html` 与 `ort117/` 运行时，后续可离线启动。

浏览器的高耗时同步任务运行在独立 Worker 中，停止按钮通过终止 Worker 中断计算，不会卡住页面交互。由于当前后端入口是同步调用，进度条显示运行状态而非逐场战斗百分比。

## ABCP5 特征构造复刻（进行中，2027-01-02）

新增可复用模块与实验入口（默认不影响既有已验证链路）：
- `abcp5/ds4_core.js`：从 `DataStructure4.html` 逐字节抽出的算法核心（KSA / NameFeature / 46 维特征 / 11 套×1124 系数），Node 与浏览器均可加载；已验证 Rust golden 15/15、WASM 参考 100/100。
- `abcp5/duo_features.js`：按 `abcp5.exe` 反汇编实现的「duo 行 → 130 维特征」骨架。`ABCP5_DUO.duoToRaw(line)` 返回 130 个原始特征 + 标签 + 警告。
- `abcp5/probe_input.txt` / `abcp5/probe_run.bat`：30 组 duo 探针与 Windows 本机一键运行脚本，用于生成 exe 的对拍样本。
- `abcp5.html` 新增「duo 名字模式（实验）」复选框，**默认关闭**；开启时把 `name@team+name@team` 行转成 130 维再走原有推理链路，状态栏明确标注「实验·未校准，仅供对拍」。
- `sw.js` 升 v4，预缓存两个 JS 模块与 `../abcp/` 模型/scale。

**已确定（反汇编 + ONNX 维度 + scale 分布三方吻合）**：130 = 2×65；每人 65 个 double 经 `cvtpd2ps` 转 float；前 43 维 = DS4 SP2 语义 `x[0..42]`（护盾折点 60、`skill_para[25]`、31/32 封顶 64、kill 0.8/128）；`x[43]`=隐匿标志、`x[44]`=守护迁移；两人按 `Name+0x4d8` 的 double 降序、相等时按名字串 `memcmp`；duo 用 `+` 分隔，`cvt_name` 做 ANSI→UTF-8；输出向量 0x208=520 字节。

**（已完成，历史记录）待对拍校准（默认置 0、不参与正式结果）**：`x[45..53]` 9 个 shadow 派生（`x[32]>0` 时从 `Name+0x4e0..0x528` 拷贝）、`x[54..64]` 11 个机制计数（`x[31]>0` 时写 `0x6d8..0x728`）、`--team-upgrade`/`--cross-team-upgrade` 的精确字节规则，以及排序键 `Name+0x4d8` 的归一化公式。

把 `probe_input.txt` 与 `probe_run.bat` 放进 `abcp/`（四件套同目录）双击运行，把生成的 `probe_result.txt`（`<分数> <duo>` 行）发回即可逐行校准上述剩余项。

## ABCP5.5 源码到手后的转正（2027-01-02 续）

用户提供了原版工具包说明与源码（ABCP55_README.txt / predict_mech.cpp / match_old.cpp /
result_process4.cpp），特征构造从「反汇编推测」升级为「逐语句复刻」，`abcp5.html` 的 duo
名字模式**已转正为默认输入模式**。

- `abcp5/duo_features.js` 重写为 `predict_mech.cpp` 的完整移植：
  `Name::load_team / ksaName(两轮) / collectNameBase / load_shadowname / load_name /
  upgrade / get_43`、`build`（含 `?shadow` 派生与 20 万条缓存）、`split_duo_line`、
  `normalize_duo_input_line`、`extract_feature`。`ds4_core.js` 保留为参考核心，不再被页面加载。
- 65 维语义闭合：x[0..7] 属性/HP（用 name_bonus）、x[8..42] 技能等效熟练度
  （`skill_para[25]`、zd/kill 衰减、折点 60）、x[43] 隐匿标志、x[44] 守护迁移、
  x[45..53] 9 个 shadow 派生（`x[32]>0`）、x[54..64] 11 个机制计数（`x[31]>0`）；
  两人按 `cfz` 降序、相等按原始名字串字典序；输出 130 个 float。
  注意 `shadowi[7]/[8]` 的 `/2` 是 **C++ 整数除法**（向零截断），已按此实现。
- 三种互升级模式：`team`（默认同队加成）、`no-team`、`cross`，对应 exe 的三个开关，
  条件为 `enable_team_upgrade && (enable_cross_team_upgrade || X.clan_name == Y.clan_name)`。
- 输出口径对齐原版：`scale.txt` 262 个 float；归一化与 `out*y_scale+y_bias` 全 float 逐步舍入；
  `%.2f <duo>`（两位小数，除以 100 为胜率百分数）；排序按分数降序、相同分数按 duo 字典序
  （result_process4.cpp 语义）；sieve 为分数下限。
- 验证：用从 `predict_mech.cpp` 抽取的纯算法 C++ golden harness，**199 行 × 130 维 × 3 模式
  共 77,610 个元素零差异**；再用 Python ORT 作 golden，headless Chromium 网页端到端
  **30 行 × 3 模式 + 4 行 130 维旧链路全部逐行一致**。

### iPad / iOS 25 上生成 results
不能双击 `.bat` 或 `.exe`（iOS 不执行 Windows PE/批处理），但**网页版可用**：
在 Safari 打开 Pages 的 `openbox/abcp5.html`（ORT Web 1.17.1 非 threaded wasm，无需 COOP/COEP），
默认即 duo 名字模式 → 粘贴/上传 duo 行或留空自动读 `../abcp/input.txt` → 选互升级模式 →
「运行预测」→「下载 result.txt」/「下载 result_without_score.txt」。可「添加到主屏幕」当入口。
模型与 scale 从仓库 `abcp/` 读取，Service Worker 已预缓存，离线可用。

### Codespace 里让 AI 代理跑 exe（可选双重确认，当前非必需）
`abcp5/probe_codespace.sh`：在 GitHub Codespace（Ubuntu，`sudo` 可用）里装 wine + vcrun2022，
用 `wine ./abcp5.exe model4.onnx probe_input.txt scale.txt 4 0 probe_result.txt` 生成对拍样本。
把脚本和 `probe_input.txt` 放进仓库后，在 Codespace 里让代理执行并把 `probe_result.txt` 给回即可。
由于特征构造已按源码逐号验证，这一步只用于确认 exe 与源码一致，不是投放前置条件。

## 4.1.0 工具包 / openbox 0.5.6 到手后的核对（2027-01-02 续 2）

- `abcp5/` 新增 `LICENSE`（MIT, Copyright (c) 2026 abrucestd）、`ABCP55_manifest.json`、
  `active_model.json`；`abcp5.html` 已注明模型版本 `illusion_native_v2` 与模型 sha256。
- manifest 确认仓库 `abcp/model4.onnx`、`abcp5.exe`、`onnxruntime.dll` 全部逐 sha 一致；
  `scale.txt` 262 个数值零差异（仅尾部 CRLF 1 字节差）。`source/predict_mech.cpp` 与
  上轮提供的源码 sha256 一致，duo 复刻仍是最新版口径。
- `abcp5_runner.hpp` 显示 DS 4.1.0 调用 exe 不带 team-upgrade 开关（默认同队加成）、
  sieve 默认 4200；网页默认 `team` 模式与之一致。
- openbox 0.5.6 的 `setting/` 与网页 `DataExtra/*.txt` 内容逐项一致（仅换行符差），
  **数据源已是最新版**。详见根目录《材料盘点与最新版核对报告.md》。
