# ImageOptimWin v1 原生架构实验（不用于生产）

原型采用 C++20 / Win32、CMake、MSVC /MT，沿用现有应用图标。参考 SpineJsonOptimizer 的原生编译方式，不修改当前 WPF 稳定版。当前只包含 SVG 候选文件体积验证：选择或拖入 SVG，使用固定 SVGM v0.4.0 safe 模式，临时目录输出；不修改、覆盖或保存原图，候选文件在验证后删除。尚未迁移其他图片格式、后台队列、取消操作、主题、偏好设置、备份恢复、RSA/双源自动更新。实验 UI 同步等待单个引擎最多约 15 秒，不能当作成品。

选择 SVGM 的原因：官方 Windows x64 ZIP 830981 字节，官方 OXVG v0.0.10 完整 Windows x64 CLI 26000896 字节（包含额外功能）。SVGCleaner 0.9.5 更小但版本较旧。SVGM 采用 MIT/Apache-2.0，测试后再决定正式引擎。下载固定 SHA-256 的原生引擎，用户侧不需要 Node.js。

Windows 实验构建（需 CMake 和 MSVC）：

    cmake -S native/windows -B dist/native-build -A x64
    cmake --build dist/native-build --config Release

将已验证的 svgm.exe 放到原型旁的 tools 目录。native/tests/svg_probe.py 对合成 SVG 测量体积、检查源文件未变和 XML 输出，并可使用 Chrome/Edge 检查渲染像素。样本通过不代表任意 SVG 的语义、字体、动画、外部资源或嵌入场景等价。正式产品需补充真实资产、大规模回归和跨架构更新验证。

独立实验流水线只在 experiment/native-v1 分支运行，不创建 GitHub Release，不签名发布，不同步 CNB，不影响 latest。
