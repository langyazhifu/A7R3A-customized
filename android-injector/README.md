# android-injector · A7R3A SA2 手机一键注入器

把最终全功能 **SA2（V1.80 + SA1 + ABCDF）** 固件直接内置进安卓 APK，通过 **USB OTG** 连接索尼 **ILCE-7RM3A（A7R3A）** 实现免电脑、免 root 一键纯 RAM 注入。

- 应用名：`A7R3A一键注入` ｜ 包名：`com.a7r3a.sa2injector` ｜ 版本：`1.3.1-SA2`（versionCode 4）
- 系统要求：Android 6.0（API 23）及以上，手机需支持 USB OTG（Host 模式）
- 纯 Java + Android 官方 `UsbDeviceConnection` API，**无 native 依赖、无 Python/Chaquopy、无需 root**

> **从旧版升级**：v1.3.1 起改用独立包名 `com.a7r3a.sa2injector`（避免与上游官方同名包冲突），
> 若手机已安装旧版 `com.a7r3a.injector`，请先卸载旧版再安装新版；签名证书不变，与上游官方 App 可共存。
> 本版重点修复了「安卓手机注入不成功」的 USB 大包传输与握手可靠性问题，详见文末「v1.3.1 修复说明」。

## 1. 直接安装使用（推荐普通用户）

到仓库 [Releases](https://github.com/langyazhifu/A7R3A-customized/releases/latest) 下载 `A7R3A_SA2_Injector.apk` 安装即可。

1. 相机设置：USB 连接模式设为 **大容量存储（Mass Storage）**，保持开机（电量充足）。
2. 用支持数据传输的 OTG 线 / 转接头连接手机和相机（不要用 MTP 模式）。
3. 打开「A7R3A一键注入」App：
   - 系统弹出 USB 访问权限对话框时点 **允许**（若切换 Service Mode 重枚举后再次弹出，也点允许）。
   - 点 **① 一键注入 SA2（自动识别并卸载旧版）**。App 会自动：MSC 认证切换到 Senser Service Mode（`0x0336`）→ 开启 shell 终端 → 若已有旧模块自动卸载 → 挂载 `/tmp_bt` 内存盘 → 安装/复用 FL4 LUT 内核模块（ABI v3）→ 注入 `addon_lut_sa.so` → 校验就绪标志。
   - 弹出 **VERDICT: PASS** 后即可直接拔掉 OTG 线拍摄。
4. 其它按钮：`② 卸载当前模块`（不关机退出扩展）、`查看相机状态/日志`、`复制全部日志`（遇到问题时复制反馈给作者）。
5. 纯 RAM 特性：关机或拔掉电池约 10 秒即完全恢复出厂，不写入相机 Flash。换版或重注无需每次拔电池，按钮①会自动卸载旧版。

### 常见问题
- **提示当前为 MTP 模式**：在相机菜单把 USB 连接改为「大容量存储」。
- **OTG 不识别 / 没有权限弹窗**：部分国产手机需在系统设置里手动开启「OTG 连接」（长时间不用会自动关闭）；确认转接头支持数据而非仅充电；重插 OTG 后重试。
- **手机省电策略断连**：注入过程中屏幕保持常亮，若仍断连可在手机设置中临时关闭该 App 的省电限制。
- **卸载后想彻底清干净**：正常关机并拔电池约 10 秒即可清除全部 RAM 驻留与内核模块。

## 2. 从源码构建 APK（面向开发者）

本目录**不包含**作者的发布签名私钥（`*.jks` 已被 `.gitignore` 忽略）。首次执行构建脚本时会在本机 `keystore/` 下**自动生成一个新的自签名密钥库**并复用。
因此：**你自己构建的 APK 与 Release 下载的 APK 签名证书不同**，互相覆盖安装时安卓会提示签名冲突，先卸载旧版再装即可（卸载 APK 不影响相机 RAM，重开相机或重新注入即可）。

### 依赖
- JDK 17（设置环境变量 `JAVA_HOME`）
- Android SDK Platform `android-34` 与 Build-Tools `34.0.0`（设置环境变量 `ANDROID_HOME`）
- Python 3.8+（仅用于运行构建脚本，打包阶段不需要 Gradle / Android Studio）

### 一键构建
```bash
cd android-injector
python build_apk.py
```
脚本流程：`aapt2 compile` → `aapt2 link` → `javac` → `d8` → `zipalign` → 生成/复用本地 keystore → `apksigner` 签名并验证 → `aapt dump badging` 检查。
输出：`android-injector/dist/A7R3A_SA2_Injector.apk`。

可选环境变量：
- `A7R3A_KS_PATH`：自定义 keystore 路径（默认 `keystore/a7r3a-sa2.jks`）
- `A7R3A_KS_PASS`：自定义 keystore 密码（默认本地自签密码）
- `ANDROID_HOME` / `ANDROID_SDK_ROOT`：Android SDK 根目录

`app/assets/` 已内置发布版三件套（`addon_lut_sa.so`、`a7r3_fl4_r3a.ko`、`dual_hud_payload.bin`），开箱即可打包，且**默认不再自动从其它目录同步固件**（防止误把不同分支的 `.so` 打进 APK）。若确实需要从固件构建树同步，显式设置 `A7R3A_FIRMWARE_TREE=<expanded-menu 目录>` 即可。

## 3. 测试与验证

### PC 端字节级向量验证（`VerifyCore.java` / `VerifyProtocol.java`）
将原版 Python（keystone / pmca）生成的机器码与协议收发脚本导出到 `testdata/`，在 PC JVM 上与 Java 实现逐字节比对：
- 覆盖 `sha1_faulty` 60 组向量、各 PID 认证分支（含非 `0x0336` 仅前 4 字节哈希规则）、2.1MB 多块分片上传与 40KB 响应重组、`setTerminalEnable` 包序；
- 覆盖 7 个远程 ARM32 辅助 ELF 与 `sdk_stub.bin`（含 PID 位数变化导致的 `.balign 4` NOP 填充与 ELF `p_filesz/p_memsz` 动态更新），共 110+ 组向量与原版 keystone 输出完全一致。

### 全栈「模拟手机 OTG → 模拟相机固件」端到端仿真（`sim_test/`）
不 mock App 内部逻辑，而是给 `MainActivity` / `UsbBridge` / `AndroidUsbLink` / `InjectorCore` 提供精简 Android API 测试替身，通过本地 TCP 桥连接 Python 编写的相机侧固件模型（独立用 pmca 原版密钥做密码学验签、模拟 MSC→`0x0336` 断连重枚举、TTY 回显与碎片分包、BusyBox shell、内核模块状态机）。

运行方式（需 JDK 17 与 Python 3.13/3.14，在完整克隆的仓库根目录下）：
```bash
cd android-injector/sim_test
python make_stubs.py
python run_sim.py
```
覆盖 5 大场景 15 项断言：冷启动 MSC 切换+自动挂 tmpfs+防重复点击、旧模块热换版（自动卸载+FL4 复用+新文件名槽位）、MTP 模式零包拦截、慢授权异步等待+`insmod` 失败自动重试、同开机周期卸载→查状态→再重注。

## 4. v1.3.1 修复说明（针对「手机注入不成功」）

1. **Senser 32 KB 分块写 + Android 单次传输 ≤16 KB**（核心修复）：旧版一次 `bulkTransfer` 直接发送 641 KB 的 `.so`，Android USB Host 不会自动拆 URB，常见 `-ENOMEM`/超时，导致半包与 `Wrong senser sequence`。现与 Windows 版 `SenserWriteChunk=0x8000` 对齐，每个 32 KB 块单独重试 4 次，底层每笔再限制 16 KB。
2. **端点 STALL 清除与会话重连**：写失败时主动发 `CLEAR_FEATURE(ENDPOINT_HALT)`；整个 Service 终端建立失败时清除全部端点 STALL、重建 USB 连接并重试一轮；终端握手最多 3 次（先探测是否 active，再二次认证），避免 `ERROR_BUSY` 式重复占用。
3. **权限等待与总超时解耦**：连接总时限从 60 s 提高到 180 s，容纳 MSC→Service Mode 重枚举后的第二次 USB 授权弹窗；PendingIntent 仅 API 31+ 使用 `FLAG_MUTABLE`。
4. **安全校验加固**：注入前强制核对 `/version.txt == 37161_01.2021032401`；校验 `.ko` 为 ARM32 `ET_REL`、`.so` 为 ARM32 `ET_DYN`；**绝不 `rmmod a7r3_fl4`**；注入后严格核对 `SDK_LUT_ABI=0x3`，若残留旧 ABI 内核模块会明确提示拔电池断电 10 秒。
5. **独立包名与版本可见性**：包名改为 `com.a7r3a.sa2injector`，`versionCode=4` / `versionName=1.3.1-SA2`；启动日志显示版本与内置 `.so`/`.ko` 完整 SHA-256，便于核对下载包是否一致。

## 5. 验证边界说明
上述字节级测试与全栈仿真均已在 PC 端通过（含 32 KB 分块、固件预检、ABI 校验）；**APK 尚未在实体安卓手机 OTG 上做真机联调**（不同品牌手机内核 `usbfs` 分包行为与 OTG 省电策略可能有差异）。首次真机使用如遇异常，请点 App 内「复制全部日志」并到本仓库提 Issue 附上日志。

## 6. 许可证
本目录代码按 **GPL-3.0** 发布（与主项目一致，见仓库根目录 `LICENSE`）。
Senser USB 认证与封包协议参考自 [`ma1co/Sony-PMCA-RE`](https://github.com/ma1co/Sony-PMCA-RE)（MIT）；远程内存加载与模块注入思路参考上游 `expanded-menu` 的 `ram_loader` 工具链。
