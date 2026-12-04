# ImageOptimWin v1 原生架构实验（非正式版）

采用 C++20 / Win32、CMake、MSVC /MT，沿用应用图标。PNG/JPEG/GIF/SVG 默认无损，SVGM 0.4.0 safe，无 .NET / Node.js。保守地默认保留栅格图片元数据；有损压缩从菜单手动启用（质量 80）。已接入后台批处理、停止、清除、再优化、选中项恢复。图片路径使用 Unicode。

每个引擎只处理临时副本；候选经过 XML 或 WIC 格式、尺寸/帧数检查，再择小。替换前检查文件身份、大小与时间；同卷 ReplaceFile 创建原图备份。实验版把隐藏备份留在原图目录，即使清除记录或退出也不会删除，避免实验版本造成不可逆损失。取消当前引擎通过 Windows Job Object 终止子进程树。恢复前需要确认；不要直接用于不可替代的素材。文件检查与替换之间仍有极短的并发修改窗口，检查不是完整像素验证。

尚未完成：正式界面/主题、细化引擎设置与持久化、设置迁移、目录递归、多任务并行、签名双源自动更新与跨架构回滚。当前一次处理一个图片，不能作为 v0.9.6 的自动升级包。

Windows 构建（CMake + MSVC）：

    cmake -S native/windows -B dist/native-build -A x64
    cmake --build dist/native-build --config Release
    ./native/bundle-engines.ps1

将 Release 下的 ImageOptimNativeProbe.exe 复制到 dist/native-preview，与 tools 同目录。测试使用合成样例，CI 包含原生压缩/恢复/取消与 SVG 像素比较。有限样例不保证任意文件的语义、颜色管理、动画、字体及嵌入场景一致性。

只在 experiment/native-v1 分支生成 CI Artifacts，不创建正式 Release，不同步 CNB，不影响 main/latest。
