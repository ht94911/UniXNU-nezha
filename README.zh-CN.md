# YouNiXNU 设备树 — 小米 17 Ultra（`nezha`）

[English Documentation (README.md)](README.md)

本仓库提供在 **小米 17 Ultra（`nezha`，高通骁龙 8 至尊版 Gen 5 / SM8850）** 上基于 [YouNiXNU](https://github.com/YouNiXNU/docs) 无损双启动 **iOS 27.0.1（`24A446`，arm64e，4 KiB 页）** 所需的完整设备树、内核与用户态驱动、UEFI 固件及端到端构建打包工具链。整个过程无需重新分区，完整保留原厂 Android HyperOS 系统与数据。

## 硬件支持状态

| 子系统 | 硬件平台 | 实现说明 | 状态 |
| --- | --- | --- | --- |
| SoC 与 CPU | 高通 SM8850（6+2 Oryon，8 核） | PSCI 1.1 单核与 OSI 簇休眠（`0x01000054`），Canoe WALT 调频 | 已支持 |
| 显示与触控 | 1200×2608 120 Hz OLED、Goodix/HID | DPU 零拷贝直出、SDR Gamma 背光曲线、多点触控与音量/电源键 | 已支持 |
| GPU 与 Metal | 高通 Adreno 840（`a840`） | 原生 Metal V2（`AIR -> NIR -> IR3 -> Gen8 PM4`）、HWCG、160 MHz 静置降频、WebGL 2.0 | 已支持 |
| 视频编解码 | 高通 Iris VPU 4.0 | 硬件 H.264/HEVC 解码与 HEVC 编码（`VPU4` + `H264H7.videoencoder`） | 已支持 |
| 存储 | UFS 4.1（LUN 0，4 KiB LBA） | `ShengUfs` 物理块边界隔离的钉住文件根卷（`SHNGROOT`）、持久 APFS Data、`VROOTB01` | 已支持 |
| 无线网络 | 高通 WCN7860（Peach） | 原生 Wi-Fi 7（`NezhaWcn7860`）与蓝牙（`QcaBluetooth`） | 已支持 |
| 蜂窝基带与定位 | SM8850 Modem + IPA v5.5 | `QcomBaseband`（`NBARCH01` 归档、QMI/RMTFS/IPA）与 GNSS 定位服务 | 已支持 |
| 音频 | LPASS ADSP + TAS25xx + WCD9395 | AudioReach GPR/APM/PRM、ACDB 音频图自动提取、立体声扬声器/麦克风、`NezhaAudio27.driver` | 已支持 |
| 相机 | OVX10500U + OV50M + S5KJN5 + S5KHPE | 四摄 CAMSS/CSIPHY2.4/CCI/IFE 管线与 Metal ISP（`libNezhaCamera27.dylib`） | 已支持 |
| 传感器与马达 | SSC + TCS3760 + IMU + 线性马达 | 原生 SSC 传感器桥接（`__nezsensor`）与触觉引擎（`NezhaHaptics27`） | 已支持 |
| 电源与热管理 | PMIC SPMI v8 + Gen4 ADC + SC8585 | 电池/温度遥测、JEITA/CCCV 充放电控制、低静置功耗（约 `-90 mA`） | 已支持 |
| 引导固件 | EDK2 + DarwinBoot | `uefi/nezhaPkg`（`NezhaBootShim` + `SILICIUM_UEFI.fd`），支持内存临启与 UFS 无电脑双启 | 已支持 |

## 仓库目录结构

```text
.
├── BoardConfig.toml          # 板级启动参数、内存布局与打包默认配置
├── device.toml               # YouNiXNU 设备清单与内核构建集成定义
├── products.toml             # YouNiXNU 产品定义（uni_nezha-ios27-reference）
├── proprietary-files.txt     # 小米 17 Ultra 原厂安卓与 Apple IPSW 本地输入清单
├── local_manifests/          # YouNiXNU repo 工作区清单
├── profiles/                 # iOS 27.0.1（24A446）系统画像与符号锚点
├── soc/                      # 高通 SM8850（Kaanapali）平台公共层
├── dts/ & adt/               # 设备树源码与 ADT 规范化配置
├── patches/                  # YouNiXNU 内核集成层（uck-12377）
├── drivers/                  # 原生内核与用户态驱动（Adreno840、NativeMetalA840、Iris、Camera、USB、UFS、AppSync）
├── package/                  # 板级子系统驱动（Audio27、Baseband27、Bluetooth27、Camera、Haptics27、Power27、Sensors、Wcn7860）
├── components/               # 模块化组件清单
├── uefi/                     # EDK2 nezhaPkg 固件源码与无损双启切换工具
├── docs/                     # 架构说明、无损双启规范与真机验证记录
└── tools/
    ├── pinfile/              # 安卓钉住文件分配、裸块写入与 FIEMAP 物理块导出工具
    ├── prelink/              # 严格 38 组件 arm64e fileset 预链接器
    ├── trustcache/           # 多模块 TrustCache 生成器
    ├── vroot/                # RSA-3072 机主 VerifiedRoot（VROOT01 / VROOTB01）签发工具
    └── package/              # 统一端到端打包工具集：
        ├── extract_android_firmware.py  # 通过只读 ADB 一键提取小米 17 Ultra 全部原厂原料
        ├── pack_root.py                 # SHNGROOT 根卷（root.img）装配器
        ├── pack_baseband.py             # NBARCH01 基带归档（baseband.img）打包器
        ├── pack_sensors.py              # 8 MiB __nezsensor 传感器 ustar 打包器
        ├── pack_camera.py               # 纯 Python ELF64 + Chromatix 相机固件（__nezcam / __nezaux）打包器
        ├── pack_firmware.py             # 6 段固件注入、ACDB 音频图提取、严格预链接与 HMAC 封签
        ├── pack_adt.py                  # 可启动 Apple DeviceTree（kernel.macho.adt）生成器
        ├── pack_gpuaddon.py             # NGPUADD2 用户态叠加包与 TrustCache 构建器
        ├── pack_ramdisk.py              # DBRDISK1 初始 Data 种子（scratch-data.img）打包器
        ├── pack_bootimg.py              # FAT32 payload.img 与 Android boot-final.img 打包器
        ├── build_userland_macos.py      # macOS arm64e 用户态驱动与插件编译器
        ├── build_uefi.py                # 纯源码 EDK2 CLANGPDB UEFI 编译器
        ├── extract_os_files.py          # 从已解密 OS.dmg 提取所需原生系统文件
        └── build_image.py               # 一键式全流程镜像组装入口
```

> **合规声明**：本仓库**仅包含源代码与构建工具**，不包含任何 Apple 二进制/IPSW、高通或小米私有固件、设备密钥或个人身份数据。所有闭源固件与系统镜像均由机主从自己的手机和官方 IPSW 在本地提取生成。

## 从零构建与部署流程

### 环境准备

- **Linux 宿主（x86_64/arm64，如 Ubuntu 24.04 / WSL2）**：Python 3.11+、`openssl`、`mtools`（`mkfs.vfat`、`mcopy`）、`clang`/`lld`（编译 UEFI）、Android NDK（编译 `pinfile`），Python 依赖 `capstone` 与 `pyfsapfs`。
- **macOS 宿主或 CI runner（Xcode 16+ / iPhoneOS SDK）**：用于编译 XNU 内核（`m kernel`）、编译 arm64e 用户态驱动（`build_userland_macos.py`），以及使用 `/usr/bin/aea` 解密官方 `.dmg.aea` 镜像。
- **目标设备**：已解锁 Bootloader 并具备 root 权限的小米 17 Ultra（`nezha`），电脑端已配置 `adb` 与 `fastboot`。
- **官方 IPSW**：`iPhone14,4` 的 iOS 27.0.1（`24A446`）官方恢复固件。

### 第一步：从小米 17 Ultra 提取原厂安卓原料

将手机保持在原厂 HyperOS 安卓系统并连接 USB，运行只读提取工具，自动抓取并整理全部 GPU、VPU4、音频 ADSP/ACDB/校准、Wi-Fi 7、蓝牙、传感器、相机及基带/EFS 原料：

```bash
python3 tools/package/extract_android_firmware.py \
    --out-dir ./work/vendor-inputs
```

### 第二步：准备 Apple 系统镜像与机主签名策略

在 macOS 上解密 `24A446`（`iPhone14,4`）IPSW 中的 OS 与 Cryptex1,SystemOS 镜像，解压 `kernelcache.release.iphone14`，并保留两份 IPSW `.trustcache` 文件。

生成属于你自己的 RSA-3072 密钥对并签发 `OS.vroot`、`SystemOS.vroot` 与 `kernel.macho.vroot`：

```bash
python3 tools/vroot/make_ios27_vroot_bundle.py \
    --gen-key \
    --private-key ./work/keys/owner-private.pem \
    --public-key ./work/keys/owner-public.pem \
    --os-image ./work/donor/043-69531-664.dmg \
    --systemos-image ./work/donor/043-70042-713.dmg \
    --out-dir ./work/vroot
```

组装 `SHNGROOT` 根卷镜像与 `NBARCH01` 基带归档镜像：

```bash
python3 tools/package/pack_root.py \
    --os-image ./work/donor/043-69531-664.dmg \
    --systemos-image ./work/donor/043-70042-713.dmg \
    --out ./work/images/root.img

python3 tools/package/pack_baseband.py \
    --baseband-dir ./work/vendor-inputs/baseband \
    --out ./work/images/baseband.img
```

在 macOS 上生成空白 APFS 初始 Data 种子并打包为 `DBRDISK1`：

```bash
hdiutil create -size 512m -fs APFS -volname Data -layout NONE -format UDRW ./work/data-seed.dmg
python3 tools/package/pack_ramdisk.py pack \
    --input ./work/data-seed.dmg \
    --output ./work/images/scratch-data.img
```

### 第三步：在手机端创建钉住文件并导出物理块映射

编译 `tools/pinfile/pinfile.c` 并推送至 `/data/local/tmp/pinfile`，在 `/data/unixnu/ios27/` 下预分配钉住文件（不动任何安卓分区），通过 `pinfile rawwrite` 将 `root.img` 与 `baseband.img` 写入各自物理块，对只读镜像设置不可变属性（`chattr +i`），并导出物理块表：

```bash
# 在手机 root shell 中执行（预分配钉住文件、裸块写入并导出物理块表）：
/data/local/tmp/pinfile create /data/unixnu/ios27/root.img 14920
/data/local/tmp/pinfile create /data/unixnu/ios27/baseband.img 176
/data/local/tmp/pinfile create /data/unixnu/ios27/data.img 65536
/data/local/tmp/pinfile extents /data/unixnu/ios27/root.img --json > root-extents.json
/data/local/tmp/pinfile extents /data/unixnu/ios27/data.img --json > data-extents.json
/data/local/tmp/pinfile extents /data/unixnu/ios27/baseband.img --json > baseband-extents.json
/data/local/tmp/pinfile extents /data/unixnu/ios27/payload.img --json > payload-extents.json
```

完整的钉住文件分配与安全保护规范请参阅 [docs/DUALBOOT.md](docs/DUALBOOT.md)。

### 第四步：从源码编译内核、用户态驱动与 UEFI

#### 4.1 编译 XNU 内核与基础设备树（macOS）

```bash
mkdir -p younixnu-ws && cd younixnu-ws
repo init -u https://github.com/YouNiXNU/manifest.git -b main
mkdir -p .repo/local_manifests
cp /path/to/UniXNU-nezha/local_manifests/nezha.xml .repo/local_manifests/
repo sync -j8

# 嵌入第二步生成的机主 RSA-3072 公钥
mkdir -p device/xiaomi/nezha/local
cp /path/to/work/keys/owner-public.pem device/xiaomi/nezha/local/ios27-root-owner-public.pem

source build/envsetup.sh
lunch uni_nezha-ios27-reference
m nothing
m dtb
m kernel-prep
m kernel --usb-debug
```

生成产物：
- `out/uni_nezha-ios27/global__reference/dtb/device-tree.normalized.adt`
- `out/uni_nezha-ios27/global__reference/kernel/raw-kernel.macho`

#### 4.2 编译 arm64e 用户态驱动与 HAL 插件（macOS）

```bash
python3 tools/package/build_userland_macos.py \
    --out-dir ./work/userland
```

#### 4.3 编译 UEFI 固件（Linux）

```bash
python3 tools/package/build_uefi.py \
    --out-dir ./work/uefi
```

### 第五步：一键组装完整启动镜像

执行统一打包入口，自动完成 6 个内核固件段打包（含 ACDB 音频图、传感器 ustar、相机 CSIPHY/Chromatix 模组）、严格 38 组件预链接、HMAC 封签、设备树补全、用户态叠加与 TrustCache 构建，最终输出 `boot.img` 与 `payload.img`：

```bash
python3 tools/package/build_image.py \
    --raw-kernel ./work/kernel/raw-kernel.macho \
    --base-adt ./work/kernel/device-tree.normalized.adt \
    --vendor-inputs ./work/vendor-inputs \
    --donor-kernelcache ./work/donor/kernelcache.decompressed \
    --os-dmg ./work/donor/043-69531-664.dmg \
    --vroot ./work/vroot/kernel.macho.vroot \
    --scratch-data ./work/images/scratch-data.img \
    --ipsw-trustcaches \
        ./work/donor/043-69531-664.dmg.aea.trustcache \
        ./work/donor/043-70042-713.dmg.aea.trustcache \
    --userland-dir ./work/userland \
    --root-extents ./work/extents/root-extents.json \
    --data-extents ./work/extents/data-extents.json \
    --protected-extents ./work/extents/payload-extents.json \
    --baseband-extents ./work/extents/baseband-extents.json \
    --baseband-image ./work/images/baseband.img \
    --shim ./work/uefi/NezhaBootShim.bin \
    --uefi-fd ./work/uefi/SILICIUM_UEFI.fd \
    --out-dir ./work/out
```

> **基带开关说明**：如仅需 Wi-Fi 环境，省略 `--baseband-extents` 与 `--baseband-image` 即可，`pack_adt.py` 会自动关闭 `/baseband` 配置。
>
> **扩展用户态叠加说明**：如需叠加额外的第三方用户态组件或动态库注入，可通过可重复参数 `--extra-userland DIR`、`--patch-dylib <OS内路径>:<overlay内路径>:<注入库路径>[:weak]` 与 `--extra-boot-args <参数>` 接入。

### 第六步：无损临时启动

严禁刷写 `boot_a` 或改动安卓分区，使用 `fastboot boot` 临时从内存启动：

```bash
adb reboot bootloader
fastboot boot ./work/out/image/boot.img
```

重启或关机后自动返回原厂 Android HyperOS。

## 相关文档

- [系统架构说明](docs/ARCHITECTURE.md)
- [无损双启与钉住文件存储方案](docs/DUALBOOT.md)
- [真机验证报告](docs/HARDWARE-VERIFICATION.md)

## 开源协议

本仓库板级集成源码、打包工具与文档基于 [BSD-2-Clause-Patent](LICENSE) 协议开源（个别文件以其头部 SPDX 声明为准）。
