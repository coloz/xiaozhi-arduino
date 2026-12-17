#pragma once

#include "Assistant.h"

namespace xiaozhi {

// Apply all three settings before constructing the objects. No global state,
// hardware pins, server capability flags or Wi-Fi power policies are changed.
enum class PerformanceProfile : uint8_t { Standard, LowLatency, Performance };

inline AsyncTransportConfig transportFor(PerformanceProfile profile) {
    AsyncTransportConfig t;
    if (profile == PerformanceProfile::Standard) return t;
    const bool fast = profile == PerformanceProfile::Performance;
    t.poll_interval_ms = 1;
    t.task_priority = fast ? 3 : 1;
    t.audio_event_queue_depth = t.receive_binary_pool_depth = fast ? 6 : 4;
    t.transmit_audio_pool_depth = fast ? 24 : 12;
    t.maximum_audio_sends_per_cycle = fast ? 4 : 2;
    t.maximum_events_per_loop = fast ? 8 : 6;
    return t;
}

inline void tuneAssistant(AssistantConfig& cfg, PerformanceProfile profile) {
    if (profile == PerformanceProfile::Standard) return;
    cfg.runtime.task_priority = profile == PerformanceProfile::Performance ? 5 : 3;
    cfg.prefetch_websocket_dns = true;
    // One Opus packet per frame. Override afterwards for a custom server.
    cfg.client.max_audio_payload_bytes = 1275;
}

// Avoid pulling the optional board-specific I2S implementation into Xiaozhi.h.
// Call after choosing the hardware sample rate, before overriding DMA settings.
template<class Config>
void tuneAudio(Config& cfg, PerformanceProfile profile) {
    if (profile == PerformanceProfile::Standard) return;
    const bool fast = profile == PerformanceProfile::Performance;
    const uint32_t rate = cfg.useLegacyHardwareConfig ?
        cfg.hardwareSampleRate : cfg.hardware.output.sampleRate;
    if (rate >= 8000 && rate <= 48000 && rate % 100 == 0) {
        cfg.dmaFrames = cfg.readFramesPerLoop = rate / 100;
        cfg.dmaDescriptorCount = fast ? 5 : 4;
        cfg.playbackIdleDelayMs = cfg.dmaDescriptorCount * 10 + 15;
    }
    cfg.outputTaskPriority = fast ? 6 : 5;
    cfg.decoderTaskPriority = fast ? 4 : 2;
    cfg.maximumDecodeQueueMs = 1200;
    cfg.maximumDecodePackets = 22;
    cfg.maximumUplinkPackets = fast ? 20 : 8;
    cfg.uplinkPacketsPerLoop = 4;
    cfg.performanceLogIntervalMs = 0;
}
}  // namespace xiaozhi
