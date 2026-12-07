#include "../host/fcs_audio_buffer.hpp"

#include <float.h>
#include <stdio.h>

using fcs::host::AudioFrameRing;
using fcs::host::ClampAudioMix;
using fcs::host::IsFiniteAudioSample;

namespace {

bool Expect(bool condition, const char* message) {
    if (!condition) printf("FAIL: %s\n", message);
    return condition;
}

bool AllZero(const float* samples, uint32_t frames) {
    for (uint32_t sample = 0; sample < frames * 2; ++sample) {
        if (samples[sample] != 0.0f) return false;
    }
    return true;
}

float FromBits(uint32_t bits) {
    float value = 0.0f;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

bool UnderflowAndSilence() {
    AudioFrameRing ring;
    float mix[12]{};
    if (!Expect(ring.MixAdd(mix, 6) == 0 && AllZero(mix, 6),
                "an empty ring contributes silence")) return false;
    const float signal[] = {0.25f, -0.5f, 0.75f, -0.125f};
    if (!Expect(ring.Push(signal, 2) == 0 && ring.Push(nullptr, 2, true) == 0 &&
                ring.Size() == 4, "signal and silent packets retain frame counts")) return false;
    if (!Expect(ring.MixAdd(mix, 6) == 4 && ring.Size() == 0 &&
                memcmp(mix, signal, sizeof(signal)) == 0 && AllZero(mix + 4, 4),
                "underflow preserves the available signal and zero tail")) return false;
    if (!Expect(ring.Push(nullptr, 1) == 0 && ring.MixAdd(nullptr, 1) == 0 &&
                ring.Size() == 1, "a missing destination cannot consume audio")) return false;
    ring.Reset();
    mix[0] = 0.125f;
    if (!Expect(ring.MixAdd(mix, 6) == 0 && mix[0] == 0.125f,
                "an unselected or empty source does not erase another source")) return false;
    return true;
}

bool IndependentSourcesAndClipping() {
    AudioFrameRing first;
    AudioFrameRing second;
    const float a[] = {0.75f, -0.5f, 0.25f, 0.125f};
    const float b[] = {0.5f, -0.75f, -0.125f, 0.25f};
    float mix[4]{};
    first.Push(a, 2);
    second.Push(b, 2);
    if (!Expect(first.MixAdd(mix, 2) == 2 && second.Size() == 2 &&
                memcmp(mix, a, sizeof(a)) == 0,
                "selecting one source neither mixes nor drains another")) return false;
    first.Push(a, 2);
    memset(mix, 0, sizeof(mix));
    if (!Expect(first.MixAdd(mix, 2) == 2 && second.MixAdd(mix, 2) == 2 &&
                ClampAudioMix(mix, 2) == 1000 && mix[0] == 1.0f && mix[1] == -1.0f &&
                mix[2] == 0.125f && mix[3] == 0.375f,
                "selected sources add independently and clip after mixing")) return false;
    first.Push(a, 2);
    first.Reset();
    memset(mix, 0, sizeof(mix));
    if (!Expect(first.Size() == 0 && first.MixAdd(mix, 2) == 0 && AllZero(mix, 2),
                "deselect/reset cannot replay buffered audio")) return false;
    const float meter[] = {-0.125f, 0.375f};
    memcpy(mix, meter, sizeof(meter));
    return Expect(ClampAudioMix(mix, 1) == 375,
                  "the meter reports the absolute stereo peak in permille");
}

void FillSequence(float* samples, uint32_t frames, uint32_t start) {
    for (uint32_t frame = 0; frame < frames; ++frame) {
        samples[frame * 2] = static_cast<float>(start + frame);
        samples[frame * 2 + 1] = -static_cast<float>(start + frame);
    }
}

bool ExpectSequence(const float* samples, uint32_t frames, uint32_t start) {
    for (uint32_t frame = 0; frame < frames; ++frame) {
        if (samples[frame * 2] != static_cast<float>(start + frame) ||
            samples[frame * 2 + 1] != -static_cast<float>(start + frame)) return false;
    }
    return true;
}

bool BoundedLatencyAndWraparound() {
    AudioFrameRing ring;
    constexpr uint32_t capacity = AudioFrameRing::kCapacityFrames;
    float input[(capacity + 7) * 2]{};
    float mix[capacity * 2]{};
    FillSequence(input, capacity + 7, 0);
    if (!Expect(ring.Push(input, capacity) == 0 && ring.Push(input + capacity * 2, 4) == 4 &&
                ring.Size() == capacity && ring.MixAdd(mix, capacity) == capacity &&
                ExpectSequence(mix, capacity, 4),
                "overflow drops the oldest frames and preserves stereo order across wrap")) return false;
    ring.Push(input, 2);
    memset(mix, 0, sizeof(mix));
    if (!Expect(ring.Push(input, capacity + 7) == 9 && ring.Size() == capacity &&
                ring.MixAdd(mix, capacity) == capacity && ExpectSequence(mix, capacity, 7),
                "oversized packets retain only the newest 100ms and count all drops")) return false;
    ring.Push(input, 1);
    if (!Expect(ring.Push(nullptr, UINT32_MAX, true) == UINT32_MAX - capacity + 1 &&
                ring.Size() == capacity,
                "huge silent packet lengths cannot overflow capacity or drop accounting")) return false;
    memset(mix, 0, sizeof(mix));
    return Expect(ring.MixAdd(mix, capacity) == capacity && AllZero(mix, capacity),
                  "silent oversized packets replace stale signal with bounded silence");
}

bool NonfiniteAndOverflow() {
    AudioFrameRing first;
    AudioFrameRing second;
    const float nan = FromBits(0x7fc00001u);
    const float positiveInfinity = FromBits(0x7f800000u);
    const float negativeInfinity = FromBits(0xff800000u);
    const float invalid[] = {nan, positiveInfinity, negativeInfinity, 0.25f};
    float mix[4]{};
    first.Push(invalid, 2);
    first.MixAdd(mix, 2);
    if (!Expect(mix[0] == 0.0f && mix[1] == 0.0f && mix[2] == 0.0f && mix[3] == 0.25f &&
                ClampAudioMix(mix, 2) == 250,
                "invalid input samples cannot poison another source or the meter")) return false;
    const float extremes[] = {FLT_MAX, -FLT_MAX};
    first.Push(extremes, 1);
    second.Push(extremes, 1);
    memset(mix, 0, sizeof(mix));
    first.MixAdd(mix, 1);
    second.MixAdd(mix, 1);
    if (!Expect(ClampAudioMix(mix, 1) == 1000 && mix[0] == 1.0f && mix[1] == -1.0f,
                "finite-source addition overflow saturates to finite full scale")) return false;
    const float directInvalid[] = {nan, positiveInfinity, negativeInfinity, -0.125f};
    memcpy(mix, directInvalid, sizeof(mix));
    if (!Expect(ClampAudioMix(mix, 2) == 1000 && mix[0] == 0.0f && mix[1] == 1.0f &&
                mix[2] == -1.0f && mix[3] == -0.125f,
                "final sanitizing handles NaN and both infinity signs")) return false;
    for (float sample : mix) {
        if (!Expect(IsFiniteAudioSample(sample), "the output contains only finite PCM")) return false;
    }
    return Expect(ClampAudioMix(nullptr, UINT32_MAX) == 0 &&
                  first.Push(nullptr, 0) == 0 && first.Size() == 0,
                  "empty requests and null optional meters are harmless");
}

} // namespace

int main() {
    if (!UnderflowAndSilence() || !IndependentSourcesAndClipping() ||
        !BoundedLatencyAndWraparound() || !NonfiniteAndOverflow()) return 1;
    printf("PASS: bounded stereo audio rings preserve independent selections, silence, "
           "mixing, clipping, finite output, oldest-frame dropping and reset\n");
    return 0;
}
