# Alch 如何把模型移出动作循环

本文适用于 `npm start` 和本机控制台启动的默认原生运行时。阅读入口是 [createRuntime](../src/runtime.js)。它把长期规划、任务分发、脚本执行和危险响应接在同一套事件总线上。

| 问题 | 谁决定 | 决策依据 |
| --- | --- | --- |
| 这一阶段要完成什么？ | Strategy，可调用 LLM | 本轮目标、环境摘要、当前计划、记忆 |
| 现在能做哪一步？ | Distribution，默认由程序决定 | 当前背包、可执行脚本、失败原因、续跑进度 |
| 这个方块怎么挖，接下来往哪里走？ | C++ Action | 方块观测、脚下支撑、工具、服务端回包 |
| 受伤后要不要打断采矿？ | 原生 Tac 和任务执行器 | 玩家状态、威胁、正在执行的任务 |
| 哪些失败值得记下来？ | Reflection，可调用 LLM | 事件、实测库存、失败指纹和预算设置 |

## 跟踪一次缺镐后的分发

1. 采矿脚本报告工具不可用。执行器发出失败事件，分发器记录当前动作和未执行的步骤。
2. 下一次分发检查生存条件和背包。如果物品足以补做镐子，修复规则把合成动作排在剩余采矿动作前。原矿道和目标参数随任务保存。
3. 任务在本地脚本目录中校验后进入执行器。执行结果和新的观测继续驱动分发。危险响应可以优先占用执行器。
4. 如果既无适用规则，也无可安全恢复的动作，默认分发器返回空任务，等待下一次观测。这个出口位于模型调用之前。

修复规则见 [distribution-presets.js](../src/native/distribution-presets.js)，分发及断点持久化见 [distribution.js](../src/native/distribution.js)。给程序增加新能力时，把可观察的前置条件和失败原因放进规则，把逐格执行和服务端结果校验放进原生脚本。

## 为什么挖第二个方块可以接着做

一次 `fishbone_mine` 或 `mine_vein` 可以跨多个方块。脚本按已挖出的空间检查新暴露面，发现矿物后继续检查相邻块，再根据采集和通行情况回到矿道。脚本持有当前施工位置和推进方向，无需把每个方块交给模型重新规划。遇到延迟时，按 GUI 工具调用中的观测、移动、挖掘顺序定位耗时。源码入口见 [navigation.cpp](../native/agent/navigation.cpp) 和 [原生脚本目录](../native/agent)。

## 把指定目标交给 LLM 分发

在 4173 的“启动控制”填写本轮目标，勾选“由 LLM 分发本轮指定目标”，然后开启新一轮。该设置随会话保存。比如填写“在下界打封闭隧道，到最近的堡垒箱子，只打开就结束”。分发模型收到目标原文、当前世界状态、脚本目录和近期动作回执。它可以先用 inspect_state 的 nearbyChests 参数查询箱子，再用 move_to 的 coveredTunnel 参数开路，最后用 open_chest 打开窗口。开箱脚本只调用查看窗口接口。脚本回报成功后，模型可返回空任务和完成标记，分发器保存结果。

同一通道可以使用远古残骸采集、动物调查与喂食、捕鱼、装岩浆和工作台合成等脚本。每个指定任务都按实际回执推进。常规会话默认走本地规则。指定目标会产生 Distribution 模型用量，可在本轮预算中查看。

## 哪些情况下仍会消耗 Token

Strategy 可以按周期或阶段变化请求新计划。Reflection 在配置了会话预算时对近期失败做去重，新失败可以触发模型，没有新失败时采用本地总结。不限额会话允许按复盘间隔调用模型。显式构造采用模型分发的兼容模式仍保留在代码中。模型调用参数里的 `noThink` 只影响该次请求，检查有无调用应看 `llm-request` 事件。

主面板的模型调用记录列出请求所属层。历史 `tokenUsage` 的主合计单列 Reflection，会话预算账本 `data/llm-session-budget.json` 的输入、输出及 `byLayer` 包含已结算的 Reflection 用量。预算模式中的未结算预留单独显示。核对同一轮的开始时间再比较数据。要估算节省比例，需要相同开局与任务的对照，并同时记录完成情况、耗时和用量。

## 本地验证

在仓库根目录用 PowerShell 运行以下命令。原生测试需要 C++17 的 g++，JavaScript 测试使用支持 `node --test` 的 Node.js。

```powershell
npm run build-native
node --test test/distribution-programmatic.test.js test/distribution-presets.test.js test/distribution-task-continuity.test.js
node --test test/debug.test.js test/ui-session.test.js test/supervisor.test.js
```

程序分发测试向模型接口注入计数器，覆盖失败修复和空闲路径。会话测试覆盖预算有无上限、任务恢复与控制台生命周期。游戏 API 使用测试替身，因此这些测试无法给出比赛服务器上的采矿速度或成功率。

## 使用观察面板

`npm run ui` 提供本机控制台，默认端口为 4173。可以在启动前设置本轮目标、配置预算，运行中查看 Strategy、任务队列、方块操作和模型请求。停止或更换进程后，当前状态从新进程重新采集。只读观察页默认使用 4174。NeoForge 1.21.11 客户端的 Human Trace 保留轨迹采集，用于事后和 Bot 记录比较。

[下载六页 PowerPoint](Alch-autonomy.pptx)
