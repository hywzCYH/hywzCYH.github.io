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

## 工具与兼容性

- 页面包含 `to-diy`、`namer-pf`、`cqd/cqp`、`pair`、`base`、`DS4` 和 CLI `filter`。
- `cqd/cqp`、`pair`、DIY、属性筛选及技能榜调用 Openbox 共享后端；评分模式调用现有 API。
- 停止会终止专用 Worker，丢弃当前未完成任务，再创建新 Worker；内核会重新初始化。
- TXT、CSV、TOML 可通过文件导入；CSV 支持选择列、起始行和奇偶行。浏览器安全模型不允许网页直接读取桌面路径。
- DS4 浏览器接口目前包含 `bc/fz/wc/fs/pj` 单人评分和 `pp/pd/qp/qd/cqd` SP1 评分。依赖 `abcp5.exe` 的阶段不运行，也不以近似值替代。
- 输出可以下载为文本文件；用户选择的工具、主题和结果视图保存在本机 `localStorage`，输入内容不持久化。
- Safari/iOS 可在 Worker/WASM 支持的设备上使用；首次打开需要下载 WASM 文件。服务工作线程在 HTTPS 或 localhost 下缓存页面与 WASM，后续可离线启动。

浏览器的高耗时同步任务运行在独立 Worker 中，停止按钮通过终止 Worker 中断计算，不会卡住页面交互。由于当前后端入口是同步调用，进度条显示运行状态而非逐场战斗百分比。
