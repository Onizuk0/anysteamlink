// Exercise the production monitor loop with a deterministic asynchronous PulseAudio API.
#include "audio/audio.hpp"
#include "audio/remote_microphone.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#include <pulse/pulseaudio.h>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#define CHECK(x)                                                                                                  \
    do {                                                                                                          \
        if (!(x)) {                                                                                               \
            std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x);                                           \
            std::abort();                                                                                         \
        }                                                                                                         \
    } while (false)
namespace {
std::atomic<bool> running;
int frames = 0, connects = 0, disconnected = 0;
std::atomic<int> microphone_writes{}, microphone_peak{};
bool no_monitor = false;
int16_t pcm[960]{};
} // namespace
struct pa_context {};
struct pa_stream {};
struct pa_operation {};
extern "C" {
pa_context* pa_context_new(pa_mainloop_api*, const char*) {
    return new pa_context;
}
void pa_context_unref(pa_context* c) {
    delete c;
}
void pa_context_disconnect(pa_context*) {
    ++disconnected;
}
int pa_context_connect(pa_context*, const char*, pa_context_flags_t flags, const pa_spawn_api*) {
    CHECK(flags & PA_CONTEXT_NOAUTOSPAWN);
    return 0;
}
pa_context_state_t pa_context_get_state(const pa_context*) {
    return PA_CONTEXT_READY;
}
pa_operation* pa_context_get_server_info(pa_context* c, pa_server_info_cb_t cb, void* arg) {
    pa_server_info info{};
    info.default_sink_name = "speakers";
    info.default_source_name = "microphone";
    cb(c, &info, arg);
    return new pa_operation;
}
pa_operation* pa_context_get_sink_info_by_name(pa_context* c, const char* name, pa_sink_info_cb_t cb, void* arg) {
    CHECK(!std::strcmp(name, "speakers"));
    pa_sink_info info{};
    if (!no_monitor)
        info.monitor_source_name = "output.monitor";
    cb(c, &info, 0, arg);
    cb(c, nullptr, 1, arg);
    return new pa_operation;
}
pa_operation_state_t pa_operation_get_state(const pa_operation*) {
    return PA_OPERATION_DONE;
}
void pa_operation_unref(pa_operation* op) {
    delete op;
}
pa_stream* pa_stream_new(pa_context*, const char*, const pa_sample_spec* spec, const pa_channel_map*) {
    CHECK(spec->channels == 2 && spec->format == PA_SAMPLE_S16NE && spec->rate == 48000);
    return new pa_stream;
}
void pa_stream_unref(pa_stream* s) {
    delete s;
}
int pa_stream_disconnect(pa_stream*) {
    return 0;
}
int pa_stream_connect_record(pa_stream*, const char* dev, const pa_buffer_attr* attr, pa_stream_flags_t flags) {
    CHECK(dev && !std::strcmp(dev, "output.monitor"));
    CHECK(attr->fragsize == 1920 && (flags & PA_STREAM_DONT_MOVE));
    ++connects;
    return 0;
}
int pa_stream_connect_playback(pa_stream*, const char* dev, const pa_buffer_attr*,
                               pa_stream_flags_t flags, const pa_cvolume*, pa_stream*) {
    CHECK(dev && !std::strcmp(dev, "asl_mic_test") && (flags & PA_STREAM_DONT_MOVE));
    return 0;
}
size_t pa_stream_writable_size(const pa_stream*) {
    return sizeof(pcm);
}
int pa_stream_write(pa_stream*, const void* data, size_t size, pa_free_cb_t, int64_t, pa_seek_mode_t) {
    CHECK(size == sizeof(pcm));
    auto* samples = static_cast<const int16_t*>(data);
    microphone_peak = *std::max_element(samples, samples + 960);
    ++microphone_writes;
    return 0;
}
pa_stream_state_t pa_stream_get_state(const pa_stream*) {
    return PA_STREAM_READY;
}
size_t pa_stream_readable_size(const pa_stream*) {
    return sizeof(pcm);
}
int pa_stream_peek(pa_stream*, const void** data, size_t* bytes) {
    *data = frames == 0 ? pcm : nullptr;
    *bytes = sizeof(pcm);
    return 0;
}
int pa_stream_drop(pa_stream*) {
    if (++frames == 2)
        running = false;
    return 0;
}
}
int main() {
    running = true;
    no_monitor = true;
    asl::capture_monitor(2, running, [](auto) { CHECK(false); });
    CHECK(!connects && disconnected == 1);
    no_monitor = false;
    pcm[0] = 2334;
    int calls = 0;
    asl::capture_monitor(2, running, [&](asl::Samples samples) {
        CHECK(samples.size() == 960);
        CHECK(samples.front() == (calls ? 0 : 2334));
        ++calls;
    });
    CHECK(connects == 1 && calls == 2 && disconnected == 2);

    using namespace std::chrono_literals;
    asl::RemoteMicrophone mic;
    // Official client's StartMicrophoneData body (channel 3, Opus stereo 48 kHz).
    constexpr uint8_t start[] = {0x10, 3, 0x18, 3, 0x28, 0x80, 0xf7, 2, 0x30, 2};
    auto* format = cstart_audio_data_msg__unpack(nullptr, sizeof(start), start);
    CHECK(format && !mic.start("", *format));
    CHECK(mic.start("asl_mic_test", *format));
    cstart_audio_data_msg__free_unpacked(format, nullptr);
    asl::OpusStream encoder(2);
    for (int i = 0; i < 960; ++i) pcm[i] = int16_t(12000 * std::sin(i * 0.04));
    encoder.push(pcm, [&](asl::AudioPacket encoded) {
        std::vector<uint8_t> frame(13);
        frame[0] = k_EStreamDataPacket;
        frame[1] = 17;
        frame.insert(frame.end(), encoded.begin(), encoded.end());
        mic.receive(4, frame); // Incorrect channel must produce no audio.
        mic.receive(3, frame);
        mic.receive(3, frame); // Duplicate.
        frame[1] = 16;
        mic.receive(3, frame); // Stale.
    });
    for (int i = 0; i < 100 && !microphone_writes; ++i) std::this_thread::sleep_for(5ms);
    std::this_thread::sleep_for(20ms);
    mic.stop();
    CHECK(microphone_writes == 1 && microphone_peak > 2000 && disconnected == 3);
}
