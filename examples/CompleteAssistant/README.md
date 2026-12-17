# CompleteAssistant

适用于 `OJ_ESP32S3_BASIC`（OpenJumper ESP32-S3 Basic、ES8311）的完整语音示例，无显示库依赖。包含官方服务配置与激活码、Wi-Fi 自动恢复、麦克风录音、Opus 编解码、TTS 播放、按钮/串口控制、手动打断、MCP GPIO 工具和运行统计。

也可修改顶部 `XIAOZHI_BOARD`，或通过构建参数选择 `OJ_ESP32S3_OJOY`、`NULLLAB_AI_VOX3` 等已支持的音频板；按实际硬件设置按钮和 GPIO 输出引脚。示例不会初始化显示屏。

## 编译与使用

1. 使用 Arduino ESP32 Core 3.3.x（已按 3.3.12 验证），选择 ESP32-S3 开发板并开启对应 PSRAM。选择与板载 Flash 容量匹配、应用空间至少 3 MB 的分区；不需要语音唤醒模型分区即可编译默认示例。
2. 安装 Xiaozhi、ArduinoJson 7.x、ArduinoWebsockets 0.5.4，以及本库 `extras/arduino-libraries` 中的 `EspressifOpus` 和 `EspressifEs8311`。这两个适配库当前附带 ESP32-S3 编解码二进制。
3. 将 `Secrets.example.h` 复制为 `Secrets.h`，填写 Wi-Fi。WebSocket URL 留空即使用官方服务；首次启动在串口读取激活码并按服务提示完成绑定。默认直接配置字段仅在自建服务模式使用。
4. 烧录后打开 115200 串口。`ready` 表示网络和本地音频初始化完成；按 BOOT 开始对话，服务会在首次会话时完成 WebSocket 连接和 hello 握手。

自建服务：填写 `XIAOZHI_WEBSOCKET_URL`、`XIAOZHI_AUTHORIZATION`、实际协议版本和 `XIAOZHI_ROOT_CA`。`wss://` 必须提供有效 PEM 根证书；配置会复制证书，不依赖配置对象的寿命。TLS 直接模式会同步时间；局域网 `ws://` 跳过 SNTP，可在无外网时使用。两种模式都会自动补齐设备身份。支持 WebSocket 协议 v1/v2/v3；本入口尚未实现 MQTT 会话，也不会下载/刷写配置响应中的固件。MCP 使用已建立的 WebSocket 会话；HTTP notify 路由不在本示例实现范围内。

## 用户代码保持非阻塞

```cpp
xiaozhi::Assistant assistant;

void setup() {
  assistant.attachAudioPort(&audio);  // 音频对象寿命必须覆盖 Assistant。
  assistant.addTool(std::move(tool));
  assistant.begin(config, callbacks);
}

void loop() {
  assistant.loop(4);                 // 有界派发用户回调。
  if (buttonPressed) assistant.requestToggleChat();
  // 在这里运行自己的传感器、界面和状态机。
}
```

`begin()` 仅复制配置并创建启动任务，不等待联网。Wi-Fi 等待、SNTP、HTTPS 配置、激活轮询、错误退避和音频初始化都在后台。`loop()` 不做网络 I/O；阶段通知、STT/TTS 文本、情绪和错误回调都由它派发。阶段快照包括 `WifiConnecting`、`Provisioning`、`Activating`、`Ready`、`Retrying`、`Error` 和 `Stopped`。通知可合并，`assistant.startup()` 可读取当前快照。

协议与录音、编解码、播放由独立任务运行。用户回调应短小；MCP handler 运行在协议任务，示例只做一次 GPIO 写操作。HTTP、步进电机等待和绘屏等较慢操作应先入队，再由用户自己的任务处理。串口输出使用固定缓冲区和分段发送；主循环每轮最多处理 8 个输入字符，按钮通过时间戳去抖。每轮末尾通过 `vTaskDelay(1)` 让出一个调度 tick，供空闲任务和其他任务运行，不等待网络/音频完成；可按应用调度需求调整。音频内部周期日志已禁用，周期统计由用户串口缓冲区统一输出。音频队列、网络池和回调队列均有容量上限，饱和时可以通过统计看到拒绝/丢弃。

`begin()` 返回成功表示启动请求已受理；控制方法在 `assistant.ready()` 为 true 时可用。`ready` 不等于当前 WebSocket 会话已就绪，可用 `assistant.runtime().sessionReady()` 查看会话状态；首次开始监听会异步建立会话。

## 控制

| 操作 | 功能 |
| --- | --- |
| BOOT 短按 / `t` | 开始或结束对话 |
| BOOT 长按 / `a` | 立即请求停止当前 TTS |
| `s` | 开始录音，由服务器自动停止 |
| `p` / `e` | 手动录音 / 停止录音 |
| `w` | 模拟一次唤醒词事件，可打断播放 |
| `m` | 切换本地播放静音 |
| `c` | 关闭当前会话 |
| `q` | 分轮调用 `end(0)`，异步收尾 |

GPIO 工具 `self.gpio.set_output(enabled)` 控制默认 GPIO 21；使用外接 LED 时串联合适电阻。可通过 `XIAOZHI_EXAMPLE_OUTPUT_GPIO` 修改引脚。按钮默认 GPIO 0，可通过 `XIAOZHI_EXAMPLE_BUTTON_GPIO` 修改。

服务器 AEC 与实时语音打断仅在协商结果为协议 v2 且服务器支持 AEC 时启用，因为 v2 携带实际播放时间戳。其他版本默认半双工，仍支持按钮/串口手动打断。是否能有效回声消除还取决于服务器配置和硬件声学条件。

## 可选 ESP-SR 唤醒

默认 `XIAOZHI_EXAMPLE_WAKE=0`，无需 ESP-SR、模型文件或自定义模型分区。启用本地“你好小智”唤醒时改为 1，并安装与 ESP32-S3/Core 匹配的 ESP-SR 库、选择含 `model` 分区的分区表、烧录对应 WakeNet 模型。可参考 `TftEmotionFace` 示例已有模型分区和烧录方式。模型/分区不匹配会报告音频初始化错误。

默认本地唤醒仅在空闲时识别。需要半双工 TTS 期间的本地唤醒打断时，可显式启用 `enableWakeWordInterruption`；若启用本地 AFE 回声消除，还需麦克风/播放参考双声道布局和 ES8311 DAC 参考配置。应在实际板上验证识别率和回声抑制。服务器 AEC 与本地唤醒 AEC 是独立路径。

## 生命周期与调优

`begin/end/loop` 及工具/音频配置应由同一个应用任务调用；非 ISR 控制请求可来自其他应用任务。不要在工作期间直接调用底层 `Client`，`runtime()` 仅提供只读状态和统计。`startup()` 为复制一致的字符串快照会短暂取得互斥锁，`stage()` 直接读取原子阶段，`loop()` 只尝试取得快照锁，不等待。构造 `Assistant` 时可传 `AsyncTransportConfig` 调整网络池/任务；`AssistantConfig.runtime` 调整协议任务和回调容量。

`end(timeout_ms)` 在启动、协议和网络任务退出后才释放资源。返回 false 表示收尾尚未完成，可继续调用 `end(0)`，期间不能重新 `begin()` 或销毁音频对象。回调内调用 `end()` 会被拒绝，请设置标志并在回调返回后执行。TLS/HTTP 等依赖可能在自身超时返回前无法取消；有限超时保证用户无需等待收尾完成，库不会强删仍使用资源的任务。析构会等待完整收尾，所以动态删除应先确认 `end()` 成功。

本例将压缩下行队列限制在 1200 ms、22 个固定包槽，上行 8 个包；不复制音频载荷到用户回调。每 10 秒输出最大协议服务耗时、超预算次数、命令拒绝、回调丢弃、网络丢包和堆内存。根据实测突发和音频帧长调整容量，避免积压导致交互延迟；编译通过不能替代真机录音、播放、断网恢复和声学测试。

## 验证记录

2026-10-14 使用 Arduino CLI 1.5.1、ESP32 Core 3.3.12、ArduinoJson 7.4.2、ArduinoWebsockets 0.5.4，完成默认 ESP32-S3 示例构建：程序约 1.51 MB，静态 RAM 50,620 字节。开启 ESP-SR 的 `esp_sr_16` 分支也编译通过：程序约 2.91 MB（3 MB 应用分区的 92%），静态 RAM 64,860 字节；添加其他功能前应检查分区余量。静态 RAM 数字不含运行时网络池、任务栈、Opus 或 TLS 分配，应结合串口 `heap/min` 统计检查实际余量。ESP32-C3 的无音频 `HeadlessWebSocket` 核心路径与三组 C++17 主机回归均通过；主机测试包含完整消息校验、MCP、状态通知、播放排空和打断。
