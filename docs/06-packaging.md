# 06 打包、分发与跨平台交付

> 目标：一次构建产出可离线安装、可重定位、可增量升级的 Windows/Linux 交付物，并让插件成为独立可分发的单元。
> 版本：0.1 ｜ 状态：评审草案

---

## 1. 交付物矩阵

| 产物 | 平台 | 形式 | 用途 |
|---|---|---|---|
| `SRSP-<ver>-win64.zip` | Windows | 便携目录 | 免安装、内网拷贝、CI |
| `SRSP-<ver>-win64.msi` / `.exe` | Windows | 安装器 | 正式交付、开始菜单、文件关联 |
| `SRSP-<ver>-x86_64.AppImage` | Linux | 单文件 | 跨发行版便携运行 |
| `srsp_<ver>_amd64.deb` | Debian/Ubuntu | 包 | 系统集成、依赖声明 |
| `srsp-<ver>-linux-x86_64.tar.gz` | Linux | 便携目录 | 服务器/无头部署 |
| `*.srpkg` | 全平台 | 插件包 | 插件独立发布与升级 |
| `srsp-sdk-python-<ver>.whl` | 全平台 | Python wheel | 脚本与自动化 |
| `sbom.json` / `SHA256SUMS` | 全平台 | 元数据 | 合规与校验 |
| 符号包 `*.pdb` / `*.debug` | 全平台 | 独立归档 | 崩溃分析 |

命名规范：`<产品>-<语义版本>-<平台标签>`，平台标签固定为 `win64`、`linux-x86_64`、`linux-aarch64`（预留）。

---

## 2. 运行时目录布局（可重定位）

```
SRSP-1.0.0-win64/
├─ bin/
│  ├─ srsp-studio.exe
│  ├─ srsp-cli.exe
│  ├─ srsp-bridge.exe            # Python 边车启动器（或 .py + 解释器）
│  ├─ srsp_core.dll              # 内核（与 exe 同目录，保证 DLL 搜索命中）
│  ├─ libstdc++-6.dll            # MinGW 运行库（随包）
│  ├─ libgcc_s_seh-1.dll
│  ├─ libwinpthread-1.dll
│  ├─ Qt6Core.dll  Qt6Gui.dll  Qt6Widgets.dll ...
│  └─ platforms/qwindows.dll     # Qt 平台插件（windeployqt 生成）
├─ plugins/                      # SRSP 插件（非 Qt 插件）
│  └─ org.srsp.dynamics.rigid/
│     ├─ plugin.json
│     └─ bin/srsp_dynamics_rigid.dll
├─ share/
│  ├─ srsp/
│  │  ├─ schemas/                # 运行时校验用
│  │  ├─ fonts/
│  │  ├─ stars/                  # 星表
│  │  └─ earth/                  # 基础地球纹理（可选高清包）
│  ├─ doc/
│  └─ licenses/
├─ VERSION.json                  # 构建信息、git hash、依赖清单
└─ LICENSES/                     # 第三方许可证全文
```

要点：

- **可重定位**：所有路径相对可执行文件解析，不写死安装目录；`VERSION.json` 记录构建信息。
- **Qt 插件不与 SRSP 插件混放**：Qt 平台插件固定在 `bin/platforms`，SRSP 插件在 `plugins/`。
- **插件依赖**：插件自带 DLL 与其同目录；加载器使用 `AddDllDirectory` 把插件目录加入搜索路径，避免全局污染。
- **工具链分层**：进程内插件在 Windows 同时产出 `ucrt64` 与 `msvc` 两份二进制，`.srpkg` 内按 `bin/<os-arch-toolchain>/` 分层（标签与解析规则见 02 §2）；MSVC 产物随包带 `vcruntime140*.dll`/`msvcp140*.dll`（或按 02 §4.1 静态链接 CRT）。
- **数据与程序分离**：高精度星历、重力场、地球瓦片可作为独立"数据包"安装到 `share/srsp/data/` 或 `SRSP_DATA_DIR`。

Linux 布局遵循 FHS：

```
/usr/bin/srsp-studio
/usr/lib/srsp/libsrsp_core.so.1
/usr/lib/srsp/plugins/...
/usr/share/srsp/{schemas,stars,earth}
/usr/share/doc/srsp/
```

---

## 3. Windows 打包

### 3.1 依赖收集

对每个 `.exe/.dll` 递归解析导入表：

```bash
# MSYS2 中
ldd srsp-studio.exe | awk '{print $3}' | grep -i '/ucrt64/bin' | sort -u
# 或
objdump -p srsp-studio.exe | grep "DLL Name"
```

脚本 `tools/packaging/collect-dlls.sh`：

1. 从构建目录收集可执行文件与插件；
2. 递归解析依赖，仅保留来自 `C:/msys64/ucrt64/bin` 的 DLL；
3. 排除系统 DLL（`kernel32`、`user32`、`ucrtbase`、`vcruntime` 等）；
4. 复制到 `bin/` 并去重；
5. 生成 `VERSION.json` 与 `SHA256SUMS`（由 `package.sh` 在收集后调用）。

### 3.2 Qt 部署

本机基线 Qt 6.11.1（`mingw-w64-ucrt-x86_64-qt6-base` + `-qt6-tools`，部署工具为 `windeployqt6`）；MSVC 工具链需改用 Qt 官方 MSVC 构建或 vcpkg 的 Qt。

```bash
windeployqt --release --no-translations --no-system-d3d-compiler \
  --dir dist/SRSP-1.0.0-win64/bin \
  dist/SRSP-1.0.0-win64/bin/srsp-studio.exe
```

- 保留 `platforms/qwindows.dll`、`styles/`、`imageformats/`、`iconengines/`；
- **保留 `opengl32sw.dll`**：远程桌面/虚拟机无硬件 OpenGL 时的兜底（Qt 会按需加载）；
- 若使用 Vulkan，保留 `vulkan-1.dll`（系统通常自带，可不带）；
- 多语言：仅保留 `zh_CN`、`en` 翻译文件。

### 3.3 安装器

v1 推荐 **Inno Setup 6**（免费、稳定、脚本简单、支持 per-user 与静默安装）：

- 默认安装到 `%LOCALAPPDATA%\Programs\SRSP`（无需管理员）；
- 可选"为所有用户安装"到 `%ProgramFiles%\SRSP`；
- 开始菜单、桌面快捷方式、`.srproj` 文件关联；
- 卸载保留用户配置（可选清理）；
- 静默参数 `/SILENT /NORESTART`，便于批量部署。

企业需要 MSI 时再引入 WiX（CMake 3.27+ 支持 WiX 3/4 的 CPack 生成器），二者共用同一文件布局。

### 3.4 代码签名

```bat
signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 ^
  /f cert.pfx /p %CERT_PASS% bin\srsp-studio.exe
```

- 签名对象：主程序、CLI、核心 DLL、安装器；
- 时间戳必须；EV 证书可减少 SmartScreen 警告；
- 插件包单独签名（见 §5）。


### 3.5 D1 分级验证现状与检查单（2026-12-31）

| 级别 | 内容 | 结果 |
|---|---|---|
| L-A | `integration.package_layout` + `integration.package_runtime`（PATH 限 System32；CLI/Studio 离屏冒烟）+ per-user 安装/卸载实测（157 文件，注册表清零） | ✅ 已做，**仅为近似干净**，不等于真实干净机 |
| L-B | Windows Sandbox / 一次性容器 | ⛔ 当前不可做：`WindowsSandbox.exe` 缺失；无 Docker；WSL 无可用发行版。不得标为通过 |
| L-C | 管理员（UAC）安装变体 | ⏳ 未做：当前会话非管理员；需交互桌面 UAC 由用户确认 |

**L-C 人工检查单（交互桌面、管理员）**

1. 由用户在 UAC 提示中确认，以管理员身份启动安装器（`srsp-installer-*.exe`，默认 per-machine 布局）。
2. 确认 CLI 与 Studio 安装到管理员目标（`C:\\Program Files\\SRSP` 或向导所选路径），开始菜单项与卸载注册表项存在。
3. 在新的 `cmd` 中运行 `srsp-cli version`；运行 `srsp-studio --snapshot <png> --renderer qt` 并确认产出 PNG。
4. 通过应用/卸载器卸载；确认安装目录与 `HKCU/HKLM ...\\Uninstall\\...` 项已清除（用户配置按安装器策略保留）。
5. 记录结果（通过/失败、安装路径、残留项、命令输出摘要）到 CHANGELOG 或 docs/06。

未验证：真实干净 VM（需用户提供环境）、管理员变体（L-C）、代码签名/SBOM（B8 触发条件）。

---

## 4. Linux 打包

### 4.1 构建基线

- 在 **Ubuntu 22.04** 容器中构建（glibc 2.35），保证在 22.04/24.04/Debian 12 上可运行；
- 不在滚动发行版上构建发布物（glibc 过新）；
- 链接系统 OpenGL/X11/Vulkan，不打包驱动。

### 4.2 AppImage

```bash
cmake --install "$SRSP_AI_MODEL/Temp/build/linux-gcc-release" --prefix AppDir/usr
linuxdeploy --appdir AppDir \
  --executable AppDir/usr/bin/srsp-studio \
  --desktop-file srsp.desktop \
  --icon-file srsp.png \
  --plugin qt
appimagetool AppDir SRSP-1.0.0-x86_64.AppImage
```

- 需打包 Qt 库与 xcb 相关库；`--plugin qt` 自动处理；
- 验证：在干净容器（`ubuntu:22.04`）中以 `--appimage-extract-and-run` 跑冒烟场景。

### 4.3 deb

CPack DEB 生成器，`CPACK_DEBIAN_PACKAGE_DEPENDS` 声明：

```
libc6 (>= 2.35), libstdc++6, libgl1, libx11-6, libxcb1,
libxkbcommon-x11-0, libvulkan1 | mesa-vulkan-drivers
```

安装路径走 FHS；`postinst` 更新桌面数据库与 MIME。

### 4.4 无头服务器

`srsp-cli` + `srspd`（后续）以 `tar.gz` 交付，不依赖 Qt；渲染用 `renderer.null`；数据目录挂载只读共享盘。

---

## 5. 插件包 `.srpkg`

### 5.1 格式

`.srpkg` 是 zip 容器（存储模式或 deflate），扩展名仅用于识别：

```
org.srsp.env.spice-0.3.1.srpkg
├─ plugin.json
├─ bin/
│  ├─ windows-x86_64/srsp_env_spice.dll
│  └─ linux-x86_64/libsrsp_env_spice.so
├─ data/
│  └─ kernels/README.md          # 大文件不放包内，按需下载
├─ schema/
│  └─ config.schema.json
├─ LICENSE
├─ THIRD_PARTY_NOTICES.md
└─ META-INF/
   ├─ checksums.json             # 每个文件的 sha256
   └─ signature.minisig          # 对 checksums.json 的签名
```

### 5.2 安装

```bash
srsp-cli plugin install ./org.srsp.env.spice-0.3.1.srpkg
srsp-cli plugin list
srsp-cli plugin enable org.srsp.env.spice
srsp-cli plugin rollback org.srsp.env.spice
```

- 安装目录：`%LOCALAPPDATA%\SRSP\plugins\<id>\<version>\`；活跃版本记录在 `installed.json`；
- 校验：解压前验证签名 → 逐文件校验 sha256 → 校验 manifest 与二进制 ABI；
- 失败回滚：安装到临时目录，成功后原子替换；
- 保留最近 2 个版本用于回滚。

### 5.4 当前实现（2026-12-21）

- 打包：`tools/packaging/New-PluginPackage.ps1 -PluginDir <plugins/id> -OutDir dist` → `<id>-<version>.srpkg`，内含 `META-INF/checksums.json`（每文件 SHA-256）；
- 校验/安装：`tools/packaging/Test-PluginPackage.ps1 -Package <file> [-AllowUnsigned] [-InstallRoot <dir>]` → 校验清单与哈希，可选安装到 `<root>/<id>/<version>/` 并更新 `installed.json`；
- 测试：`integration.plugin_package_{build,verify,unsigned_rejected}`；
- **已实现**：安装保留 active/previous 两版本并在 `installed.json` 记录；脚本 `-Rollback <id>` 交换版本；`integration.plugin_package_rollback` 覆盖。\n- **已实现**：minisign 兼容签名/验签（`Sign-PluginPackage.ps1` + `Test-PluginPackage.ps1 -PublicKey`，依赖 OpenSSL Ed25519；签名覆盖 checksums.json 与 trusted comment）；`srsp-cli plugin list|rollback`（`--install-root`）。\n- **已实现**：`srsp-cli plugin install <pkg>`（C++ zip/zlib 解压、SHA-256 校验、Ed25519/minisign 验签，`--allow-unsigned`/`--public-key`/`--install-root`）；require zlib + OpenSSL，缺失时命令报 unsupported。\n- **未实现**：签名密钥分发/吊销（B8）。
### 5.3 签名与信任

- 使用 **minisign**（Ed25519）对 `checksums.json` 签名；
- 平台内置官方公钥；用户可添加第三方发布者公钥；
- 未签名插件只在 `--allow-unsigned` 下可加载，并在 UI 中持续告警；
- 发布者密钥泄露的吊销列表随平台更新分发。

---

## 6. 版本、兼容与升级

| 维度 | 规则 |
|---|---|
| 平台版本 | SemVer；1.x 保持 ABI 1.x 兼容 |
| 场景/项目文件 | 旧版本可打开新文件时提示；新版本自动迁移旧文件并备份 |
| 插件 ABI | 主版本必须匹配；次版本向后兼容 |
| 插件依赖 | 安装时解析能力区间，冲突则拒绝并给出可选组合 |
| 数据包 | 带版本与哈希；不兼容时提示更新插件或数据 |

升级策略：

- 平台升级不覆盖用户插件目录；
- 升级前自动备份 `installed.json` 与设置；
- 大版本升级提供 `srsp-cli doctor` 检查插件兼容性并列出替代实现。

---

## 7. 用户数据目录

| 内容 | Windows | Linux |
|---|---|---|
| 配置 | `%APPDATA%\SRSP\settings.json` | `~/.config/srsp/` |
| 缓存 | `%LOCALAPPDATA%\SRSP\cache\` | `~/.cache/srsp/` |
| 插件 | `%LOCALAPPDATA%\SRSP\plugins\` | `~/.local/share/srsp/plugins/` |
| 日志 | `%LOCALAPPDATA%\SRSP\logs\` | `~/.local/state/srsp/logs/` |
| 项目 | 用户自选（默认 `Documents\SRSP\`） | 用户自选 |
| 录制 | 项目内 `runs/` | 项目内 `runs/` |

原则：程序目录只读；所有可写数据走用户目录；便携模式（`--portable`）将数据放在程序目录旁的 `userdata/`。

---

## 8. 构建产物生成（CMake/CPack）

```cmake
include(InstallRequiredSystemLibraries)
set(CPACK_PACKAGE_NAME "SRSP")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_VENDOR "SRSP Team")
set(CPACK_PACKAGE_CONTACT "dev@example.org")

if(WIN32)
  set(CPACK_GENERATOR "ZIP")
else()
  set(CPACK_GENERATOR "TGZ;DEB")
  set(CPACK_DEBIAN_PACKAGE_MAINTAINER "SRSP Team <dev@example.org>")
  set(CPACK_DEBIAN_PACKAGE_DEPENDS "libc6 (>= 2.35), libstdc++6, libgl1, libx11-6")
endif()
include(CPack)
```

流程脚本 `tools/packaging/package.sh`（随 M3 提供）：

1. Release 构建 + 测试；
2. `cmake --install` 到 staging；
3. 收集运行库（Windows）/ `linuxdeploy`（Linux）；
4. 生成 `VERSION.json`、`SHA256SUMS`、`sbom.json`；
5. 生成 zip / AppImage / deb / 安装器；
6. 在干净环境跑冒烟测试（见 §10）。

---

## 9. 体积预算

| 组成 | 预算 |
|---|---|
| 内核 + 官方插件 | 80 MB |
| Qt6（Core/Gui/Widgets/Quick/Quick3D） | 120 MB |
| 地球纹理（8K + 夜灯 + 法线） | 150 MB |
| 星表、字体、文档 | 30 MB |
| 安装器压缩后 | ≤ 250 MB |
| 安装后 | ≤ 600 MB |

高精度星历（DE440，约 120 MB）与 30 m 地球瓦片作为**可选数据包**，不进入基础安装器。

---

## 10. 发布前冒烟测试

在**干净虚拟机/容器**（无 MSYS2、无开发工具、断网）中执行：

- [ ] 安装器可完成安装/卸载，快捷方式与文件关联正确
- [ ] 首次启动无缺失 DLL/插件报错，版本信息正确
- [ ] 打开示例项目，播放 60 s，帧率达标
- [ ] 切换 2 个动力学插件，结果一致（容差内）
- [ ] 录制 10 s 并回放，状态哈希一致
- [ ] 相机传感器出图，深度/分割通道正常
- [ ] 插件管理器可安装/禁用/卸载 `.srpkg`
- [ ] 中文界面与高 DPI 正常
- [ ] 卸载后用户数据按预期保留/清理

自动化：`tools/packaging/smoke-test.ps1` / `.sh`（随 M3 提供）驱动 CLI 无头用例，UI 用例手工执行。

---

## 11. 发布流程

```
tag v1.0.0
  └─ CI: 构建矩阵（win-ucrt64 / linux-gcc）→ 测试 → 打包 → 签名 → 生成 SBOM
       └─ 制品：zip、安装器、AppImage、deb、符号包、SHA256SUMS
            └─ 干净环境冒烟
                 └─ 发布页 + 变更日志 + 已知问题
```

- 发布分支保护；制品只从 tag 构建；
- 每个制品记录可复现信息（编译器、依赖版本、源码 commit）；
- 符号文件单独归档并保留至少 2 个版本，用于崩溃回溯。
## 发布门禁（2026-11-11）

发布或声明"完成"前必须全部通过，任一失败即阻断：

| 门 | 命令 | 阈值 |
|---|---|---|
| 全量测试 | `ctest --preset win-ucrt64-debug` | 全绿（当前 79 项） |
| 文档 | `ctest -R docs_check` | 通过 |
| 格式 | `ctest -R format_check` | 通过 |
| 动力学性能 | `bench_dynamics semi` | 半隐式 ≤ 300 µs，`verdict=PASS` |
| 世界性能 | `bench_world` | 16 实体 + 扰动 ≤ 1000 µs，`verdict=PASS` |

一键执行：`pwsh -File tools/ci/release_gate.ps1`（失败时列出具体门并返回非零）。

基线记录（2026-11-28，UCRT64 **Release**）：`bench_dynamics semi` 243.2 µs、`bench_world` 8.0 µs（p95 8.6 µs）、`ctest` 84/84（Debug 与 Release 均通过）。

**禁止**为通过门禁而放宽阈值或跳过测试；阈值调整需单独提案并记录理由。
> **性能门必须用 Release 预设**：Debug 构建未优化，`bench_dynamics` 实测约 24.5 ms，不代表真实性能；`tools/ci/release_gate.ps1` 在缺少 `win-ucrt64-release` 构建时跳过性能门并提示配置命令，而不是把 Debug 数字当作失败。
## 打包脚本（2026-11-22）

```powershell
pwsh -File tools/packaging/Pack-Srsp.ps1 `
  -BuildDir deepseek/Temp/build/win-ucrt64-release `
  -OutDir dist -Version 0.1.0 -Check
```

产物：`dist/srsp-<version>-win64.zip`，内含两个应用、`plugins/`、`examples/`、`docs/` 与 `srsp-package.json`（每文件 SHA-256、版本、提交号）。

- 包是**可重定位**的：清单内路径均为相对路径；
- `-Check` 会逐文件复核哈希，任一不符即失败；
- Qt 与 MinGW 运行库由 `windeployqt` + 同前缀 DLL 收集（`-SkipQt` 可跳过）；
- `integration.package_layout` 在每次 `ctest` 中执行同一脚本并自检。
## 安装器（模板）

`tools/packaging/srsp.iss` 是 Inno Setup 6 模板，直接使用上一节生成的 `stage/`：

```powershell
# 一键构建（推荐）：缺工具时返回码 2 并给出安装提示
pwsh -File tools/packaging/Build-Installer.ps1 -StageDir dist\stage -Version 0.1.0

# 或直接调用 iscc
iscc tools/packaging/srsp.iss /DStageDir=dist\stage /DVersion=0.1.0
```

`Build-Installer.ps1` 的返回码：`0` 成功、`1` stage 不完整、`2` 未安装 Inno Setup、`3` 编译失败。

产物：`dist/srsp-<version>-win64-setup.exe`。

**状态（2026-12-01）：按用户安装变体已验证。**

```powershell
Build-Installer.ps1 -StageDir dist\stage -Version 0.1.0 -PerUser
```

实测：编译成功（31.7 MB）→ 静默安装（157 文件）→ 已安装 CLI 在 `PATH=System32` 下输出版本 → 静默卸载（目录与 `HKCU` 卸载项均清除）。

未验证：默认的**管理员变体**需要 UAC，非交互会话无法应答；真实干净 VM 与代码签名仍缺。模板因此保留 `admin` 为默认，`-PerUser` 用于无提权安装与自动化测试。Release 包实测为 **44.97 MB / 154 项**（含依赖闭包；Debug 同结构）。
## 包运行检查（干净机器近似）

```powershell
pwsh -File tools/packaging/Test-Package.ps1 -StageDir dist\stage -OutDir dist\runtime
```

以 `PATH=System32` 的子进程运行 `srsp-cli version`、`world --model ... --law pid`、`srsp-studio --snapshot`，任何对开发机 PATH 的依赖会直接启动失败。

**局限**：它只证明包不依赖本机 PATH，不能替代真实干净 VM（系统组件、字体、权限仍需人工确认）。该检查已发现并修复一次真实缺陷：初版包缺少 `libsrsp_core.dll` 与 gRPC 依赖。
