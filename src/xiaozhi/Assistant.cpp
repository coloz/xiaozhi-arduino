#include "Assistant.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <limits>
#include <utility>

#include "ArduinoWebSocketTransport.h"
#include "Esp32Identity.h"
#include "detail/WebSocketHost.h"
#include <lwip/dns.h>
#include <lwip/tcpip.h>
#include <new>

namespace xiaozhi {
namespace {
constexpr uint32_t kForever = std::numeric_limits<uint32_t>::max();

uint32_t remainingTime(int64_t started_us, uint32_t timeout_ms) {
    if (timeout_ms == kForever) return kForever;
    const uint64_t elapsed_ms =
        static_cast<uint64_t>(std::max<int64_t>(0, esp_timer_get_time() - started_us)) / 1000;
    return elapsed_ms >= timeout_ms ? 0 : timeout_ms - elapsed_ms;
}

std::string ownedString(const char* value) { return value ? value : ""; }

void prefetchHost(const std::string& url) {
#if LWIP_DNS
    const auto host = detail::dnsHost(url);
    if (host.empty() || host.size() >= DNS_MAX_NAME_LENGTH) return;
    char* copy = new (std::nothrow) char[host.size()+1];
    if (!copy) return;
    std::copy_n(host.c_str(),host.size()+1,copy);
    // lwIP copies the DNS name into its own table. Its callback never holds
    // an Assistant pointer, even if shutdown races this lookup.
    const auto queued = tcpip_try_callback([](void* ctx) {
        auto* name = static_cast<char*>(ctx);
        ip_addr_t result{};
        dns_gethostbyname(name,&result,[](const char*,const ip_addr_t*,void*) {},nullptr);
        delete[] name;
    },copy);
    if (queued != ERR_OK) delete[] copy;
#else
    (void)url;
#endif
}
}  // namespace

const char* assistantStageName(AssistantStage stage) {
    switch (stage) {
        case AssistantStage::Stopped:
            return "stopped";
        case AssistantStage::WifiConnecting:
            return "wifi_connecting";
        case AssistantStage::Provisioning:
            return "provisioning";
        case AssistantStage::Activating:
            return "activating";
        case AssistantStage::Ready:
            return "ready";
        case AssistantStage::Retrying:
            return "retrying";
        case AssistantStage::Error:
            return "error";
    }
    return "unknown";
}

class Assistant::Impl {
   public:
    explicit Impl(const AsyncTransportConfig& transport_config)
        : transport_(websocket_, transport_config),
          client_(transport_),
          runtime_(client_),
          snapshot_mutex_(xSemaphoreCreateMutex()) {}

    ~Impl() {
        end(kForever);
        if (snapshot_mutex_) vSemaphoreDelete(snapshot_mutex_);
    }

    bool attachAudioPort(EncodedAudioPort* port) {
        return !active_ && !dispatching_ && client_.attachAudioPort(port);
    }

    bool addTool(McpTool tool, std::string* error) {
        if (active_ || dispatching_) {
            if (error) *error = "configure MCP tools before Assistant::begin";
            return false;
        }
        return client_.mcp().addTool(std::move(tool), error);
    }

    bool begin(const AssistantConfig& config, AssistantCallbacks callbacks) {
        if (active_ || dispatching_ || !snapshot_mutex_) return false;
        config_ = config;
        callbacks_ = std::move(callbacks);
        copyOfficialStrings(config.official);
        attempt_ = 0;
        if (!validConfig()) {
            // Reset stale activation information even for a rejected restart.
            xSemaphoreTake(snapshot_mutex_, portMAX_DELAY);
            snapshot_.activation_code.clear();
            xSemaphoreGive(snapshot_mutex_);
            publish(AssistantStage::Error, "invalid Assistant configuration");
            return false;
        }
        stopping_.store(false, std::memory_order_release);
        ready_gate_.store(kGateStarting);
        bootstrap_exited_.store(false, std::memory_order_release);
        active_ = true;
        publish(AssistantStage::WifiConnecting, "connecting to Wi-Fi");
        BaseType_t created;
        if (config_.bootstrap_task_core < 0) {
            created = xTaskCreate(bootstrapEntry, "xz-startup", config_.bootstrap_task_stack_size,
                                  this, config_.bootstrap_task_priority, nullptr);
        } else {
            created = xTaskCreatePinnedToCore(
                bootstrapEntry, "xz-startup", config_.bootstrap_task_stack_size, this,
                config_.bootstrap_task_priority, nullptr, config_.bootstrap_task_core);
        }
        if (created != pdPASS) {
            bootstrap_exited_.store(true, std::memory_order_release);
            active_ = false;
            publish(AssistantStage::Error, "could not create startup task");
            return false;
        }
        return true;
    }

    size_t loop(size_t maximum) {
        if (dispatching_) return 0;
        dispatching_ = true;
        size_t dispatched = 0;
        AssistantStartup snapshot;
        if (takeChangedSnapshot(snapshot)) {
            if (callbacks_.on_startup) {
                callbacks_.on_startup(snapshot);
                ++dispatched;
            }
        }
        if (ready() && (maximum == 0 || dispatched < maximum)) {
            dispatched += runtime_.loop(maximum == 0 ? 0 : maximum - dispatched);
        }
        dispatching_ = false;
        return dispatched;
    }

    bool end(uint32_t timeout_ms) {
        if (dispatching_) return false;
        if (!active_) return true;
        const int64_t started = esp_timer_get_time();
        stopping_.store(true, std::memory_order_release);
        ready_gate_.store(kGateClosed);
        while (!bootstrap_exited_.load(std::memory_order_acquire) || request_readers_.load() != 0) {
            if (remainingTime(started, timeout_ms) == 0) return false;
            vTaskDelay(1);
        }
        // bootstrap never calls end(): it relinquishes Runtime ownership when
        // it exits. The application is now its sole lifecycle owner.
        if (!runtime_.end(remainingTime(started, timeout_ms))) return false;
        if (!transport_.end(remainingTime(started, timeout_ms))) return false;
        active_ = false;
        publish(AssistantStage::Stopped, "stopped");
        return true;
    }

    bool ready() const { return ready_gate_.load() == kGateReady; }
    AssistantStage stage() const { return stage_.load(std::memory_order_acquire); }

    AssistantStartup startup() const {
        AssistantStartup snapshot;
        if (snapshot_mutex_ && xSemaphoreTake(snapshot_mutex_, portMAX_DELAY) == pdTRUE) {
            snapshot = snapshot_;
            xSemaphoreGive(snapshot_mutex_);
        }
        return snapshot;
    }

    template <typename Request>
    bool request(Request&& operation) {
        if (!ready()) return false;
        // Sequential ordering across the gate and reader count closes the
        // race where shutdown observes zero before a delayed request enters.
        request_readers_.fetch_add(1);
        const bool accepted = ready() && operation(runtime_);
        request_readers_.fetch_sub(1);
        return accepted;
    }

    const ClientRuntime& runtime() const { return runtime_; }
    AsyncTransportStats transportStats() const { return transport_.stats(); }

   private:
    // Declaration order also establishes safe reverse destruction order.
    ArduinoWebSocketTransport websocket_;
    AsyncTransport transport_;
    Client client_;
    ClientRuntime runtime_;
    SemaphoreHandle_t snapshot_mutex_ = nullptr;
    AssistantConfig config_;
    AssistantCallbacks callbacks_;
    std::string provisioning_url_, board_type_, board_name_, language_;
    std::string primary_ntp_, secondary_ntp_;
    AssistantStartup snapshot_;
    uint32_t snapshot_sequence_ = 0;
    uint32_t delivered_sequence_ = 0;
    uint32_t attempt_ = 0;
    bool active_ = false;
    bool dispatching_ = false;
    std::atomic<bool> stopping_{false};
    static constexpr uint8_t kGateClosed = 0;
    static constexpr uint8_t kGateStarting = 1;
    static constexpr uint8_t kGateReady = 2;
    std::atomic<uint8_t> ready_gate_{kGateClosed};
    std::atomic<bool> bootstrap_exited_{true};
    std::atomic<uint32_t> request_readers_{0};
    std::atomic<AssistantStage> stage_{AssistantStage::Stopped};

    void copyOfficialStrings(const OfficialServiceOptions& options) {
        provisioning_url_ = ownedString(options.provisioning_url);
        board_type_ = ownedString(options.board_type);
        board_name_ = ownedString(options.board_name);
        language_ = ownedString(options.language);
        primary_ntp_ = ownedString(options.primary_ntp_server);
        secondary_ntp_ = ownedString(options.secondary_ntp_server);
        config_.official.provisioning_url = provisioning_url_.c_str();
        config_.official.board_type = board_type_.c_str();
        config_.official.board_name = board_name_.c_str();
        config_.official.language = language_.c_str();
        config_.official.primary_ntp_server = primary_ntp_.c_str();
        config_.official.secondary_ntp_server =
            secondary_ntp_.empty() ? nullptr : secondary_ntp_.c_str();
    }

    bool validConfig() const {
        const bool direct = !config_.client.websocket_url.empty();
        const bool secure = config_.client.websocket_url.compare(0, 6, "wss://") == 0;
        const bool plain = config_.client.websocket_url.compare(0, 5, "ws://") == 0;
        const bool needs_clock = !direct || secure;
        return !config_.wifi_ssid.empty() && config_.wifi_ssid.size() <= 32 &&
               config_.wifi_password.size() <= 64 && config_.root_ca.size() <= 32768 &&
               config_.client.websocket_url.size() <= 2048 &&
               config_.client.authorization.size() <= 2048 && config_.wifi_timeout_ms > 0 &&
               config_.wifi_timeout_ms <= 600000 && config_.retry_initial_ms > 0 &&
               config_.retry_initial_ms <= config_.retry_maximum_ms &&
               config_.retry_maximum_ms <= 600000 && config_.activation_poll_ms >= 1000 &&
               config_.activation_poll_ms <= 600000 && config_.bootstrap_task_stack_size >= 4096 &&
               config_.bootstrap_task_priority > 0 &&
               config_.bootstrap_task_priority < configMAX_PRIORITIES &&
               config_.bootstrap_task_core >= -1 &&
               config_.bootstrap_task_core < portNUM_PROCESSORS &&
               (!direct || ((secure || plain) && (!secure || !config_.root_ca.empty()))) &&
               (!needs_clock ||
                (!primary_ntp_.empty() && primary_ntp_.size() <= 255 &&
                 secondary_ntp_.size() <= 255 && config_.official.time_sync_timeout_ms > 0 &&
                 config_.official.time_sync_timeout_ms <= 600000)) &&
               (direct ||
                (!provisioning_url_.empty() && !board_type_.empty() && !board_name_.empty() &&
                 !language_.empty() && provisioning_url_.size() <= 2048 &&
                 board_type_.size() <= 128 && board_name_.size() <= 128 && language_.size() <= 32 &&
                 config_.official.request_timeout_ms > 0 &&
                 config_.official.request_timeout_ms <= 65535));
    }

    void publish(AssistantStage stage, const std::string& message, uint32_t retry_ms = 0,
                 const std::string& activation_code = {}) {
        if (!snapshot_mutex_) return;
        xSemaphoreTake(snapshot_mutex_, portMAX_DELAY);
        snapshot_.stage = stage;
        snapshot_.attempt = attempt_;
        snapshot_.retry_in_ms = retry_ms;
        snapshot_.message.assign(message.data(), std::min<size_t>(message.size(), 384));
        if (!activation_code.empty() || stage == AssistantStage::Ready ||
            stage == AssistantStage::Stopped ||
            (stage == AssistantStage::WifiConnecting && attempt_ == 0)) {
            snapshot_.activation_code.assign(activation_code.data(),
                                             std::min<size_t>(activation_code.size(), 128));
        }
        ++snapshot_sequence_;
        stage_.store(stage, std::memory_order_release);
        xSemaphoreGive(snapshot_mutex_);
    }

    bool takeChangedSnapshot(AssistantStartup& output) {
        // The application loop never waits for a worker to release the mutex.
        if (!snapshot_mutex_ || xSemaphoreTake(snapshot_mutex_, 0) != pdTRUE) return false;
        const bool changed = snapshot_sequence_ != delivered_sequence_;
        if (changed) {
            output = snapshot_;
            delivered_sequence_ = snapshot_sequence_;
        }
        xSemaphoreGive(snapshot_mutex_);
        return changed;
    }

    bool sleepCancelable(uint32_t duration_ms) const {
        const uint32_t started = millis();
        while (!stopping_.load(std::memory_order_acquire)) {
            const uint32_t elapsed = millis() - started;
            if (elapsed >= duration_ms) return true;
            vTaskDelay(std::max<TickType_t>(
                1, pdMS_TO_TICKS(std::min<uint32_t>(25, duration_ms - elapsed))));
        }
        return false;
    }

    bool connectWifi() {
        if (WiFi.status() == WL_CONNECTED) return true;
        publish(AssistantStage::WifiConnecting, "connecting to Wi-Fi");
        WiFi.mode(WIFI_STA);
        WiFi.setAutoReconnect(true);
        WiFi.begin(config_.wifi_ssid.c_str(), config_.wifi_password.c_str());
        const uint32_t started = millis();
        while (WiFi.status() != WL_CONNECTED && millis() - started < config_.wifi_timeout_ms) {
            if (!sleepCancelable(25)) return false;
        }
        return WiFi.status() == WL_CONNECTED;
    }

    bool synchronizeTime() {
        constexpr time_t kKnownGoodEpoch = 1700000000;
        if (time(nullptr) >= kKnownGoodEpoch) return true;
        publish(AssistantStage::Provisioning, "synchronizing time for TLS");
        configTime(0, 0, config_.official.primary_ntp_server,
                   config_.official.secondary_ntp_server);
        const uint32_t started = millis();
        while (time(nullptr) < kKnownGoodEpoch &&
               millis() - started < config_.official.time_sync_timeout_ms) {
            if (!sleepCancelable(25)) return false;
        }
        return time(nullptr) >= kKnownGoodEpoch;
    }

    static void bootstrapEntry(void* context) {
        Impl* self = static_cast<Impl*>(context);
        self->bootstrap();
        // No object access after publishing completion. end() may now tear
        // down owned objects; this task only deletes its own FreeRTOS stack.
        self->bootstrap_exited_.store(true, std::memory_order_release);
        vTaskDelete(nullptr);
    }

    void bootstrap() {
        uint32_t retry_ms = config_.retry_initial_ms;
        const bool direct = !config_.client.websocket_url.empty();
        const bool needs_clock =
            !direct || config_.client.websocket_url.compare(0, 6, "wss://") == 0;
        while (!stopping_.load(std::memory_order_acquire)) {
            ++attempt_;
            std::string error;
            if (!connectWifi()) {
                error = "Wi-Fi connection timed out";
            } else if (needs_clock && !synchronizeTime()) {
                error = "NTP time synchronization failed";
            } else {
                ClientConfig client_config = config_.client;
                bool configured = direct;
                ProvisioningResult provisioning;
                if (!direct) {
                    publish(AssistantStage::Provisioning, "fetching service configuration");
                    configured = ArduinoOfficialService::configure(client_config, provisioning,
                                                                   error, config_.official);
                    if (stopping_.load(std::memory_order_acquire)) return;
                    // Some responses contain activation without a WebSocket
                    // section, so activation takes precedence over configure().
                    if (provisioning.activation.present) {
                        publish(AssistantStage::Activating,
                                provisioning.activation.message.empty()
                                    ? "activate this device in the service console"
                                    : provisioning.activation.message,
                                config_.activation_poll_ms, provisioning.activation.code);
                        if (!sleepCancelable(config_.activation_poll_ms)) return;
                        retry_ms = config_.retry_initial_ms;
                        continue;
                    }
                    if (provisioning.mqtt.present && !provisioning.websocket.present) {
                        publish(AssistantStage::Error,
                                "service returned MQTT only; Assistant requires WebSocket");
                        return;
                    }
                }
                if (configured) {
                    if (stopping_.load(std::memory_order_acquire)) return;
                    if (config_.prefetch_websocket_dns) prefetchHost(client_config.websocket_url);
                    if (client_config.device_id.empty())
                        client_config.device_id = Esp32Identity::deviceId();
                    if (client_config.client_id.empty())
                        client_config.client_id = Esp32Identity::persistentClientId();
                    if (client_config.enable_server_aec && config_.require_timestamped_server_aec &&
                        client_config.protocol_version != 2) {
                        client_config.enable_server_aec = false;
                        client_config.enable_voice_barge_in = false;
                    }
                    websocket_.setCACertificate(config_.root_ca.empty()
                                                    ? ArduinoOfficialService::rootCACertificate()
                                                    : config_.root_ca.c_str());
                    Callbacks client_callbacks = callbacks_;
                    if (!runtime_.begin(client_config, std::move(client_callbacks),
                                        config_.runtime)) {
                        publish(AssistantStage::Error, "runtime/audio initialization failed");
                        return;
                    }
                    // All Runtime begin/end mutations finish before loop() can
                    // access its queues. bootstrap performs no lifecycle work
                    // after this release, even when shutdown was requested.
                    uint8_t starting = kGateStarting;
                    if (ready_gate_.compare_exchange_strong(starting, kGateReady)) {
                        publish(AssistantStage::Ready, "assistant ready");
                    }
                    return;
                }
            }
            if (stopping_.load(std::memory_order_acquire)) return;
            publish(AssistantStage::Retrying, error, retry_ms);
            if (!sleepCancelable(retry_ms)) return;
            retry_ms = std::min<uint32_t>(
                config_.retry_maximum_ms,
                retry_ms > config_.retry_maximum_ms / 2 ? config_.retry_maximum_ms : retry_ms * 2);
        }
    }
};

Assistant::Assistant(const AsyncTransportConfig& config) : impl_(new Impl(config)) {}
Assistant::~Assistant() = default;
bool Assistant::attachAudioPort(EncodedAudioPort* port) { return impl_->attachAudioPort(port); }
bool Assistant::addTool(McpTool tool, std::string* error) {
    return impl_->addTool(std::move(tool), error);
}
bool Assistant::begin(const AssistantConfig& config, AssistantCallbacks callbacks) {
    return impl_->begin(config, std::move(callbacks));
}
size_t Assistant::loop(size_t maximum) { return impl_->loop(maximum); }
bool Assistant::end(uint32_t timeout_ms) { return impl_->end(timeout_ms); }
bool Assistant::ready() const { return impl_->ready(); }
AssistantStage Assistant::stage() const { return impl_->stage(); }
AssistantStartup Assistant::startup() const { return impl_->startup(); }
const ClientRuntime& Assistant::runtime() const { return impl_->runtime(); }
AsyncTransportStats Assistant::transportStats() const { return impl_->transportStats(); }
bool Assistant::requestStartListening(ListeningMode mode) {
    return impl_->request([mode](ClientRuntime& r) { return r.requestStartListening(mode); });
}
bool Assistant::requestStopListening() {
    return impl_->request([](ClientRuntime& r) { return r.requestStopListening(); });
}
bool Assistant::requestToggleChat() {
    return impl_->request([](ClientRuntime& r) { return r.requestToggleChat(); });
}
bool Assistant::requestAbortSpeaking(AbortReason reason) {
    return impl_->request([reason](ClientRuntime& r) { return r.requestAbortSpeaking(reason); });
}
bool Assistant::requestWakeWordDetected(const std::string& word) {
    return impl_->request([&word](ClientRuntime& r) { return r.requestWakeWordDetected(word); });
}
bool Assistant::requestPlaybackMute(bool muted) {
    return impl_->request([muted](ClientRuntime& r) { return r.requestPlaybackMute(muted); });
}
bool Assistant::requestCloseSession() {
    return impl_->request([](ClientRuntime& r) { return r.requestCloseSession(); });
}
bool Assistant::requestSendMcp(const std::string& payload) {
    return impl_->request([&payload](ClientRuntime& r) { return r.requestSendMcp(payload); });
}
}  // namespace xiaozhi
