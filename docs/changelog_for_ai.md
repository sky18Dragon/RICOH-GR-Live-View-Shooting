# Changelog for AI Agents

本文件记录对后续 AI/Codex 有帮助的项目级事实变化。代码提交日志仍以 Git 为准。

## 2027-01-01 — 富士 X100VI 连续预览与横屏快门

- 代码确认：横屏连续预览；`FujiDriver::shoot()` 在 `Previewing` 时走 PTP `0x100E`，其余走蓝牙；预览中断后自动重开，意外断开的蓝牙自动重连。
- 实机确认（X100VI）：预览期间蓝牙快门写入被确认但不拍照。PTP 快门拍到后，命令端口之外的事件通道（55741）依次发 `0xC004`（已拍）和 `0xC001`（预览可取）；不用 `0x9022` 取走预览，画面停住，约 10 s 后断线。
- 实机确认（X100VI）：视频没人读时相机不回答 PTP 指令；异常断开后约 60–77 s 内蓝牙没有响应。
- 实机确认（X100VI）：取流约 14 min、约 9.7 fps；最终版脚本触发 5 次快门，5 次均收到 `0xC004`，无断线。
- 代码修改（共用）：`GrWifi::begin()` 在 `WiFi.mode()` 之前注册事件回调，修复偶发崩溃；理光固件同样受影响。
- 实机确认（X100VI）：关闭预览后相机约 5 s 才退出遥控，其间蓝牙快门被确认但不拍照（按 `D229` / `D22A` 剩余量判断）；热点开启后没有客户端加入时，相机 13 s 后仍不拍照。
- 代码修改：转竖屏 1.5 s 后关闭预览（原为 30 s），`ClosingPreview` 等 `a68e3f66` 报告热点关闭再允许快门；热点开启途中转竖屏改为连上后正常结束。实机自测 2 次转竖屏各拍 1 张，均拍到。
- 用户确认（2027-01-01）：修改后转竖屏，相机屏幕正常切回拍摄画面；其余功能正常。
- 实机确认（GR IV，全量固件，用户操作 + 串口日志）：预览打开 13 次全部成功，无 `Guru Meditation` / `Backtrace`；竖 / 横屏快门、重启后横屏、关机后唤醒正常；预览 4.0–7.2 fps。
- 观察（GR IV，未修改，无改动前的同条件日志可比）：带信道提示或缓存参数的首次 Wi-Fi 连接多次超时约 2–3 s，之后自动重试成功；蓝牙密钥失效时 `BLE binding: state=BOND_INVALID` 每轮循环都打印，约 16 s 输出 3474 行。
- TODO_UNVERIFIED：GR II、GR III 系列未随 `gr_wifi.cpp` 改动复测。

## 2026-12-31 — 富士 X100VI 取得第一帧画面

- 代码确认：转横屏时通过蓝牙让相机开热点（`600655e6` 写 `04 00`），连 192.168.0.1:55740 完成 PTP 握手，启动取景后从 55742 取一帧，然后结束会话并关闭 Wi-Fi。只取一帧，没有连续预览。
- 实机确认（X100VI，用户操作 + 串口日志，一次）：可直接设 `DF01=22` 进入取景，不必先进图库状态 20；`DF24=0x2000B`；相机未要求按 OK 即给出状态 6。
- 实机耗时：开热点 7.8 s，加入 Wi-Fi 3.8 s，握手到视频端口打开 1.7 s，第一帧 0.3 s。画面 640×480，27,714 字节，解码 37 ms。
- 热点密码不写日志，也不存入闪存（`WiFi.persistent(false)`）。
- TODO_UNVERIFIED：连续取流、帧率、重复进出横屏、取景后蓝牙快门、相机弹确认框的情况；640×480 按 216×144 解码，画面比例是否正确。

## 2026-12-30 — 富士 X100VI 蓝牙配对、重连与快门

- 代码确认：`brands/fujifilm/` 实现安全蓝牙协议（固件 ≥ 1.30）的配对、按序列号重连和快门；`FujiDriver` 只依赖接口，协议规则与状态机由 `native-fuji-x100vi` 覆盖。
- 快门成功 = 相机确认了写入，不等于确认拍到照片；失败不补拍。
- 理光固件体积不变，未改动理光源码。
- 实机现象（X100VI，2026-12-31）：配对加密成功且能触发快门，但相机停在“确认配对中”，配对列表里没有本设备，重启后连不上。
- 代码修改：连接时按 furble / libfuji 补全状态订阅并写入定位间隔（原先只订阅 4 项）；必需项失败即视为连接失败。
- 实机确认（X100VI，2026-12-31，用户操作 + 串口日志）：补全注册后可完成配对，约 11 s 就绪；StickS3 重启后自动重连约 7.6 s；相机断开（0x213）后重连约 7.9 s；重连后快门写入均被确认。
- 观察：相机约每 10 s 通过 `ad06c7b7` 请求一次位置，并通过 `f9150137` 请求对时；目前都不应答，连接和快门未见异常。
- TODO_UNVERIFIED：按键次数与照片张数是否一致、长时间连接与耗电、相机固件版本（用户未提供）。

## 2026-12-30 — 编译期选品牌 + 富士 X100VI 空驱动

- 代码确认：新增 `RVF_BRAND_RICOH` / `RVF_BRAND_FUJIFILM`（每个固件恰好一个，默认理光）、`ActiveCameraDriver`、`brands/fujifilm/FujiDriver`，以及环境 `sticks3-fuji-x100vi`、`native-fuji-x100vi`。
- 富士驱动当时只是占位（已被上一条取代）：未实现任何富士协议，不启动 BLE / Wi-Fi。不要据此声称支持 X100VI。
- TODO_UNVERIFIED：富士固件与本次理光固件均未在实机上运行。

## 2026-10-13 — LiveView BLE 快门回滚 + BLE/Wi-Fi 共存调优（待实机验证）

- 代码确认：GR III / GR IV `allowBlePreviewParking=false`，横屏 LiveView 期间保持 BLE、快门走 BLE（GR III 横屏 HTTP 快门出现断连后回滚）；`LIVEVIEW_MAX_FPS` 回到 7。HTTP 快门路径代码保留未启用。
- 代码确认：新增 BLE LiveView 低占空比（102.5 ms / latency 0 / 6 s）机制与开关 `BLE_LIVEVIEW_LOW_DUTY_ENABLED`，Normal 参数与 `connect()` 一致由 `static_assert` 保证；重连识别用 `connectionSerial()`。
- 实机确认（GR IIIx，用户日志 2026-10-13）：低占空比平均约 4.0 FPS 且出现一次快门写入无应答 → 监督超时；连接时参数平均约 6.2 FPS、8/8 快门确认。据此默认关闭低占空比。Wi-Fi RSSI −30～−52 dBm，无意外断开，Wi-Fi 链路不是瓶颈。
- 代码确认：相机状态通知订阅移到 BLE WLAN ON 之前；推流期间不再触发（原先 LiveView 打开后阻塞 4.3–4.8 s，误触发卡顿看门狗）。
- 代码确认：Wi-Fi 显式 `WIFI_PS_MIN_MODEM`、STA HT20、TX 19.5 dBm；新增 STA 断开原因记录与 `LINK:` 周期日志。
- 实机确认（GR IIIx，用户日志 2026-10-13 15:31–15:35）：状态通知订阅提前到 WLAN ON 之前后无误报卡顿，横屏 20 次 BLE 快门全部确认、无断连，FPS 约 5.5。
- 代码确认：相机 AP join 未关联 1.5 s 即重新 join（最多 3 次）；Passkey 输入窗口 45 s → 28 s 并显示倒计时（GR IIIx 约 30 s 以 0x213 放弃配对），提交后安全等待延长 `RICOH_BLE_PASSKEY_BOND_WAIT_MS`（10 s）。
- 文档修正：GR III WLAN 门控实际为"读取成功且非 BLE_STARTUP / POWER_OFF_TRANSFER"（代码早已放行 OTHER / PLAYBACK），`power_state_policy.md` 等已同步。
- 实机确认（GR IIIx，用户日志 2026-10-13 15:45–15:50）：Wi-Fi 快速重试每次在 1.53 s 触发、约 0.27 s 后连上，相机 AP join 由约 4.0 s 降到约 1.8 s；Passkey 在窗口第 ~26 s 提交、31.3 s 完成绑定，依赖新增的提交后等待。
- 代码确认：充电指示去抖（`charging_indicator_policy.h`）：开即时显示，关需原始值持续 12 s 为未充电；满电补充时的 3–6 s 来回跳动显示为充电中。
- 自动化：Native 121/121 通过。ESP32 固件编译未在本次会话验证（用户本机编译烧录）。
- TODO_UNVERIFIED：订阅提前后 GR IIIx 横屏拍摄断线是否复现；GR III / GR IV 回归；RSSI 与安装方式关系。

## 2026-09-04 — GR II 支持完成实机验证

- 用户确认当前 `codex/feat-gr-ii-support` 分支的 RICOH GR II 支持已在真实相机上验证通过。
- 已验证支持范围包括 Wi-Fi-only 手机配网、连接相机 AP、LiveView 和 HTTP 快门链路；GR II 不使用 BLE。
- 支持状态升级为“已实机验证”。相机固件版本、长期 FPS、MJPEG 响应细节和是否进入过快门 fallback 分支仍需在正式实机记录中补充，不能据此推断所有 GR II 固件版本均已回归。

## 2026-07-24 — GR IIIx 本分支固件实机验证

- 用户确认当前 `codex/feat-gr3-family-support` 分支固件已通过 RICOH GR IIIx 相机实机验证。
- 该结论只升级 GR IIIx，不自动覆盖 GR III、GR III HDF 或 GR IIIx HDF；这些机型仍需独立实机记录。
- 详细实机矩阵、相机固件版本、StickS3 commit、是否清空 NVS、FPS/耗时和去密日志仍待补充到 `docs/gr3_family_test_record.md`。

## 2026-07-18 — GR III Family 协议 Profile 实现（待实机验证）

- 新增 `Gr2Family` / `Gr3Family` / `Gr4Family` / `Unknown` 能力模型；Unknown 默认拒绝 WLAN、Power、Shutter 副作用写入，GR II 仅预留 ManualOnly/ManualConfiguration。
- GR IV 保留固定 Handle 路径；GR III WLAN/Power/凭据正式路径只使用 Service + Characteristic UUID，不做跨代盲写回退。
- 新增 GR III 六位 Passkey 设备端输入、地址类型归一化、受保护读取触发配对，以及只按明确安全错误删除旧 Bond 的恢复策略。
- NVS Profile schema 升至 v4，旧 v3 身份/Bond/Wi-Fi 数据可读取，缺少代际字段时安全地重新识别。
- GR III WLAN 必须 authenticated encryption + fresh `CAPTURE`；待机后断开，以 Profile 的 8 秒最小间隔建立只读探测连接。
- 2026-07-18 自动化结果：Native 27/27，StickS3 发布构建成功。GR III/IIIx 实机矩阵和本次 GR IV/IV HDF 回归尚未执行，不得标记为本分支已实机验证。
- 实机记录模板：`docs/gr3_family_test_record.md`。

## 2026-07-03 — 建立 Codex 嵌入式项目记忆系统

新增/完善：

- `AGENTS.md`
- `docs/project_overview.md`
- `docs/hardware.md`
- `docs/pin_map.md`
- `docs/ricoh_ble_protocol.md`
- `docs/wifi_preview_flow.md`
- `docs/power_state_policy.md`
- `docs/known_issues.md`
- `docs/codex_review_checklist.md`
- `docs/test_plan.md`
- `logs/README.md`
- `logs/issue_template.md`
- `logs/2026-06-28-camera-power-state-investigation.md`
- `logs/2026-07-02-preview-lag-investigation.md`

核心记忆：

- 当前固件已在 RICOH GR IV 与 RICOH GR IV HDF 上实机验证。
- BLE/Wi-Fi/LiveView 以 GR IV BLE-first 流程为核心。
- Power State `0x00EB` + Operation Mode 是防止误唤醒相机的核心策略。
- `BLE_STARTUP` / `POWER_OFF_TRANSFER` 不得自动 Wi-Fi ON。

## 历史事实索引

- 2026-06-27/28：代码注释记录 GR IV WLAN handles 与 Power State handles 来自 Android app / HCI logs 抓包。
- 当前 README：GR IV 与 GR IV HDF 已验证可用，GR III/GR II 不可用。
- 当前代码：Button A 使用 RICOH Shooting Service 的 ShootingFlavor + OperationRequest。

## TODO_UNVERIFIED

- GR IV / GR IV HDF 长时间运行和不同相机固件版本兼容性。
- 预览性能基线数据。

## 后续 Codex 修改代码时必须注意

- 每次重要功能改动后更新本文件一条 AI-readable 记录。
- 记录应区分代码确认、实机确认和 TODO_UNVERIFIED。
