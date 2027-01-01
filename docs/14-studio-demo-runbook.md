# Studio 开发者演示运行手册（手动启动 + 自动 demo + SPICE）

- 日期：2027-01-01
- 适用范围：本地 Windows MSYS2 UCRT64 构建；需要 `srsp-studio` 可执行文件
- 关联：[11 模块总览](11-module-overview.md)、[02 插件契约](02-plugin-contract.md)、[05 MSYS2 开发环境](05-msys2-dev-environment.md)、[06 打包](06-packaging.md)

## 1. 目标

手动启动 Studio 后无需先改任何参数即可看到**一段自动运行过程（5 s demo）**，通过场景、属性面板、进度条与状态标签直观检查当前工程（World / WorldPose / PID / 可选 SPICE 插件）的开发进度。

## 2. 标准启动（默认无 SPICE，自动 demo）

在已构建的开发者环境（先按 [05](05-msys2-dev-environment.md) 设置 `Enter-AgentEnv.ps1` 与 PATH）：

```powershell
Set-ExecutionPolicy -Scope Process Bypass -Force
. .\tools\ai\Enter-AgentEnv.ps1 -Model deepseek
$env:Path = 'C:\msys64\ucrt64\bin;' + $env:Path

.\deepseek\Temp\build\win-ucrt64-debug\bin\srsp-studio.exe examples\models\arm6.srm.json
```

启动后的可见流程（无需点击）：

1. Studio 立即 `start_demo_run(5000)`：
   - 重置 dynamics/World（保留环境与已安装的 SPICE provider）；
   - PID 目标设为 joint1 = **0.2 rad**，启用内置 PID；
   - 以 16 ms 定时器约 1× 实时步进（每次 `advance(16)`，每步 1 ms）。
2. 底部出现 **`Run demo (5 s)`** 按钮、进度条与状态标签 `demo: running N/5000 ms`；
3. 约 5 s 后自动停止：`demo: done 5000/5000 ms`，Play 按钮恢复 `Play`，状态栏显示 `demo complete: 5000 ms simulated`；
4. 此时右侧 properties 应显示 `step: 5000`、`time: 5 s`（按实际渲染/调度略有差异时以 `demo: done` 为准），viewpoint overlay 含 `SPICE: off` 与 `demo ...` 行。

可手动操作：

- **Pause / Play**：暂停/继续当前 demo；**Step**：单步 1 ms；**Reset**：重置 World/dynamics；
- **Run demo (5 s)**：重新开始 5 s demo；
- **PID joint1** 复选框/目标滑杆、**joint1 torque** 滑杆：手动检查控制器与力矩行为；
- 时间线滑杆/属性面板/场景树/视口。

## 3. 可选 SPICE 环境（手动验证插件流程）

前置：CSPICE 官方 N0067 源码已在本地（如 `deepseek/Temp/spike/spice/cspice-win/cspice`），并开启可选插件构建：

```powershell
cmake --preset win-ucrt64-debug -DSRSP_ENABLE_SPICE_PLUGIN=ON `
  -DSRSP_CSPICE_SOURCE_DIR=<解压的N0067源码目录>
cmake --build --preset win-ucrt64-debug --target srsp_env_spice srsp_studio
```

（默认构建 `SRSP_ENABLE_SPICE_PLUGIN=OFF`，CI 不含 CSPICE；启用了可选构建后请记得改回 OFF 或使用单独 build 目录再跑默认门禁。）

让 Studio 启动时预填并启用 SPICE（仅本 PowerShell 会话）：

```powershell
$build = '.\deepseek\Temp\build\win-ucrt64-debug'
$env:SRSP_SPICE_MANIFEST = "$build\plugins\org.srsp.env.spice\plugin.json"
$env:SRSP_SPICE_KERNELS  = 'C:\path\latest_leapseconds.tls;C:\path\de440s.bsp'
$env:SRSP_SPICE_ET0      = '788961600'     # 2025-01-01 TDB；可按仿真时段修改
$env:SRSP_SPICE_OBSERVER = 'EARTH'
.\$build\bin\srsp-studio.exe examples\models\arm6.srm.json
```

预期可见：

- SPICE 面板自动填入 manifest/kernels/et0/observer，`Use SPICE` 勾选，状态标签 `SPICE: active calls=N`（每步 SUN/MOON 查询，calls 随 demo 增长）；
- properties 有 `spice: SPICE: active calls=N` 行；viewport overlay 含同样状态；
- 自动 demo 仍正常结束（`demo: done 5000/5000 ms`）；
- 若 manifest/kernels 错误，标签变 `SPICE: load failed: ...` / `SPICE: init failed: ...`，`Use SPICE` 自动取消勾选，status bar 显示原因。

手动使用 SPICE 面板：填写 manifest、kernels（用 `;` 分隔 LSK/SPK 等）、et0、observer → 勾选 `Use SPICE` 或点 `Load / Apply`；取消勾选 → 清除 provider 并卸载插件。`Browse...` 可打开文件选择对话框（manifest；kernels 支持多选）。

## 4. 无头自动检查（CI/开发回归）

```powershell
ctest --preset win-ucrt64-debug -R integration.studio
```

默认三项均通过（无 SPICE）：`integration.studio_selftest`、`integration.studio_ui`、`integration.studio_ui_rhi`。带 SPICE 环境变量运行 UI 自测（离屏）：

```powershell
$env:QT_QPA_PLATFORM = 'offscreen'
$env:SRSP_SPICE_MANIFEST = "$build\plugins\org.srsp.env.spice\plugin.json"
$env:SRSP_SPICE_KERNELS  = '...lsk;...spk'
$env:SRSP_SPICE_ET0      = '788961600'
.\$build\bin\srsp-studio.exe --selftest-ui examples\models\arm6.srm.json
```

应看到：

```
PASS: SPICE provider active (SPICE: active calls=30)
PASS: joint torque command applied (5.0 N*m)
PASS: PID joint1 reached 0.201 rad
PASS: scene matches the world environment
PASS: demo run 200 ms completed and stopped
PASS: studio panels wired (bodies=7, joints=6, timeline=60000)
```

（自测中的 demo 为 200 ms 快速断言；交互启动默认 5000 ms。）

## 5. 已知边界

- Studio 渲染的 Earth 位置仍取自 `EnvironmentSpec`；SPICE provider 覆盖的是 World 步进采样位置（SRP/eclipse/第三体等），不是 Earth 可视化已由 SPICE 驱动——若需画面一致需后续把场景 Earth 也接 provider；
- `ephemeris.eclipse` 仍未实现（插件返回 `SRSP_E_UNSUPPORTED`）；
- 插件与内核不入仓库；默认构建无 CSPICE；CI 默认仍 110 项、不注册可选插件测试；
- 可选插件构建在本机 UCRT64 GCC 验证；CI/内核分发/许可仍需用户决策（见 [02 插件契约](02-plugin-contract.md) 实现状态与计划 of record D-13）。
