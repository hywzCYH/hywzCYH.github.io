@echo off
REM 在 Windows x64 上生成 ABCP5 对拍样本（与仓库 abcp/ 四件套同目录运行）
REM 用法：把本文件、probe_input.txt 放进 abcp/ 目录（含 abcp5.exe / model4.onnx /
REM       scale.txt / onnxruntime.dll），双击或命令行执行；产物 probe_result.txt 请发回。
cd /d "%~dp0"
abcp5.exe model4.onnx probe_input.txt scale.txt 4 0 probe_result.txt
echo.
echo 完成：probe_result.txt 已生成（"<分数> <duo>" 行）
pause
