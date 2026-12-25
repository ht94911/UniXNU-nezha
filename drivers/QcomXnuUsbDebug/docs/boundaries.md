# 支持边界与责任分工

## 通用化范围

SoC 资源放在配置头文件中，DWC3、私有 DMA 域、XNU 输出挂钩和主机控制分别维护。配置头文件适用于寄存器布局兼容的平台；布局变化时需要调整对应实现。当前功能范围为 CDC 调试，不包含完整 Linux USB gadget 子系统。

| 层 | 模块提供 | 消费者必须提供或验证 |
| --- | --- | --- |
| SoC 资源 | 显式基址、窗口、时钟偏移、SID、IOVA 配置与静态检查 | DTS/芯片资料、真实寄存器布局、资源可访问性 |
| 板级交接 | 就绪状态资格检查和受限接管 | 供电、父时钟、PHY/repeater、Type-C DEVICE 路由、退出固件与独占控制器 |
| USB | 无分配 DWC3 轮询、CDC ACM full/high speed | USB 线缆与主机、枚举、吞吐及断线恢复验收 |
| DMA | Qualcomm SMMUv2 私有 S1 域、精确 stream 租约及恢复 | 此实现匹配的 SMMU 布局、空闲 bank/slot/ASID、连续物理内存 |
| OS | Darwin22 版本化补丁、公共接口、worker/panic 接口 | 对应版本的构建、内建链接、启动参数与镜像 |
| 显示 | 一次注册 provider、固定 RGB 快照、分块传输和 PNG 工具 | CPU 映射、缓存同步、实际扫描对象、锁及生命周期 |
| 重启 | 命令排队、ACK drain、独立线程正常 `reboot_kernel` | 已确认 PSCI SMC reset 能力及正常系统关机链 |

SM8550 配置来自已有 socrates 实现。测试中的 relocated 配置仅证明地址/SID/偏移参数化，不证明另一款 SoC 可用。SMMUv3、不同 GCC/PHY 寄存器布局、SuperSpeed、完整冷启动及休眠恢复均需独立实现和验收。

## XNU 与硬件资源

补丁目前仅支持 补丁工具锁定的 XNU 8796.141.3 revision。升级 XNU 要添加独立 profile，核查真实调用路径和编译记录；模块接口不承诺跨版本内核 ABI。日志是额外出口，保留原图形/串口路径。

所有 CPU 可提交日志，只有启动 CPU 服务硬件；正常 worker 每次调度等待约 5ms。当前静态 CPU 积压 4MiB、传输队列 16KiB、DMA arena 32KiB、私有页表 12KiB，另有默认 16MiB 截图快照，须计入内核常驻内存预算。无主机读取、持续超量输出和生产者争用均可丢字节，状态计数用于识别损失。

原生后端只使用私有转换域，不自动降级 identity/BYPASS，不关闭全局 SMMU。地址检查无法防止不可访问总线的异步异常。停止、TLB 同步或所有权无法证明安全时，保留静态内存与租约直到复位；不能强行释放来继续运行。

## 双向控制、重启和截图

控制必须同时开启 `qcom-usb-debug=1 qcom-usb-ctl=1`。CRC32 检测传输损坏，session/sequence 防止会话串线和命令重放；它们不提供身份认证或加密。控制适用于明确开启的开发设备和可信物理 USB 主机。Mac 采集器单独拥有串口，控制客户端通过本地私有 Unix socket 通信。

重启仅在模块持有最终重启回调，或板级显式注册已经验证的现有回调且当前 `PE_halt_restart` 仍与其完全一致时接受。新 profile 默认禁止后者；nezha 的 `QUD_EXISTING_PE_RESET_OWNER=1` 只开放资格注册，消费者还须以 `nezha-usb-reboot=1` 显式开启并提供 NezhaLog 自己的已安装回调。`QUD_PSCI_SMC_RESET=0` 始终禁止模块自行安装/执行 SMC reset；没有合格回调时返回 `nohook`，不覆盖已有回调。资格在能力查询、请求接收和 ACK 排空后的 arm 再次核对，arm 同时核对 session/generation 和两级发送队列。`queued` 只表示命令已接收，随后经过独立线程、日志排空及正常关机链，实际复位与恢复必须观察设备确认。命令不从 IRQ、panic 或 USB 锁内部执行。

nezha Wi-Fi 调试的显式例外：`nezha-usb-reboot=1` 保留正常 shutdown；`=2` 仅在 `qcom-usb-ctl=1 sheng-data-persist=1` 且根卷由包契约固定只读时开放。044 的正常 shutdown 实测卡在根卷卸载后，模式 2 因此在进入 shutdown 之前由独立线程排空 ACK、arm，并再次核对已知 owner、session/generation、空队列与一次性 consume，随后调用 NezhaLog 原有无 UFS 等待的 PSCI 原语。它不执行 sync/unmount、最终截图或日志盘 flush，也不以定时器作为普通启动默认行为；日志明确标为 direct/no-unmount，主机须先保存现场，实际回安卓仍独立验收。模块自身的 `QUD_PSCI_SMC_RESET=0` 不变，硬件原语仍由板级唯一实现负责。

截图默认没有来源，返回 `unavailable`。固定 framebuffer 适配器只接受显示驱动提供的已有 CPU 映射和明确格式，不接收主机传来的任意内存地址。映射/cookie 必须有效至复位；动态扫描缓冲、非一致内存或需要锁的驱动使用自定义 provider。provider 必须有界、无分配、复制完整 RGB888，返回前释放显示引用/锁，不能递归调用日志/USB。

快照上限默认 16MiB，每边不超过 4096，尺寸还须满足 `width*height*3` 上限。BGRA/RGBA 固定适配器丢弃 alpha，不处理旋转、HDR、压缩/tiled buffer 或合成器对象。并发显示写入可能撕裂；要求一致帧时由 provider 固定扫描源并同步。快照证明读取了注册的图像，不证明面板可见、桌面恢复、触控或 Metal shader 执行。

## 验收层级

模型与交叉编译证明算法及编译契约；归档审计证明模块符号；八个 XNU C 单元和冷入口指令片段的编译检查补丁接口。完整内核链接、真实枚举、日志、正常重启与真实扫描截图另行验收。独立模块尚未接入活动设备或刷机，现有检查没有新增硬件验证结论。来源设备的历史证据见 [sources-and-evidence.md](sources-and-evidence.md)。

## 日志覆盖

消息缓冲与早期挂钩只记录已到达这些入口的字节。可选用户态采集器经 root-only BSD sysctl 回传有限分页快照，不依赖 GPU。Darwin22 原生额度 ABI、20H392 私有系统源 ABI 与 SoC 配置分别维护；原厂权限和签名检查保留。固件进入内核前的日志、任意 stdout/stderr、已丢失/关闭/脱敏内容不在覆盖内。完整性和部署方法见 [logging.md](logging.md)。

## nezha XNU23 初始化上下文修正（USB003）

002在真实XNU映射GCC时触发关中断分配断言。原生init现在仅允许正常启动CPU线程、IRQ开启且非中断上下文调用；ml_io_map/unmap、资格回调、域操作、最多5秒枚举及回滚均在独占PREPARING生命周期中执行，未持IRQ-masked runtime/state guard。短state guard仅声明/发布状态，运行时硬件入口在PREPARING/STOPPING拒绝访问；控制台只入CPU队列，状态读取已发布快照，panic不进入半初始化硬件。stop的硬件清理亦在正常上下文进行。

初始化一生一次，不在失败后重复映射。三处映射任一失败立即停，按逆序释放此前映射；资格拒绝且未开始修改硬件也释放全部映射。开始halt/接管后保守保留原来的三份映射和静态DMA直至复位，无法证明停止/恢复时保留租约，不增BYPASS/全局SMMU操作。正常已激活的轮询短guard与panic专用有界排空不是可分配上下文；不从其中初始化或映射。

新增tests/check_init_context.py直接执行生产原生C路径（替换CPU指令/系统声明和硬件接口），模拟XNU映射分配契约、IRQ/CPU/context拒绝、三处映射失败、真实线程竞争、递归日志/panic/状态、清理失败和完整无主机5秒预算。反向突变把映射放回IRQ guard时必须失败。模型与目标构建不能代替下一轮真实启动/枚举。

## nezha USB004 exact stream lease

The default installer still refuses any matching inherited stream. The explicit
ExactUsb entry additionally requires the board's unique USB master declaration,
one canonical unmasked TRANS pair, an idle exclusive S1 bank with no nested or
other-stream references, a halted DEVICE controller, and unchanged global mode.
The old bank is never programmed or reused: its complete configuration image,
ACTLR and fault state remain immutable, and a different unused bank and unused
ASID are required. Wide/overlapping/shared/active/unknown routes refuse before
SMMU writes. FAULT/BYPASS firmware quirks are not probed or emulated.

Read-only observation records all match counts and up to four complete rules,
explicit truncation/completeness, geometry/mode and controller halt. Initial
pairs are re-read to detect torn snapshots. Before the first mutation, every
subsequent domain write and restore, reread all routes, foreign/nested bank and
ASID use, old context image, identity and halted controller. Firmware must have
exited and the caller must own USB and serialize SMMU configuration; observation
is not a hardware atomic lock and cannot authorize a competing firmware writer.

The exact pair is invalidated only after the new private translated bank is
ready; unmatched streams retain existing global fault policy. A failed write
may have taken effect, so ownership/restore checks include each controlled
partial state. Restore invalidates the owned private route, disables/flushes the
private ASID under its own format, restores the unused bank's original image,
then publishes the saved original pair in validity-safe order. The old bank/TLB
is untouched. Lost ownership or poisoned/failed TLB maintenance retains the
lease, mappings and static pages; no implicit retry or freeing DMA is allowed.

Resource sources: N0 live.dtb's 110 apps-SMMU iommus tuples identify only dwc3
SID40/mask0. The DT qcom,handoff-smrs entry is display800/mask2, not a blanket
USB grant. The Qualcomm SM8850 arm_smmu_handoff_cbs model preserves named rules
and banks; data-a-live ArmSmmu4KStreams requires exact slots/no overlap and
exclusive ownership. These are semantic references, not reused bypass/reset
code. Actual inherited USB rule details remain unknown until USB004 runs.
