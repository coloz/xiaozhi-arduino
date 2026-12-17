/*
 * Complete voice assistant for OpenJumper ESP32-S3 Basic (ES8311).
 * setup() starts asynchronous initialization; loop() remains available to your
 * application throughout Wi-Fi, provisioning, activation, recording and TTS.
 * Copy Secrets.example.h to Secrets.h and fill in your Wi-Fi credentials.
 */

#ifndef XIAOZHI_BOARD
#define XIAOZHI_BOARD OJ_ESP32S3_BASIC
#endif
#ifndef XIAOZHI_EXAMPLE_WAKE
#define XIAOZHI_EXAMPLE_WAKE 0  // Set to 1 after installing an ESP-SR model partition.
#endif
#define XIAOZHI_AUDIO_ENABLE_WAKE_ESP_SR XIAOZHI_EXAMPLE_WAKE

#include <ArduinoWebsockets.h>
#include <EspressifOpus.h>
#include <EspressifEs8311.h>
#include <Xiaozhi.h>
#include <xiaozhi/Assistant.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#if __has_include("Secrets.h")
#include "Secrets.h"
#else
#include "Secrets.example.h"
#endif

#ifndef XIAOZHI_EXAMPLE_BUTTON_GPIO
#define XIAOZHI_EXAMPLE_BUTTON_GPIO 0
#endif
#ifndef XIAOZHI_EXAMPLE_OUTPUT_GPIO
#define XIAOZHI_EXAMPLE_OUTPUT_GPIO 21  // Optional external LED / logic output.
#endif

namespace {
I2sOpusAudioPort::Config makeAudioConfig() {
  auto config = xiaozhi_audio_board::makeConfig();
  // Keep burst handling bounded and favor interactive latency over backlog.
  config.maximumDecodeQueueMs = 1200;
  config.maximumDecodePackets = 22;
  config.maximumUplinkPackets = 8;
  config.uplinkPacketsPerLoop = 4;
  config.performanceLogIntervalMs = 0;  // Only the application ring writes periodic logs.
  config.enableWakeDetection = XIAOZHI_EXAMPLE_WAKE != 0;
  // Wake detection remains idle-only by default. Local wake interruption/AEC
  // needs microphone/reference wiring and model validation; see README.
  config.enableWakeWordInterruption = false;
  return config;
}

// Declaration order makes Assistant shut down before the borrowed audio port.
I2sOpusAudioPort audio(makeAudioConfig());
xiaozhi::Assistant assistant;
std::atomic<bool> output_enabled{false};
bool shutdown_pending = false;
bool playback_muted = false;

// User logging never waits for USB/UART. Full buffers drop a complete line;
// serviceLog() emits only the bytes the serial driver currently accepts.
char log_buffer[2048];
size_t log_read = 0;
size_t log_write = 0;
size_t log_size = 0;
uint32_t log_lines_dropped = 0;

void queueLog(const char* format, ...) {
  char line[224];
  va_list arguments;
  va_start(arguments, format);
  const int written = vsnprintf(line, sizeof(line), format, arguments);
  va_end(arguments);
  if (written <= 0) return;
  const size_t length = static_cast<size_t>(written) < sizeof(line)
                            ? static_cast<size_t>(written) : sizeof(line) - 1;
  if (length > sizeof(log_buffer) - log_size) {
    ++log_lines_dropped;
    return;
  }
  for (size_t i = 0; i < length; ++i) {
    log_buffer[log_write] = line[i];
    log_write = (log_write + 1) % sizeof(log_buffer);
  }
  log_size += length;
}

void serviceLog() {
  if (log_size == 0 || !Serial) return;
  const int available = Serial.availableForWrite();
  if (available <= 0) return;
  size_t chunk = log_size;
  if (chunk > 128) chunk = 128;
  if (chunk > static_cast<size_t>(available)) chunk = available;
  if (chunk > sizeof(log_buffer) - log_read) chunk = sizeof(log_buffer) - log_read;
  const size_t sent = Serial.write(
      reinterpret_cast<const uint8_t*>(log_buffer + log_read), chunk);
  log_read = (log_read + sent) % sizeof(log_buffer);
  log_size -= sent;
}

void requestChat() {
  if (!assistant.requestToggleChat()) queueLog("[control] not ready / queue full\n");
}

void serviceButton() {
  // Debounce with a timer; a short press toggles conversation, a long press
  // aborts current speech. No delay(), wait loop, or ISR allocation is needed.
  static bool previous_raw = false;
  static bool stable_pressed = false;
  static bool long_press_sent = false;
  static uint32_t changed_ms = 0;
  static uint32_t pressed_ms = 0;
  const uint32_t now = millis();
  const bool raw = digitalRead(XIAOZHI_EXAMPLE_BUTTON_GPIO) == LOW;
  if (raw != previous_raw) {
    previous_raw = raw;
    changed_ms = now;
  }
  if (raw != stable_pressed && now - changed_ms >= 30) {
    stable_pressed = raw;
    if (stable_pressed) {
      pressed_ms = now;
      long_press_sent = false;
    } else if (!long_press_sent) {
      requestChat();
    }
  }
  if (stable_pressed && !long_press_sent && now - pressed_ms >= 700) {
    long_press_sent = true;
    assistant.requestAbortSpeaking();
  }
}

void serviceConsole() {
  // Bound work even if a host sends a large stream of commands.
  for (uint8_t i = 0; i < 8 && Serial.available() > 0; ++i) {
    switch (Serial.read()) {
      case 't': requestChat(); break;
      case 's': assistant.requestStartListening(xiaozhi::ListeningMode::AutoStop); break;
      case 'p': assistant.requestStartListening(xiaozhi::ListeningMode::ManualStop); break;
      case 'e': assistant.requestStopListening(); break;
      case 'a': assistant.requestAbortSpeaking(); break;
      case 'w': assistant.requestWakeWordDetected("你好小智"); break;
      case 'm':
        playback_muted = !playback_muted;
        assistant.requestPlaybackMute(playback_muted);
        break;
      case 'c': assistant.requestCloseSession(); break;
      case 'q': shutdown_pending = true; break;
      default: break;
    }
  }
}

void reportStats() {
  static uint32_t last_ms = 0;
  const uint32_t now = millis();
  if (now - last_ms < 10000) return;
  last_ms = now;
  const auto runtime = assistant.runtime().stats();
  const auto network = assistant.transportStats();
  queueLog("[stats] heap=%lu min=%lu loopMax=%luus overruns=%lu cmdReject=%lu cbDrop=%lu logDrop=%lu\n",
           static_cast<unsigned long>(ESP.getFreeHeap()),
           static_cast<unsigned long>(ESP.getMinFreeHeap()),
           static_cast<unsigned long>(runtime.service_cycle_maximum_us),
           static_cast<unsigned long>(runtime.service_cycle_overruns),
           static_cast<unsigned long>(runtime.commands_rejected),
           static_cast<unsigned long>(runtime.callbacks_dropped),
           static_cast<unsigned long>(log_lines_dropped));
  queueLog("[network] reconnect=%lu txDrop=%lu rxDrop=%lu sendP95=%luus pollP95=%luus output=%u\n",
           static_cast<unsigned long>(network.reconnect_attempts),
           static_cast<unsigned long>(network.transmit_audio_rejected),
           static_cast<unsigned long>(network.receive_binary_dropped),
           static_cast<unsigned long>(network.send_timing.p95_us),
           static_cast<unsigned long>(network.poll_timing.p95_us),
           output_enabled.load() ? 1 : 0);
#if XIAOZHI_EXAMPLE_WAKE
  const auto wake = audio.wakeStats();
  queueLog("[wake] enabled=%u frames=%lu detected=%lu rms=%lu peak=%lu\n",
           wake.enabled ? 1 : 0, static_cast<unsigned long>(wake.frames),
           static_cast<unsigned long>(wake.detections),
           static_cast<unsigned long>(wake.rms), static_cast<unsigned long>(wake.peak));
#endif
}
}  // namespace

void setup() {
  Serial.begin(115200);
  pinMode(XIAOZHI_EXAMPLE_BUTTON_GPIO, INPUT_PULLUP);
  pinMode(XIAOZHI_EXAMPLE_OUTPUT_GPIO, OUTPUT);
  digitalWrite(XIAOZHI_EXAMPLE_OUTPUT_GPIO, LOW);

  assistant.attachAudioPort(&audio);
  xiaozhi::McpTool output_tool;
  output_tool.name = "self.gpio.set_output";
  output_tool.description = "Enable or disable the example GPIO output";
  output_tool.properties = {xiaozhi::McpProperty::Boolean("enabled")};
  output_tool.handler = [](const xiaozhi::McpArguments& args) {
    bool enabled = false;
    if (!args.getBool("enabled", enabled)) return xiaozhi::McpResult::Error("missing enabled");
    // This bounded GPIO action is safe on the protocol task. Queue motors,
    // displays, HTTP requests, or other slow work to your application task.
    digitalWrite(XIAOZHI_EXAMPLE_OUTPUT_GPIO, enabled ? HIGH : LOW);
    output_enabled.store(enabled);
    return xiaozhi::McpResult::Boolean(true);
  };
  std::string error;
  if (!assistant.addTool(std::move(output_tool), &error)) {
    queueLog("[MCP] %.120s\n", error.c_str());
  }

  xiaozhi::AssistantConfig config;
  config.wifi_ssid = XIAOZHI_WIFI_SSID;
  config.wifi_password = XIAOZHI_WIFI_PASSWORD;
  config.official.board_type = "oj-esp32s3basic";
  config.official.board_name = "OpenJumper ESP32-S3 Basic";
  config.client.websocket_url = XIAOZHI_WEBSOCKET_URL;
  config.client.authorization = XIAOZHI_AUTHORIZATION;
  config.client.protocol_version = XIAOZHI_PROTOCOL_VERSION;
  config.root_ca = XIAOZHI_ROOT_CA;
  config.client.enable_server_aec = true;
  config.client.enable_voice_barge_in = true;
  // Provisioned v2 enables timestamped server AEC/realtime capture. Assistant
  // automatically keeps other protocol versions half duplex by default.
  config.require_timestamped_server_aec = true;

  xiaozhi::AssistantCallbacks callbacks;
  callbacks.on_startup = [](const xiaozhi::AssistantStartup& startup) {
    queueLog("[startup] %s attempt=%lu retry=%lums %.96s\n",
             xiaozhi::assistantStageName(startup.stage),
             static_cast<unsigned long>(startup.attempt),
             static_cast<unsigned long>(startup.retry_in_ms), startup.message.c_str());
    if (!startup.activation_code.empty())
      queueLog("[activation] code=%s\n", startup.activation_code.c_str());
  };
  callbacks.on_state_changed = [](xiaozhi::State, xiaozhi::State state) {
    queueLog("[state] %s\n", xiaozhi::stateName(state));
  };
  callbacks.on_event = [](const xiaozhi::Event& event) {
    queueLog("[event] type=%u text=%.96s emotion=%.24s\n",
             static_cast<unsigned>(event.type), event.text.c_str(), event.emotion.c_str());
  };
  callbacks.on_error = [](xiaozhi::ErrorCode code, const std::string& message) {
    queueLog("[error] %s %.120s\n", xiaozhi::errorName(code), message.c_str());
  };
  callbacks.on_wake_word = [](const std::string& word) {
    queueLog("[wake] %.80s\n", word.c_str());
  };
  // Audio playback is handled by the attached port. Leaving on_audio unset
  // avoids copying Opus packets into the application callback queue.
  if (!assistant.begin(config, std::move(callbacks)))
    queueLog("[startup] request rejected; check configuration\n");
  queueLog("Controls: BOOT short=chat long=abort; t/s/p/e/a/w/m/c/q\n");
}

void loop() {
  assistant.loop(4);
  serviceButton();
  serviceConsole();
  reportStats();
  if (shutdown_pending && assistant.end(0)) {
    shutdown_pending = false;
    queueLog("[shutdown] complete\n");
  }
  serviceLog();
  // Your sensors, UI, state machines, and timers run here. Avoid long blocking
  // callbacks; protocol and audio continue independently if your loop is slow.
  // Release one scheduler tick so idle/other lower-priority tasks can run.
  // This is scheduling cooperation; no network or audio completion is awaited.
  vTaskDelay(1);
}
