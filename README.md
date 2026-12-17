# Xiaozhi Arduino

[English](README_EN.md) | 简体中文

这是基于小智项目的Arduino实现。
它不是把原 ESP-IDF 工程整体复制进 Arduino，而是保留语音会话必需的协议与状态逻辑，将显示、板卡和算法实现改成可选适配层。

## 2.7.1 异步连接与内存

使用异步传输时，Client 分别为等待连接打开、等待服务端 hello 计时，每段使用 `ClientConfig::handshake_timeout_ms`，默认 10 秒。超时后关闭会话并回到空闲，未完成的同步网络调用仍可能继续，但过期结果会被丢弃。若希望远端关闭后等待下一次唤醒，可设 `AsyncTransportConfig::reconnect_after_disconnect = false`。

ESP32 可设 `AsyncTransportConfig::prefer_psram_payloads = true`，使音频收发槽优先使用 PSRAM，给 TLS 留出内部内存。默认关闭，外部内存不可用时回退到普通堆。

有 PSRAM 且启用 FreeRTOS 外部栈支持的板卡还可设置音频配置的 `processingStacksInPsram = true`，将录音和 Opus 任务栈放到 PSRAM。此选项默认关闭。启用后如果外部栈分配失败，音频启动会返回失败。

## 2.6.0 可选性能配置

已有工程可以继续使用原来的构造方式。低延迟和高性能模式需要同时配置音频端口、网络传输和助手。先选板型和硬件采样率，再套用配置，最后按板型覆盖参数。以下代码需在音频板型头文件之后使用。

```cpp
constexpr auto mode = xiaozhi::PerformanceProfile::Performance;
I2sOpusAudioPort::Config makeAudio() {
    auto a = xiaozhi_audio_board::makeConfig();
    xiaozhi::tuneAudio(a, mode);
    return a;
}
I2sOpusAudioPort audio(makeAudio());
xiaozhi::Assistant assistant(xiaozhi::transportFor(mode));

// 在 setup() 中，先填好网络和回调，再启动。
// xiaozhi::AssistantConfig cfg;
// xiaozhi::tuneAssistant(cfg, mode);
// assistant.attachAudioPort(&audio);
// assistant.begin(cfg, callbacks);
```

| 预设 | 每轮最多发送音频包 | 网络收包槽 / 发包槽 | 本地上行包数 | 默认播放尾延时 |
|---|---:|---:|---:|---:|
| Standard | 1 | 2 / 4 | 40 | 100 ms |
| LowLatency | 2 | 4 / 12 | 8 | 55 ms |
| Performance | 4 | 6 / 24 | 20 | 65 ms |

Standard 保留传入的配置。其余两档按单包 Opus 配置 1275 字节音频上限，预取 WebSocket 域名，保留原有证书校验和断开语义。补发包前检查控制队列和时间预算。自定义服务器若使用更大的音频包，请同步调整客户端、传输和解码上限。更改 DMA 参数时，尾延时须覆盖 DMA 和扬声器余音。P4 可从 Performance 开始，内存较紧的 S3 建议先试 LowLatency。

- 只在用户主动发起新会话时，在 `assistant.requestToggleChat()` 前调用 `audio.armLocalStart()`。设备在握手期间把最近的 Opus 包留在内存，获准聆听后发送。取消或失败会使本次缓存失效。60 ms 帧下两档分别缓存约 480 ms 和 1200 ms。不要在后台自动调用。
- `audio.setOutputPercent(60)` 将数字振幅设为原来的 60%，应用层负责持久化。可用 `audio.pipelineStats()` 和 `assistant.transportStats()` 检查丢包、错误和时延。PCM 与电平回调在音频工作任务运行，指针仅在回调内有效，回调内避免阻塞、打印或分配内存。
- `enableSpeechConditioning` 和 `adaptiveSpeechGate` 同时开启时，噪声门随安静片段的 RMS 调节。默认关闭。它不会自行发送结束指令。保留默认 60 ms 帧，只有已知服务端支持时再试 20 或 40 ms 帧。
- P4 的设备标识使用自身基础 MAC。随附 EspressifOpus 在 extras 内分别提供 esp32p4 和 esp32s3 静态库。板级联网驱动、设备分区、显示和 Wi-Fi 省电策略仍由应用决定。

## 2.5.2：完整非阻塞语音示例

优先从 [CompleteAssistant](examples/CompleteAssistant/README.md) 开始。默认使用 ESP32-S3 Basic / ES8311，包含录音、Opus、TTS、官方配置与激活、断线恢复、按钮/串口打断、MCP GPIO 工具和运行统计；无需显示库，默认无需唤醒模型。复制示例的 `Secrets.example.h` 为 `Secrets.h` 并填写 Wi-Fi，选择至少 3 MB 应用分区即可编译。

新的 `Assistant` 集成了 Transport、Client 和 Runtime：`begin()` 提交后台启动，`loop()` 限量派发应用回调，控制统一调用 `request*()`。Wi-Fi、NTP、HTTP/TLS、激活轮询和音频初始化都在后台任务中，Arduino 主循环从启动起就能处理自己的业务。局域网明文 `ws://` 不要求互联网或 NTP；`wss://` 使用证书验证。`begin/end/loop` 由同一个应用任务调用，MCP handler 应只做有界操作。

```cpp
// 已选择音频板型并创建 audio 后：
xiaozhi::Assistant assistant;

void setup() {
  assistant.attachAudioPort(&audio);
  xiaozhi::AssistantConfig config;
  config.wifi_ssid = "YOUR_SSID";
  config.wifi_password = "YOUR_PASSWORD";
  assistant.begin(config);  // 不等待联网、激活或音频初始化
}

void loop() {
  assistant.loop(4);
  // 按钮等业务调用 assistant.requestToggleChat() / requestAbortSpeaking()
  delay(1);  // 让出一个调度 tick，独立协议与音频任务继续运行
}
```

本次对齐 [官方 main 提交 e076ac4（2026-10-13）](https://github.com/78/xiaozhi-esp32/commit/e076ac496e2d93dc3a2308a0491d745afe9489ab)，核对了应用、状态机、WebSocket、MCP 和音频核心源码。新增 MCP 字符串 `maxLength` 和初始化能力回调；`notify` 的 URL/字幕通过 `EventType::Notification` 有界传递给应用扩展。HTTP/Ogg 通知播放、MQTT/UDP 和动态字形推送仍属于独立扩展，hello 明确声明 `glyph_push=false`，不能把完整语音示例理解为移植所有 ESP-IDF 功能。

性能改动包括控制 JSON 直写、状态监听器快照复用、默认不预留原始事件 JSON（默认 4 槽节省约 8 KiB payload 容量）、同采样率播放直通、整数下采样跳过无贡献 FIR。48→16 kHz 的一个 60 ms 包由 1920 次滤波取样降至 960 次，PCM 保持一致；这代表该滤波路径的计算削减，不是整机性能翻倍。完整示例关闭音频任务周期串口日志，采用固定日志环和 1200 ms 下行积压上限。

可在主机运行 `tests/host` 回归：`cmake -S tests -B .build/host -DARDUINOJSON_INCLUDE_DIR=<ArduinoJson/src>`、`cmake --build .build/host --config Release`、`ctest --test-dir .build/host -C Release --output-on-failure`。Windows 也可运行 `tests/run-host.ps1 -ArduinoJsonInclude <ArduinoJson/src> -Compiler <g++或zig路径>`。已执行的分配探针同时覆盖 C++ new 和 ArduinoJson malloc/realloc：8000 条控制消息、8000 次状态转换均为 0 次堆分配。真机仍需验证录音、音质、DMA 残留、WakeNet/AEC、弱网与恢复时序。

## 设计目标

- 保持 Xiaozhi WebSocket 协议 v1/v2/v3、Opus 帧格式、会话状态和 MCP JSON-RPC 兼容。
- 不依赖 LVGL、字体、表情、音效资源、摄像头、LED、具体开发板或 ESP-SR。
- 不使用全局单例；一个 sketch 可以创建、替换或测试多个独立对象。
- 所有网络和音频输入都有大小、类型和边界检查。
- TLS 默认安全：`wss://` 必须提供可信 CA；若没有证书，只能改用自定义 Transport。

## 核心和扩展边界

| 放在本库核心中 | 由 Arduino/板级扩展提供 |
|---|---|
| 会话状态机、事件和标准表情枚举 | LVGL/U8g2/屏幕 UI |
| WebSocket v1/v2/v3 编解码 | I2S 和具体音频 Codec 芯片 |
| hello/listen/abort/STT/TTS/LLM 消息 | PCM↔Opus 编解码器与重采样 |
| MCP 工具注册、参数校验、分页和服务端 AEC 协议 | ESP-SR、WakeNet、VAD、设备端 AFE/AEC |
| OTA/激活配置解析与 HTTP 获取 | 摄像头、LED、按钮、电源管理 |
| ESP32 MAC、持久 UUID、固件版本 | 字体、表情、OGG 和 assets 分区 |
| 可注入 `Transport` / `EncodedAudioPort` | MQTT+UDP 传输扩展 |

Arduino 会递归编译库 `src/` 中的 `.cpp`，因此可选音频实现以按需包含的头文件保存在 `src/xiaozhi/audio`。应用可定义 `XIAOZHI_BOARD`，由 `Xiaozhi.h` 引入所选音频实现；也可显式包含 `Es8311Audio.h` 等音频入口，在 `.ino` 中填写配置对象。两种方式都不使用时，不会引入 Opus、Codec 或 ESP-SR 依赖。

## 安装

需要：

- ESP32 Arduino Core 3.x；已验证基线为 3.3.11（ESP-IDF 5.5.5）。
- ArduinoJson 7.x（必需，Library Manager 会依据 `library.properties` 安装）。
- ArduinoWebsockets 0.5.4 或更新版本（只在使用内置 `ArduinoWebSocketTransport` 时安装）。

使用内置 WebSocket 适配器的 sketch 应像示例一样显式
`#include <ArduinoWebsockets.h>`。这让 Arduino 构建器发现可选依赖并把其 include
路径传给 Xiaozhi；不使用该适配器时则无需安装或包含 ArduinoWebsockets。

将本目录复制到 Arduino sketchbook 的 `libraries/Xiaozhi`，或者在 Arduino IDE 中选择“项目 → 加载库 → 添加 ZIP 库”。

显示库不是核心依赖，按需单独安装并打开对应示例：

- `examples/U8g2Display`：U8g2 2.36+，适合单色 OLED。
- `examples/U8g2RobotEyesEmotion`：U8g2RobotEyes 1.3+ 与 U8g2 2.36+；把服务端的精确表情字符串直接显示为 128×64 小智眼睛。
- `examples/TftEsPiDisplay`：TFT_eSPI 2.5+；烧录前配置其 `User_Setup`，并直接在 `.ino` 顶部填写 Wi-Fi。
- `examples/TftEmotionFace`：TftRobotEyes 1.1+ 与 TFT_eSPI 2.5+；把服务端的精确表情字符串直接显示为全彩动画眼睛，并输出带稳定枚举值的串口状态。
- `examples/LvglDisplay`：LVGL 9.x + TFT_eSPI 2.5+；LVGL 负责控件，TFT_eSPI 只负责刷屏。示例自带最小 `lv_conf.h`，干净安装无需修改 LVGL 库目录。该配置只启用示例实际使用的 Label 控件并关闭主题、复杂绘制、Flex/Grid；如需其他控件或圆角/阴影，请按需开启，并留意默认应用分区余量。

五个显示示例都演示 UI 集成，但用途并不完全相同：`U8g2Display`、`U8g2RobotEyesEmotion` 和 `LvglDisplay` 是无音频的显示集成；`TftEsPiDisplay` 与 `TftEmotionFace` 是包含麦克风采集、Opus 编解码和扬声器播放的完整语音终端。显示头文件仍只留在示例侧；可选音频实现位于库的 `src/xiaozhi/audio`，在选择音频板或显式包含音频入口时引入。示例默认字体只保证 ASCII；显示中文 STT/TTS 时，应在对应显示库中选择覆盖中文字形的字体。

两个完整语音示例通过编译期音频 Profile 选择硬件路径，只编译所选后端：

- ES8311 Codec 全双工；
- 麦克风与扬声器共享时钟的 I2S；
- 麦克风与扬声器使用独立 I2S 控制器，例如 INMP441 或 MSM261 搭配 MAX98357A；
- PDM 麦克风搭配 MAX98357A；
- 由应用提供回调的自定义 Codec。

Profile 选择、所需引脚和适用限制见 [AUDIO_PROFILES.md](AUDIO_PROFILES.md)。五个示例的显示层仍只通过 `Callbacks` 接收状态和事件，没有任何显示头文件进入本库 `src/`；不使用显示时，无需安装上述任一显示库。

## 音频开发板预设

常用开发板的麦克风、扬声器、Codec、I2S 和音频 I2C 配置保存在
`src/xiaozhi/boards`。在 `.ino` 开头、包含 `Xiaozhi.h` 之前选择一个宏值
即可，无需创建 `BoardConfig.h` 或逐项复制音频引脚：

```cpp
#define XIAOZHI_BOARD NULLLAB_AI_VOX
#include <Xiaozhi.h>
```

也可以通过构建参数选择，例如
`-DXIAOZHI_BOARD=NULLLAB_AI_VOX`。当前内置：

| 选择值 | 开发板 | 音频硬件 |
| --- | --- | --- |
| `OJ_ESP32S3_BASIC` | OpenJumper ESP32 AIOT Basic（`oj_esp32s3basic`） | ES8311，共享全双工 I2S |
| `OJ_ESP32S3_OJOY` | OpenJumper OJoy ESP32-S3 圆屏板 | ES8311，共享全双工 I2S，GPIO9 功放使能 |
| `NULLLAB_AI_VOX` | NULLLAB AI VOX 一代 | SPH0645 麦克风 + 独立 I2S 功放 |
| `NULLLAB_AI_VOX3` | NULLLAB AI-VOX3 | ES8311，共享全双工 I2S |

两个 TFT 完整语音示例默认显式选择 `OJ_ESP32S3_BASIC`。
OJoy 使用 `OJ_ESP32S3_OJOY`；CH13613 QSPI 圆屏、grokEyes 和构建/烧录步骤见
[TftEmotionFace 的 OJoy 说明](examples/TftEmotionFace/README.md#ojoy-圆屏开发板)。
AI VOX 一代预设对应 [ai_vox 的 examples/ai_vox_board](https://github.com/nulllaborg/ai_vox/tree/main/examples/ai_vox_board)；
AI-VOX3 预设对应 [examples/ai-vox3](https://github.com/nulllaborg/ai_vox/tree/main/examples/ai-vox3)。两者引脚不同，请按硬件版本选择。

AI-VOX3 用法（替换完整示例顶部的板型选择即可）：

```cpp
#define XIAOZHI_BOARD NULLLAB_AI_VOX3
#include <Xiaozhi.h>
```

AI-VOX3 音频 I2C 为 SDA=13、SCL=12，ES8311 的 Wire 地址为 `0x18`（上游的 `0x30` 是 8 位地址）；
I2S0 为 MCLK=11、BCLK=10、WS=8、DOUT=7、DIN=9，输入和输出均为 16 kHz、16 位双声道 slot，采集左声道。
麦克风默认增益为 30 dB；sketch 若显式定义 `BOARD_AUDIO_MIC_GAIN_DB`，以 sketch 的设置为准。
本地唤醒默认开启，仍需安装音频依赖并配置 ESP-SR 模型分区；只用按键对话时可在包含头文件前定义 `XIAOZHI_AUDIO_ENABLE_WAKE_ESP_SR 0`。
Arduino IDE 选择 ESP32S3 Dev Module、OPI PSRAM、16 MB Flash；启用唤醒时选择 `ESP SR 16M` 分区并烧录模型。

音频预设不会定义任何屏幕、背光或按钮引脚。TFT_eSPI 不支持构造函数传入
引脚，因此由用户配置已安装库的 `User_Setup.h` 或构建参数，示例目录不再
附带显示配置头文件；U8g2 的时钟和数据引脚直接保留在单个 `.ino` 的构造器
附近。切换音频板不会改变显示配置。

自定义音频板使用 `CUSTOM_BOARD`，并在包含
`xiaozhi/boards/BoardPresets.h` 前定义所需的 `BOARD_AUDIO_*` 与
`XIAOZHI_AUDIO_PROFILE` 宏。

## 在 ino 中直接配置音频

也可以直接填写 C++ 配置对象，不需要板型、Profile 或引脚宏。包含一种音频入口后，使用 `Config::forCompiledProfile()` 获取该后端的格式默认值，再填写硬件参数。以下为 AI-VOX3 的音频配置：

```cpp
#include <EspressifOpus.h>
#include <Wire.h>
#include <EspressifEs8311.h>
#include <xiaozhi/audio/Es8311Audio.h>
#include <Xiaozhi.h>

I2sOpusAudioPort::Config makeAudioConfig() {
  auto config = I2sOpusAudioPort::Config::forCompiledProfile();
  auto& output = config.hardware.output;
  output.sampleRate = 16000;
  output.mclk = 11; output.bclk = 10; output.ws = 8; output.data = 7;
  config.hardware.input = output;
  config.hardware.input.data = 9;
  auto& codec = config.hardware.es8311;
  codec.wire = &Wire;
  codec.i2cSda = 13; codec.i2cScl = 12; codec.address = 0x18;
  codec.noDacReference = false;
  codec.microphoneGainDb = 30.0f;
  config.captureChannel = I2sOpusAudioPort::CaptureChannel::Left;
  return config;
}

I2sOpusAudioPort audioPort(makeAudioConfig());
// 在 setup() 中、runtime.begin(...) 之前：
// client.attachAudioPort(&audioPort);
```

完整用法见 [ManualAudioConfig.ino](examples/ManualAudioConfig/ManualAudioConfig.ino)：Wi-Fi 和音频参数都在 `.ino` 中配置，使用官方配置服务，通过 BOOT/串口开始和打断对话，无需显示库。AI-VOX3 选择 ESP32S3 Dev Module、OPI PSRAM、16 MB Flash 和 `Huge APP` 分区，以容纳音频固件；默认不需要 ESP-SR 模型分区。

直接配置时不要定义 `XIAOZHI_BOARD`；一个 sketch 只选择一个音频入口，并只在一个翻译单元、其他音频头文件之前包含它。`Es8311Audio.h` 的默认格式为 16 位双声道；其他入口包括 `I2sDuplexAudio.h`、`I2sSimplexAudio.h`、`PdmAudio.h` 和 `CustomCodecAudio.h`，具体字段见 [AUDIO_PROFILES.md](AUDIO_PROFILES.md)。配置在构造 `audioPort` 时复制，后续修改原对象不会更新端口，也不能通过运行时字段启用未编译的后端。

这些直接配置入口默认关闭本地唤醒；需要唤醒时，在入口前定义 `XIAOZHI_AUDIO_ENABLE_WAKE_ESP_SR 1` 并包含 `<ESP_SR.h>`，配置和烧录模型分区，再按需设置 `config.enableWakeDetection`。所有音频入口需要 Opus；ES8311 入口另需 ES8311 库和 Wire。

## 表情事件

服务端的 `{"type":"llm","emotion":"happy"}` 会产生 `EventType::Emotion`。
核心将标准表情名解析到 `event.emotion_type`（`xiaozhi::Emotion`），同时在
`event.emotion` 中保留原始字符串，以兼容已有代码和自定义服务端表情：

```cpp
callbacks.on_event = [](const xiaozhi::Event& event) {
  if (event.type != xiaozhi::EventType::Emotion) return;

  Serial.printf("emotion=%s code=%u\n", event.emotion.c_str(),
                static_cast<unsigned>(event.emotion_type));
  switch (event.emotion_type) {
    case xiaozhi::Emotion::Happy:
      // 显示开心表情。
      break;
    case xiaozhi::Emotion::Sad:
      // 显示难过表情。
      break;
    case xiaozhi::Emotion::Unknown:
      // event.emotion 仍保存服务端的自定义名称。
      break;
    default:
      break;
  }
};
```

`emotionFromName()` 和 `emotionName()` 可用于应用自己的字符串/枚举双向转换。
枚举数值固定，可用于本地串口协议；线上 Xiaozhi 协议仍使用小写字符串名称。
标准枚举按官方对照表提供 21 种：`neutral`、`happy`、`laughing`、`funny`、
`sad`、`angry`、`crying`、`loving`、`embarrassed`、`surprised`、`shocked`、
`thinking`、`winking`、`cool`、`relaxed`、`delicious`、`kissy`、`confident`、
`sleepy`、`silly`、`confused`。

`TftEmotionFace` 和 `U8g2RobotEyesEmotion` 都直接调用
`eyes.setExpression(event.emotion.c_str())`，不再维护第二份表情映射表。两者使用官方配置服务；将各自的 `Secrets.example.h` 复制为被 Git 忽略的 `Secrets.h` 并填写 Wi-Fi 即可。没有该文件时，示例自动离线轮播全部 21 种表情，便于先做屏幕和动画板测。

## 底层用法（同步初始化）

以下保留手动组装底层对象的方式。`ArduinoOfficialService::configure()` 是同步 API，应放到自己的启动任务；需要从启动起保持应用主循环可用时，直接使用上面的 `Assistant` / `CompleteAssistant`。

```cpp
#include <Xiaozhi.h>

xiaozhi::ArduinoWebSocketTransport network_transport;
xiaozhi::AsyncTransport transport(network_transport);
xiaozhi::Client client(transport);
xiaozhi::ClientRuntime runtime(client);

void setup() {
  // 先连接 Wi-Fi。服务端配置留空时直接使用小智官方配置服务。
  xiaozhi::ClientConfig config;
  xiaozhi::ProvisioningResult provisioning;
  std::string error;
  xiaozhi::OfficialServiceOptions serviceOptions;

  // 自建兼容配置服务时，解除下一行注释并修改地址：
  // serviceOptions.provisioning_url = "https://your-server.example/xiaozhi/ota/";

  if (!xiaozhi::ArduinoOfficialService::configure(
          config, provisioning, error, serviceOptions)) {
    Serial.println(error.c_str());
    return;
  }
  network_transport.setCACertificate(
      xiaozhi::ArduinoOfficialService::rootCACertificate());

  xiaozhi::Callbacks callbacks;
  callbacks.on_event = [](const xiaozhi::Event& event) {
    // 将 STT/TTS/emotion/alert 交给 Serial、LVGL 或任意 UI。
  };
  callbacks.on_error = [](xiaozhi::ErrorCode, const std::string& message) {
    Serial.println(message.c_str());
  };
  if (runtime.begin(config, callbacks)) {
    runtime.requestStartListening(xiaozhi::ListeningMode::AutoStop);
  }
}

void loop() {
  // 这里只派发用户回调；WebSocket、协议超时和音频上行在独立任务运行。
  runtime.loop();
}
```

推荐 Arduino 应用使用 `ClientRuntime`。它把单写者 `Client`、WebSocket 轮询、协议超时和 `EncodedAudioPort::loop()` 固定在独立 FreeRTOS 任务；普通请求通过有界队列非阻塞提交，stop、abort、wake 和本地 mute 则进入优先于普通命令/MCP 的固定紧急通道。同类紧急意图会合并，wake 保留最新的固定长度内容，因此显示刷新、传感器读取或第三方库偶尔卡住 Arduino `loopTask` 时，小智链路和本地打断仍继续运行。

内置联网示例还使用 `AsyncTransport` 包装 `ArduinoWebSocketTransport`：DNS、TCP/TLS、WebSocket poll 和 socket send 全部在独立网络任务执行，Client/Runtime 只接触有界的 RX/TX 池。网络任务默认优先级 1，低于 Runtime 的 2，因此即使底层调用忙等，本地控制也能抢占。控制文本队列优先于音频队列；音频 TX 池饱和时只拒绝并统计该包，不会关闭会话。断线会切换连接 generation、丢弃旧会话的收发包，并按 250 ms 起步、最大 5 s 的指数退避保持 desired-connected 重连。`close()` 会立即取消 desired state，阻塞中的底层同步 connect 即使稍后才返回，其结果也会按旧 generation 丢弃。`connect_timeout_ms` 明确标记超时尝试；底层 ArduinoWebsockets 的同步 DNS/TLS 调用本身不能被强制终止，但不会再占住 Runtime。池深、容量上限、任务和退避参数都可通过 `AsyncTransportConfig` 调整；Client 启动时还会把 `ClientConfig` 的精确文本 wire 上限及“Opus payload + v2/v3 协议头”的二进制 wire 上限逐层传给 wrapper 和底层 Transport，超过预分配容量会拒绝启动。`transport.stats()` 提供 connect、poll、send 与 RX dispatch 最近 64 次的 P50/P95 和生命周期 max；超限统计保留最近一次的 RX/TX 来源、文本/二进制类型、实际长度、限制和时间戳。包装器启动后，不要从其他任务直接访问被包装的 Transport。

`runtime.loop()` 只限量派发用户回调，默认每次最多 4 个；即使暂时不调用，也只会延迟 UI/日志，不会停止协议和已挂接音频端口。Runtime 为回调按语义分流：state/capture 各使用一个只保留最新值的覆盖槽，wake/event/error 使用独立的有界可靠队列，audio observer 使用可丢弃的 best-effort 队列，绝不会挤占关键事件或影响音频端口的实际播放。Runtime 初始化时还为 MCP、wake、event、完整 audio observer 和 error 分别建立固定 payload 池；提交前先按各自上限检查长度，池耗尽或队列拥塞时按消息类型计数，不在热路径逐条 `new/delete`。池深与长度上限可在 `ClientRuntimeConfig` 调整，未订阅的 observer 不建立对应池；`runtime.stats()` 可查看合并次数、按类型丢弃和队列/池最高水位。不要在 Runtime 活动期间直接调用底层 `client`；改用 `request*` 方法。按键中断可使用 `requestStopListeningFromISR()`、`requestAbortSpeakingFromISR()`、`requestWakeWordDetectedFromISR()` 和 `requestPlaybackMuteFromISR()`；这些接口只发布 pending bit 或固定结构，不在 ISR 中调用协议或音频代码。需要完全自定义调度或同步主机测试时，仍可不创建 Runtime，继续直接使用 `Client::loop()`。

默认 Runtime 使用 8192 字节栈、优先级 2、固定到 core 0。搭配 `AsyncTransport` 和内置 I2S 音频端口时，Runtime 不再按固定 2 ms 主动轮询：普通命令、紧急控制、wake、Transport RX、音频上行和播放进度都会发送 task notification；无事件时，等待时间取 Client handshake/channel deadline 与播放 watchdog deadline 的最小值，没有 deadline 就持续休眠。`AsyncTransport` 的重连 timer 由网络任务等待，到期产生的连接事件再通知 Runtime。同步 Transport 或未实现 `EncodedAudioPort::eventDriven()` 的旧音频扩展会自动使用 `poll_interval_ms` 兼容轮询；播放 watchdog 到期但硬件仍在排空时，才使用 `idle_poll_interval_ms` 复查。Runtime 默认把单次服务轮预算设为 5000 µs，`runtime.stats()` 提供生命周期 max 和超预算次数；该计时包含紧急控制、命令、`Client::loop()` 与 RX dispatch，不包含后续任务等待。双核 Arduino 通常把 `loopTask` 放在 core 1，因此默认值能隔离大多数用户代码；单核芯片的有效 core 仍是 0。只需要统计或显示下行音频时，优先设置 `on_audio_meta`，它只跨任务传递时间戳、Opus 字节数和音频格式；只有确实需要读取 Opus 内容时才设置 `on_audio`，后者会从固定池复制 payload。已经挂接 `EncodedAudioPort` 时，observer 拥塞只丢观察回调，不会丢实际播放数据。

`Event` 默认只保留已解析的 STT、TTS、emotion、alert 等语义字段，不复制原始协议 JSON。调试或自定义协议确实需要原文时，可显式设置 `ClientConfig::include_raw_event_json = true`，并用 `maximum_raw_event_json_bytes` 设置不大于 `max_json_bytes` 的严格上限；超限事件仍提供语义字段，但 `event.json` 为空。

Runtime 默认还会监控 TTS 播放：进入 `Speaking` 后 12 秒未收到首包，或最后一包后 12 秒仍未继续且播放端已空闲，会在服务任务中直接关闭过期会话；该判断不依赖 Arduino `loop()` 或 UI 回调。可用 `ClientRuntimeConfig::playback_watchdog` 调整两个超时或禁用，并通过 `runtime.stats()` 查看首包/包间超时次数和播放忙闲。

更推荐实现 `EncodedAudioPort` 并在 `runtime.begin()` 前调用 `client.attachAudioPort(&port)`，让音频扩展处理 Opus 编解码和硬件队列。未使用音频端口的高级用法可直接用 `Client` 的同步 API 管理手工上行帧。

`EncodedAudioPort` 还提供借用式 `play(const AudioFrameView&)`、移动播放、`cancelPlayback()` 和 `queuedPlaybackMs()` 钩子；旧扩展无需修改即可继续编译。借用视图中的 Opus 指针只在 `play()` 调用期间有效，自定义端口若要异步解码，必须在返回前同步复制到自己的有界缓冲。实现取消钩子后，用户打断、TTS 新轮次、会话关闭或网络断开会立即废弃旧播放数据，避免缓冲语音继续播出。

完整的 `TftEsPiDisplay` 音频示例将 I2S 采集、Opus 编解码和 I2S 输出放在独立任务中，Runtime 任务限量批量转交已编码的上行包，并让上行先于一次可能批量处理消息的 WebSocket 轮询。四条热路径队列使用预分配固定环；PCM 与下行 Opus 缓冲在启动时分配，上行 Opus 容器在首次编码后留在固定池中复用。下行从网络借用视图直接复制一次到解码池，暖机后不再为每包分配内存。默认下行池允许 42 个排队包、每包最大 1275 字节，并同时受 2400 ms 延迟上限约束；可通过 `maximumDecodePackets`、`maximumDownlinkOpusBytes` 和 `maximumDecodeQueueMs` 调整。采集下采样使用按实际比例生成的 15-tap Q15 滤波器，48→24 kHz 播放使用流式 31-tap Q15 滤波器，上采样采用跨包连续的单样本延迟因果插值。上下行有界队列既吸收 Wi-Fi/服务器突发，又在用户手动打断时由代际号立即废弃全部旧包。会话仍连接时示例关闭 Wi-Fi 省电，以降低首包和连续对话抖动。设备端 ESP-SR AFE/AEC 仍是板级扩展，必须按真实回声参考路径单独实现和验证。

为兼容 2.4.0 原实现，`protocol_version` 默认是 1。核心 `ClientConfig` 默认请求服务端 AEC/语音打断，但完整 TFT 示例只在服务端实际下发协议 v2 时启用 `Realtime`：v2 会把“已实际写入 I2S 的下行包时间戳”配给上行帧。v1/v3 没有该字段，实体测试会把扬声器回声误判为插话、造成回复只播几个字，因此示例自动回退 `AutoStop`，保证回复完整；BOOT 键、串口 `t` 和 `abortSpeaking()` 仍可立即手动打断。

完整 TFT 示例可直接在 `.ino` 中用编译期宏配置：

```cpp
#define XIAOZHI_ENABLE_SERVER_AEC_DEFAULT 1
#define XIAOZHI_ENABLE_VOICE_BARGE_IN_DEFAULT 1
#define XIAOZHI_ALLOW_UNTIMESTAMPED_SERVER_AEC 0
```

运行期可逐个 Client 覆盖：

```cpp
xiaozhi::ClientConfig config;
config.enable_server_aec = true;
config.enable_voice_barge_in = true;
```

将两项都设为 `false` 即回到 `AutoStop` 半双工。只有确认自定义 v1/v3 服务端或设备端确实能消除回声时，才将 `XIAOZHI_ALLOW_UNTIMESTAMPED_SERVER_AEC` 设为 1；官方 v1 端点不应强制开启。语音打断要求有效 AEC；手动打断不受这些开关影响。

## 并发契约

使用 `ClientRuntime` 时，底层 `Client` 只由 Runtime 任务访问。Arduino 任务和用户回调只能调用 `runtime.request*()`、读取 Runtime 的原子状态快照或调用 `runtime.loop()`；不要混用 `client.loop()` 或其他 Client 控制 API。`runtime.end()` 会等待服务任务退出并完成 Client/音频端口清理；若有限超时返回 `false`，对象仍保持有效，应稍后重试，不能提前销毁 Transport、Client 或音频端口。

`Client::loop()` 是会话的单写者。同步自定义 `Transport` 可以从 `connect/send/close` 同步派发回调，也可以从其 `loop()` 派发，但所有调用必须在 Client 所在的同一任务，不能从隐藏的 RTOS 任务直接进入 Client；`AsyncTransport` 是受控例外，它在网络任务复制数据，但只从 Client 调用的 `loop()` 派发回调。回调产生的协议文本会先进入小型有界队列，在当前 `connect/loop/send` 返回后发送，因此同步 Transport 不必支持递归 `send`；同步回调链超过上限会关闭会话，不能无限自激。`sendText/sendBinary` 返回前必须消费或复制输入数据，不能保留指针；`close()` 必须幂等并建立代际屏障，旧连接不能在新连接开始后派发回调。硬件中断和音频任务应先写入自己的有界队列，再由音频端口的 `loop()` 交给 Client；事件驱动音频端口还应在发布上行包或推进播放后调用 Runtime 安装的 `AudioEventNotifier`，通知只负责唤醒，不能跨任务进入 Client。音频端口的 `end()` 返回前必须停止工作任务和全部上行回调。状态机本身带锁，并在释放锁后通知监听器，避免重入死锁。

直接使用 Client 时，用户回调中不要调用 `startListening()`、`closeSession()`、`sendMcp()` 等控制 API；为防止递归状态转换，这些调用会返回失败。可以设置 sketch 标志并在 `client.loop()` 返回后执行。使用 Runtime 时则可从回调提交 `runtime.request*()`。

## 安全和资源限制

- `ClientConfig` 可以限制 JSON 和 Opus payload 大小，默认分别为 8192 和 4096 字节；Transport 的二进制限制会自动加上所选协议的 wire header。
- v2/v3 二进制头使用显式大端读写，拒绝截断、伪造长度和超大 payload，不修改接收缓冲区。
- MCP 参数进行类型、必填、默认值和整数范围校验；错误文本由 ArduinoJson 转义。
- `user_only` MCP 工具默认拒绝远端调用；只有本地 UI 通过 `setUserToolAuthorizer()` 明确授权后才能执行。
- Provisioning HTTP 由调用者传入 `NetworkClient`。HTTPS 时应传入已配置 CA 的 `NetworkClientSecure`。
- 内置 WebSocket 适配器不提供关闭 TLS 证书校验的开关。

内置适配器把 ArduinoWebsockets 0.5.x 设为逐分片通知，并按 Client 下传的文本/二进制上限分别重组；累计超限或分片顺序错误会立即关闭连接。适配器自身容量硬上限为 16384 字节。ArduinoWebsockets 0.5.4 的策略 setter 不会重建已有 StreamBuilder，所以每个新 client 的首条分片消息仍会在依赖内短暂保留第二份；单个 WebSocket 帧也仍由依赖库在回调前分配。连接不可信端点时，构建 ArduinoWebsockets 必须设置 `_WS_CONFIG_MAX_MESSAGE_SIZE`，其值不得小于运行时所需的最大 wire frame 且不得超过 16384；例如当前完整示例使用 `compiler.cpp.extra_flags=-D_WS_CONFIG_MAX_MESSAGE_SIZE=16384`。若该编译期值也对适配器源码可见，`setLimits()` 会拒绝更大的运行时配置；否则仍由适配器在回调后执行运行时限制。也可注入一个在读取阶段就限长的自定义 `Transport`。

## 当前兼容范围

核心目标为 ESP32、ESP32-S3、ESP32-C3、ESP32-C5、ESP32-C6 和 ESP32-P4。WebSocket 会话、协议、MCP、配置解析和已编码 Opus 帧接口属于本库；具体音频硬件、Opus 实现、离线唤醒、UI 和 MQTT+UDP 是独立扩展边界。详见 [MIGRATION.md](MIGRATION.md)。
