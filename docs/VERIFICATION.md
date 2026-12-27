# v1.1.2 验证记录与边界

日期：2026-12-27；目标 Steam《Buckshot Roulette》v2.2.0.6 x64 / Godot 4.1.1。测试通过原生只读工具与合成单测；游戏操作用桌面输入，未向游戏写内存、未改安装文件。下文所有地址、引用计数都是特定进程的运行期观测值，仅作证据，不是程序常量。

## 1. 用户问题与根因

反馈：**单人最后一枚识别有问题；本轮只有两颗子弹时识别也有问题**；此前还反馈过显示成“装填前展示顺序”，按刷新也无法恢复。

根因在研发取证中复现并确认：

- `ShellSpawner.SpawnShells` 的 `tempSequence` 是洗牌前/蓝图副本，`sequenceArray` 才是真正被消耗的队列，`seq = sequenceArray` 使真队列被两个 Array 变量共享。底层 `ArrayPrivate` 是引用计数对象，`CowData` 是可变元素向量。
- 旧 v1.1.0/v1.1.1 的 `choose_single_player_queue` **没有真正确认 ArrayPrivate 身份**：同长度时猜“地址较高者为真队列”，数组变短后猜唯一短者。堆分配在换轮/搬迁后会重用块并反转地址高低；于是少数轮廓中选了蓝图，之后刷新只是重跑同一个启发式，继续错。
- v1.1.2 只读扫描内存里的 `ArrayPrivate` 包装（Godot 4.1.1）：`+0` 强引用计数、`+16` 指向该 CowData 元素的指针、`+24` read_only 必须为空、`+32` typed.type=4。一次全扫先找合法 backed ArrayRun，再第二遍切块并行查找指向这些元素的强引用 owner。
- `shared seq` 使真实 `sequenceArray` 的包装 `refs=2`，临时蓝图只有 `refs=1`。选择函数只接受唯一一个 `array_refs>=2` 的候选；同一轮内即便真数组搬到较低地址、甚至与蓝图等长/同内容，仍按所有权选对。没有已确认的唯一 owner 就保持搜索状态，不回落旧启发式、不显示猜测顺序。

## 2. 最终产物和测试

- 最终 GUI 为 x64 原生静态构建，日志版本 `v1.1.2`；`bin\BuckshotRadar.exe` SHA256 `5E1B13C10A3EC2F180E59840603786F33C4EBD9381C7637259DD1525F35141A4`。
- `g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Isrc tests\sequence_tests.cpp src\sequence.cpp` 重编译并通过，输出 `sequence_tests: all checks passed`。测试源在 `tests\sequence_tests.cpp`，发布用 exe 同源。
- 新回归覆盖：低地址真实队列 `refs=2` 胜过高地址蓝图；残留弱 owner 不抢；空弹搬迁后真实队列变为更低地址且 `ArrayPrivate+16` 同步时更新仍认对；同长/同内容也按强引用而非长度内容；无包装返回未知；错误 typed=28 不认可；两个 `refs=2` 歧义返回未知；旧 rc=0 假尾、CowData 逻辑长度与释放检测保持。
- 旧的多发/短匣/搬移/空仓合成回归及只读安全性保留。未引入注入、写游戏内存、网络或自启动。

## 3. 最终版真实单人对局观测

证据分两个原始文件，均只摘录最终 v1.1.2 运行：`docs/evidence/v112_probe_trace.txt`（开火前原生探针 stdout + 同一局 GUI 日志）、`docs/evidence/v112_live_log.txt`（GUI 实机日志 15 行）。

| 时刻与动作 | 最终版观测（原日志节选） | 解释 |
|---|---|---|
| 22:56:07 装填完成后、开火前 | `tracking 0x1FF50D021A0 cow_rc=1 array_refs=2 array_private=0x1FF11C525E0 size=3 pattern=BLB | blueprint 0x1FF50CFCD40 pattern=LBB array_refs=1 scan_s=1.698015` | 3 发真队列是洗牌结果的 `BLB`，不是蓝图的 `LBB`；探针 stdout rev2 `ready ... BLB` |
| 之后向自己打一枪（首枚 B，空弹） | `backing vector relocated after consuming blank`；重新定位 `tracking 0x1FF7FC26FC0 ... array_refs=2 ... size=2 pattern=LB` | 剩两枚 `LB` 仍按 owner 认对；空弹保留回合 |
| 22:59:44 GUI 启动连接 | `Buckshot Radar v1.1.2 starting`，`Attached read-only to PID 12408`；22:59:49 `tracking 0x1FF7FC26FC0 ... array_refs=2 ... pattern=LB` | 两枚轮廓正确；同轮蓝图仍 `LBB refs=1` |
| 23:03:40–45 实际点击面板底部“刷新” | `Manual refresh button clicked` → `accepted; starting a fresh full scan now` → `tracking 0x1FF7FC26FC0 ... array_refs=2 ... pattern=LB | blueprint 0x1FF50CFCD40 ... refs=1 scan_s=1.711512` | 真刷新，不是只重绘；缓存丢弃重扫后仍认对 owner，不跳蓝图 |
| 向庄家开一枪（LB 的 L，实弹） | `relocated after consuming live` → `tracking 0x1FF4B70F7B0 ... array_refs=2 ... size=1 pattern=B | blueprint ... LBB refs=1 scan_s=1.766433` | 最后一枚 B 被正确识别；它搬到了低于蓝图的地址仍认对 |
| 最后一枚消耗后 | `queue consumed/released at 0x1FF4B70F7B0 (last order=B); clearing display and watching blueprint.` → `idle watch: polling ShellSpawner blueprint` | 清空显示，不保留最后一枚过期数据；开始等新装填 |
| 23:04:20 自动重装触发 | `ShellSpawner array changed; rescanning for newly loaded shells.` | 通过蓝本变化检测下一批 |
| 23:04:29 关键反例：新一批初始 | `tracking 0x1FF50CFCD40 cow_rc=1 array_refs=2 array_private=0x1FF0DDBDBE0 size=5 pattern=BLLLB | blueprint 0x1FF50D00940 pattern=LLLBB array_refs=1 scan_s=1.722741` | **同长 5；真队列在较低地址 `0x1FF50CFCD40`，蓝图在较高 `0x1FF50D00940`。旧“同长取高地址”必然把 `LLLBB` 当真实；新版按 refs=2 正确选 `BLLLB`。**
| 23:05:05 在这批向自己打首枪（B 空弹） | `sequence changed at 0x1FF50CFCD40: BLLLB -> LLLB; next=live` | 初显 `BLLLB` 首枚确为空弹；消耗后剩 `LLLB`（实、实、实、空），首显更新正确。同时证明不是把旧蓝图 `LBB` 或新蓝图 `LLLBB` 作答案。 |

> 注：表中“同长/地址反转”的地址以原始日志 `0x1FF50CFCD40` 与 `0x1FF50D00940` 为准。单次结果证明这个具体失败类型在 v1.1.2 被消除；它依赖强引用不变量，不是针对这局地址写的特例。

`v112_live_log.txt` 中 22:59:49 那一行是已消耗一枚后 GUI 首次连接，所以列为 `LB`；开火前的 `BLB refs=2` 来自更早的最终探针 stdout/同源引擎日志，现保存在 `v112_probe_trace.txt`，两者不矛盾。

## 4. 历史回归与界面

- v1.1.0 曾用旧算法跑过真实一批 `BLB→LB→B→空→自动重装 BBLLL→BLLL`，三发逐发可核验，证明 CowData 长度与搬移重扫链路有效；其选队列启发式已被 v1.1.2 淘汰，旧文件 `v110_native_*` 仅作历史记录，不再作为身份算法依据。
- v1.1.1 全局 `Ctrl+Q` 实测记录仍在下面保留；v1.1.2 没改热键、拖动、点击穿透、刷新触发、默认可见等界面行为。主界面宣传图已更新为 v1.1.2 实机单人截图 [v112_live_overlay.png](evidence/v112_live_overlay.png)（首枚空弹消耗后实时显示剩余四发 `LLLB`）。
- v1.0.4 多人房主功能（AOB/堆扫描、唯一洗牌队列、最后单枚、刷新、拖动、热键、连续7发、自动重装）代码路径保留；v1.1.x 改动单人解码/选择后仅跑公共回归，未重做新的真人多人对局。多人主机目标与客户端限制不变。

## 5. v1.1.1 — Ctrl+Q 热键实测（历史）

- 独立验收实例完整加载后，日志确认默认可见、`Global hotkey registered: Ctrl+Q`。
- Windows 系统按键事件实测：单独 Q 可见时不隐藏；Ctrl+Q 后 `Overlay hidden by Ctrl+Q.`；隐藏时单独 Q 不显示；再次 Ctrl+Q 后 `Overlay shown by Ctrl+Q.`；扫描期间普通 Q 无 toggle 日志。
- 未添加自启动；仍为显式手动启动。

## 6. 不能声称的部分

1. **不是穷尽实机统计**。本次 v1.1.2 真机核验了初始 owner 选择、手工刷新、空弹/实弹搬移、最后单枚、清空、自动重装、同长低地址反例及下一枪增量；没有连续多局 100% 成功率统计，也没有对逆变器改首弹、所有随机排列、1/2发初始轮逐一实机测试。这些由同一身份不变量/CowData 长度和合成回归覆盖。
2. **无仪表级 FPS/帧时间**。稳定跟踪每 50 ms 读几十字节；定位或刷新是全扫，本机实测约 1.7–1.8 s 两遍只读多线程，明显比旧版快，但未测帧率。没有观察到最终跑测时游戏崩溃；有限的调试输入过程不能代表全部硬件。
3. **仅目标版本/角色**。单人本地、多人房主；普通多人客户端没有真值，不读包不注入不绕过反作弊。Game/Godot 更新后布局变化属于不支持范围，校验失败保持等待，详见 [RISKS.md](RISKS.md)。
