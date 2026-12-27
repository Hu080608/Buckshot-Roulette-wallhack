# 🎯 Buckshot Radar · 轮盘弹序

### 在轮盘扣下扳机之前，先看清下一发。

Steam 版《恶魔轮盘》（Buckshot Roulette）的 **C++17 原生、只读外部内存**弹序覆盖层。

![version](https://img.shields.io/badge/version-v1.1.2-f97316)
![platform](https://img.shields.io/badge/Windows-x64-3b82f6)
![C++](https://img.shields.io/badge/C%2B%2B-17-00599c)
![read-only](https://img.shields.io/badge/memory-read--only-22c55e)
![startup](https://img.shields.io/badge/autostart-none-64748b)

> 🔐 **权限要求：必须以管理员身份运行。** 请右键 `BuckshotRadar.exe`，选择 **“以管理员身份运行”** 并确认 UAC。非管理员启动会被程序拒绝并提示退出。详见[使用说明](#-使用说明)。

[⬇️ 最新 Release](https://github.com/Hu080608/Buckshot-Roulette-wallhack/releases/latest) · [🧪 实机验证](docs/VERIFICATION.md) · [⚠️ 风险与边界](docs/RISKS.md) · [📣 宣传素材](docs/PROMOTION.md)

![Buckshot Radar 实机弹序面板：剩余四发，实弹、实弹、实弹、空弹](docs/evidence/v112_live_overlay.png)

*实机单人模式：消耗首枚空弹后，面板自动刷新为剩余四发 `LLLB`——实弹、实弹、实弹、空弹。*

## ✨ 亮点与优势

- **🎯 看清真实击发顺序**：高亮“下一发”，用实弹暖红、空弹冰蓝逐发显示剩余弹匣，弹匣余量与当前第几发一目了然。
- **🧠 不靠长度或地址猜身份**：核对 Godot `ArrayPrivate` 的强引用归属，选中被真实消耗的队列，而不是装填前的展示蓝图。即使两者长度相同、内容不同，甚至真队列的堆地址更低，也不会选错。
- **🔄 全程动态更新**：空弹、实弹、逆变器翻转、最后单枚、仅两枚的短弹匣、数组搬移、清空、自动重装都会刷新；底部“刷新”会重新核对身份，不会跳回旧蓝图。
- **🎮 单人 + 多人房主**：自动识别模式，不需填 PID、地址或偏移。多人模式仅支持房主本机；普通客户端本地没有真实隐藏队列，不在支持范围。
- **🪟 专为游戏设计的 Overlay**：默认显示，`Ctrl+Q` 显隐，按住标题拖动，正文鼠标穿透、不抢游戏焦点；附带可点击的“刷新”按钮。
- **🪶 原生、轻量、只读**：Win32 + GDI+ + PSAPI，C++17 静态编译，无第三方运行库；稳定阶段每 50 ms 只读几十字节。不注入、不写游戏内存、不改游戏文件、不联网、无自启动。
- **🧯 不确定就不显示**：权限失败、版本不匹配、装填未完成或归属有歧义时保持等待/搜索，不输出猜测顺序，不崩溃或卡住游戏。

## 🔐 权限要求

**必须以管理员身份运行本工具。**

1. 先退出任何旧版 `BuckshotRadar.exe`。
2. 在资源管理器中右键 `bin\BuckshotRadar.exe` → **以管理员身份运行** → 在 UAC 对话框选择“是”。
3. 在终端启动时，也必须使用**以管理员身份运行**的 PowerShell、Windows Terminal 或命令提示符：`Start-Process .\bin\BuckshotRadar.exe -Verb RunAs`。
4. 如果面板显示“需要管理员”，或日志出现 `OpenProcess(...) denied ... Win32=5`，请退出后按上述方式以管理员身份重新启动，再点击“刷新”。同时确认游戏进程仍在运行。

程序启动时会检查管理员令牌；**非管理员会弹出提示并退出，不进入读取状态**。因此无需尝试“用普通权限运行”，也不要通过修改完整性标签、降低游戏权限或绕过系统安全策略来规避权限要求。不要把本工具复制到游戏目录运行，也不需要修改游戏。

![最终 v1.1.2 在非管理员启动时的强制权限提示](docs/evidence/v112_admin_gate_required.png)

## 🚀 使用说明

1. 通过 Steam 正常启动《Buckshot Roulette》。支持 **单人模式**，以及 **多人模式的房主**；游戏界面语言不限。
2. **以管理员身份运行** `bin\BuckshotRadar.exe`（见上一节）。
3. 面板默认可见。`Ctrl+Q` 显示/隐藏；单独按 `Q` 不会触发。按住顶部标题区域可拖动面板；正文与弹序卡片不拦截游戏鼠标，底部“刷新”按钮可点击。
4. 等待状态自动变为 **实时**。弹序从左到右就是下一发到最后一发的击发顺序。
5. 弹匣打空后面板显示“等待下一轮”；新一轮装填及最终洗牌完成后自动更新，无需重启。

| 状态 | 含义 |
|---|---|
| 实时 | 当前显示的是已确认的剩余击发顺序；第 1 发为下一发 |
| 正在定位弹匣 | 游戏刚启动、仍在菜单或装填/洗牌尚未完成；不显示猜测值 |
| 等待下一轮 | 上个弹匣已清空或释放，正在等待新一轮装填 |
| 等待游戏 | 尚未找到 `Buckshot Roulette.exe`；启动游戏后自动附加 |
| 需要管理员 | 读取权限被拒绝；必须退出后以管理员身份重新启动 |

**日志**：`bin\logs\BuckshotRadar.log`（程序旁）。

**只读探针**（同样需要管理员权限的终端）：`bin\radar_probe.exe --pid <PID> --seconds 30`。

## 🎯 支持范围

| 环境 | 支持情况 |
|---|---|
| Steam x64《Buckshot Roulette》`v2.2.0.6` / Godot `4.1.1` | ✅ 已实测 |
| 单人模式本地 `ShellSpawner.sequenceArray` | ✅ 支持，最终队列就绪后显示 |
| 多人模式 **房主** 的 `sequence_in_shotgun` | ✅ 支持 |
| 多人模式普通客户端 | ❌ 不支持：客户端公开字典不含真实随机顺序，本工具不读网络包、不破协议 |
| 其他游戏版本、其他平台（如 itch.io / Linux / 32 位） | ❌ 未支持；Godot 更新可能改变结构 |
| 除 `"live"`（实弹）与 `"blank"`（空弹）外的其他弹种 | ❌ 未观察到也未支持；遇到未知字符串不会猜测 |

**只读不等于零风险。** 本工具打开游戏句柄并读取私有内存，公开对局使用前请确认规则允许；不提供反检测。详见 [docs/RISKS.md](docs/RISKS.md)。

## 🧠 实现原理

- **外部只读**：用 Toolhelp32 找到 Steam 版进程，只请求 `PROCESS_VM_READ` 等只读权限，通过 `VirtualQueryEx` / `ReadProcessMemory` 读取已提交的私有可读区；不注入 DLL、不建远程线程、不写内存、不联网。
- **定位真实数组**：Godot 4.1 的 `Array[String]` 元素是 24 字节 `Variant`，字符串元素指向 UTF-32LE 的 `"live"` / `"blank"` 数据。程序只接收带合法 `CowData` 头（引用计数、逻辑长度）的向量，并按逻辑长度读取，避免被残留内存干扰。
- **区分真队列与蓝图（v1.1.2 修复）**：确认候选 `Array` 的 `ArrayPrivate` 包装，并统计指向同一包装的有效强引用。稳定后 `tempSequence` 蓝图只有 `array_refs=1`；真正被击发消费的 `sequenceArray` 同时被 `seq` 别名引用，实测 `array_refs=2`。**恰好一个候选项为 2 时才认定为真队列**；长度、内容或地址高低都不参与身份判断。
- **等待最终洗牌**：装填动画期间蓝图与副本可能相同或仍在变化；程序等待最终洗牌完成并稳定后再发布顺序。
- **动态生命周期**：稳定跟踪时读取真队列头与内容，任何内容变化立即更新；旧向量头失效时，若原长度大于 1，会把它当作 Godot 搬移，重新扫描并按所有权找回缩短后的数组；若原长度是最后的 1 枚，则清空显示并等待蓝图地址被新一轮替换，再全扫重新定位。
- **地址不写死**：每次装填、搬移、刷新都会重新扫描；日志里的十六进制地址只是观测证据，不在程序常量中。

## 🧪 实机验证

证据来自最终 v1.1.2 原生只读引擎的真实运行，完整步骤、日志摘录与限制见 [docs/VERIFICATION.md](docs/VERIFICATION.md)。

| 阶段 | 真队列（强引用归属） | 蓝图（未消费） | 验证结果 |
|---|---|---|---|
| 初始装填 | `BLB`，`array_refs=2` | `LBB`，`array_refs=1` | 探针实时输出 `BLB` |
| 空弹 → 搬迁 | `LB`，`array_refs=2` | `LBB` | 自动更新，未误认蓝图 |
| 手工刷新 | 全扫后仍选 `LB`（`refs=2`） | `LBB` | 刷新不跳回蓝图 |
| 实弹 → 最后单枚 | 搬迁到更低地址的 `B`，`refs=2` | `LBB` | 最后一枚识别正确；打空后清空等待 |
| 自动重装后的关键反例 | `BLLLB @ 0x1FF50CFCD40`，`refs=2` | `LLLBB @ 0x1FF50D00940`，`refs=1` | **同长度、真队列地址更低**，仍选对真队列 |
| 对真实队列打首枚空弹 | `BLLLB → LLLB`，下一发实弹 | 蓝图保持 `LLLBB` | 面板显示剩余 `LLLB`（即仓库主图） |

单元测试覆盖低地址真实队列、同长度不同内容、旧包装残留、错误 typed、无包装与双 `refs=2` 歧义；运行 `bin\sequence_tests.exe` 全部通过。**边界**：未做长期多局随机统计、帧率示波器级测量或逐一实机覆盖所有道具/随机分支，不能宣称“所有场景 100% 已实机验收”。

## 🛠️ 编译

**工具链**：Windows 10/11 x64；MinGW-w64 GCC/G++ 16.1.0（实测）；CMake ≥ 3.20（可选）；纯 Win32 + GDI+ + PSAPI，静态链接。

在项目根目录的 PowerShell 中：

```powershell
# 编译主程序、探针和测试
New-Item -ItemType Directory -Force build | Out-Null
g++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Isrc `
  src\main.cpp src\radar_engine.cpp src\overlay.cpp src\sequence.cpp src\process_memory.cpp src\log.cpp `
  -o build\BuckshotRadar.exe -mwindows -municode -static -static-libgcc -static-libstdc++ -lgdiplus -lpsapi -pthread
g++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Isrc `
  tools\radar_probe.cpp src\radar_engine.cpp src\sequence.cpp src\process_memory.cpp src\log.cpp `
  -o build\radar_probe.exe -static -lpsapi -pthread
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Isrc tests\sequence_tests.cpp src\sequence.cpp -o build\sequence_tests.exe

# 单元测试
.\build\sequence_tests.exe

# 可选：CMake 构建
cmake -S . -B build-cmake -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build-cmake
ctest --test-dir build-cmake --output-on-failure
```

编译后按需将 `build\*.exe` 放入 `bin\`。主程序与读取探针必须在管理员权限下运行；纯逻辑单元测试只用于开发验证，不访问游戏进程。发布包**不包含**开机启动脚本、计划任务、服务或注册表项。

## 📁 工程结构

```
BuckshotRadar-v1.1.2/
├─ bin/                        预编译程序：BuckshotRadar.exe、radar_probe.exe、sequence_tests.exe
├─ src/
│  ├─ main.cpp                 Win32 入口、管理员检查、Ctrl+Q、UI 定时器
│  ├─ overlay.cpp/.hpp         GDI+ 分层透明窗口、弹形卡片、拖动、刷新按钮
│  ├─ radar_engine.cpp/.hpp    后台读取线程与单人/多人状态机
│  ├─ sequence.cpp/.hpp        并行内存扫描、Variant/CowData/ArrayPrivate 解析
│  ├─ process_memory.cpp/.hpp  找到进程、只读打开、内存读取
│  └─ log.cpp/.hpp             线程安全滚动日志
├─ tools/radar_probe.cpp       只读命令行探针
├─ tests/sequence_tests.cpp    合成内存源回归测试
├─ docs/
│  ├─ VERIFICATION.md          实机验证、证据与边界
│  ├─ RISKS.md                 权限要求、合规与排障
│  ├─ PROMOTION.md             项目介绍与发布文案
│  └─ evidence/                截图与原始日志摘录
├─ CMakeLists.txt
├─ SHA256SUMS.txt
├─ CHANGELOG.md
└─ README.md
```

## ⚠️ 风险与使用边界

- **管理员权限是硬性要求**：本工具只读打开游戏进程，但仍需遵循 Windows 权限与 UAC；不要尝试绕过权限控制。
- **游戏条款与公平性**：这是读取隐藏信息的辅助工具，不是官方功能。在公开多人对局中使用可能违反 Steam/游戏条款、赛事规则或当地法律，并可能被检测、踢出或封禁。仅在你有权使用辅助的离线/私人环境使用，本工具不提供反检测或隐身。
- **版本敏感**：仅针对实测的 Steam x64 `v2.2.0.6`。游戏更新后结构可能变化；定位失败时程序只显示搜索并写日志，需要重新验证。
- **普通联机客户端不可用**：不要用于在线客户端窃取/推断其他玩家本机数据；工具不解析网络流量。
- **性能边界**：全扫只在定位、搬移、重载或手工刷新时发生（实测约 1.7–1.8 秒，多线程两遍只读），稳定跟踪很轻，但不等同于经过专业仪表测量的“零帧率影响”。
- **无自启动**：不会随游戏或 Windows 自动启动，每次由你手动以管理员身份运行；全局 `Ctrl+Q` 在游戏有焦点时同样生效，属于预期热键行为。

完整合规、故障排查与替代思路见 [docs/RISKS.md](docs/RISKS.md)；功能迭代见 [CHANGELOG.md](CHANGELOG.md)。
