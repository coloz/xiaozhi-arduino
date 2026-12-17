# Xiaozhi Arduino

English | [简体中文](README.md)

This is an Arduino implementation of the Xiaozhi project.
Rather than copying the entire original ESP-IDF project into Arduino, it retains the protocols and state-management logic required for voice sessions while turning display, board, and algorithm implementations into optional adaptation layers.

## 2.7.1 asynchronous connections and memory

Client applies `ClientConfig::handshake_timeout_ms` independently to asynchronous transport opening and the server hello. Each phase defaults to 10 seconds. A timeout closes the session and returns Client to idle. An underlying blocking call may finish later, but its stale result is discarded. Set `AsyncTransportConfig::reconnect_after_disconnect = false` to wait for a fresh wake after the peer ends the session.

On ESP32, set `AsyncTransportConfig::prefer_psram_payloads = true` to reserve audio payload slots in PSRAM and leave internal memory for TLS. This option defaults to false. Allocation falls back to the regular heap when external memory is unavailable.

Boards with PSRAM and FreeRTOS external stack support can also set `processingStacksInPsram = true` in the I2S audio configuration to place the input and Opus worker stacks in PSRAM. The option defaults to false. If an external stack allocation fails, audio startup fails.

## 2.6.0 optional performance profiles

Existing constructors keep the standard defaults. Select one `xiaozhi::PerformanceProfile` value and use it throughout the application. After setting the hardware rate, call `xiaozhi::tuneAudio(audioConfig, mode)`. Construct the assistant with `xiaozhi::Assistant assistant(xiaozhi::transportFor(mode))` and call `xiaozhi::tuneAssistant(config, mode)` before begin.

| Profile | Audio sends per cycle | RX / TX slots | Uplink packets | Playback tail |
|---|---:|---:|---:|---:|
| Standard | 1 | 2 / 4 | 40 | 100 ms |
| LowLatency | 2 | 4 / 12 | 8 | 55 ms |
| Performance | 4 | 6 / 24 | 20 | 65 ms |

Standard leaves supplied settings unchanged. The other profiles prefetch the WebSocket hostname and assume one Opus packet of at most 1275 bytes per frame. Adjust client, transport and decoder limits together for custom servers. Keep the tail longer than the DMA backlog and acoustic decay.

Call `audio.armLocalStart()` only immediately before a user-initiated toggle from Idle. Capture stays local until listening starts. Canceling invalidates the staged frames. At 60 ms per packet the two tuned profiles retain 480 ms and 1200 ms. Use `audio.setOutputPercent(60)` for linear amplitude, `audio.pipelineStats()` for audio counters and `assistant.transportStats()` for network metrics. PCM pointers are borrowed only during the callback. Keep audio callbacks short and nonblocking.

Enable both `enableSpeechConditioning` and `adaptiveSpeechGate` for the optional RMS noise gate. The server still controls endpointing. Use shorter frames only with a compatible server. The bundled Opus library contains ESP32-S3 and ESP32-P4 archives. The application owns the board-specific Wi-Fi transport, display and sleep policy.

## 2.5.2: complete asynchronous voice example

Start with [CompleteAssistant](examples/CompleteAssistant/README.md). It includes ES8311 capture, Opus encoding/decoding, TTS playback, official provisioning and activation, reconnects, button/serial interruption, an MCP GPIO tool, and bounded logging/statistics. Select ESP32-S3 Basic, enable the appropriate PSRAM, choose an application partition of at least 3 MB, and copy `Secrets.example.h` to `Secrets.h` with your Wi-Fi credentials. Display libraries and wake models are optional.

`Assistant` owns the transports, Client and Runtime. `begin()` accepts background startup; `loop()` dispatches a bounded number of application callbacks; `request*()` submits controls without network waits. Wi-Fi, SNTP, HTTP/TLS, activation polling and audio initialization run on workers. A local plain `ws://` server needs no NTP or internet connection. Use one application task for begin/end/loop and keep MCP handlers bounded. `startup()` is a synchronized snapshot; `stage()` and `ready()` are atomic reads. Shutdown supports `end(0)` retries while retaining resources until workers finish.

The reference is [upstream main e076ac4, 2026-10-13](https://github.com/78/xiaozhi-esp32/commit/e076ac496e2d93dc3a2308a0491d745afe9489ab), checked against the application, state machine, WebSocket, MCP and audio sources. Updates include string `maxLength`, MCP initialization capability hooks and bounded notification URL/subtitle events. HTTP/Ogg notification playback, MQTT/UDP and dynamic glyph rendering remain extension responsibilities; hello advertises `glyph_push=false`.

Control JSON avoids a DOM; state dispatch reuses listener snapshots; raw event JSON capacity is reserved only when requested (about 8 KiB less with default four slots). Equal-rate playback bypasses resampling, and integer downsampling skips a zero-weight FIR fetch: a 60 ms 48-to-16 kHz frame uses 960 rather than 1920 FIR fetches with identical PCM. This is a measured operation-count reduction, not an overall speed claim. The complete example uses a 1200 ms downlink backlog limit and disables synchronous periodic audio logs.

Portable C++17 regressions are in `tests/host`: configure with `cmake -S tests -B .build/host -DARDUINOJSON_INCLUDE_DIR=<ArduinoJson/src>`, build with `cmake --build .build/host --config Release`, and run `ctest --test-dir .build/host -C Release --output-on-failure`. Windows can also use `tests/run-host.ps1 -ArduinoJsonInclude <ArduinoJson/src> -Compiler <g++-or-zig-path>`. Executed probes cover both C++ new and ArduinoJson malloc/realloc: 8000 control messages and 8000 state transitions each performed zero heap allocations. Capture, acoustic quality, DMA cancellation latency, WakeNet/AEC and network recovery still require physical hardware validation.

## Design Goals

- Maintain compatibility with the Xiaozhi WebSocket protocol v1/v2/v3, Opus frame formats, session state, and MCP JSON-RPC.
- Avoid dependencies on LVGL, fonts, emoji, sound-effect assets, cameras, LEDs, specific development boards, or ESP-SR.
- Avoid global singletons so that one sketch can create, replace, or test multiple independent objects.
- Validate the size, type, and boundaries of all network and audio input.
- Keep TLS secure by default: `wss://` connections must provide a trusted CA. If no certificate is available, a custom `Transport` must be used instead.

## Core and Extension Boundaries

| Included in the library core | Provided by Arduino/board-level extensions |
|---|---|
| Session state machine, events, and standard emotion enum | LVGL/U8g2/display UI |
| WebSocket v1/v2/v3 encoding and decoding | I2S and specific audio codec chips |
| hello/listen/abort/STT/TTS/LLM messages | PCM-to-Opus/Opus-to-PCM codecs and resampling |
| MCP registration, validation, pagination, and server-AEC protocol | ESP-SR, WakeNet, VAD, and device-side AFE/AEC |
| OTA/activation configuration parsing and HTTP retrieval | Cameras, LEDs, buttons, and power management |
| ESP32 MAC address, persistent UUID, and firmware version | Fonts, emoji, OGG files, and asset partitions |
| Injectable `Transport` / `EncodedAudioPort` | MQTT+UDP transport extensions |

Arduino recursively compiles `.cpp` files under a library's `src/` directory, so the optional audio implementation is stored as opt-in headers under `src/xiaozhi/audio`. Define `XIAOZHI_BOARD` to have `Xiaozhi.h` include the selected implementation, or explicitly include an audio entry point such as `Es8311Audio.h` and fill a configuration object in the `.ino`. Applications using neither path pull in no Opus, codec, or ESP-SR dependency.

## Installation

Requirements:

- ESP32 Arduino Core 3.x; the verified baseline is 3.3.11 (ESP-IDF 5.5.5).
- ArduinoJson 7.x (required; Library Manager installs it according to `library.properties`).
- ArduinoWebsockets 0.5.4 or later (install only when using the built-in `ArduinoWebSocketTransport`).

A sketch that uses the built-in WebSocket adapter should explicitly include
`#include <ArduinoWebsockets.h>` as shown in the examples. This allows the Arduino
builder to discover the optional dependency and pass its include path to Xiaozhi.
ArduinoWebsockets does not need to be installed or included when this adapter is not used.

Copy this directory to `libraries/Xiaozhi` in your Arduino sketchbook, or choose **Sketch > Include Library > Add .ZIP Library** in the Arduino IDE.

Display libraries are not core dependencies. Install them separately as needed and open the corresponding example:

- `examples/U8g2Display`: U8g2 2.36+ for monochrome OLED displays.
- `examples/U8g2RobotEyesEmotion`: U8g2RobotEyes 1.3+ and U8g2 2.36+; displays the server's exact emotion strings as 128x64 Xiaozhi eyes.
- `examples/TftEsPiDisplay`: TFT_eSPI 2.5+; configure its `User_Setup`, then edit Wi-Fi directly at the top of the `.ino` before flashing.
- `examples/TftEmotionFace`: TftRobotEyes 1.1+ and TFT_eSPI 2.5+; displays the server's exact emotion strings as full-color animated eyes and prints serial state with stable enum values.
- `examples/LvglDisplay`: LVGL 9.x + TFT_eSPI 2.5+; LVGL manages widgets, while TFT_eSPI only flushes pixels to the display. The example includes a minimal `lv_conf.h`, so a clean installation does not require changes to the LVGL library directory. This configuration enables only the Label widget used by the example and disables themes, complex drawing, Flex, and Grid. Enable additional features as needed for other widgets, rounded corners, or shadows, and keep an eye on the remaining space in the default application partition.

All five display examples demonstrate UI integration, but they do not have identical scope. `U8g2Display`, `U8g2RobotEyesEmotion`, and `LvglDisplay` are display-only integrations without audio. `TftEsPiDisplay` and `TftEmotionFace` are complete voice terminals with microphone capture, Opus encoding/decoding, and speaker playback. Display headers remain on the example side; the optional audio implementation lives under `src/xiaozhi/audio` and is included when an audio board or an explicit audio entry point is selected. Their default fonts cover ASCII only. To display Chinese STT/TTS text, choose a font with the required Chinese glyphs in the corresponding display library.

The two complete voice examples select their hardware path through a compile-time audio profile, so only the chosen backend is compiled:

- full-duplex ES8311 codec;
- I2S microphone and speaker sharing clocks;
- microphone and speaker on separate I2S controllers, such as an INMP441 or MSM261 paired with a MAX98357A;
- a PDM microphone paired with a MAX98357A;
- an application-provided custom codec.

See [AUDIO_PROFILES.md](AUDIO_PROFILES.md) for profile selection, required pins, and hardware constraints. The display layer in all five examples still receives states and events only through `Callbacks`; no display header is included under this library's `src/`. A project without a display therefore needs none of the display libraries above.

## Audio Board Presets

Microphone, speaker, codec, I2S, and audio-I2C settings for common boards live
under `src/xiaozhi/boards`. Select one value at the top of the `.ino`, before
including `Xiaozhi.h`; no `BoardConfig.h` or copied audio pin list is required:

```cpp
#define XIAOZHI_BOARD NULLLAB_AI_VOX
#include <Xiaozhi.h>
```

The same selection can be supplied as a build flag, for example
`-DXIAOZHI_BOARD=NULLLAB_AI_VOX`. Built-in presets are:

| Selection | Board | Audio hardware |
| --- | --- | --- |
| `OJ_ESP32S3_BASIC` | OpenJumper ESP32 AIOT Basic (`oj_esp32s3basic`) | ES8311 on shared full-duplex I2S |
| `OJ_ESP32S3_OJOY` | OpenJumper OJoy ESP32-S3 round AMOLED board | ES8311 on shared full-duplex I2S, GPIO9 PA enable |
| `NULLLAB_AI_VOX` | first-generation NULLLAB AI VOX | SPH0645 microphone plus an independent I2S amplifier |
| `NULLLAB_AI_VOX3` | NULLLAB AI-VOX3 | ES8311 on shared full-duplex I2S |

The two complete TFT voice examples explicitly default to
`OJ_ESP32S3_BASIC`. The AI VOX preset follows the `ai_vox`
repository's `examples/ai_vox_board`. The separate AI-VOX3 preset follows
[examples/ai-vox3](https://github.com/nulllaborg/ai_vox/tree/main/examples/ai-vox3).
Select `NULLLAB_AI_VOX3` before including `Xiaozhi.h`
for that hardware revision.

For OJoy, select `OJ_ESP32S3_OJOY`. Its ES8311 uses SDA5/SCL4, MCLK6,
BCLK14, WS12, TX11 (codec DIN), RX13 (codec DOUT), and active-high PA9.
The [TftEmotionFace OJoy build script](examples/TftEmotionFace/build_ojoy.ps1)
selects this preset and the CH13613 QSPI 480x480 setup for both TFT_eSPI and
grokEyes, enables OPI PSRAM, and uploads the Chinese wake model with `-Upload`.

AI-VOX3 uses I2C SDA=13/SCL=12 and Wire address `0x18` (upstream `0x30`
is an 8-bit address). Shared I2S0 uses MCLK=11, BCLK=10, WS=8, DOUT=7,
and DIN=9, with 16 kHz, 16-bit stereo slots and left-channel capture.
Microphone gain defaults to 30 dB unless the sketch defines
`BOARD_AUDIO_MIC_GAIN_DB`. Local wake detection defaults to enabled and
requires the audio dependencies and an ESP-SR model partition. Define
`XIAOZHI_AUDIO_ENABLE_WAKE_ESP_SR 0` before the include for button-only use.
Select ESP32S3 Dev Module, OPI PSRAM, and 16 MB Flash in Arduino IDE;
for local wake detection, select the `ESP SR 16M` partition and flash its model.

Audio presets define no display, backlight, or button pins. TFT_eSPI cannot
accept pins in its constructor, so configure the installed library's
`User_Setup.h` or its build flags; the examples no longer carry a display setup
header. U8g2 clock and data pins stay beside the constructor in the single
`.ino`. Changing an audio preset never changes the display configuration.

For a new audio board, select `CUSTOM_BOARD` and define the
required `BOARD_AUDIO_*` and `XIAOZHI_AUDIO_PROFILE` macros before including
`xiaozhi/boards/BoardPresets.h`.

## Configure Audio Directly in the ino

You can also fill a C++ configuration object without board, profile, or pin macros. Include one audio entry point, use `Config::forCompiledProfile()` for its format defaults, and fill in the hardware settings. For AI-VOX3:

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
// In setup(), before runtime.begin(...):
// client.attachAudioPort(&audioPort);
```

See [ManualAudioConfig.ino](examples/ManualAudioConfig/ManualAudioConfig.ino) for the complete sketch. It keeps Wi-Fi and audio settings in the `.ino`, uses official provisioning, and starts or interrupts conversations through BOOT/serial without a display library. For AI-VOX3, select ESP32S3 Dev Module, OPI PSRAM, 16 MB Flash, and the `Huge APP` partition so the audio firmware fits. No ESP-SR model partition is needed by default.

Do not define `XIAOZHI_BOARD` for this path. Select exactly one audio entry point in exactly one sketch translation unit, before other audio headers. `Es8311Audio.h` defaults to 16-bit stereo. Other entry points are `I2sDuplexAudio.h`, `I2sSimplexAudio.h`, `PdmAudio.h`, and `CustomCodecAudio.h`; see [AUDIO_PROFILES.md](AUDIO_PROFILES.md) for their fields. The constructor copies the configuration, so finish editing it before constructing `audioPort`. Changing the original object afterward does not update the port, and runtime fields cannot enable a backend that was not compiled.

These entry points disable local wake detection by default. To enable it, define `XIAOZHI_AUDIO_ENABLE_WAKE_ESP_SR 1` and include `<ESP_SR.h>` before the audio entry point, configure and flash the model partition, and set `config.enableWakeDetection` as needed. All audio entry points require Opus; the ES8311 entry point also requires the ES8311 library and Wire.

## Emotion Events

A server message such as `{"type":"llm","emotion":"happy"}` produces an
`EventType::Emotion` event. The core parses standard names into
`event.emotion_type` (`xiaozhi::Emotion`) and also retains the raw protocol value
in `event.emotion` for source compatibility and custom server emotions:

```cpp
callbacks.on_event = [](const xiaozhi::Event& event) {
  if (event.type != xiaozhi::EventType::Emotion) return;

  Serial.printf("emotion=%s code=%u\n", event.emotion.c_str(),
                static_cast<unsigned>(event.emotion_type));
  switch (event.emotion_type) {
    case xiaozhi::Emotion::Happy:
      // Show a happy face.
      break;
    case xiaozhi::Emotion::Sad:
      // Show a sad face.
      break;
    case xiaozhi::Emotion::Unknown:
      // event.emotion still contains the custom server value.
      break;
    default:
      break;
  }
};
```

Use `emotionFromName()` and `emotionName()` for application-side conversion in
either direction. Enum numbers are stable for a local serial protocol; the
Xiaozhi wire protocol continues to use lowercase string names.
The official table defines 21 standard values: `neutral`, `happy`, `laughing`,
`funny`, `sad`, `angry`, `crying`, `loving`, `embarrassed`, `surprised`,
`shocked`, `thinking`, `winking`, `cool`, `relaxed`, `delicious`, `kissy`,
`confident`, `sleepy`, `silly`, and `confused`.

`TftEmotionFace` and `U8g2RobotEyesEmotion` both call
`eyes.setExpression(event.emotion.c_str())` directly, with no second mapping
table. Both use the official provisioning service. Copy each example's
`Secrets.example.h` to the Git-ignored `Secrets.h` and fill in Wi-Fi settings.
Without that file, the examples automatically cycle all 21 emotions offline so
the screen and animation path can be tested first.

## Low-level usage (synchronous initialization)

The following shows manual assembly. `ArduinoOfficialService::configure()` is synchronous and should run on your own startup task. Use `Assistant` / `CompleteAssistant` above when application work must continue throughout startup.

```cpp
#include <Xiaozhi.h>

xiaozhi::ArduinoWebSocketTransport network_transport;
xiaozhi::AsyncTransport transport(network_transport);
xiaozhi::Client client(transport);
xiaozhi::ClientRuntime runtime(client);

void setup() {
  // Connect to Wi-Fi first. Leaving the service configuration empty uses the
  // official Xiaozhi provisioning service directly.
  xiaozhi::ClientConfig config;
  xiaozhi::ProvisioningResult provisioning;
  std::string error;
  xiaozhi::OfficialServiceOptions serviceOptions;

  // To use a self-hosted compatible provisioning service, uncomment the next
  // line and replace the URL:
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
    // Forward STT/TTS/emotion/alert events to Serial, LVGL, or any other UI.
  };
  callbacks.on_error = [](xiaozhi::ErrorCode, const std::string& message) {
    Serial.println(message.c_str());
  };
  if (runtime.begin(config, callbacks)) {
    runtime.requestStartListening(xiaozhi::ListeningMode::AutoStop);
  }
}

void loop() {
  // Only user callbacks run here. WebSocket, timeouts, and audio uplink run on
  // the dedicated Xiaozhi task.
  runtime.loop();
}
```

`ClientRuntime` is recommended for Arduino applications. It keeps the single-writer `Client`, WebSocket polling, protocol timeouts, and `EncodedAudioPort::loop()` on a dedicated FreeRTOS task. Normal requests use a bounded queue, while stop, abort, wake, and local mute use a fixed urgent channel that runs before normal commands. A temporarily slow display refresh, sensor read, or third-party library on Arduino's `loopTask` therefore does not stop the Xiaozhi data path or local interruption controls.

The built-in network examples also wrap `ArduinoWebSocketTransport` in `AsyncTransport`. DNS, TCP/TLS, WebSocket polling, and socket sends run on a separate network task; Client/Runtime sees only bounded RX/TX pools. Its default priority 1 is below Runtime's 2, so local controls can preempt even a lower-level busy wait. Control text has priority over audio; a saturated audio TX pool rejects and counts only that packet instead of closing the session. A disconnect advances the connection generation, discards old-session RX/TX, and preserves desired-connected retry with exponential backoff from 250 ms to 5 s. `close()` cancels desired state immediately; if a blocking synchronous connect returns later, its old-generation result is discarded. `connect_timeout_ms` explicitly classifies timed-out attempts. ArduinoWebsockets' synchronous DNS/TLS call itself cannot be forcibly terminated, but it no longer occupies Runtime. Configure pool capacity ceilings, task placement, and backoff with `AsyncTransportConfig`. At Client startup, the exact `ClientConfig` text wire limit and binary wire limit (Opus payload plus the v2/v3 header) are passed through the wrapper to the underlying Transport; startup fails if they exceed a preallocated capacity. `transport.stats()` reports rolling P50/P95 over the latest 64 connect, poll, send, and RX-dispatch samples plus lifetime maxima. Oversize stats retain the latest RX/TX source, text/binary type, actual length, limit, and timestamp. Do not access the wrapped Transport from another task after the wrapper has started.

`runtime.loop()` only dispatches a bounded number of user callbacks (four by default). Delaying it postpones UI/log callbacks but does not stop protocol or attached-audio servicing. Callbacks are routed by semantics: state and capture each overwrite a latest-value slot; wake, event, and error use a separate bounded reliable queue; audio observers use a best-effort queue that can drop observations without crowding critical events or dropping actual playback. Runtime uses fixed payload pools for large callback and command data. `runtime.stats()` exposes coalescing, typed drops, pool exhaustion, and queue/pool high-water marks. Do not call the underlying `client` while its Runtime is active. Code that needs fully custom scheduling or deterministic synchronous tests can omit Runtime and continue to drive `Client::loop()` directly.

The default Runtime uses an 8192-byte stack, priority 2, and core 0. With `AsyncTransport` and the built-in I2S audio port it no longer polls every 2 ms: normal commands, urgent controls, wake events, Transport RX, audio uplink, and playback progress send a task notification. With no event, Runtime waits for the minimum Client handshake/channel deadline or playback-watchdog deadline, and sleeps indefinitely when neither exists. `AsyncTransport` waits for its reconnect timer on the network task and notifies Runtime only when a connection event is ready. A synchronous Transport or legacy audio extension that does not implement `EncodedAudioPort::eventDriven()` automatically retains the `poll_interval_ms` compatibility fallback; `idle_poll_interval_ms` is used only to recheck hardware that is still draining after an expired playback watchdog. Runtime's default service-cycle budget is 5000 µs; `runtime.stats()` reports its lifetime maximum and overrun count. The measurement includes urgent controls, commands, `Client::loop()`, and RX dispatch, but excludes the following task wait. Arduino normally runs `loopTask` on core 1 on dual-core parts, while core 0 remains valid on single-core chips. Prefer `on_audio_meta` when the application only needs downlink timestamps, Opus byte counts, and format information. Set `on_audio` only when the application must inspect the Opus payload, because that observer copies data from a fixed pool across tasks.

`Event` retains parsed STT, TTS, emotion, alert, and other semantic fields without copying the raw protocol JSON by default. To inspect the original message for debugging or a custom protocol, explicitly set `ClientConfig::include_raw_event_json = true` and set `maximum_raw_event_json_bytes` to a strict value no larger than `max_json_bytes`. Oversized events still deliver their semantic fields, but leave `event.json` empty.

The recommended audio integration is to implement `EncodedAudioPort` and call `client.attachAudioPort(&port)` before `runtime.begin()`. Advanced applications without an audio port can still use the synchronous `Client` API for manually supplied uplink frames.

`EncodedAudioPort` also has borrowed `play(const AudioFrameView&)`, move-aware playback, `cancelPlayback()`, and `queuedPlaybackMs()` hooks; existing extensions remain source compatible. The Opus pointer in a borrowed view is valid only for the duration of `play()`. A custom port that decodes asynchronously must copy it synchronously into its own bounded buffer before returning. Implementing cancellation lets a user abort, a new TTS turn, session closure, or a transport disconnect invalidate buffered speech immediately instead of playing stale audio.

The complete `TftEsPiDisplay` audio example runs I2S capture, Opus codec work, and I2S output on separate tasks; the Runtime task forwards a bounded batch of encoded uplink packets before WebSocket polling. Its hot queues are preallocated fixed rings. PCM and downlink Opus storage are allocated at startup, while uplink Opus containers stay in a fixed pool after their first encoded packet. A downlink borrowed view is copied once from the transport directly into the decode pool, with no per-packet allocation after warmup. The default downlink pool permits 42 queued packets of at most 1275 bytes and is independently bounded by the 2400 ms latency limit; tune these with `maximumDecodePackets`, `maximumDownlinkOpusBytes`, and `maximumDecodeQueueMs`. The sketch keeps Wi-Fi power saving disabled during a session. Device-side ESP-SR AFE/AEC remains a board extension that needs a real playback-reference path and hardware validation.

For compatibility with 2.4.0, `protocol_version` defaults to 1. Core `ClientConfig` requests server AEC and voice barge-in by default, but the complete TFT examples enter `Realtime` only when provisioning actually selects protocol v2, whose uplink frames carry played-downlink timestamps. Hardware testing showed that the official v1 endpoint mistakes speaker echo for barge-in and stops replies after a few syllables, so v1/v3 automatically use `AutoStop`. Button, serial, and `abortSpeaking()` interruption remain available.

The complete TFT examples expose compile-time switches directly in the `.ino`:

```cpp
#define XIAOZHI_ENABLE_SERVER_AEC_DEFAULT 1
#define XIAOZHI_ENABLE_VOICE_BARGE_IN_DEFAULT 1
#define XIAOZHI_ALLOW_UNTIMESTAMPED_SERVER_AEC 0
```

Or override one Client at runtime:

```cpp
xiaozhi::ClientConfig config;
config.enable_server_aec = true;
config.enable_voice_barge_in = true;
```

Set both fields to `false` for half-duplex `AutoStop`. Set `XIAOZHI_ALLOW_UNTIMESTAMPED_SERVER_AEC` to 1 only for a custom v1/v3 server or device path that has been acoustically verified; do not force it with the official v1 endpoint. Manual interruption remains independent of these switches.

## Concurrency Contract

With `ClientRuntime`, only its service task accesses the underlying `Client`. Arduino tasks and user callbacks must use `runtime.request*()`, read Runtime's atomic state snapshots, or call `runtime.loop()`; do not mix in `client.loop()` or Client control calls. `runtime.end()` waits for service-task exit and Client/audio teardown. If a finite timeout returns `false`, the Runtime is still valid: retry later and do not destroy its Transport, Client, or audio port early.

`Client::loop()` is the sole writer for the session. A synchronous custom `Transport` may dispatch callbacks from `connect/send/close` or `loop()`, but every call must run on the Client task and never enter Client from a hidden RTOS task. `AsyncTransport` is the controlled exception: its network task copies data, while callbacks are dispatched only from the `loop()` call made by Client. Protocol text produced by a callback is kept in a small bounded queue and sent after the active `connect/loop/send` returns, so a synchronous Transport need not support recursive `send`; an overlong callback chain closes the session instead of self-triggering forever. `sendText/sendBinary` must consume or copy their input before returning and must not retain the pointer. `close()` must be idempotent and establish a generation barrier so an old connection cannot dispatch after a new one begins. Hardware interrupts and audio tasks should first write to their own bounded queues, which the audio port's `loop()` then passes to Client. An event-driven audio port should also call the installed `AudioEventNotifier` after publishing uplink work or advancing playback; the notifier only wakes Runtime and must never enter Client across tasks. An audio port's `end()` must stop its workers and all uplink callbacks before returning. The state machine itself is protected by a lock and notifies listeners only after releasing it, preventing reentrant deadlocks.

When using Client directly, do not call control APIs such as `startListening()`, `closeSession()`, or `sendMcp()` from a user callback. These calls fail to prevent recursive state transitions. Set a sketch flag and act after `client.loop()` returns. With Runtime, callbacks may instead submit `runtime.request*()` operations.

## Security and Resource Limits

- `ClientConfig` can limit JSON and Opus payload sizes; the defaults are 8192 and 4096 bytes, respectively. Transport's binary limit automatically includes the selected protocol's wire header.
- The v2/v3 binary headers use explicit big-endian reads and writes. Truncated data, forged lengths, and oversized payloads are rejected without modifying the receive buffer.
- MCP arguments are validated for type, required fields, default values, and integer ranges. Error messages are escaped by ArduinoJson.
- Remote calls to `user_only` MCP tools are denied by default. They can run only after the local UI explicitly authorizes them through `setUserToolAuthorizer()`.
- The caller supplies the `NetworkClient` used for provisioning HTTP requests. For HTTPS, pass a `NetworkClientSecure` configured with a CA certificate.
- The built-in WebSocket adapter does not provide an option to disable TLS certificate validation.

The built-in adapter switches ArduinoWebsockets 0.5.x to fragment notifications and reassembles text and binary messages against the exact limits installed by Client; it closes immediately on a cumulative oversize or invalid fragment sequence. Its own capacity ceiling is 16384 bytes. In ArduinoWebsockets 0.5.4, changing the policy does not rebuild the existing StreamBuilder, so the first fragmented message of each new client still briefly has a second dependency-owned copy; an individual frame is also allocated before the callback. For an untrusted endpoint, build ArduinoWebsockets with `_WS_CONFIG_MAX_MESSAGE_SIZE` no smaller than the largest required runtime wire frame and no larger than 16384. The complete examples use `compiler.cpp.extra_flags=-D_WS_CONFIG_MAX_MESSAGE_SIZE=16384`. When that compile-time value is also visible while building the adapter, `setLimits()` rejects any larger runtime request; otherwise the adapter still applies the runtime guard after the dependency callback. A custom Transport can enforce the limit even earlier while reading.

## Current Compatibility Scope

The core targets ESP32, ESP32-S3, ESP32-C3, ESP32-C5, ESP32-C6, and ESP32-P4. WebSocket sessions, protocols, MCP, provisioning parsing, and the encoded Opus frame interface belong to this library. Specific audio hardware, Opus implementations, offline wake-word detection, UI, and MQTT+UDP remain separate extension boundaries. See [MIGRATION.md](MIGRATION.md) for details.
