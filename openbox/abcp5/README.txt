本目录保留为可选输入目录；当前页面优先自动读取仓库根的 abcp/ 目录：
  ../abcp/model4.onnx   ABCP5 的 ONNX 预测模型（仓库 hywzcyh.github.io/abcp/，已存在）
  ../abcp/scale.txt     262 个缩放/归一化数值（已存在）
  ../abcp/input.txt     可选，预测输入（留空 textarea 时自动读取）
也可在 abcp5.html 页面里直接上传 model4.onnx / scale.txt 覆盖。

输入行格式（每行一条预测）：
  130 个原始特征值（逗号或空白分隔） [空格后跟组合名，如 alpha@teamA+beta@teamA]
页面会按 scale.txt 的 x_mean/x_std 标准化后送入模型，输出按 out*y_std+y_mean 换算，
按分数降序、sieve 过滤，写出 result.txt 与 result_without_score.txt。

关于 abcp5.exe（仓库 abcp/abcp5.exe）：
  - onnxruntime.dll 已补齐到仓库 abcp/（实测 ORT 1.24.2，唯一导出 OrtGetApiBase，
    向下兼容 exe 请求的 API 17）；导入表只有 KERNEL32.dll / msvcrt.dll（系统自带）与它，
    C++ 运行库已静态链接。DLL 自身另依赖 VC++ 2015-2022 运行库
    （MSVCP140.dll / VCRUNTIME140.dll 等，缺则装 VC Redist）。四件套齐全。
  - 本机生成对拍样本（Windows x64）：
      abcp5.exe model4.onnx input.txt scale.txt 4 0 result.txt
    input.txt 每行一个 duo（可带首行数量或旧 "score duo" 行），
    result.txt 为 "<分数> <duo>" 行。
  - exe 用法：abcp5.exe model4.onnx input.txt scale.txt thread_count [min_score]
    [output.txt] [--team-upgrade | --no-team-upgrade | --cross-team-upgrade]
  - exe 输入为每行一个 duo（可带首行数量或旧 "score duo" 行），内部由
    extract_feature / Name::get_43 / build 构造 130 维特征（exe 自带完整 COFF 符号表，
    函数名齐全，可据此复刻，无需额外源码）。网页版尚在复刻这一环，纯名字行会明确报错。

## 特征构造复刻（已转正）
  - ds4_core.js：从 DataStructure4.html 抽出的算法核心（KSA / 46 维特征 / 系数表），已逐号验证。
  - duo_features.js：duo 行 → 130 维骨架。前 45 维已确定，后 20 维与互升级待对拍，
    默认置 0 / 关闭，页面状态栏会标注「实验·未校准，仅供对拍」。
  - probe_input.txt（30 组 duo）+ probe_run.bat：把这两个文件复制到仓库 abcp/ 目录
    （与 abcp5.exe / model4.onnx / scale.txt / onnxruntime.dll 同目录），双击 bat，
    生成的 probe_result.txt 即为对拍样本（"<分数> <duo>" 行），发回后可校准剩余 20 维。

## 转正后的使用（与原版 exe 一致）
  - `duo_features.js` 逐语句复刻 predict_mech.cpp，已用 C++ golden 逐号验证
    （199 行 × 130 维 × 3 模式零差异），duo 名字模式现为 abcp5.html 默认。
  - 三模式：team（同队加成，默认）/ no-team / cross，页面下拉框可切。
  - `probe_codespace.sh`：可选，在 GitHub Codespace 里用 wine 跑 exe 生成对拍样本。
  - `ds4_core.js` 保留为参考核心，页面不再加载。
