# Web 显示端与网关数据接口

- 状态：设计（扩展项，非当前主线）
- 日期：2026-11-15
- 关联：[01 架构](01-architecture.md)、[03 数据契约](03-data-contracts.md)、[12 组件标准](12-component-standard.md)、[07 §18](07-roadmap-risks.md)、可行性分析（模型本地计划，未入库）

## 1. 定位与边界

Web 显示端是**可选部署形态**：同一内核 + 新增 `apps/gateway` + `web/` 前端。

| 变 | 不变 |
|---|---|
| UI 在浏览器；状态经网关传输 | C ABI、World、快照/命令语义、组件模型 |
| 视口由浏览器渲染（three.js/WebGPU） | 相机传感器与录制画面仍由后端渲染 |
| 插件由后端装载，浏览器编排 | 信任级别与边车隔离方式 |
| 参数由表单编辑，服务端校验 | `component.json` 与 SRM 的 schema |

**硬规则**：网关是 L3 应用，只调用 L1/L2 公共接口；Web 化不得修改内核数值路径，也不得绕过命令队列写状态。

## 2. 拓扑

```
浏览器 (web/)
├─ 视口：three.js / WebGPU，消费 scene + snapshot
├─ 参数：JSON Schema → 表单，提交后由后端校验
├─ 插件：上传 .srpkg、预检、装载/卸载、查看信任级别
└─ 录制：通道列表、下载 MCAP、回放控制
      │  HTTPS REST（控制面）      WSS（状态/命令/事件）
      ▼
Gateway (apps/gateway)
├─ SessionManager：每会话一个 World + 一个 srsp_context
├─ REST：项目/参数/插件/录制/健康检查
├─ WS：snapshot 推送、command 下发、event 广播
└─ 鉴权、配额、审计（P5 起）
      ▼
内核（现有）：World / PluginHost / Environment / 动力学 / 传感器 / MCAP
```

## 3. 会话模型

| 概念 | 说明 |
|---|---|
| Session | 一次仿真实例；拥有独立 World、插件集合、录制目录 |
| 生命周期 | `create → load(project) → run/pause/step → close` |
| 隔离 | 会话间状态、插件、录制目录互不可见；关闭释放全部资源 |
| 权威时钟 | 只由会话推进；客户端只能请求 `pause/step/resume`，不得设置时间 |

## 4. REST 接口（v1）

| 方法 | 路径 | 用途 | 关键校验 |
|---|---|---|---|
| `GET` | `/api/v1/health` | 存活与版本 | — |
| `GET` | `/api/v1/capabilities` | 能力清单（内核/插件/传感器） | — |
| `POST` | `/api/v1/projects` | 创建项目（组件清单 + 参数） | schema 校验 |
| `POST` | `/api/v1/components/validate` | 校验组件清单，返回按路径问题 | 与 CLI 同源 |
| `GET` | `/api/v1/components` | 已注册组件类型与图标 | — |
| `POST` | `/api/v1/sessions` | 创建会话 | 资源配额 |
| `GET` | `/api/v1/sessions/{id}` | 状态、generation、步数 | — |
| `POST` | `/api/v1/sessions/{id}/run` | 运行/暂停/单步 | 状态机 |
| `POST` | `/api/v1/sessions/{id}/params` | 应用参数（下次装载生效或重建） | 校验 + diff |
| `GET` | `/api/v1/sessions/{id}/snapshot` | 拉取最新快照（REST 兜底） | — |
| `POST` | `/api/v1/plugins` | 上传 `.srpkg` | 包结构/白名单/大小 |
| `POST` | `/api/v1/plugins/{id}/validate` | 预检 manifest 与依赖 | schema + 签名 |
| `POST` | `/api/v1/sessions/{id}/plugins` | 装载插件 | 信任级别 |
| `DELETE` | `/api/v1/sessions/{id}/plugins/{pid}` | 卸载 | 引用计数 |
| `GET` | `/api/v1/sessions/{id}/recordings` | 录制列表 | — |
| `GET` | `/api/v1/sessions/{id}/recordings/{rid}` | 下载 MCAP | 大小限制 |

错误统一为 `{code, message, detail_path?}`；`400` 参数/校验、`401/403` 鉴权、`404` 资源、`409` 状态冲突、`413` 过大、`429` 限流。

## 5. WSS 协议

子协议：`srsp.ws/1`。二进制帧用于快照，文本帧用于控制与事件。

### 5.1 客户端 → 服务端

| 消息 | 字段 | 说明 |
|---|---|---|
| `subscribe` | `topics: ["snapshot","events","sensors"]` | 订阅集合 |
| `command` | `session, seq, t_tai_ns, target, kind, payload` | 与内核 `WorldCommand` 对应；`(session, seq)` 幂等 |
| `pause/resume/step` | `session` | 时钟控制请求，由后端执行 |
| `ack` | `generation` | 确认已消费到的快照（背压） |

### 5.2 服务端 → 客户端

| 消息 | 字段 | 说明 |
|---|---|---|
| `snapshot` | 二进制：16B 头 + N×176B | 与内核快照布局一致（magic/version/stride/count） |
| `event` | `type, t, payload` | eclipse、故障、插件状态、录制状态 |
| `sensor` | `entity, kind, t, payload_ref` | 大数据走 Blob 引用，不塞进 WS 帧 |
| `error` | `code, message` | 命令被拒等 |
| `hello` | `session, version, capabilities` | 建连握手 |

### 5.3 快照二进制布局（与内核一致）

| 偏移 | 长度 | 内容 |
|---|---|---|
| 0 | 4 | magic `@SRSP` |
| 4 | 4 | 版本（当前 2） |
| 8 | 4 | 步长（176） |
| 12 | 4 | 实体数 |
| 16 | 64 | 实体 id（UTF-8，截断 63 + NUL） |
| 80 | 24 | 位置 3×f64 |
| 104 | 24 | 速度 3×f64 |
| 128 | 8 | 质量 f64 |
| 136 | 32 | 姿态 4×f64 |
| 168 | 24 | 体角速度 3×f64 |

**背压**：服务端按 `ack` 的 generation 丢弃过期快照；客户端未确认时降频（60 → 30 → 10 Hz），不阻塞仿真。

## 6. 命令语义

| 规则 | 内容 |
|---|---|
| 幂等 | `(session_id, seq)` 去重；重复命令返回上次结果 |
| 时序 | 命令带 `t_tai_ns`，由会话在其步边界应用；早于当前步的命令按步首处理 |
| 校验 | 未知目标/非法值 → `error`，不进入队列 |
| 不回写 | 客户端不能直接提交状态；只读快照 |
| 确定性 | 网络重排不影响结果：会话按 `(t, priority, seq)` 排序 |

## 7. 插件上传与装载

1. 上传 `.srpkg` → 解包到会话隔离目录（禁止 `..`、符号链接、绝对路径）；
2. manifest 校验 + 签名/信任级别判定；
3. 预检结果返回能力清单与依赖问题；
4. 装载：T0/T1 进程内，T2/T3 强制边车；失败回滚，不留半装载；
5. 卸载：引用计数为 0 才释放；使用中返回 `409`。

## 8. 参数编辑流程

```
浏览器表单（schema 生成）
  → POST /components/validate（或 /sessions/{id}/params）
  → 后端解析优先级（CLI > 项目 > 模型 > 默认）+ 校验
  → 返回 {resolved, provenance[], issues[]}
  → 前端展示 diff
  → 应用：运行中会话需重建（显式）
```

前端不内置物理校验；单位后缀与必填项由服务端返回。

## 9. 安全与配额

| 项 | 措施 |
|---|---|
| 鉴权 | Token（P5）；WS 建连校验 `Origin` |
| 上传 | 大小上限、包结构白名单、解包隔离 |
| 路径 | 会话目录白名单，禁止穿越 |
| 执行 | 不可信插件走边车，禁止以服务权限直接执行 |
| 配额 | 每会话实体数、内存、带宽上限；超限 `429` |
| 审计 | 装载/卸载/参数变更记录 |

## 10. 版本与兼容

- REST 前缀 `/api/v1`；破坏性变更升 `/api/v2`；
- WS 子协议 `srsp.ws/1`；帧版本沿用快照头版本；
- 网关与内核同包发布，`GET /health` 返回内核版本与 ABI 版本；
- 旧前端遇到未知字段应忽略（向前兼容）。

## 11. 测试与验收

| 层 | 用例 |
|---|---|
| 协议契约 | 快照帧解析、命令幂等、错误码、背压降频 |
| 会话 | 两会话隔离；关闭释放；重启恢复 |
| 插件 | 非法包拒绝；T2/T3 走边车；卸载引用计数 |
| 参数 | 缺必填报错路径；优先级与 provenance；diff 应用 |
| 双渲染 | 固定场景下浏览器与后端像素差异 ≤ 阈值 |
| 安全 | 路径穿越、超大包、未授权访问 |

## 12. 修订记录

| 日期 | 版本 | 说明 |
|---|---|---|
| 2026-11-15 | V1 | 初稿：定位、拓扑、会话、REST/WSS 接口、快照二进制、命令语义、插件与参数流程、安全、版本与测试 |
