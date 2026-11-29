# svbox / svbox-Android 性能优化清单（待兼容性收敛后按序实施）

> **核心原则**：不纠结一次性冷启动微调，优先攻克**运行期每秒执行数千～数万次的超高频热路径**（哪怕单次只省几微秒，乘以高频调用就能显著改善 1% Low 帧率、交互流畅度、CPU 余量与发热续航）。
>
> **架构约束**：Layer 1 [`svbox`](file:///storage/Users/currentUser/Workspace/svbox) 保持 100% 通用 Linux 容器运行时（零 Android/OHOS 专有逻辑）；只读 `rootfs14/` 始终 0 字节改动；所有优化项均需前后同口径微基准 + `HAD-W32` 真机实测验收。

---

## 一、当前性能基线留档（2026-11-28，`HAD-W32` Kirin X90）

### 1.1 `svbox` 系统调用微基准（`cpu12–19` 大核，[`test/bench/bench.c`](file:///storage/Users/currentUser/Workspace/svbox/test/bench/bench.c)，单位 `ns/op`）

| 测试项 | 原生 `native` | 纯 `inline` | `inline + backstop`（`hybrid` 系统服务） | `pure_seccomp`（`adaptive` 下 App/Zygote） | 备注 |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **`getpid`** | `290` | `230` (0.79×) | `318` (1.10×) | `286` (0.99×) | 已走 BPF 直通 |
| **`pread_4k`** | `803` | `1,498` (1.87×) | `1,497` (1.86×) | `800` (1.00×) | 已走 BPF fast-io |
| **`pwrite_4k`** | `1,492` | `2,178` (1.46×) | `2,194` (1.47×) | `1,506` (1.01×) | 已走 BPF fast-io |
| **`stat`** | `7,169` | `18,266` (2.55×) | `23,539` (3.28×) | `35,036` (4.89×) | 路径解析 + `SIGSYS` |
| **`open_close`** | `12,929` | `24,482` (1.89×) | `30,435` (2.35×) | `50,487` (3.90×) | 路径解析 + 2 次 `SIGSYS` |
| **`readdir_64`** | `68,721` | `73,896` (1.08×) | `83,739` (1.22×) | `122,517` (1.78×) | 含虚拟目录合并 |
| **`fstat`** | `671` | `1,289` (1.92×) | `3,023` (4.51×) | **`12,874` (19.19×)** | 吃完整 `SIGSYS` 往返 |
| **`mmap+munmap 64K`** | `1,536` | `2,759` (1.80×) | `6,176` (4.02×) | **`26,105` (17.00×)** | 2 次 `SIGSYS` 往返（各 ~11 µs） |

> **关键发现**：`pure_seccomp` 下单次内核 `SIGSYS + rt_sigreturn` 固定开销约 **`+10–12 µs`**；目前 `adaptive` 默认对 Zygote 及全部 Android App 启用 `--no-inline-patch`，因此**任何漏在 BPF 直通表外的高频 syscall 都会放大 10×–19×**。

### 1.2 宿主机运行期 `hiperf` 基线（《棕色尘埃 2》60 FPS 前台稳态，4s 采样）
- 历史大头 `smaps_rollup`（`55.71%`）已于 `57e8fa0` 降至 **`0.00%`**；
- 当前剩余宿主机 Top 热点为纯图形 IPC：`recv (14.53%)`、`pthread_cond_signal (5.75%)`、`gpu-work-server __read_chk (5.43%)`、`RenderThread::main (3.10%)`、`epoll_wait (1.73%)`、`send (1.61%)`。

---

## 二、P0 级优化：BPF 高频直通与指令重排（最高性价比，约 50 行通用代码）

> **目标文件**：[`svbox/src/loader/backstop.c`](file:///storage/Users/currentUser/Workspace/svbox/src/loader/backstop.c)（对照 [`svbox/src/payload/logic/dispatch.c`](file:///storage/Users/currentUser/Workspace/svbox/src/payload/logic/dispatch.c) 与 [`net_stack.c`](file:///storage/Users/currentUser/Workspace/svbox/src/payload/logic/net_stack.c)）
> **预估综合收益**：60 FPS Vulkan 游戏 CPU 占用下降 **10%–20%**，WebView / ART GC / SQLite / 应用内滑动流畅度提升 **15%–30%**。

- [ ] **P0-1：`sendto(206)` / `recvfrom(207)` 无地址分支（`arg4 == 0`）BPF 直通**
  - **现状**：Guest 侧所有 `gfxstream` Vulkan/GLES 命令包（`send`/`recv` 每秒数千～上万次）、音频流、已连接 TCP/TLS 全部命不中 BPF 白名单，每次吃 `~11 µs` 的 `SIGSYS`。
  - **方案**：在 `backstop_filter()` 中判断 `(nr == 206 || nr == 207) && arg4_lo == 0 && arg4_hi == 0` 直接 `SECCOMP_RET_ALLOW`（仅当 `!cfg.isolate` 且无需用户态逐包统计时，或由 `svbox-net` 侧统一统计代理流量）。
  - **安全边界**：
    - `arg4 != NULL`（带 `sockaddr_un` 路径改写、无连接 UDP 路由、带 `sockaddr_nl` 地址）依然走 payload，语义 100% 不变；
    - 虚拟 `AF_NETLINK` FD 底层是已连接 `AF_UNIX SOCK_SEQPACKET`，无地址 `send`/`recv` 直接通内核即可正确收发；
    - 仅确认 `/proc/net/dev` 实时 `rx/tx` 计数需求（普通直连流量若无强需求可豁免，或按参数开关控制）。
  - **预期**：`send`/`recv` 从 `~11 µs` 降至 `~0.8 µs`（**~13×**）。

- [ ] **P0-2：`mmap(222)` 常规匿名分配、`mprotect(226)` 非可执行、`madvise(233)` 非破坏性分支 BPF 直通**
  - **现状**：ART GC 读屏障、Scudo 分配器、Unity 堆、Chromium PartitionAlloc 每秒大量调用，全部吃 `SIGSYS`（`mmap+munmap 64K` 实测慢 **17×**）。
  - **对照 [`dispatch.c:517-536`](file:///storage/Users/currentUser/Workspace/svbox/src/payload/logic/dispatch.c#L517-L536)**（100% 语义等价，零兼容风险）：
    1. `mprotect(226)`：`arg2 & PROT_EXEC (0x4) == 0` → 直接 `ALLOW`；
    2. `mmap(222)`：同时满足 `!(arg2 & PROT_EXEC)`、`!(arg3 & (MAP_FIXED | MAP_FIXED_NOREPLACE))`、`arg3 & MAP_ANONYMOUS`、`arg1_hi == 0 && arg1_lo < 0x10000000`（<256 MiB，保留鸿蒙大内存 >4 GiB 避让）→ 直接 `ALLOW`；
    3. `madvise(233)`：`arg2 != 4 (MADV_DONTNEED) && arg2 != 8 (MADV_FREE) && arg2 != 24 (MADV_DONTNEED_LOCKED)` → 直接 `ALLOW`；进一步当进程处于 `--no-inline-patch` 且未产生任何 `map_exec_copy` 时可评估全放行或快速跳过。
  - **预期**：单次常规匿名 `mmap` 与非可执行 `mprotect` 从 `~13 µs` 降至 `~0.8 µs`（**~16×**）。

- [ ] **P0-3：补齐漏网的 100% 纯透传高频 syscall**
  - 对照 [`dispatch.c`](file:///storage/Users/currentUser/Workspace/svbox/src/payload/logic/dispatch.c) 与 [`slow_syscalls.inc`](file:///storage/Users/currentUser/Workspace/svbox/src/payload/arch/aarch64/slow_syscalls.inc)，以下在 payload 中为纯透传（或仅极窄参数需要拦截），加入 BPF 直通零风险：
    - `timerfd_settime(86)` / `timerfd_gettime(87)`（Android `Looper`/`Choreographer`/`ALooper` 每帧必调）
    - `membarrier(283)`（ART GC / Unity Jobs / Chromium 线程同步高频调用）
    - `getrandom(278)`（HTTPS/TLS/Bionic/加密高频调用）
    - `epoll_pwait2(441)` / `pselect6(72)`（现代事件循环）
    - `fcntl(25)` 当 `arg1 != 0 (F_DUPFD) && arg1 != 1030 (F_DUPFD_CLOEXEC)`（SQLite 每次事务疯狂调用 `F_SETLK`/`F_GETFL`/`F_SETFL`）
    - `mremap(216)` 当 `(arg3 & 4 /* MREMAP_DONTUNMAP */) == 0`

- [ ] **P0-4：BPF 指令热点前置 / 二分树重排**
  - **现状**：[`backstop.c:137-187`](file:///storage/Users/currentUser/Workspace/svbox/src/loader/backstop.c#L137-L187) 采用 40+ 条顺序 `JEQ`，且最高频的 `io_allowed[]`（`read`/`write`/`pread64`/`pwrite64`）排在第 35–41 条末尾。
  - **方案**：将 Top 10 最高频（`futex`, `clock_gettime`, `sendto`, `recvfrom`, `read`, `write`, `pread64`, `pwrite64`, `epoll_pwait`, `mmap`/`mprotect`）置于 BPF 入口最前，或按 nr 有序二分分发（深度从 O(45) 降至 O(6)）。

---

## 三、P1 级优化：高频 IPC / 元数据 / GPU 流水线深度降耗

> **目标**：把剩余高频大头（`ioctl`、`fstat`、`munmap`、Vulkan/GLES 跨进程 socket 唤醒）进一步压低。

- [ ] **P1-1：`adaptive` 模式精细化分级（`hybrid` 优先 + 按需回退 `pure_seccomp`）**
  - **现状**：`adaptive` 对所有从 Zygote fork 出的 App 一刀切开启 `--no-inline-patch`，导致连系统只读 `/system/lib64/libc.so` 里的 `ioctl(BINDER)`、`fstat`、`getuid`/`geteuid`、`openat` 都必须吃 `SIGSYS`。
  - **方案**：大多数应用/反作弊只校验 `/data` 下自身 APK/`.so` 代码段，不校验系统 `/system`/`/apex` 只读镜像；后续可实测将默认 App 策略切为 `hybrid`（`--no-inline-patch-prefix /data --no-inline-patch-prefix /data_mirror`），仅对实测校验系统 `libc.so` 的少数特殊应用落入 `pure_seccomp` 黑名单。
  - **预期**：`fstat` `12.9 µs → 3.0 µs`（**4.3×**），`open_close` `50.5 µs → 30.4 µs`（**1.7×**），Binder `ioctl` 与 `getuid` 省去全部 `SIGSYS` 往返。

- [ ] **P1-2：`munmap(215)` 无 `exec-copy` 快路径**
  - **现状**：[`integrity.c:33`](file:///storage/Users/currentUser/Workspace/svbox/src/payload/logic/integrity.c#L33) 为清理 `vma_track` 拦截全部 `munmap`。
  - **方案**：在未启用 `--guard` 且无 `exec-copy` 时，在 payload 入口以原子计数 `g_vma_track_count == 0` 立即透传；若进一步支持 per-process 无 `exec-copy` 标志，配合 P0-2 可把 `mmap+munmap 64K` 从 `26.1 µs` 整体压至 **`< 2 µs`**。

- [ ] **P1-3：`fstat(80)` 普通 FD 零开销快路径**
  - **现状**：[`dispatch.c:749`](file:///storage/Users/currentUser/Workspace/svbox/src/payload/logic/dispatch.c#L749-L754) 每次 `fstat` 都调用 `proot_vfd_fix_fstat()` 查虚拟 FD 表，但 99.9% 的 FD 是普通文件。
  - **方案**：加 `g_vfd_active_count == 0` 原子快路径与 1024-bit 无锁位图（仅置位 procfs/vdev FD），并配合 P1-1 避免 `SIGSYS`。

- [ ] **P1-4：`gfxstream` 宿主机/客体小包合批与 `RenderThread` 唤醒优化**
  - **依据**：当前 `hiperf` Top 热点已是 `recv (14.53%)` + `pthread_cond_signal (5.75%)` + `epoll_wait (1.73%)` + `send (1.61%)`。
  - **方案**：审计 [`gpu/android_guest/apply_guest_patches.py`](file:///storage/Users/currentUser/Workspace/svbox-Android/gpu/android_guest/apply_guest_patches.py) 中可合并 flush 的 Vulkan 编码调用（在确保不破坏 `seqno` 顺序前提下，减少非同步命令的冗余小包 `send()`），降低内核 socket 切换与 `RenderThread` 条件变量唤醒频次。

- [ ] **P1-5：前台 `DisplayVk` 偶发 `18–22 ms` GPU 尖刺排查**
  - **观测**：`SWAPPY_DIAG` 观测到被其他窗口遮挡时 `swGpu max = 9.2 ms`，前台焦点可见时每 2 秒有 2–4 帧 `swGpu` 尖刺至 `18–22 ms`（均值仍仅 `5.3 ms`，60 FPS 稳态无掉帧，但在重负载 3D 场景下会收窄余量）。
  - **方向**：核查 Maleoon 916 上 `DisplayVk::postImpl()` 与 `VkDecoder` 共享队列锁 `m_compositorVkQueueLock` 的竞争，以及 ArkUI 顶栏刷新频率（如 FPS 数字更新节流至 500–1000ms），减少与游戏帧的 GPU 抢占。

---

## 四、P2 级优化：单游戏独立移植包（Standalone HAP）专项（规划预留）

> 等主体兼容性稳定后，在模拟器内附带「导出单游戏独立运行环境 HAP」功能时同步落地：

- [ ] **P2-1：按游戏裁剪最小 Android 运行时**
  - 移除独立游戏不需要的系统服务/桌面/MediaProvider 扫描/多余后台广播，缩减常驻进程数（60+ → ~15）与冷启动耗时（目标 < 5s）。
- [ ] **P2-2：分层只读存储与启动预热**
  - 只读底座层 + 游戏只读 APK/资源包层 + 独立轻量可写存档层（消除 15+ GB 重复拷贝与大目录 `stat` 风暴）；
  - 持久化 `svc_cache` 跨进程预热 + Vulkan PSO 管线缓存与 ART AOT Profile 随包打包，根除首进关卡着色器编译卡顿。
- [ ] **P2-3：游戏画像固化运行参数**
  - 导出时记录已验证最优配置（`syscallMode`、`refreshRate`、`resolution`、键鼠映射、CPU 核集策略），做到开箱即稳满帧。

---

## 五、实施后统一验收标准

每落完一组优化（如 P0 全部），按以下同口径验收并追加记录到 [`docs/EXPERIENCE_LOG.md`](file:///storage/Users/currentUser/Workspace/svbox-Android/docs/EXPERIENCE_LOG.md)：

1. **`svbox` 全量回归 & 纯净度**：`test/` 全量测试 100% PASS，Layer 1 零 Android/OHOS 关键词。
2. **同口径微基准对比**：在 `HAD-W32` 大核 `cpu12–19` 复跑 `bench.c`（对比第 1.1 节表格），验证：
   - `mmap+munmap 64K`（`pure_seccomp`）：`26,105 ns` → 目标 `< 5,000 ns`（P0-2） / `< 2,000 ns`（+P1-2）；
   - 新增 `sendto/recvfrom (addr=NULL)`、`mprotect (RW)`、`timerfd_settime`、`fcntl(F_GETFL)` 微基准均达到原生 `~1.0×–1.2×`。
3. **`HAD-W32` 真机应用实测**：
   - 《棕色尘埃 2》3D 场景 60.0 FPS 稳态下 `hiperf` 宿主机与客体 CPU 占用对比下降；
   - 切后台→零旋转回归前台仍保持 <1s 自动回满 60 FPS；
   - Chromium / Edge / WebView / 微信 / 游戏反作弊零回归崩溃。
