#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace fcs::host {

inline bool IsFiniteAudioSample(float value) {
    static_assert(sizeof(float) == sizeof(uint32_t), "Audio requires 32-bit float PCM.");
    uint32_t bits = 0;
    memcpy(&bits, &value, sizeof(bits));
    return (bits & 0x7f800000u) != 0x7f800000u;
}

// One worker owns each ring. Samples are interleaved, stereo, 48 kHz float PCM.
// A full ring drops the oldest audio so latency never grows past 100 ms.
class AudioFrameRing final {
public:
    static constexpr uint32_t kCapacityFrames = 4800;

    uint32_t Push(const float* samples, uint32_t frames, bool silent = false) {
        if (!frames) return 0;
        uint32_t dropped = 0;
        uint32_t sourceOffset = 0;
        if (frames >= kCapacityFrames) {
            sourceOffset = frames - kCapacityFrames;
            dropped = sourceOffset + size_;
            read_ = 0;
            size_ = 0;
            frames = kCapacityFrames;
        } else if (size_ + frames > kCapacityFrames) {
            dropped = size_ + frames - kCapacityFrames;
            read_ = (read_ + dropped) % kCapacityFrames;
            size_ -= dropped;
        }
        uint32_t write = (read_ + size_) % kCapacityFrames;
        for (uint32_t frame = 0; frame < frames; ++frame) {
            const size_t source = (static_cast<size_t>(sourceOffset) + frame) * 2;
            for (uint32_t channel = 0; channel < 2; ++channel) {
                const float value = silent || !samples ? 0.0f : samples[source + channel];
                samples_[write * 2 + channel] = IsFiniteAudioSample(value) ? value : 0.0f;
            }
            write = (write + 1) % kCapacityFrames;
        }
        size_ += frames;
        return dropped;
    }

    // Add only available samples; the caller zeroes its mix once before adding
    // selected sources. Underflow leaves the remaining mix samples unchanged.
    uint32_t MixAdd(float* mix, uint32_t frames) {
        if (!mix || !frames) return 0;
        const uint32_t consumed = frames < size_ ? frames : size_;
        for (uint32_t frame = 0; frame < consumed; ++frame) {
            mix[static_cast<size_t>(frame) * 2] += samples_[read_ * 2];
            mix[static_cast<size_t>(frame) * 2 + 1] += samples_[read_ * 2 + 1];
            read_ = (read_ + 1) % kCapacityFrames;
        }
        size_ -= consumed;
        return consumed;
    }

    void Reset() { read_ = size_ = 0; }
    uint32_t Size() const { return size_; }

private:
    float samples_[kCapacityFrames * 2]{};
    uint32_t read_ = 0;
    uint32_t size_ = 0;
};

// Clamp after all selected sources have been added. Invalid NaNs become
// silence; an infinity from finite-sample addition saturates in its direction.
// Return a finite, rounded peak level in permille for the UI meter.
inline uint32_t ClampAudioMix(float* mix, uint32_t frames) {
    if (!mix || !frames) return 0;
    float peak = 0.0f;
    const size_t sampleCount = static_cast<size_t>(frames) * 2;
    for (size_t sample = 0; sample < sampleCount; ++sample) {
        float value = mix[sample];
        if (!IsFiniteAudioSample(value)) {
            uint32_t bits = 0;
            memcpy(&bits, &value, sizeof(bits));
            value = (bits & 0x007fffffu) ? 0.0f
                : ((bits & 0x80000000u) ? -1.0f : 1.0f);
        } else if (value > 1.0f) {
            value = 1.0f;
        } else if (value < -1.0f) {
            value = -1.0f;
        }
        mix[sample] = value;
        const float magnitude = value < 0.0f ? -value : value;
        if (magnitude > peak) peak = magnitude;
    }
    return static_cast<uint32_t>(peak * 1000.0f + 0.5f);
}

} // namespace fcs::host
