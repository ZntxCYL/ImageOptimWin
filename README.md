# ImageOptimWin

非官方 Windows 图片优化工具，交互参考 macOS ImageOptim。v1 使用 C++20 / 原生 Win32，完整离线包不依赖 .NET、Node.js 或 npm。支持 Windows 10/11 x64。

## 下载

- GitHub 正式发布：https://github.com/ZntxCYL/ImageOptimWin/releases/latest
- 腾讯 CNB 国内镜像：https://cnb.cool/ZntxCYL/ImageOptimWin

新安装选择 **ImageOptimWin-native-win-x64.zip**，完整解压至独立目录并运行 ImageOptim.Win.exe。正式版本以 Release 为准。旧 v0.9.x 客户端的一次性升级会使用 ImageOptimWin-win-x64-Bundled.zip 兼容包；它包含旧更新器所要求的真实 Node/SVGO 文件，新版不调用这些文件。后续更新使用轻量原生包。

| 格式 | 内置引擎 |
| --- | --- |
| PNG | OxiPNG、pngquant（可选有损） |
| JPEG | JPEGOptim、MozJPEG |
| GIF | Gifsicle |
| SVG | SVGM safe |

中文界面、拖入文件/文件夹、后台批处理、取消、重新优化、结果统计、备份与恢复、深浅色主题和偏好设置。设置与旧版兼容。只在有效候选更小时替换原图；首次使用请先测试素材副本。隐藏备份保存在原图目录，清除记录不会删除备份。

## 构建

开发环境：Windows x64、Visual Studio C++ 工具链、CMake 3.24+、Python 3，以及构建时网络连接。双击 build-windows.cmd，或在 PowerShell 中运行 ./native/build.ps1。

生成 dist/ImageOptimWin-native-win-x64.zip。运行软件本身不需要任何上述开发工具。

GitHub Actions 的 Native Windows build and signed release 工作流执行完整 Windows 回归和打包。版本号统一在 native/VERSION。v1+ 标签触发两个发布包的 RSA 签名与正式发布；私钥仍由现有 GitHub Actions Secret 管理，不进入源码、ZIP 或 CNB。

## 更新与许可

GitHub/CNB 双源并发检查，下载后校验 RSA 签名和 SHA-256。独立原生更新器重新验签、检查 ZIP 路径和组件、备份旧目录、等待新程序健康确认并在失败时尝试回滚。CNB 自动镜像可能晚于 GitHub。

- [原生版使用及开发说明](native/README.md)
- [第三方引擎与许可证](native/THIRD_PARTY.md)
- [更新记录](CHANGELOG.md)
- [旧 WPF 版 v0.9.6](https://github.com/ZntxCYL/ImageOptimWin/tree/v0.9.6)

旧版 C# 源码保留作历史参考，不参与原生发布包构建。本项目不是 ImageOptim 官方移植版。使用前请备份重要图片；有限测试不保证所有真实素材和系统环境均无差异。
