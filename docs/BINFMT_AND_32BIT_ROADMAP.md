# 跨架构执行（`svbox --binfmt`）与 Android 32 位兼容技术备忘与路线图

> 记录时间：2026-11-28  
> 状态：**规划记录（暂未实施，待主线兼容性收尾后按需启动）**  
> 分层原则：跨架构分发能力（`--binfmt`）严格沉淀在 **Layer 1 `svbox` 通用 Linux 容器层**；具体二进制翻译器（`FEX-Emu` / `Box64` / `qemu-x86_64` / `qemu-arm` 等）由外部按需挂载，`svbox` 不绑定、不感知任何特定翻译器。

---

## 1. 本机硬件与宿主实测结论（HarmonyOS PC · `HAD-W32`）

在 `HAD-W32`（麒麟 X90，20 逻辑核，HongMeng Kernel 1.13.0，4KB 页大小）上实测 3 组核心（`cpu 0..3: 0x48/0xd42`、`cpu 4..11: 0x48/0xd43`、`cpu 12..19: 0x48/0xd03`）：

- **全部 20 核读取 `ID_AA64PFR0_EL1` 均为 `0x0001000100110011`**：
  - `EL0`（bit `[3:0]`）= `1`（**纯 AArch64-only**；若支持硬件 AArch32 则为 `2`）
  - `EL1`（bit `[7:4]`）= `1`（纯 AArch64-only）
- **`/sys/devices/system/cpu/aarch32_el0` 不存在**（与骁龙 8+ Gen 1 等 Cortex-A710 异构 32 位芯片不同，本机无硬件 AArch32 EL0 执行能力）。
- **宿主用户态**：仅含 64 位动态链接器 `/lib/ld-musl-aarch64.so.1`，且应用沙箱无 root / 无法加载 Linux 内核模块（如 `tango32.ko`）。

**结论**：本机运行任何非 AArch64 程序（包括 32 位 ARM `armeabi-v7a` 与 `x86_64` / `i386` Linux）必须通过 **纯用户态二进制翻译器**。

---

## 2. 上游 Android 镜像 ABI 实测盘点

### 2.1 Google 官方 Android SDK 系统镜像（`dl.google.com` 实测 `build.prop`）
覆盖 `google_apis_playstore`、`google_apis`、`android`（default AOSP）全部三个频道：

| 官方镜像系列 | 实测 `build.prop` 关键项 | 是否提供 32+64 混合 |
|---|---|---|
| `google_apis_playstore` `arm64-v8a`（API 29 ~ 35，Android 10 ~ 15） | `abilist=arm64-v8a`、`abilist32=`（空）、`native.bridge=0` | **无（全系列纯 64 位）** |
| `google_apis` & `default` `arm64-v8a`（API 30 / 34） | `abilist=arm64-v8a`、`abilist32=`（空）、`native.bridge=0` | **无（全系列纯 64 位）** |
| `google_apis_playstore` `x86_64`（API 34，Android 14） | `abilist=x86_64,arm64-v8a`、`abilist32=`（空）、`native.bridge=libndk_translation.so` | **无（连 x86_64 A14 也已去 32 位，仅翻 64 位）** |

> Google 官方镜像内闭源的 `libndk_translation.so`（底层 Berberis）仅存在于 `x86_64` 镜像且用于 ARM→x86_64 翻译，**Google 从未提供 ARM32→ARM64 的 Berberis 后端**。

### 2.2 Redroid 官方镜像（Docker Hub `redroid/redroid` 实测）

| Android 版本 | 32+64 混合双架构镜像（arm64 压缩体积） | 纯 64 位镜像（arm64 压缩体积） |
|---|---|---|
| Android 16 | `redroid/redroid:16.0.0-latest` (~839 MB) | `16.0.0_64only-latest` (~699 MB) |
| Android 15 | `redroid/redroid:15.0.0-latest` (~783 MB) | `15.0.0_64only-latest` (~661 MB) |
| **Android 14** | **`redroid/redroid:14.0.0-latest` (~763 MB)** | **`14.0.0_64only-latest` (~643 MB，当前默认)** |
| Android 13 / 12 | `13.0.0-latest` / `12.0.0-latest` | `13.0.0_64only-latest` / `12.0.0_64only-latest` |
| Android 11 ~ 8.1 | `11.0.0-latest` ~ `8.1.0-latest`（默认 32+64） | — |

**模拟器镜像策略**：
- **默认**：保持纯 64 位镜像（`redroid:14.0.0_64only` 或 Google 官方 `arm64-v8a` 镜像），最低内存占用与满血原生性能；
- **可选 32+64 混合模式**：按需拉取 `redroid/redroid:14.0.0-latest`（或 `15.0.0-latest`），配合 `svbox --binfmt arm:...` 运行 `zygote32`。

---

## 3. 架构方案与性能评估

### 3.1 Android 32/64 混合模式（`zygote64_32`）开销
- **对现有 64 位 App 与系统服务**：**性能损耗 = 0%**（按进程严格隔离，`zygote64` 与全部 64 位进程不经过翻译器）。
- **常驻额外开销**：仅多一个 `zygote32` 进程（约 **80 ~ 150 MB 内存**，支持做成开关/按需拉起；空闲时 CPU ≈ 0%）；双架构镜像多占约 300 ~ 400 MB 磁盘。
- **32 位 App 自身表现**：
  - GPU 渲染仍通过 `gfxstream` 走宿主 64 位 Maleoon Vulkan 原生加速；Android 8+ 的 32 位 `libbinder` 默认走 64 位 Binder 协议。
  - CPU 算力取决于所挂翻译器：
    - 商业闭源 **Tango**（ARM32→ARM64，带 AOT + `/dev/tango32` 内核模块）：保留 **75% ~ 90%** 原生算力，但受 EULA 闭源授权与内核模块限制，不能直接开源集成。
    - 开源静态 **`qemu-arm`**：纯用户态、免内核模块、零授权风险，CPU 保留 **15% ~ 30%**（适合轻量工具、AVG/Galgame、2D 老游戏，重度 3D 动作游戏吃力）。

### 3.2 独立 x86_64 Linux 容器开销
- `svbox` 仅拦截 syscall（不解释指令），计算与图形负载中 `svbox` 自身额外开销 **< 2% ~ 5%**。
- 性能主要由外部挂载的翻译器决定：
  - **`qemu-x86_64`（静态）**：**15% ~ 30%**，单文件零依赖，最适合 CLI / Docker 镜像 / 工具链快速落地。
  - **`FEX-Emu`**：**55% ~ 80%**，支持 OpenGL/Vulkan Thunking；本机 **4KB 页大小**天然契合。
  - **`Box64`（含 Box32）**：**65% ~ 90%+**，自动将 `libc`/`libGL`/`libvulkan` 等劫持到原生 ARM64 库。
- **20 核空闲核心协同**：
  - 空闲核心可承担 **后台 Tier-2 优化 JIT 编译**、**安装/启动前多核并行 AOT 预翻译**，以及 **宿主图形（gfxstream）/ I/O / 网络线程物理核隔离**，消除编译卡顿并稳住 1% Low 帧；
  - 单线程热点代码执行速度的上限仍取决于翻译器本身的代码生成质量（阿姆达尔定律）。

---

## 4. Layer 1：`svbox --binfmt` 通用设计规范

### 4.1 CLI 接口（对齐 `--vdev` 风格，可重复，上限 8 条）
```bash
--binfmt <MATCH>:<INTERP>[:<FLAGS>]
```
- **`<MATCH>`**：
  - ELF 架构简写：`x86_64`、`i386`、`arm`、`riscv64`、`riscv32`
  - 通用魔数匹配：`magic@<offset>=<hex>[/<mask_hex>]`（兼容任意可执行格式，如 PE/MZ、WASM 等）
- **`<INTERP>`**：原生宿主架构（AArch64）解释器路径。
- **`<FLAGS>`**（可选组合）：
  - `H`（默认，类内核 `binfmt_misc` `F` 标志）：解释器位于**宿主机路径**，不污染容器 `--root`。
  - `G`：解释器位于**容器内路径**，按容器 VFS 路径解析。
  - `P`（preserve-argv0）：传 `[interp, guest_path, orig_argv0, orig_argv1...]`（标准 Linux `binfmt_misc` `P` 标志）。
  - `0`（qemu `-0` 模式）：传 `[interp, "-0", orig_argv0, guest_path, orig_argv1...]`。
  - 默认（无 `P`/`0`）：传 `[interp, guest_path, orig_argv1...]`。

### 4.2 `svbox` 改动清单（纯 Layer 1，零 Android/OHOS 耦合）
1. **`svbox/src/payload/include/config.h`**：
   - 新增 `struct binfmt_entry` 与 `binfmt_count` / `binfmts[CONFIG_MAX_BINFMTS]` 放入 `payload_config_t`（经 `svbox_handoff_t` memfd 自动继承至全部子进程）。
2. **`svbox/src/loader/options.c`**：
   - 解析并校验 `--binfmt`，更新 `--help`。
3. **`svbox/src/payload/logic/vfs_exec.c`**：
   - 原生 `EM_AARCH64` ELF 优先命中 `elf_magic()`（零开销直跑，天然避免递归死循环）；
   - `#!` 脚本链逐层解析完成后，若最终脚本解释器为异构 ELF（如 x86_64 `/bin/sh`），自动命中 `binfmt_match()` 将整条脚本参数转交翻译器；
   - 异构 ELF 或自定义魔数直接命中 `binfmt_match()`，切 `exec_target` 到原生解释器，保留 `exec_exe` / `exec_name` 为 guest 程序名。
4. **`svbox/src/loader/main.c`**：
   - 初始入口（`!opt.child`）同样执行 `binfmt_match()`，确保首进程即可直接拉起异构程序；
   - `H` 模式解释器若为动态链接 ELF，直接按宿主路径加载其 `PT_INTERP`（静态解释器则无 `PT_INTERP`）。

### 4.3 运行时已具备与需注意的底层保障
- **信号隔离已就绪**：`svbox/src/payload/logic/integrity.c` 已防止 guest/翻译器覆盖或屏蔽 `SIGSYS`，同时把 `SIGSEGV` / `SIGILL` / `SIGTRAP` 直接交还翻译器处理。
- **JIT 与 inline-patch 边界**：配合 `--seccomp-backstop` 时，翻译器动态生成的匿名 JIT 页走 `SIGSYS` 兜底，不会被误改写。
- **低 4GB 地址空间**：32 位翻译器需要低 4GB 映射空间，`svbox` 自身 loader/payload/stub 处于高位 ASLR 区域，互不冲突。
- **Android 32 位额外配套（Layer 3）**：除 `svbox --binfmt arm:...` 与 `redroid:14.0.0-latest` 镜像外，还需为 32 位进程补充一份 `armeabi-v7a` 版本的 guest `gfxstream` / `gralloc` `.so` 放进 `/vendor/lib/` 以对接宿主 64 位 Vulkan 渲染。
