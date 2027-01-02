#!/usr/bin/env bash
# 可选：在 GitHub Codespace（Ubuntu）里用 wine 跑 Windows abcp5.exe 生成对拍样本。
# 从仓库根目录执行：bash openbox/abcp5/probe_codespace.sh
# 需要仓库 abcp/ 下有 abcp5.exe、model4.onnx、scale.txt、onnxruntime.dll（四件套）。
# 产物：abcp/probe_result.txt（"<分数> <duo>" 行，供与网页版逐行对拍）。
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT/abcp"
cp -f "$ROOT/openbox/abcp5/probe_input.txt" ./probe_input.txt

if ! command -v wine64 >/dev/null 2>&1 && ! command -v wine >/dev/null 2>&1; then
  sudo apt-get update -qq
  sudo apt-get install -y -qq wine64 || sudo apt-get install -y -qq wine
fi
WINE="$(command -v wine64 || command -v wine)"

# onnxruntime.dll 1.24.2 依赖 MSVCP140/VCRUNTIME140 等 VC++ 2015-2022 运行库
if ! command -v winetricks >/dev/null 2>&1; then
  sudo apt-get install -y -qq winetricks || true
fi
export WINEPREFIX="$ROOT/abcp/.wine_prefix"
export WINEDEBUG=-all
if command -v winetricks >/dev/null 2>&1; then
  winetricks -q vcrun2022 || echo "[WARN] vcrun2022 安装失败，若 exe 报缺 DLL 请手动装 VC Redist"
fi

"$WINE" ./abcp5.exe model4.onnx probe_input.txt scale.txt 4 0 probe_result.txt
echo "=== 对拍样本 abcp/probe_result.txt ==="
cat probe_result.txt
