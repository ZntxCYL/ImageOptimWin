## ImageOptimWin v1.0.0 · 原生 C++ / Win32

- 全原生 Windows x64 主程序和独立更新器，无需安装 .NET、Node.js 或 npm。
- 完整内置 PNG、JPEG、GIF、SVG 优化工具，SVGM 替代 SVGO；支持无损及可选有损。
- 中文界面、批处理、原图备份恢复、设置继承、GitHub/CNB 双源更新、RSA/SHA-256 完整性验证。
- 原生完整离线包体积显著缩小。请将 ZIP 完整解压至独立应用目录。

**新安装请下载 ImageOptimWin-native-win-x64.zip。**

ImageOptimWin-win-x64-Bundled.zip 专供 v0.9.x 旧客户端的一次性兼容迁移，含原有 Node/SVGO 文件以满足旧更新器的检查；新版不调用这些文件。之后原生客户端更新会使用轻量原生包。亦可手动下载轻量包并解压至新目录，设置会继承。

已进行 Windows CI 压缩/恢复和更新安装回归验证。请保留重要素材的独立备份；不同 Windows 实机环境、真实素材和界面显示仍可能存在差异。
