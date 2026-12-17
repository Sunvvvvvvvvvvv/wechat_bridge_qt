# 微聊搭子（wechat_bridge_qt）

基于 Qt 6 / C++17 的 Windows 微信读屏自动回复工具。程序不修改微信客户端，也不接入微信协议，而是通过截屏、OCR 理解聊天内容，再调用 OpenAI 兼容的大模型生成回复并模拟键盘发送。

## 主要功能

- **微信读屏**：定时截取微信窗口的会话列表、会话标题、消息区和输入区
- **消息识别与差分**：按气泡左右归属和字体大小识别发送者，只处理新消息
- **自动回复**
  - 群聊：结合上下文由模型自行判断是否需要回复、有时可以自然接话
  - 单聊：消息都会交给模型回应
  - 同一会话短时间连发的消息会合并成一次请求
- **模型接入**：兼容 OpenAI Chat Completions 接口，支持普通模型与思考模型
- **人物与记忆**
  - 角色设定、本人称呼、本人画像、说话规则和言行禁忌
  - 会话事实、群事件、长期记忆与共享大脑整理
  - 私聊窗口支持记录上下文，并可在冷场后主动找话题
- **界面私聊**：在软件的私聊页直接以角色身份聊天
- **会话白名单**：只有白名单中的会话才会自动回复
- **日志与配置**：运行日志、模型交互记录；配置集中在 `config.json`

## 构建环境

- Windows 10/11 x64
- Qt 6（Core、Gui、Widgets、Network；开启单元测试时还需要 Qt Test）
- CMake 3.16+ 与支持 C++17 的编译器（MSVC 或 MinGW）
- OCR：
  - 默认使用 Windows 系统 OCR
  - 可选启用 RapidOCR：需要 ONNX Runtime 头文件和 `onnxruntime.dll`，以及 `resources/models/` 下的模型文件；缺少时会自动回退到系统 OCR

推荐直接用 Qt Creator 打开项目根目录下的 `CMakeLists.txt`，选择 Qt 6 Kit 后配置并构建。

命令行示例（路径按本机 Qt 安装位置调整）：

```powershell
cmake -S . -B build -DCMAKE_PREFIX_PATH="C:/Qt/6.10.1/mingw_64"
cmake --build build
```

## 运行与配置

首次运行会在程序所在目录生成或使用以下文件：

- `config.json`：运行配置，默认模板来自 `data/config.json`
- `api_key.txt`：可选，API Key 也可以直接在界面的配置页填写
- `layout.json`：截图区域标定
- `memory/`、`*.jsonl`、`bridge.log` 等：记忆、对话记录和运行日志

基本使用步骤：

1. 打开程序，进入「配置」页填写接口地址、模型名和 API Key
2. 设置角色名、本人称呼、角色设定、说话规则和会话白名单
3. 点击「区域识别」，在微信窗口上框选标题、消息、输入框和会话列表区域
4. 根据需要调整检查间隔等常用参数，点击「保存全部设置」
5. 回到「运行」页启动监控，并开启自动回复

高级调参项（采集节奏、OCR 判定阈值、记忆整理、主动聊天等）位于 `config.json` 的 `advanced` 字段，修改后重启或重新保存配置生效。

## 目录结构

```text
wechat_bridge_qt/
├─ src/                  C++ 源码、界面和核心逻辑
├─ data/
│  ├─ config.json        默认配置模板
│  └─ prompts/           外置提示词模板
├─ resources/
│  ├─ ui/                样式表与图标资源
│  ├─ models/            OCR 模型目录（*.onnx 不随代码仓库分发）
│  └─ onnxruntime/       ONNX Runtime 依赖目录（不随代码仓库分发）
├─ cmake/                构建辅助脚本
├─ docs/                 设计文档
└─ CMakeLists.txt
```

## 注意事项

- `build/`、运行日志、记忆文件、窗口标定、API Key 和 OCR 模型/ONNX Runtime 二进制文件不会提交到 Git 仓库
- 如需完整运行 RapidOCR，请自行准备 ONNX Runtime 和 OCR 模型放入对应目录，或将模型作为 Release 附件单独分发
- 请仅在遵守相关法律法规和微信使用条款的前提下使用本项目
