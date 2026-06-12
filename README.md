---

# TimeBridge-AI

> 原生 AI 聊天客户端，可运行于 **Windows 95 / 98 / Me**  
> 支持 DeepSeek、OpenAI、Moonshot (Kimi)、智谱 GLM 及所有 OpenAI 兼容接口  
> 流式响应 · Markdown 渲染 · 完全自绘制 UI  
> **单个原生 EXE，无 .NET / 无现代运行时**

---

## 📌 为何采用这种架构

Win9x 上的难点**并非 UI** —— 而是 **HTTPS**。  
每个现代 AI API 都要求 TLS 1.2+ 配合 ECDHE/AES-GCM 加密套件，而 Win9x 自带的 TLS 栈（WinInet / SChannel）最高只支持 SSL3 / TLS 1.0，握手必然被所有服务端拒绝。

**解决之道**：我们在用户态自行实现 TLS —— 使用裁剪后的 [mbedTLS] 库，运行在原生 Winsock2 TCP Socket 之上。整个程序完全不触碰系统的 TLS 提供程序。

其余部分则严格遵循 Win9x API 范围：  
`IPv4-only gethostbyname`、ANSI API、`GetTickCount`、GDI 自绘制、RichEdit 渲染。

---

## 📁 项目结构

```
TimeBridge-AI/
├─ src/
│  ├─ str.[ch]           动态长度字节缓冲区（杜绝 strcpy）
│  ├─ json.[ch]          微型递归下降 JSON 解析器 + 构造器
│  ├─ compat.[ch]        Win9x 兼容层、OS 检测
│  ├─ config.[ch]        INI 加载/保存、内置供应商模板、密钥混淆
│  ├─ net.[ch]           Winsock2 TCP + 用户态 mbedTLS（关键层）
│  ├─ http.[ch]          HTTP/1.1 + 分块传输 + SSE 解析
│  ├─ agent.[ch]         聊天会话模型 + OpenAI 兼容请求编排
│  ├─ mdrtf.[ch]         Markdown → RTF 转换 + 代码页转换
│  ├─ worker.[ch]        后台请求线程（PostMessage 桥接 UI）
│  ├─ ui.c               主窗口、自绘制聊天界面、设置对话框
│  ├─ app.rc             设置对话框资源
│  ├─ resource.h         控件/菜单 ID
│  └─ mbedtls_config.h   裁剪后的 mbedTLS 配置（TLS1.2 + ECDHE+AES-GCM）
├─ Makefile.wat          Open Watcom 构建（推荐）
├─ Makefile.vc6          Visual C++ 6.0 构建（备选）
├─ third_party/          放置 mbedTLS 源码
└─ assets/               cacert.pem（与 EXE 一同分发）
```

---

## 🧱 分层设计

```
            +---------------------------------------------+
   UI 线程  |  ui.c  （窗口、RichEdit、自绘制）             |
            +----------------------^----------------------+
                                 │ PostMessage(WM_AGENT_*)
            +----------------------+----------------------+
 工作线程   |  worker.c  （单请求线程，绝不触碰 GUI）        |
            +----------------------^----------------------+
                                 │ 回调 (on_token/on_done)
            +----------------------+----------------------+
            |  agent.c   会话管理 + OpenAI 兼容请求体       |
            +----------------------^----------------------+
            |  http.c    HTTP/1.1 + SSE 组帧               |
            +----------------------^----------------------+
            |  net.c     Winsock2 TCP + mbedTLS 握手       |
            +---------------------------------------------+
```

> **核心稳定性规则**：只有 UI 线程能接触 GDI 对象。工作线程仅通过 `PostMessage` 报告进度，保证窗口响应性并避免跨线程 GDI 损坏。

---

## 🔧 构建前提

### 1. 获取 mbedTLS

下载 mbedTLS **3.x** 版本，解压后目录结构为：

```
third_party/mbedtls/include/mbedtls/*.h
third_party/mbedtls/library/*.c
```

> 若使用其他版本，请调整 Makefile 中的 `TLS_OBJS` 列表。提供的 `mbedtls_config.h` 已将库裁剪为仅包含现代端点所需的 TLS 1.2 客户端加密套件。

### 2. 选择编译器

| 编译器 | 说明 |
|--------|------|
| **Open Watcom C/C++**（推荐） | 持续维护，支持 C99，完美生成 Win9x PE |
| **Visual C++ 6.0**（备选） | 原生 Win9x 工具链，静态链接 `/MT`，无 NT 依赖 |

> ❌ 现代 MSVC **不可用** —— 其 CRT 会调用 `EncodePointer`、`GetTickCount64` 等 Win9x 不存在的函数，导致加载崩溃。

### 3. 获取 CA 证书包

为了实现**单文件 EXE**，证书包被编译进二进制：

```bash
python tools/embed_ca.py cacert.pem > src/cacert_data.h
```

- 仓库中附带了一个**空**的 `cacert_data.h` 占位符，仅用于保证项目可直接编译。
- **无需重新编译即可更新根证书**：若 EXE 同目录下存在 `cacert.pem` 文件，运行时会**额外加载**（与嵌入证书合并）。
- 最后手段：`工具 → 允许不安全的 TLS` 会禁用验证（状态栏有明显警告）—— 请避免。

---

## 🏗️ 构建

### Open Watcom

```bash
wmake -f Makefile.wat
```

### Visual C++ 6.0

```bash
nmake -f Makefile.vc6
```

两者均在项目根目录生成 `TimeBridge-AI.exe`，中间文件位于 `build/`。  
清理：`wmake -f Makefile.wat clean`（或 nmake 对应命令）。

---

## 🚀 运行

1. 将 `TimeBridge-AI.exe` 复制到 Win9x 物理机或虚拟机。  
   （若构建时已嵌入 CA 证书，则**仅需这一个文件**）
2. **Win95 额外步骤**：安装 Winsock 2 Update（`w95ws2setup.exe`）以及 RichEdit/公共控件可再发行组件。Win98/Me 已包含。
3. 启动程序，打开 `工具 → 供应商 / API 密钥`，选择供应商，粘贴 API 密钥，点击**保存**。
4. 输入消息，按**发送**或 `Ctrl+Enter`。  
   响应将流式返回并渲染为 Markdown。**新建对话**清空历史；工具栏下拉列表可实时切换供应商。

首次运行会在 EXE 同目录下生成 `agent.ini`（存储设置）。  
API 密钥以 XOR + 十六进制混淆形式存储（非加密，仅避免明文暴露）。

> **单文件提示**：EXE 静态链接 CRT，无需附带运行时 DLL。`riched20.dll` 和公共控件是 Win98/Me 的一部分。`agent.ini` 运行时创建。外置 `cacert.pem` 仅为可选的证书更新源。

---

## 🔁 切换 / 添加供应商

大多数供应商兼容 OpenAI `/chat/completions`，因此一个供应商就是纯配置：  
`host`、`port`、`path`、`model`、`api_key`、`stream`。

首次运行会自动创建内置默认供应商（DeepSeek、OpenAI、Moonshot、智谱），密钥为空。  
可在设置对话框中编辑，或手动编辑 `agent.ini`：

```ini
[general]
active=deepseek

[provider.deepseek]
label=DeepSeek
host=api.deepseek.com
port=443
path=/chat/completions
model=deepseek-chat
stream=1
api_key=<通过设置对话框填写>
```

---

## 🧪 在模拟 / 真实硬件上测试

推荐环境：**86Box** 或 **PCem**（周期精确模拟）运行 **Windows 98 SE**。  
VMware/VirtualBox 也可用于功能测试。

重点检查项：

- ✅ **TLS 握手**是否成功（状态栏会显示 mbedTLS 诊断信息）
- ✅ **长时间运行的 GDI 资源**：Win9x GDI 堆很小，确保 Pen/Brush/Font 都正确释放
- ✅ **低内存行为**（32–64 MB）：`session_trim` 将历史限制为 40 条消息
- ✅ **网络恢复**：中途断开网络，工作线程应报超时/IO 错误，UI 回到就绪状态

---

## ⚠️ 已知限制

| 限制项 | 说明 |
|--------|------|
| 表情符号 / 罕见字形 | 若无对应字体则无法渲染；中文 Win9x（CP936/GBK）下 CJK 正常 |
| TLS 1.3 | 默认关闭（TLS 1.2 已足够，且对老 CPU 更友好）；可按需在 `mbedtls_config.h` 中启用 |
| 熵源 | Win9x 无现代 RNG，PRNG 由 mbedTLS 熵 + pid + tick 种子。对客户端安全场景足够 |
| 工具/函数调用 | 尚未实现（本程序为聊天客户端） |

---

## 🛠️ 备选方案：若用户态 TLS 实在无法工作

如果某特定供应商或某台 Win95 机器始终无法完成 mbedTLS 握手，可以在局域网中的一台现代机器上运行 TLS 终结代理（如 `stunnel`），然后在 TimeBridge-AI 中配置一个指向该代理的**纯 HTTP** 供应商配置文件。

这会牺牲“纯 Win9x”但保证连通性。net/http 层无需修改，只需改变 `host`/`port` 并关闭 `stream` 的 TLS。

---

[mbedTLS]: https://github.com/Mbed-TLS/mbedtls
