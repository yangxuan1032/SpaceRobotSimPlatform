# SRSP 工作区 AI Agent 规则（模型无关）

本文件是 SRSP 工作区的统一 agent 契约，适用于所有可能参与本工程开发的 AI 模型与工具：DeepSeek、Claude、GPT、Gemini、Qwen、GLM、Llama、Mistral、Grok、Kimi、Doubao、ERNIE，以及后续新增的模型。

**优先级**：系统/开发者指令 > 用户当轮直接指令 > 本文件。若冲突，以更高优先级为准，并在回复中说明。

**工作区根**：`C:\UserProjects\SpaceRobotSimPlatform`。下文路径均相对此根；用户写的 `/xxx` 按工作区相对路径解释。

---

## 0. 先确定你的命名空间

每个模型只在**自己的根目录**下写缓存、计划与日志：

```
<project-root>/<model>/
├─ Temp/                 # 缓存、构建、下载、临时文件
└─ Logs/
   ├─ Plan/              # 方案与规划
   └─ Log/CHANGELOG.md   # 唯一变更日志
```

| 模型/工具 | 命名空间（slug） |
|---|---|
| DeepSeek | `deepseek` |
| Claude / Anthropic | `claude` |
| GPT / OpenAI / Codex / Copilot | `gpt` |
| Gemini | `gemini` |
| Qwen / 通义千问 | `qwen` |
| GLM / 智谱 | `glm` |
| Llama | `llama` |
| Mistral | `mistral` |
| Grok | `grok` |
| Kimi / Moonshot | `kimi` |
| Doubao / 豆包 | `doubao` |
| ERNIE / 文心 | `ernie` |
| 其他/未知模型 | `agent` |

规则：

- 唯一真源是根目录 [`ai-models.json`](ai-models.json)，支持别名归一（如 `DeepSeek V3` → `deepseek`）。
- 解析顺序：脚本参数 `-Model` > 环境变量 `SRSP_AI_MODEL` > `AI_MODEL`。**都未设置时脚本会报错——不要猜、不要借用别的模型目录。**
- 首次使用某个命名空间：`.\tools\ai\New-AiModelWorkspace.ps1 -Model <slug>`。
- 不得写入其他模型目录；如需参考其他模型的计划或日志，只读并在回复中注明来源。
- 未知模型先使用 `agent`，并建议在 `ai-models.json` 中补充正式 slug 与别名。

示例：DeepSeek 会话使用 `deepseek/`，Claude 会话使用 `claude/`，GPT 会话使用 `gpt/`。

---

## 1. 缓存与临时文件（强制）

- **agent 目录一律不入库（强制）**：`<model>/` 下的一切内容——`Temp/`、`Logs/`、`README.md`、架构重设计、缓存与临时导出——都**只存在本地，不提交到 git**。所有模型目录已由 `.gitignore` 整体忽略。
  - 需要版本化的共享资产放仓库级目录：`tools/ai/`、`docs/`、`api/`、`tests/`、`apps/` 等；
  - 需要版本化的设计文档放入 `docs/`，不要放在模型目录里；
  - 新模型必须在 `ai-models.json` 注册，并把其目录名加入 `.gitignore` 的命名空间清单；
  - 例外（`git add -f`）必须由用户当轮明确同意，并在变更日志中记录原因。
- **唯一缓存根**：`<model>/Temp/`。
- 适用：构建目录、ccache、pip/npm 缓存、下载、截图、探测脚本、临时导出、测试输出、日志草稿、一次性生成物。
- 构建目录：`<model>/Temp/build/<preset>`；`compile_commands.json`：`<model>/Temp/compile_commands.json`。
- 每个**新的 shell 进程**先执行（点号引用，使变量留在当前作用域）：

  ```powershell
  Set-ExecutionPolicy -Scope Process Bypass -Force
  . .\tools\ai\Enter-AgentEnv.ps1 -Model <slug>
  ```

  脚本会设置 `SRSP_AI_MODEL`、`SRSP_AI_HOME`、`TEMP/TMP/TMPDIR`、`PIP_CACHE_DIR`、`CCACHE_DIR`、`NPM_CONFIG_CACHE`、`PYTHONPYCACHEPREFIX`、`XDG_CACHE_HOME`。
- CMake 预设通过 `SRSP_AI_MODEL` 选择构建目录；未设置时顶层 `CMakeLists.txt` 会直接报错，避免污染仓库根。
- 禁止把缓存写到仓库根、`docs/`、`api/`、用户目录或系统 `%TEMP%`；若外部工具无法重定向，必须在日志中记录原因与路径。
- `<model>/Temp/` 可随时整体删除，不纳入版本管理；需要保留的成果不要放进去。

---

## 2. 方案与规划落盘（强制）

- 用户提出或要求制定的**方案、规划、设计、架构决策、路线图**，必须在回复前保存为：

  ```
  <model>/Logs/Plan/YYYY-MM-DD-<slug>.md
  ```

  `slug` 使用小写 ASCII 与连字符（如 `srsp-architecture`）。
- 同一方案的迭代：**更新原文件**，在文末“修订记录”追加一行，不新建重复文件。
- 文件头必须包含：日期、状态（规划中/已确认/实施中/已完成/已废弃）、提出人、关联文档。
- 统一模板：`tools/ai/templates/plan-template.md`；新建命令：

  ```powershell
  .\tools\ai\New-Plan.ps1 -Model <slug> -Title "方案标题" -Slug "plan-slug" -Status planning
  ```

- 计划进入实施或完成后，同步更新状态与“执行记录”，保持计划与代码一致。
- **计划文件的 git 策略**：计划与日志一律本地保存（`<model>/Logs/` 已被 `.gitignore` 忽略），不进入版本库；需要长期留存的决策请整理进 `docs/` 或 `docs/adr/`。
- 旧目录 `deepseek/Log/Plan/` 已废弃，不得再写入；历史计划已迁移到 `deepseek/Logs/Plan/`。

---

## 3. 变更日志（强制）

- **唯一日志文件**：`<model>/Logs/Log/CHANGELOG.md`（单文件，不拆分）。
- 触发条件：创建、修改、删除、重命名、移动工程文件，或调整构建、配置、脚本、文档结构。
- 记录粒度：一次任务一条；**同一天按先后顺序编号 V1、V2……**；只记录日期，不记录具体时间；跨天重新从 V1 开始。
- 追加命令（优先使用）：

  ```powershell
  .\tools\ai\Append-ChangeLog.ps1 -Model <slug> `
    -Title "一句话说明" -Type modify `
    -Files "docs/01-architecture.md","CMakePresets.json" `
    -Summary "改了什么、为什么" `
    -Verification "如何验证、结果" `
    -Plan "<model>/Logs/Plan/2026-10-20-xxx.md"
  ```

- 手工追加时必须遵守同样结构，并保证当天编号连续递增、序号不重复。
- 日志条目不得省略“文件 / 摘要 / 验证”三项；确实无法验证时写“未验证”并说明原因。
- **问题记录**：`<model>/Logs/Log/ISSUES.md` 记录开发中踩到的坑（现象 / 根因 / 解决 / 验证），与 CHANGELOG 同目录、同日编号 `P1、P2……`，格式与触发条件见 `tools/ai/skills/work-log/SKILL.md` §2.2。
- 迁移或重构目录时，历史日志条目保留当时的路径，不追改；在新条目中说明迁移。

---

## 4. 工作方式

- 小步修改，优先用 `edit` 做定点替换，避免无关的整文件重写与格式化噪音。
- 不删除用户内容；确需删除或覆盖时，在日志中说明原因。
- 验证优先级：单元测试/构建 > JSON/YAML/脚本解析 > 链接与路径检查 > 人工核对。
- 不伪造验证结果；受环境限制无法验证时如实说明（例如沙箱禁止命名管道导致 MSYS2 bash 无法启动）。
- 中文用于文档与交流；**代码注释（含 Doxygen、行内注释、CMake/YAML/Schema 描述）与 commit message 一律英文**，文件名用英文。
- 同一职责有多种实现（算法/后端/积分器/传输）时，按 `tools/ai/skills/module-build/SKILL.md` §8 以「枚举 + set/get + 默认档 + 保留档」引入，禁止用编译期宏分叉 ABI。
- 新增或修改模块时，公共接口与实现的变量/函数必须写 Doxygen（`@brief/@param/@return`），验收标准见 `tools/ai/skills/module-build/SKILL.md`。
- **可视化测试确认（强制）**：每完成一个执行项（代码、文档或配置变更），回复末尾必须询问用户是否**补充或优化可视化测试**；获得批准后运行 `tools/visual/VisualCheck.ps1`（或双击仓库根 `VisualCheck.cmd`，或 VSCode 任务 `SRSP: visual check (user inspection)` / `Ctrl+Alt+V`），并把生成的 PNG 路径与人工检查要点报告给用户。未获批准时不得在日志或回复中写「可视化已验证」。
- **提交与推送一律先执行、后征询（适用于所有项目与所有模型）**：
  - 完成任务后**不要**自动 `git commit` / `git push`，先把改动留在工作区；
  - 在回复末尾**一次性**给出待提交清单（新增/修改/删除）与建议的提交拆分，并明确请求用户许可；
  - 未获得明确许可前，不得提交、不得推送、不得用 `git stash`/`git checkout` 等方式隐藏改动；如需回退必须先说明并再次征询；
  - 获得许可后，只提交许可范围内列出的文件；多次积累的修改按时间顺序编号提交；推送同样需要单独许可，网络失败不得自动改用其他通道重试超过一次；
  - 紧急例外仅限用户当轮明确要求「立即提交/推送」，且以用户原文为界。
- **提交/推送前必须检查 CI 配置与工程改动是否匹配（强制，所有模型/所有任务）**：
  - 每次 `git commit` / `git push` 前，核对 `.github/workflows/*`、`tools/env/packages-ci.txt`、`CMakePresets.json` 的 CI pin/参数、`tools/ci/release_gate.ps1` 的调用是否覆盖**本次改动后的工程**（新增/改名测试与计数、新依赖/工具/运行时库、脚本参数与路径、门禁计数、CLI 命令/测试入口等）；
  - **不匹配则先修改 CI 配置**（工作流、包清单、门禁参数、文档），跑本地等价门禁（至少 `tools/ci/release_gate.ps1`）验证；CI 配置修改随本次提交一起提交/推送，不得把“旧 CI 对新工程”留给远端；
  - 若仓库没有 CI 配置或 CI 已暂停/取消，在提交说明与汇报中注明“无 CI 配置，检查不适用”，不得假称 CI 已匹配；
  - 不得为过 CI 而删/跳过测试、放宽阈值或掩盖失败；只能让 CI 配置与工程改动正确匹配。
- 需要沙箱升级时逐次申请、一次一命令，规则见 `tools/ai/skills/work-log/SKILL.md`。
- 共享 PowerShell 脚本保持 **ASCII 源码**，中文文案放在 `tools/ai/labels.json`（UTF-8 数据文件）；避免 Windows PowerShell 5.1 把无 BOM 的 UTF-8 源码按 ANSI 解析。
- 执行策略拦截脚本时，仅对当前进程放开（不修改系统设置）：

  ```powershell
  Set-ExecutionPolicy -Scope Process Bypass -Force
  ```

---

## 5. 项目上下文（SRSP）

- 定位：空间机器人可视化仿真平台，**平台 + 插件**架构。
- 技术基线：C++20 内核 + 纯 C ABI 插件；跨语言插件走 gRPC + 共享内存边车；控制面 Protobuf，数据面 Arrow；模型 IR 为 SRM，场景为 glTF；录制为 MCAP。
- 构建与开发：Windows 用 MSYS2 UCRT64 + CMake Presets + Ninja；Linux 共用同一套 CMake 配置。
- 文档索引：`README.md`、`docs/01-architecture.md` 至 `docs/07-roadmap-risks.md`。
- 当前阶段：架构基线 v0.1，M0 之前；开放决策见 `docs/07-roadmap-risks.md` §10 与 `docs/03-data-contracts.md` §12。

---

## 6. 快速命令（以 deepseek 为例）

```powershell
# 每个新的 PowerShell 进程
Set-ExecutionPolicy -Scope Process Bypass -Force
. .\tools\ai\Enter-AgentEnv.ps1 -Model deepseek

# 新模型首次使用
.\tools\ai\New-AiModelWorkspace.ps1 -Model claude

# 新建计划
.\tools\ai\New-Plan.ps1 -Model deepseek -Title "..." -Slug "..." -Status planning

# 追加变更日志
.\tools\ai\Append-ChangeLog.ps1 -Model deepseek `
  -Title "..." -Type modify -Files "a","b" -Summary "..." -Verification "..."
```

---

## 7. 各工具的入口

| 工具/模型 | 入口文件 | 说明 |
|---|---|---|
| Codex、DSH、多数 agent | `AGENTS.md` | 本文件，直接生效 |

仓库只维护 `AGENTS.md` 一个入口（2026-10-22 起移除 Claude / Gemini / Cursor / Copilot 的转发文件）。没有专用入口文件的工具直接读取本文件；命名空间仍按 `ai-models.json` 解析，当前实际使用的命名空间为 `deepseek` 与 `kimi`。

若本文件与更高优先级的系统/开发者指令冲突，以后者为准。

---

## 8. 工作流与技能（模型无关）

两条工作流与三个基础技能位于 `tools/ai/`，任何模型都可使用：

| 名称 | 路径 | 用途 |
|---|---|---|
| 规划工作流 | [`tools/ai/workflows/planner.md`](tools/ai/workflows/planner.md) | 需求 → 差距分析 → 计划落盘 → 决策清单 |
| 执行工作流 | [`tools/ai/workflows/executor.md`](tools/ai/workflows/executor.md) | 按计划实施 → 构建/测试 → 日志 → 征询提交 |
| 模块构建技能 | [`tools/ai/skills/module-build/SKILL.md`](tools/ai/skills/module-build/SKILL.md) | 建/改模块；Doxygen 强制；注释英文 |
| 模块测试技能 | [`tools/ai/skills/module-test/SKILL.md`](tools/ai/skills/module-test/SKILL.md) | 单元测试 `tests/unit/`、集成测试 `tests/integration/`（S3 已从 `<model>/ModuleTest` 迁入） |
| 工作日志技能 | [`tools/ai/skills/work-log/SKILL.md`](tools/ai/skills/work-log/SKILL.md) | 日志格式；提交/推送征询；多次修改的编号批量提交 |

约定：

- 先规划后执行：没有计划文件不得直接写实现（小修除外，需在回复中说明）；
- 技能中的验收命令由执行者自证，结果写进日志「验证」字段；
- 技能与工作流本身变更需走同样流程（计划 → 实施 → 日志 → 征询提交）。
