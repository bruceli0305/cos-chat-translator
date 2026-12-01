# cos-chat-translator

协同学院为《激战2》Windows x64 客户端开发的 Nexus 插件。

- [使用说明](nexus-addon/ChatTranslator/README.md)
- [正式版下载](https://github.com/bruceli0305/cos-chat-translator/releases)

## 从源码构建

当前源码版本为 **v0.5.34**。构建需要 Visual Studio 的 v145 x64 C++ 工具链、Windows SDK 和 PowerShell。回归测试另需 Node.js。从仓库根目录运行：

    ./nexus-addon/ChatTranslator/build.ps1 -Test

DLL 和第三方许可说明生成在 nexus-addon/ChatTranslator/build/。脚本会获取固定版本的 Nexus API 头文件和许可，Dear ImGui 1.80 源码及其 MIT 许可已随仓库提供。

仓库内含独立网络助手源码、游戏链接资料快照及公开术语的离线回退字段。术语回退仅包含协同学院已公开的中英文和备注，用于插件翻译上下文。
