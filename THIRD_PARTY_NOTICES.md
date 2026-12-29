# Third-party notices / 第三方声明

本仓库整体按 GPL-3.0 发布（见 `LICENSE`）。第三方组件保留各自许可：

- **A7R3A-expanded-menu** (1219864497a-tech) — GPL-3.0 — 上游 V1.80 菜单框架与模块。
- **a7r3-ram-extension-menu** (Kevin2651486613) — GPL-3.0 — 原生第 7 类与 A7R3A 移植研究。
- **ZVE10-Plugin 校色研究** — GPL-3.0 — 校色配方/参数映射参考与派生公式。
- **Sony-PMCA-RE** (ma1co) — MIT — VM-Bridge `pmca/` 的 USB/PMCA 协议部分。
- **compiler-rt (LLVM)** — Apache-2.0 WITH LLVM-exception — `libcompiler_rt_pic.a`。
- **libusb** / **pycryptodome** — 由 Linux VM 系统包提供。
- **字体/字形**：LUT 浮窗原有点阵字形来自 **Source Han Sans SC / 思源黑体**（SIL OFL-1.1）；v2.3 新增的 LUT Detail 字形取自 macOS 系统 **PingFang SC Medium** 的光栅化子集，仅用于 13px/11px 菜单点阵；详见 `expanded-menu/docs/LUT-VIEW.md`。

本仓库**不包含** Sony 固件、固件镜像、Sony 提取的 glibc/库文件、LUT 素材或 `A7C ScreenCal`（PolyForm Noncommercial）的代码/二进制。

上游文档内部分 “MIT” 表述为历史遗留；以本仓库顶层 `LICENSE`（GPL-3.0）及第三方自身许可为准。

---

## SA2 衍生扩展补充来源声明（本次 Fork 新增）

本 Fork 在 V1.80 基础上新增的 SA1 / SA2 拍摄辅助模块及 `android-injector/` 进一步参考/移植了以下开源项目：

| 项目 | 许可证 | 借鉴 / 移植范围 |
|---|---|---|
| **CamCorePilot/a7r3-custom-menu** (https://github.com/CamCorePilot/a7r3-custom-menu) | **GPL-3.0** | SA1 景深合成的 `ds_*` 闭环相位状态机（`local/modules/a7r3_shoot_assist_core.c` 中 `ds_*` 相位与步进时序）、焦点记忆 A/B 与定时 B 门 HDR 的 OSAL 按键队列发送（`ds_key` / `db_key` ABI）设计。原项目面向 ILCE-7RM3 fw 3.10，本项目将其算法适配至 ILCE-7RM3A fw 1.00。SA2 A 景深增强在该状态机上衍生扩展。 |
| **Kevin2651486613/a7r3-ram-extension-menu** (https://github.com/Kevin2651486613/a7r3-ram-extension-menu) | **GPL-3.0**（早期版本 MIT，以当前上游许可及源码标注为准） | 除上游已集成的模块外，SA2 D「长按按键+拨轮调 EV」（`local/modules/a7r3_ev_dial.c`）参考/移植了其「曝光补偿波轮：屏蔽物理波轮 + 长按按键调曝光补偿」的交互与拦截设计；SA2 F「SD 卡参数自动保存」（`local/modules/a7r3_config*`）参考了其 `A7R3EXT\CONFIG.CFG` 存储格式与防抖保存机制并加入纯 RAM 白名单与原子完整性校验；SA2 新增「画幅与真实 JPEG 尺寸」功能的纯整数流式 JPEG 解码/编码核心（`local/modules/a7r3_sw_jpeg.c/.h`）**移植自其 `a7r3_sw_jpeg`**（本 Fork 在原解码器基础上扩展了跨批次状态保持式编码接口 `swj_enc_stream_begin/feed8/finish`，裁剪几何、EXIF 修补与 SD 后台胶水 `a7r3_aspect_crop*` 为本 Fork 新增）。 |
| **ma1co/Sony-PMCA-RE** (https://github.com/ma1co/Sony-PMCA-RE) | MIT | `android-injector/`（纯 Java USB Host 注入器）完整参考其 Senser 认证、密钥哈希、分包封包与终端 shell 协议规范（包含 `senserKeys` 密钥常量），属于协议互操作实现。 |
| **pbatard/libwdi** (https://github.com/pbatard/libwdi) | LGPL-3.0 / GPL-3.0 等（见上游） | PC 注入脚本通过上游 `win_usb_driver.py` 引用其 Zadig 工具下载地址用于用户自行绑定 USB 驱动（本仓库不打包 Zadig 可执行文件）。 |
| **masterflai/pmca-re-reloaded** (https://github.com/masterflai/pmca-re-reloaded) | 见上游仓库 | 服务/驱动注入与工具链生态研究参考。 |

以上项目的版权与商标归各自作者所有；本 Fork 新增代码整体按 GPL-3.0 发布，与上述 GPL-3.0 代码及 MIT 协议组件兼容。各项目原作者不对本 Fork 的修改内容背书。
