#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace i2s_opus_detail {

inline uint64_t extractMono(const int16_t* input, size_t stride, int16_t* out,
                            size_t count, bool measure, uint32_t& peak) {
  uint64_t energy = 0;
  peak = 0;
  for (size_t i=0; i<count; ++i) {
    const int32_t sample=input[i*stride];
    out[i]=int16_t(sample);
    if (measure) {
      peak=std::max(peak,uint32_t(sample<0 ? -sample : sample));
      energy+=uint32_t(sample*sample);
    }
  }
  return energy;
}

// In-place if no PCM observer needs the original. The steady-state path
// has one fixed-point multiply per sample and no channel division.
inline void applyGain(const int16_t* src, int16_t* dst, size_t count,
                      size_t channels, int from, int to) {
  if (!count || !channels) return;
  size_t i = 0;
  if (from != to) {
    for (int frame = 1; frame <= 64 && i < count; ++frame) {
      const int gain = from + (to - from) * frame / 64;
      for (size_t c = 0; c < channels && i < count; ++c, ++i)
        dst[i] = int16_t((int32_t(src[i]) * gain + 16384) >> 15);
    }
  }
  if (to == 0) std::fill(dst+i, dst+count, int16_t(0));
  else if (to == 32768) {
    if (dst != src) std::copy(src+i, src+count, dst+i);
  } else {
    for (; i < count; ++i)
      dst[i] = int16_t((int32_t(src[i]) * to + 16384) >> 15);
  }
}

// Optional RMS floor for the existing speech gate. Learn only from quiet
// packets, follow decreasing noise faster and never chase sustained speech.
struct NoiseFloor {
  uint32_t estimate = 0;
  uint32_t update(uint32_t rms, uint32_t minimum, bool talking) {
    const uint32_t floor = std::min<uint32_t>(minimum, 32768);
    if (!estimate) estimate = floor / 2;
    if (!talking && rms < std::max(floor, estimate * 2)) {
      const uint32_t n = rms < estimate ? 4 : 32;
      estimate = ((n-1)*estimate + rms + n/2) / n;
    }
    return std::max(floor, std::min(floor * 3, estimate * 2));
  }
};

// Runtime-sized FIFO with no slot allocations after reset(). Callers move
// pooled payloads out before pop_front(), so the queue never frees hot buffers.
template <typename T>
class FixedRingQueue {
 public:
  class ConstIterator {
   public:
    ConstIterator(const FixedRingQueue* queue, size_t offset)
        : queue_(queue), offset_(offset) {}
    const T& operator*() const {
      return queue_->slots_[(queue_->head_ + offset_) % queue_->slots_.size()];
    }
    ConstIterator& operator++() {
      ++offset_;
      return *this;
    }
    bool operator!=(const ConstIterator& other) const {
      return queue_ != other.queue_ || offset_ != other.offset_;
    }

   private:
    const FixedRingQueue* queue_;
    size_t offset_;
  };

  void reset(size_t capacity) {
    std::vector<T> fresh(capacity);
    slots_.swap(fresh);
    head_ = 0;
    count_ = 0;
  }
  void release() {
    std::vector<T>().swap(slots_);
    head_ = 0;
    count_ = 0;
  }
  void clear() {
    while (!empty()) {
      pop_front();
    }
    head_ = 0;
  }
  bool push_back(T&& value) {
    if (count_ >= slots_.size()) {
      return false;
    }
    slots_[(head_ + count_) % slots_.size()] = std::move(value);
    ++count_;
    return true;
  }
  void pop_front() {
    if (empty()) {
      return;
    }
    slots_[head_] = T{};
    head_ = (head_ + 1) % slots_.size();
    --count_;
  }
  T& front() { return slots_[head_]; }
  const T& front() const { return slots_[head_]; }
  bool empty() const { return count_ == 0; }
  size_t size() const { return count_; }
  size_t capacity() const { return slots_.size(); }
  ConstIterator begin() const { return ConstIterator(this, 0); }
  ConstIterator end() const { return ConstIterator(this, count_); }

 private:
  std::vector<T> slots_;
  size_t head_ = 0;
  size_t count_ = 0;
};

inline bool validOpusSampleRate(uint32_t sampleRate) {
  return sampleRate == 8000 || sampleRate == 12000 || sampleRate == 16000 ||
         sampleRate == 24000 || sampleRate == 48000;
}

inline bool validOpusFrameDuration(uint16_t durationMs) {
  return durationMs == 10 || durationMs == 20 || durationMs == 40 ||
         durationMs == 60;
}

// A zero fractional phase contributes nothing from the next sample. Avoiding
// that fetch removes one complete FIR evaluation for integer downsampling
// ratios (48 -> 16 kHz, for example) and preserves the exact PCM result.
template <typename SampleAt>
int16_t downsampleAt(size_t current, size_t lastSourceIndex,
                     uint32_t fraction, SampleAt&& sampleAt) {
  int32_t sample = sampleAt(current);
  if (fraction != 0) {
    const int32_t next = sampleAt(std::min(current + 1, lastSourceIndex));
    sample += static_cast<int32_t>(
        (static_cast<int64_t>(next - sample) * fraction) >> 32);
  }
  return static_cast<int16_t>(sample);
}

}  // namespace i2s_opus_detail
