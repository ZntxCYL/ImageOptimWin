# ImageOptimWin · 原生版

Windows 10/11 x64，C++20 / Win32、CMake、MSVC /MT。完整 PNG、JPEG、GIF、SVG 压缩工具链，SVG 使用 SVGM 0.4.0 safe；无需 .NET、Node.js 或 npm。保留旧版应用图标和中文界面。

## 使用

将 ZIP 完整解压至单独的应用目录，运行 ImageOptim.Win.exe。拖入图片、文件夹或点击“+”选择多个图片，程序自动在后台依次优化。底部可停止任务、清除记录、重新优化或恢复原图。右键支持显示所在目录、重新优化选中记录、恢复和移除。通过右下角菜单调整引擎、独立 PNG/JPEG 画质、元数据处理、优化强度、时间戳和主题。设置沿用 %LOCALAPPDATA%\ImageOptimWin\settings.json；旧版设置可继承。默认无损并保留栅格元数据。

压缩工具只处理临时输入副本。候选通过 XML 或 WIC 格式、尺寸/帧数检查且体积更小才替换。替换前检查文件身份、大小及时间，并使用 ReplaceFileW 建立同卷备份。当前验证版有意将隐藏原图备份留在图片目录，清除记录或退出不删除备份；恢复前会要求确认。取消通过 Job Object 终止当前引擎进程树。有限格式检查不等于完整像素/颜色/动画语义验证；请使用备份素材验证。

## 更新协议

启动时与手动菜单并发检查 GitHub/CNB。原生发布包使用 ImageOptimWin-native-win-x64.zip、native-update-manifest.json、native-update-manifest.sig，沿用原仓库及原 RSA 公钥。下载后校验 SHA-256/长度，独立原生更新器重新验签，严格检查 ZIP 路径及组件、等待旧程序退出、备份旧目录并切换，新程序启动失败则尝试回滚。原生安装目录应单独存放应用，不混入个人文件。旧 WPF 更新器要求 Node.js/SVGO 组件，因此不能直接给它下发精简原生包；旧版通过单独的兼容过渡包完成升级；其中保留真实的旧版 Node/SVGO 文件，但原生程序不会运行它们。后续原生更新使用轻量包。

## 构建与测试

    cmake -S native/windows -B dist/native-build -A x64
    cmake --build dist/native-build --config Release
    ./native/bundle-engines.ps1

构建依赖 nlohmann/json 3.12.0 和 miniz 3.1.2（固定提交/校验值，静态编译，许可证随包）。GitHub Actions 构建、打包、执行四种格式的合成样例回归、RSA 篡改检查、ZIP 路径安全、实际目录切换/回滚及设置往返测试；更新测试使用独立临时密钥，不包含生产签名私钥。

Windows CI 测试产物不等于签名正式 Release；正式发布同时生成轻量原生包（小于 10 MiB）和旧版兼容迁移包（小于 40 MiB），检查完整引擎及测试程序/密钥污染后，用原 RSA 密钥分别签名。新安装请使用轻量包。
