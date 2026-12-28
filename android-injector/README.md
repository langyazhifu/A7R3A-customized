# android-injector · A7R3A SA2 手机一键注入器

把最终全功能 **SA2（V1.80 + SA1 + ABCDF）** 固件直接内置进安卓 APK，通过 **USB OTG** 连接索尼 **ILCE-7RM3A（A7R3A）** 实现免电脑、免 root 一键纯 RAM 注入。

- 应用名：`A7R3A一键注入` ｜ 包名：`com.a7r3a.injector` ｜ 版本：`1.0-SA2`
- 系统要求：Android 6.0（API 23）及以上，手机需支持 USB OTG（Host 模式）
- 纯 Java + Android 官方 `UsbDeviceConnection` API，**无 native 依赖、无 Python/Chaquopy、无需 root**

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

`app/assets/` 已内置发布版三件套（`addon_lut_sa.so`、`a7r3_fl4_r3a.ko`、`dual_hud_payload.bin`），开箱即可打包。若你在完整仓库内修改了 C 源码并用 `tools/build_sa_arm.py` 重新编译，构建脚本会自动优先从 `../expanded-menu/build/addon_lut_sa.so` 和 `dist/` 同步最新固件文件。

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

## 4. 验证边界说明
上述字节级测试与全栈仿真均已在 PC 端通过；**APK 尚未在实体安卓手机 OTG 上做真机联调**（不同品牌手机内核 `usbfs` 分包行为与 OTG 省电策略可能有差异）。首次真机使用如遇异常，请点 App 内「复制全部日志」并到本仓库提 Issue 附上日志。

## 5. 许可证
本目录代码按 **GPL-3.0** 发布（与主项目一致，见仓库根目录 `LICENSE`）。
Senser USB 认证与封包协议参考自 [`ma1co/Sony-PMCA-RE`](https://github.com/ma1co/Sony-PMCA-RE)（MIT）；远程内存加载与模块注入思路参考上游 `expanded-menu` 的 `ram_loader` 工具链。
