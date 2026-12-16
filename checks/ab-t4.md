# T4 健康判定和试启动看门狗（离线）

本次没有写 AP、重启或改变看门狗。只读检查发现 procd 每 5 秒喂狗，超时 24 秒。PID 1 的文件描述符指向 /watchdog，设备号为 10,130。当前系统不提供 watchdog0 的 timeleft 等属性。构建树 Linux 6.18.60 未启用 WATCHDOG_SYSFS，OPEN_TIMEOUT 为 0。默认的内核代喂没有首次打开期限。原驱动未声明 WDOG_HW_RUNNING。

## 试启动边界

只有 xrboot 消费并校验两份试用记录后，才给候选槽传入 airoha_wdt.trial_arm=1 和 watchdog.open_timeout=90。稳定槽和救援槽不传。集成时必须合入 src/airoha-trial.config 和 src/airoha-trial.patch，并检查最终内核配置。现有 T3 实验包不包含这些改动。

硬件保护从 Linux 驱动 probe 开始。启动并重载后才标记 WDOG_HW_RUNNING，由内核 watchdog core 代喂至首次打开，最长 90 秒，之后仍有硬件倒计时。首次打开后由原 preinit/procd 负责。90 秒不是复位时刻，180 秒是另一条用户态试用期限。二级引导、解压和 probe 之前卡死仍需现场复位或独立电源控制。若健康程序本身卡死而 procd 仍喂狗，也不会触发硬件复位。

## 一次性调用约定

1. 在锁定的 ab_begin 会话中用核验过的 image 初始化清零的 gate。实验默认 trial_only=true。每 1–2 秒 health_request 新取挑战，单次仅允许一份在途。即使无响应、发起失败或到达 180 秒也必须调用 health_sample，缺失回执传 NULL。不得让网络 I/O 阻塞截止时间。
2. 独立验证端必须确认管理地址、SSH、LuCI、三频实际关联和频率、NAS 与无线端双向通信全部通过后才能签名。签名是 Ed25519 原始 64 字节，输入依次为 ASCII XR-ALL-OK-v1、槽字母、32 字节十六进制票据、32 字节 FIT SHA256 原始值、32 字节随机数，共 109 字节。有效期 2 秒，使用 CLOCK_BOOTTIME。独立公钥 PEM 存在只读 /rom/etc/xr-health.pub。不能复用固件签名密钥。验证端、密钥配置及传输仍待集成。
3. 本机要求可写 overlay 可用至少 8 MiB、br-lan 启用且三频桥端口均处于 forwarding。当前板 NPU 有 1 次历史 mailbox_errors、0 次超时，检查八核寄存器非零、无邮箱超时且错误数不再增长。该检查不能证明实际硬件卸载吞吐。核对 PID 1 持有看门狗、参数和倒计时，必须观察到续喂。采样间隔超过 3 秒或 8 秒内无续喂即重计连续窗口。程序不打开看门狗。
4. 连续健康满 60 秒才允许确认，180 秒截止，试用模式不晋升。ROLLBACK 只返回回退请求，必须在同一锁内确认实际挂载、票据和两份已消费记录一致。UNCERTAIN 禁止自动重启和盲重试。本版没有执行重启的入口。还需接入 procd 一次性调用、超时退出处理及独立失联兜底。

## 验证记录

- 在飞牛独立临时目录，以 Linux 6.18.60 原驱动副本应用补丁，使用 OpenWrt ARM64 GCC 14.4、Kbuild obj-y 编译 airoha_wdt.o，确认内建参数名。未构建或启动完整新内核。
- 按 T3 工具链执行 ubi-test、boot-test、serial-test，另对使用 CFLAGS 的宿主测试启用 UBSan。108 个模拟启动场景通过。两方向各 12 组健康场景在宿主及 ARM64 musl 通过。使用临时密钥、模拟本机采样和存储，覆盖错误票据、槽、摘要、重放、过期、计数停滞、仅试用、本机异常、无回执、环境 CRC 异常、挂载异常以及中途失败后重新计满健康窗口。
- 实机仍须验证内核参数传递、属性可见性、首次接管、真实超时复位、无线回执、断电一致性和恢复路径。未验收前禁止无人值守刷写。
