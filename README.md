# OEL Recomp Launcher

为 **Operation Eternal Liberation (Recomp)** 制作的纯原生 **C++20 / Win32 / GDI+** 单文件启动器，**无 Python、无 .NET、无额外 DLL 依赖**。

## 特性

- **轻量单文件与低占用响应**：编译产物 `OEL-Recomp-Launcher.exe` 约 **3.15 MB**（含内嵌高清底图 `assets/pic1.png`、矢量标题 `assets/logo.svg` 与应用图标 `assets/oel.ico`）。采用预烘焙 GDI DIB 双缓冲缓存、内存配置缓存与 **30 FPS 重绘上限**，空闲零占用且交互即时响应。
- **极简无边框主页**：全幅背景搭配原生 GDI+ 矢量渲染标题，默认按屏幕分辨率 **60%**（16:9，且自动限制在工作区内）居中显示；支持按住背景拖动窗口，仅保留左下角并排的 **「开始游戏」** 与齿轮图标 **设置** 按钮，以及右上角最小化 / 关闭按钮。
- **Ace Combat Infinity 风格设置 HUD**（点击 **「设置」** 展开）：
  - 支持鼠标点击、**鼠标滚轮快速调整项目/切页**、`Q / E` 切换分类、`↑ / ↓` 选择、`← / →` 调整、`Enter` 编辑或执行、`Esc` 返回。
  - **RPCN 设置**：配置 `[RPCN]`（Host、Port、UDP 3658 绑定网卡、NpId、Password、Token、CertSha256）、`[GameServer]`（Url、UseSystemProxy），支持临时离线模式（仅在启动游戏期间置空 Host/Url，退出后自动恢复），保留 `config.ini` 原有注释与未知节。游戏内画面、音频、手柄与 VR 设置直接由游戏内 **F4 菜单** 管理。
  - **RPCN 账户**（原生 Windows Schannel TLS 1.2 + `PBKDF2-HMAC-SHA3-256`，协议 v34，与 `ACI-CN-Recomp` 及 RPCS3 RPCN 完全兼容，无需额外 DLL）：支持当前账号 **登录检查**（验证通过后自动 `Terminate` 释放会话）、**新账号注册**、**找回 / 重置密码**（两步式邮箱重置令牌）以及 **重发邮箱验证 Token**；共享 `<游戏目录>\rpcn-trust` 证书指纹信任库。
  - **TSS 管理**：本地查看 `NPWR04428_00-0..14.tss` 与可选 Slot 15 覆盖层状态、手动从本地目录导入 TSS、导入/移除 Slot 15 覆盖层、设置/重置 `[Game] TssDir`；重编译版直接使用游戏自带 TSS，启动游戏时不做自动复制或下载。
  - **存档工具**（已适配上游 `ACI-CN-Recomp` 的 `tus\<RPCN账号>\backups\` 布局与单次 `.tdt.restore` 恢复机制，同时兼容 RPCS3 布局）：支持自动识别当前账号存档目录、可扩展 `save_fields.ini` 字段编辑器（CRC-32/BZIP2 校验、搜索与大表滚动）、Penalty Rank 清零、Co-Op 匹配率恢复至 1550、活动机体与自定义项解锁及 `.before-unlocks.json` 快照回滚、TUS 自动备份列表与一键恢复、清除待恢复暂存以及新游戏覆盖（0 字节空哨兵）；所有修改均写入 `<账号>\<槽位>.tdt.restore` 而不覆盖原备份文件。
  - **启动器与工具**：自由配置游戏目录、游戏资源文件夹（`game` / `UsrDir` / `Eboot`）、实时调整主页窗口缩放比例（40%–90%）、原生 Windows `BCrypt` SHA-256 文件校验（内嵌 `NPUB31347` 2.11 清单）、Windows 防火墙预检与一键放行 `game.exe`、上游版本更新检查及快捷打开目录/配置/日志。

## 编译方法

需要 **Windows 10/11 (x64)**、**CMake ≥ 3.20**、**Ninja**、**LLVM (`clang++` + `llvm-rc`)** 与 **Visual Studio MSVC x64 工具链（Windows SDK）**：

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_RC_COMPILER=llvm-rc
cmake --build build
```

编译产物位于 `build\OEL-Recomp-Launcher.exe`，首次运行后会在同目录生成 `launcher.ini`。

## 开源协议

本项目采用 **[GNU Affero General Public License v3.0 (AGPL-3.0)](LICENSE)** 开源协议。
