# TimeBridge-AI 项目介绍

## 🧩 一句话概括

**TimeBridge-AI** 是一个能在 **Windows 95 / 98 / Me** 上原生运行的 AI 聊天客户端，支持 DeepSeek、OpenAI、Moonshot、智谱 GLM 等所有 OpenAI 兼容接口。单 EXE 文件，无 .NET、无现代运行时，完美穿越四分之一个世纪的时间鸿沟。

---

![屏幕截图描述](https://github.com/Bitlxc/TimeBridge-AI/raw/main/屏幕截图%202026-06-12%20204147.png)

## ✨ 核心亮点

| 特性 | 说明 |
|------|------|
| 🪟 **原生 Win9x 支持** | 在 Windows 95 / 98 / Me 上直接运行，无需任何模拟层或兼容模式 |
| 🔐 **用户态 TLS 1.2** | 自行实现 HTTPS 握手（基于 mbedTLS），绕过 Win9x 过时的安全栈 |
| 📡 **流式对话** | 真正的 SSE 流式响应，逐字输出，体验丝滑 |
| 📝 **Markdown 渲染** | 将 AI 返回的 Markdown 实时转换为 RichEdit 可显示的 RTF |
| 🎨 **纯 GDI 自绘制** | 不使用主题引擎，窗口控件完全手绘，体积小巧 |
| ⚙️ **OpenAI 兼容** | 任何支持 `/chat/completions` 接口的服务均可接入 |
| 🔌 **零依赖部署** | 单个 EXE 文件 + 可选的 CA 证书包，无 DLL 地狱 |
| 💾 **配置本地化** | API 密钥经混淆存储于 INI 文件，不依赖注册表 |

---

## 🧠 技术架构（为什么它能跑在 Win9x 上）

### 硬骨头：HTTPS
Windows 9x 自带的 Internet Explorer 和 WinInet 仅支持 SSL 3.0 / TLS 1.0，且不支持现代 AI API 所要求的 ECDHE 和 AES-GCM 加密套件。直接调用系统 WinHTTP 或 WinInet 必然握手失败。

### 突破口：用户态 TLS
- 项目绕过系统 TLS 提供程序，在用户态集成 **mbedTLS** 库
- 基于原生 **Winsock2** 的 TCP Socket 进行底层通信
- 手动完成 TLS 1.2 握手、证书验证、加密传输

### 多线程隔离
- **工作线程**：执行阻塞的网络 I/O 和 TLS 操作
- **UI 线程**：只通过 `PostMessage` 接收数据，绝不触碰 GDI 对象
- 这是避免 Win9x 上 GDI 崩溃和窗口卡顿的关键设计

### 轻量级组件
- 自研 JSON 解析器（无第三方依赖）
- 自研 Markdown → RTF 转换器（无需浏览器控件）
- 仅依赖系统自带的 `riched20.dll` 和 `comctl32.dll`

---

## 📦 构建与运行

### 支持的工具链
- **Open Watcom C/C++**（推荐）– 现代维护，C99 支持良好
- **Visual C++ 6.0**（备选）– 原汁原味的 Win9x 时代工具

### 运行环境
- 操作系统：Windows 95 (需安装 Winsock 2 更新)、Windows 98、Windows Me
- 内存：32 MB 以上（64 MB 更佳）
- 网络：能够访问目标 AI API 服务端

### 首次使用
1. 下载 `TimeBridge-AI.exe`
2. （可选）下载最新的 `cacert.pem` 放到同目录，用于更新根证书
3. 运行程序，打开“工具 → 供应商 / API 密钥”配置你的 API 密钥
4. 开始对话 🎉

---

## 🔁 支持的供应商

开箱即用内置四个主流 AI 服务商，也支持手动添加任意自定义端点：

| 服务商 | 默认模型 |
|--------|----------|
| DeepSeek | deepseek-chat |
| OpenAI | gpt-3.5-turbo |
| Moonshot (Kimi) | moonshot-v1-8k |
| 智谱 GLM | glm-4-flash |

添加自定义供应商只需在 `agent.ini` 中增加 `[provider.<id>]` 段落，填写 `host`、`port`、`path`、`model` 即可。

---

## 🧪 测试推荐

- **模拟器**：86Box / PCem（周期精确模拟）+ Windows 98 SE
- **虚拟机**：VMware / VirtualBox（功能测试用）
- **真实硬件**：奔腾 MMX ～ 奔腾 III 级别的老机器

---

## ⚠️ 已知局限

- 不支持 Emoji 和部分 Unicode 扩展字符（受限于系统字体）
- 默认未启用 TLS 1.3（如需可自行编译修改配置）
- 未实现函数调用（Function Calling）
- 程序熵源为伪随机数 + 系统 Tick，对客户端应用足够安全

---

## 🧭 项目意义

**TimeBridge-AI** 不仅是一个实用工具，更是一次技术“时间穿越”。它证明了：即使是对 TLS 1.2 和现代 API 的支持，也可以在二十多年前的操作系统上、用极小的代码量优雅实现。对那些仍在使用老硬件进行演示、怀旧、或特殊场景工作的用户，这个项目让 AI 助手也能降临到 Windows 9x 的世界。

---


> “让旧时代的系统，也能听懂未来的声音。” —— TimeBridge-AI
