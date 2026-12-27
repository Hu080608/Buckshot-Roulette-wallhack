# 🎯 Buckshot Radar · 轮盘弹序

### 在轮盘扣下扳机之前，先看清下一发。

Steam 版《恶魔轮盘》（Buckshot Roulette）的 **C++17 原生、只读外部内存**弹序覆盖层

![version](https://img.shields.io/badge/version-v1.1.2-f97316)
![platform](https://img.shields.io/badge/Windows-x64-3b82f6)
![language](https://img.shields.io/badge/C%2B%2B-17-00599c)
![read--only](https://img.shields.io/badge/memory-read--only-22c55e)
![startup](https://img.shields.io/badge/autostart-none-64748b)

[⬇️ 下载最新版](../../releases/latest) · [🚀 快速上手](#2-直接使用) · [🧠 技术原理](#3-单人模式定位原理v110-新) · [🧪 实机验证](docs/VERIFICATION.md) · [⚠️ 使用边界](docs/RISKS.md)

![Buckshot Radar 覆盖在真实游戏画面上的弹序面板](docs/evidence/v111_ctrlq_overlay.png)

> **它是什么？** 一个不抢焦点的透明置顶面板：实时把这一轮真实的击发顺序画出来，下一发、剩余每一发和弹匣余量一眼可见。按一次 `Ctrl+Q` 隐藏，再按一次恢复；按住标题拖动到顺眼的位置即可。
>
> *截图来自实机单人模式历史版本 v1.1.1；v1.1.2 保留同一界面并修复读取身份。读取结果与实际开火逐发对照，证据见[验证记录](docs/VERIFICATION.md)。*

### ✨ 为什么值得用？

| | 亮点 | 说明 |
|---|---|---|
| 🧠 | **读的是真队列，不是猜谜** | v1.1.2 按 Godot `ArrayPrivate` 强引用归属区分真实 `sequenceArray` 与装填前的蓝图；即使两者同长、同内容或堆地址高低反转，也不会认错。 |
| 🔄 | **弹壳减少，面板同步减少** | 空弹、实弹、最后单枚、弹匣清空、自动重装都会重新核对；旧地址失效自动重扫，不把过期顺序留在屏幕上。 |
| 🎯 | **单人与多人房主都能看** | 单人读取 `ShellSpawner.sequenceArray`，多人房主读取字典的 `sequence_in_shotgun` 真值；自动识别模式，无需配置偏移或进程号。 |
| 🪶 | **原生轻量 C++17** | Win32 + GDI+ + PSAPI，静态链接，无第三方运行库；稳定跟踪每 50 ms 只读几十字节，不注入、不 Hook。 |
| 🪟 | **专注游戏体验的 Overlay** | 默认可见、`Ctrl+Q` 全局显隐、标题栏拖动、正文鼠标穿透、不抢键盘焦点；还带一个可随手点击的“刷新”。 |
| 🧯 | **定位失败宁可不显示** | 权限不足、版本不匹配、装填未完成或归属有歧义只显示等待/搜索并写诊断日志，不会把未知内存硬解释为实弹/空弹。 |
| 🔍 | **可复现的验证证据** | 仓库保留只读引擎、探针、单元测试、实机逐发日志和复现步骤——包括本轮修复命中的真实同长低地址反例。 |

> **v1.1.2 修复重点**：旧版在少数轮次把“装填前展示顺序”当成实际弹序，最后一枚、两枚短弹匣或刷新时都可能中招。新版改为核对强引用计数（真队列实测 `array_refs=2`，蓝图 `array_refs=1`），不再按长度或堆地址猜。详细根因与真机对照见[验证记录](docs/VERIFICATION.md)。

> ⚠️ **只读不等于零风险**：仅支持实测的 Steam x64 `v2.2.0.6`；多人仅房主端有效，普通客户端无真实队列可读。公开对局使用前请确认规则允许，本工具不提供反检测。详见[风险说明](docs/RISKS.md)。

---

## 📚 版本与文档

当前最新：**v1.1.2**（2026-12-27）。v1.1.0 新增单人模式；v1.1.1 将显隐热键从 `Q` 改为 **`Ctrl+Q`**，避免截获游戏里的普通 Q；v1.1.2 修复单人实际队列与蓝图混淆。**不注入游戏、不写游戏内存、不改游戏文件、没有自启动、不联网、不读网络包。**

## 1. 这个版本解决什么

v1.0.4 只识别多人房主字典的 `sequence_in_shotgun`。单人战斗使用另一套 `ShellSpawner.sequenceArray`，而且“最后一枚”和“本轮只有两枚”时 Godot 会把数组搬到别的堆地址、并留下很多干扰用的二元字符串数组，旧定位器会漏掉或歧义。

v1.1 系列（v1.1.2 为当前发布版）的做法：

- **单人 / 多人自动区分**：全扫时只把地址前带合法 Godot 4.1 `CowData` 头的 `Array[String]` 当作实锤。启动阶段的假 `LB/BL` 噪声 `rc=0`，不再被误判为多人基线。
- **最后一发不再靠“新出现的单例”猜**：先按 ArrayPrivate 强引用确认**真实活动数组**，再读取它自己的 CowData 逻辑长度头，区分“还剩 1 发”“已打空”或“Godot 搬移换址”。不按长度选数组，也不按地址高低选。
- **两发及短弹匣**：短数组同样由强引用归属确认；旧地址失效后全扫按 `array_refs>=2` 重新定位缩短后的真实数组，不依赖固定地址或旧值缓存。
- **装填完成时机**：`ShellSpawner` 先产生蓝本再复制，最后才在加载动画/对话末尾做两次洗牌。程序只在副本稳定后才发布，避免装填过程中显示洗牌前顺序。
- **清空 / 下一轮**：最后一发后把旧顺序清为“待装填”，只轻量轮询蓝本地址；新一轮替换蓝本后重新全扫并自动显示。

## 2. 直接使用

已编译程序：`bin\BuckshotRadar.exe`（v1.1.2）。运行前先结束旧版 `BuckshotRadar.exe`（尤其是 v1.1.1 及更早版本），只留一个实例。

1. 用 Steam 正常启动游戏。**单人模式**或**多人模式As房主**均可；游戏语言不限（定位依据是内存字符串 `"live"` / `"blank"`，不是界面文字）。
2. 运行 `bin\BuckshotRadar.exe`。若面板显示“权限不足”，请让程序和游戏处于相同的完整性级别（通常同为普通用户；必要时同为管理员）。不要为了本工具修改游戏或反作弊。
3. 默认即显示面板。全局 **Ctrl+Q**：显示/隐藏；单独按 Q 不再触发面板。按住顶部标题区域可拖动，正文点击穿透，不抢游戏键盘鼠标焦点。v1.1.0 的单人实战读数界面见 [v1.1.0 单人模式实机截图](docs/evidence/v110_singleplayer_overlay.png)（该历史截图仍显示旧提示 Q；v1.1.1 已改为 Ctrl+Q，读取逻辑未改）。
4. 等待状态依次是：等待游戏 → 正在定位/等待完整装填 → **实时**（壳形图标按**下一发→最后一发**排列；左侧高亮是当前下一发）→ 弹匣打空后“等待下一轮” → 下一轮装填完成后自动更新。
5. 底部“刷新”让读取线程丢弃当前缓存并重新全扫；v1.1.2 每次重扫都按下面的 `ArrayPrivate` 强引用计数重新确认对象身份，因此即使真队列地址比蓝图低、甚至长度和蓝图相同，也不会刷新成错误的装填前顺序。不写游戏内存。

日志：`bin\logs\BuckshotRadar.log`。诊断探针：`bin\radar_probe.exe --pid <PID> --seconds 30`（只打印状态，没有窗口）。

### 状态说明

| 状态 | 含义 |
|---|---|
| 实时 / 实弹 / 空弹 | 当前显示的是已确认的剩余击发顺序，图标编号 01 为下一发 |
| 搜索/定位中 | 游戏启动、菜单、装填尚未 finalize；不会展示猜测顺序 |
| 等待下一轮 | 真队列已消耗/释放，旧值已清空，正在轮询蓝本地址等新一轮 |
| 需权限 | `OpenProcess` 被系统拒绝，看日志 Win32 错误；程序继续运行不崩溃 |

## 3. 单人模式定位原理（v1.1.0 新）

### 3.1 实际字段

实机核对与游戏逻辑表：

- `ShellSpawner.tempSequence`：按“先所有 live、再所有 blank”生成的蓝本；若本轮 `shufflingArray=true` 会先洗一次。
- `ShellSpawner.sequenceArray`：从蓝本复制；进入牌桌前的最后一步若本轮 `insertingInRandomOrder=true` 会**原地洗两次**。之后击发、倒酒、逆变器都改这个数组。
- `ShellEjectManager.EjectShell`、`ShotgunShooting` 等读取 `sequenceArray[0]` 后调用 `sequenceArray.remove_at(0)`；`ItemInteraction` 的逆变器把 `sequenceArray[0]` 从 live↔blank。

脚本依据来自只读解包的游戏脚本（Godot 4.1.1 PCK 的 `.gd` 为 tokenized 格式；此处只读研究，不向游戏注入/写内存，研究文件不随工具分发）。

### 3.2 内存签名

Godot 4.1 x64：

```
UTF-32LE String 数据: "live\\0" / "blank\\0"；字符串头前 8 字节可见长度
Variant: 24 字节；低 u32 = 4 (STRING)；+8 = String 数据地址
Vector<Variant> 数据前 8 字节: [u32 CowData refcount][u32 logical_size]
Array 数据: sequenceArray 的 _ptr 指向这些 Variant，长度随 remove_at 减小
```

实测一轮 3 发时稳定状态只有**两个合法的 backed 数组**：
`tempSequence` 的 `LBB`（蓝本，原址不动）与 `sequenceArray` 的 `BLB`（真队列）。两者都是合法的 `Array[String]`，**仅看内容和 CowData 头无法知道谁是游戏正在消耗的队列**。

### 3.3 选择规则（单人）

1. 全内存扫描（同 v1.0.4 的 MEM_PRIVATE + UTF-32 字符串指针校验 + 24字节 Variant）。对每个连续合法 Variant run，额外读 `address-8` 的 CowData 头：`rc>0 && rc<1e8 && 1<=logical<=32` 才 `backed=true`；**按 logical 长度截断 stale tail**。旧噪声 `LB/BL` 的 rc=0/size 不匹配，全部排除。随后第二遍只读扫描指向这些 backed vector 的指针，并校验其包装对象 `ArrayPrivate`。本机 1.5–1.8 GB 场景实测两遍合计约 **1.7–1.8 s**（8 线程、只读；进入稳定跟踪后不再全扫）。
2. 合法 backed 数：
   - **0**：菜单/启动/页切换中 → 搜索，不发布旧快照；
   - **1**：只有蓝本，没有有效的已消耗队列 → 搜索/待装填；
   - **2**：蓝本 + 真队列 → 选择真队列；
   - **≥3**：交由原多人 `sequence_in_shotgun`/公开副本算法，保持 v1.0.4 行为。
3. **v1.1.2 的身份判定——对象被谁拥有，而不是长度或地址**：
   - Godot 4.1.1 `Array` 里只有一个 `ArrayPrivate* _p`；给数组赋值（`seq = sequenceArray`）是浅拷贝，只把同一个 `ArrayPrivate` 的强引用计数加一。它和 `Vector` 内部的 CowData 写时复制计数是两个不同的计数。
   - `SpawnShells` 结束后，蓝本 `tempSequence` 只有成员变量一个强引用（实测 `ArrayPrivate.refcount = 1`）；真实队列 `sequenceArray` 同时还被 `ShellSpawner.seq` 引用（实测 `refcount = 2`，之后数组收缩/搬迁时始终为 2）。
   - 只读全扫在候选 vector 的地址范围里查指向元素的指针。命中 `hit` 后检查 `base = hit - 16`：`base+0` 低 32 位强引用计数为正；`base+16 == hit`；`base+24 == 0`（`read_only == nullptr`）；`base+32` 低 32 位 `typed.type == 4`（`Variant::STRING`）。重复命中取最大活引用计数。
   - 单人模式只在**恰好一个** backed 数组的 `array_refs >= 2` 时选它。另一个计数为 1 的数组是蓝本；两者长度谁大谁小、谁在堆的高低地址、内容是否相等都不参与选择。没有证据或出现两个 `refs>=2` 的歧义时返回空，只显示搜索并继续观察，绝不退回地址猜测。
   - 这直接修复了旧版的竞态：旧版同长度按“地址较高者”选，跨轮回收到不同堆块后会把较高地址的蓝本当成真队列；按长度选在搬移后也只是碰巧对，不能解释身份。现在刷新/重装都重新按强引用计数选。
4. **等待洗牌结束**：初始两份内容相同；发现两者相同则至少等待 6 s（覆盖动画+对话），发现内容不同（最终洗牌已发生）则再稳定 450 ms 后发布 `Ready`。期间只显示定位中，不显示蓝本或洗牌中顺序。
5. **每 50 ms 轻量读**：读真队列头的 `logical_size` 与元素。内容改变（逆变器/原地洗牌）立即更新。旧头消失：
   - 若旧序列长度 >1 → 是 CowData realloc 搬家，**不是空弹**：清旧显示为搜索，立即全扫，按 `array_refs>=2` 重新找到缩短后的真队列再发布；
   - 若旧序列长度 ==1 或头仍合法但逻辑长度0 → 真队列释放/清空：发布 `Empty`，清空弹序；只轮询仍在的蓝本地址（header-aware）等新轮次。
6. **新一轮**：蓝本被替换/头失效 → 触发全扫，识别新的两个 backed 数组并重新等待 finalize。

因为扫描每轮都重新寻找**当前存活的 CowData 数组并核对 ArrayPrivate 所有权**，没有模块基址、静态偏移、硬编码堆地址；ASLR/重启/allocator 搬移、两数组同长或地址反转都不依赖。观测到的地址只写在测试证据日志里，不在程序常量中。

## 4. 实机验证摘要

### v1.1.2 修复实测（2026-12-27 晚）

下面的地址/计数来自最终版原生探针的真实 stdout 与 GUI 的只读日志：`docs/evidence/v112_probe_trace.txt`（开火前探针）和 `docs/evidence/v112_live_log.txt`（GUI 刷新/搬移/重装）。全部是观测值，不是程序常数。

| 时刻/动作 | 实际观测 | 当时的蓝图 | 结论 |
|---|---|---|---|
| 22:56 开火前初测，已装填完 | 真队列 `0x1FF50D021A0` `BLB`，`array_refs=2`，`array_private=0x1FF11C525E0` | `LBB`，`refs=1` | 按所有权选真队列，探针 `Ready BLB` |
| 23:03:40 实际点击“刷新” | 23:03:45 重扫后仍是 `LB @0x1FF7FC26FC0 refs=2`，全扫 `1.711512 s` | `LBB refs=1` | 手工刷新不再跳到蓝图 |
| 之后向庄家打一枪实弹 | 真队列搬到**更低的地址** `0x1FF4B70F7B0`，单枚 `B refs=2` | 蓝本仍为 `LBB refs=1` | 搬家后仍按所有权选队列；打空后清显并轮询蓝本 |
| 自动下一批装填完成 23:04:29 | 真队列 `0x1FF50CFCD40` **`BLLLB` `refs=2`**，`array_private=0x1FF0DDBDBE0` | 新蓝图 `0x1FF50D00940` **`LLLBB` `refs=1`** | **两者同长，真队列地址反而更低**；旧“同长取高地址”会误报装填前蓝图，v1.1.2 选对实际 `BLLLB` |
| 新批次向自己打第一枪空弹 | 跟踪到 `0x1FF50CFCD40: BLLLB -> LLLB; next=live` | 蓝本保持 `LLLBB` | 与 `BLLLB` 首枚 B 被消耗一致；说明该局初显的是真实顺序 |

这次的自动重装复现了用户反馈的关键条件：同一批中蓝本 `LLLBB` 在较高地址 `0x1FF50D00940`，真实剩余队列 `BLLLB` 在较低地址 `0x1FF50CFCD40`（同长度且地址顺序反转），修复版仍唯一选中后者；随后真实空弹让它变为 `LLLB`。旧实现同长时取较高地址，必然在这轮显示 `LLLBB`（甚至刷新也重复选错），这就是根因。

历史 v1.1.0 验证（旧实现，仅保留作回归记录）：曾观察到真实 `BLB→LB→B→空（自动重装 BBLLL→BLLL）`；证据 `docs/evidence/v110_native_round1.txt`、`v110_native_reload.txt`、`v110_singleplayer_overlay.png`。v1.1.1 的 Ctrl+Q 实测见 `docs/evidence/v111_ctrlq_overlay.png` 和 `docs/VERIFICATION.md`。这些历史结果不代替上面的 v1.1.2 身份修复验收。

**验证边界（如实说明）**：v1.1.2 新增了对象归属合成断言（真实队列在低地址、长度相同、已有残留包装、无包装歧义、错误 typed、双 refs=2 歧义），全部单元测试通过；真实机完成初次选数组→空弹搬迁→实弹搬迁→最后单枚→清空→自动重装→同长低地址选对→下一枪增量更新。没有人工长时间多局统计、没有帧率示波器级测量，也未逐一实机覆盖逆变器/所有随机分支；这些依靠同一个强引用身份规则、CowData 逻辑长度与合成测试保证。不能表述为“所有场景 100% 已实机验收”。

## 5. 编译

工具链（本机实测）：Windows 11 x64、MinGW-w64 GCC/G++ 16.1.0、CMake ≥3.20（可选）；C++17，纯 Win32 + GDI+ + PSAPI，静态链接 GCC/libstdc++，运行时无第三方 DLL。

在项目根目录 PowerShell：

```powershell
# 方式 A：已实测的 g++ 直接构建
g++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Isrc `
  src\main.cpp src\radar_engine.cpp src\overlay.cpp src\sequence.cpp src\process_memory.cpp src\log.cpp `
  -o build\BuckshotRadar.exe -mwindows -municode -static -static-libgcc -static-libstdc++ -lgdiplus -lpsapi -pthread
# 单元测试（无需游戏）
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Isrc tests\sequence_tests.cpp src\sequence.cpp -o build\sequence_tests.exe
.\build\sequence_tests.exe                 # sequence_tests: all checks passed
# 可选 CLI 探针（控制台）
g++ -std=c++17 -O2 -DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Isrc `
  tools\radar_probe.cpp src\radar_engine.cpp src\sequence.cpp src\process_memory.cpp src\log.cpp `
  -o build\radar_probe.exe -static -lpsapi -pthread
```

CMake：`cmake -S . -B build-cmake -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release && cmake --build build-cmake && ctest --test-dir build-cmake --output-on-failure`。若 PATH 没有 g++/cmake，先把 MinGW-w64 `bin` 加入 PATH。部分受 DSH 沙箱启动的终端产生的 exe 带低完整性，无法 `OpenProcess` 到正常用户启动的游戏；从普通资源管理器启动，或仅对测试 exe `icacls <exe> /setintegritylevel Medium`。发布版不含开机启动脚本/计划任务/注册表项。

## 6. 工程结构

```
BuckshotRadar-v1.1.2/
  README.md, CHANGELOG.md
  CMakeLists.txt
  bin/BuckshotRadar.exe, radar_probe.exe, logs/
  src/
    main.cpp             Win32 消息循环、全局 Ctrl+Q、默认可见、50 ms UI 定时
    overlay.cpp/.hpp     GDI+ 分层窗口、弹形图标、拖动、刷新按钮
    radar_engine.cpp/.hpp 后台读线程：多人状态机 + v1.1 单人 CowData 状态机
    sequence.cpp/.hpp    并行全扫、Variant/String 解码、CowData 头、ArrayPrivate 强引用归属/单人选择
    process_memory.cpp/.hpp  Toolhelp PID、OpenProcess(只读)、VirtualQueryEx、ReadProcessMemory
    log.cpp/.hpp
  tools/radar_probe.cpp  只读 CLI 探针
  tests/sequence_tests.cpp 合成 MemorySource 单测
  docs/RISKS.md, docs/VERIFICATION.md, docs/evidence/…
```

## 7. 风险与不能做的事（请读完）

- **只读外部工具**，使用 `OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_QUERY_LIMITED_INFORMATION|PROCESS_VM_READ|SYNCHRONIZE)`、`VirtualQueryEx`、`ReadProcessMemory`。没有 DLL 注入/远程线程/API Hook/驱动/写进程内存。公开房主模式的内存读取本身是读取游戏进程内部真值，属于自动化/辅助工具，可能违反 Steam/游戏的反作弊、公平竞技或服务条款；用于公开联机可能被检测、封禁。请仅在允许的离线/私密测试环境使用，不要用于破坏其他玩家公平性或规避第三方反作弊。
- **多人普通客户端仍不支持**：房主发送给客户端的公开字典 `dict_send` 明确 `erase("sequence_in_shotgun")`，客户端本地没有真实洗牌顺序。v1.1.0 没有网络抓包、协议修改或注入，因此无法、也不声称从普通客户端显示真值。单人模式是本地 `ShellSpawner`，与联机客户端问题不同。
- **单人兼容性仅针对本机 Steam `v2.2.0.6` / Godot 4.1.1**。游戏更新会改变字段布局或脚本；若头或结构校验失败，程序保持搜索/等待并写日志，不把未知值当实弹/空弹，不崩溃游戏。
- **版本/布局强绑定**：单人身份判定依据 Godot 4.1.1 `ArrayPrivate` 的引用计数布局（+0 强引用、+16 CowData 指针、+24 read_only、+32 typed type）。若游戏更新改变布局，包装校验失败时程序保持“搜索/等待”，不会退回按地址猜，也不会把蓝图当弹序；需要针对新版本重新逆向验证。已验证的只有本机 Steam v2.2.0.6。
- 帧率未做仪表级测试；全扫只在定位/搬移/新一轮/手动刷新时发生（实测约 1.7–1.8 s 多线程两遍只读，1.5–1.8 GB），稳定跟踪是每 50 ms 读几十字节。若机器负载敏感建议不长时间挂着搜索状态。
- 全局 `Ctrl+Q` 是 Windows 热键，会拦截游戏内同名组合键，不改游戏键位；单独 Q 不再被工具拦截，也不再切换面板。面板置顶可能被独占全屏游戏覆盖；用无边框/窗口化或把面板置顶显示。同一账户/权限是 OpenProcess 前提，若返回 Win32=5 看日志说明对齐权限，不要尝试绕过系统。
- 因 DRM/反作弊/完整性检查而使用本工具的风险由使用者承担；若游戏或服务器禁止，优先选择官方练习/离线模式或不用。没有提供隐身、反检测、内核绕过等规避功能。
