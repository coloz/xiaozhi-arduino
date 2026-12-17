#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "AsyncTransport.h"
#include "ClientRuntime.h"
#include "Provisioning.h"

namespace xiaozhi {

enum class AssistantStage : uint8_t {
    Stopped,
    WifiConnecting,
    Provisioning,
    Activating,
    Ready,
    Retrying,
    Error,
};

const char* assistantStageName(AssistantStage stage);

// Startup notifications are coalesced snapshots. The latest activation code
// remains available even when the application does not dispatch callbacks.
struct AssistantStartup {
    AssistantStage stage = AssistantStage::Stopped;
    uint32_t attempt = 0;
    uint32_t retry_in_ms = 0;
    std::string message;
    std::string activation_code;
};

struct AssistantConfig {
    std::string wifi_ssid;
    std::string wifi_password;
    uint32_t wifi_timeout_ms = 20000;
    uint32_t retry_initial_ms = 1000;
    uint32_t retry_maximum_ms = 30000;
    uint32_t activation_poll_ms = 3000;

    // Empty websocket_url selects official provisioning. For a direct server,
    // supply its URL/token here and its PEM root CA below. WSS requires a CA.
    ClientConfig client;
    std::string root_ca;
    // begin() copies every string referenced by these options; temporary
    // caller-owned strings may be released after begin() returns.
    OfficialServiceOptions official;
    ClientRuntimeConfig runtime;
    // Timestamp feedback is available in protocol v2. Keep other negotiated
    // versions half duplex unless deliberately opting into un-timestamped AEC.
    bool require_timestamped_server_aec = true;

    uint32_t bootstrap_task_stack_size = 8192;
    uint8_t bootstrap_task_priority = 1;
    int8_t bootstrap_task_core = 0;
    // Best-effort DNS cache warm-up. No WebSocket, TLS or audio is opened.
    bool prefetch_websocket_dns = false;
};

struct AssistantCallbacks : Callbacks {
    // Like Callbacks, this runs only from Assistant::loop(), never on a worker.
    std::function<void(const AssistantStartup& startup)> on_startup;
};

// Owns WebSocket, network worker, Client, and service task. Wi-Fi, SNTP,
// provisioning, activation polling, TLS, and audio initialization stay off the
// Arduino application task. The attached audio port must outlive Assistant.
// Call begin/end/loop and tool/audio configuration on one application task.
class Assistant {
   public:
    explicit Assistant(const AsyncTransportConfig& transport_config = {});
    ~Assistant();
    Assistant(const Assistant&) = delete;
    Assistant& operator=(const Assistant&) = delete;

    // Configure before begin(), or after a successful end(). MCP handlers run
    // on the service task: queue slow hardware work instead of blocking there.
    bool attachAudioPort(EncodedAudioPort* audio_port);
    bool addTool(McpTool tool, std::string* error = nullptr);

    // true means startup was accepted, not that Wi-Fi/provisioning is ready.
    // Copies configuration and creates a task; performs no network/audio I/O.
    bool begin(const AssistantConfig& config, AssistantCallbacks callbacks = {});
    size_t loop(size_t max_callbacks = 4);

    // Requests shutdown using one timeout_ms budget across all owned workers
    // (FreeRTOS tick granularity).
    // A timeout preserves every resource: retry end(), including end(0), until
    // true before reusing/destroying attached hardware. A blocked dependency
    // must return before shutdown can finish; tasks are never forcibly deleted.
    // Reentrant end() from a callback returns false without starting shutdown.
    // Destruction waits for shutdown; do not destroy Assistant in a callback.
    bool end(uint32_t timeout_ms = 5000);

    bool ready() const;
    AssistantStage stage() const;
    // Consistent string snapshot takes a short mutex. loop() itself only tries
    // this mutex and never waits; use stage() for a lock-free phase check.
    AssistantStartup startup() const;
    // Read-only state/statistics. Use the request methods for controls.
    const ClientRuntime& runtime() const;
    AsyncTransportStats transportStats() const;

    // Non-blocking controls. Return false before Ready or after shutdown starts.
    // May be called from application tasks; these wrappers are not ISR APIs.
    bool requestStartListening(ListeningMode mode = ListeningMode::ManualStop);
    bool requestStopListening();
    bool requestToggleChat();
    bool requestAbortSpeaking(AbortReason reason = AbortReason::None);
    bool requestWakeWordDetected(const std::string& wake_word);
    bool requestPlaybackMute(bool muted);
    bool requestCloseSession();
    bool requestSendMcp(const std::string& json_rpc_payload);

   private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace xiaozhi
