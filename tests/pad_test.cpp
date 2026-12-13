#include "input/remote_pad.hpp"
#include "windows/xbox_report.hpp"
#include <cstdio>
#include <cstdlib>
#include <zlib.h>
#include <vector>
using namespace asl;
#define CHECK(x)                                                                                                  \
    do {                                                                                                          \
        if (!(x)) {                                                                                               \
            std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x);                                           \
            std::abort();                                                                                         \
        }                                                                                                         \
    } while (false)
int main() {
    CHECK(xbox_report({}) == XboxReport{});
    GamepadState sample;
    sample.axes = {-32768, -32768, 32767, 32767, -1, 32767};
    sample.buttons = (1 << 0) | (1 << 5) | (1 << 11) | (1 << 14);
    CHECK((xbox_report(sample) == XboxReport{0x1409, 0, 255, -32768, 32767, 32767, -32767}));
    sample.axes[4] = 16384;
    sample.buttons = 0xffff;
    CHECK(xbox_report(sample).left_trigger == 128 && xbox_report(sample).buttons == 0xf7f0);

    uint32_t id = 0;
    int starts = 0, resyncs = 0, updates = 0;
    std::vector<std::vector<uint8_t>> writes;
    GamepadState state;
    RemotePad pad(
        [&](const CHIDMessageToRemote& msg) {
            if (msg.command_case == CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_OPEN)
                id = msg.request_id;
            if (msg.command_case == CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_START_INPUT_REPORTS) {
                CHECK(msg.device_start_input_reports->device == 12 &&
                      msg.device_start_input_reports->length == 56);
                ++starts;
            }
            if (msg.command_case == CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_WRITE) {
                const auto& w = *msg.device_write;
                CHECK(w.device == 12);
                writes.emplace_back(w.data.data, w.data.data + w.data.len);
            }
            if (msg.command_case == CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_REQUEST_FULL_REPORT)
                ++resyncs;
        },
        [&](GamepadState s) {
            state = s;
            ++updates;
        });
    CHIDMessageFromRemote m = CHIDMESSAGE_FROM_REMOTE__INIT;
    CHIDDeviceInfo info = CHIDDEVICE_INFO__INIT;
    char path[] = "sdl://3";
    info.path = path;
    CHIDDeviceInfo* ptr = &info;
    CHIDMessageFromRemote__UpdateDeviceList list = CHIDMESSAGE_FROM_REMOTE__UPDATE_DEVICE_LIST__INIT;
    list.n_devices = 1;
    list.devices = &ptr;
    m.command_case = CHIDMESSAGE_FROM_REMOTE__COMMAND_UPDATE_DEVICE_LIST;
    m.update_device_list = &list;
    pad.handle(m);
    CHECK(!id);
    info.has_is_generic_gamepad = info.is_generic_gamepad = true;
    pad.handle(m);
    CHECK(id);
    auto first = id;
    pad.handle(m);
    CHECK(id == first);
    CHIDMessageFromRemote__RequestResponse response = CHIDMESSAGE_FROM_REMOTE__REQUEST_RESPONSE__INIT;
    response.has_request_id = response.has_result = true;
    response.request_id = id + 1;
    response.result = 12;
    m.command_case = CHIDMESSAGE_FROM_REMOTE__COMMAND_RESPONSE;
    m.response = &response;
    pad.handle(m);
    CHECK(!starts);
    response.request_id = id;
    pad.handle(m);
    CHECK(starts == 1 && writes.size() == 1);
    CHECK(writes.front() == (std::vector<uint8_t>{8, 1}));
    pad.rumble(0x1234, 0xabcd, 0x5678);
    CHECK(writes.size() == 2 && writes.back().size() == 21);
    const std::vector<uint8_t> expected{1, 0x34, 0x12, 0xcd, 0xab, 0x78, 0x56, 0, 0};
    CHECK(std::equal(expected.begin(), expected.end(), writes.back().begin()));
    CHIDMessageFromRemote__DeviceInputReports reports = CHIDMESSAGE_FROM_REMOTE__DEVICE_INPUT_REPORTS__INIT;
    CHIDMessageFromRemote__DeviceInputReports__DeviceInputReport batch =
        CHIDMESSAGE_FROM_REMOTE__DEVICE_INPUT_REPORTS__DEVICE_INPUT_REPORT__INIT;
    auto* batchptr = &batch;
    reports.n_device_reports = 1;
    reports.device_reports = &batchptr;
    CHIDDeviceInputReport item = CHIDDEVICE_INPUT_REPORT__INIT;
    auto* itemptr = &item;
    batch.n_reports = 1;
    batch.reports = &itemptr;
    batch.has_device = true;
    batch.device = 77;
    m.command_case = CHIDMESSAGE_FROM_REMOTE__COMMAND_REPORTS;
    m.reports = &reports;
    std::array<uint8_t, 56> raw{};
    raw[0] = 1;
    raw[1] = 255;
    raw[16] = 1;
    item.has_full_report = true;
    item.full_report = {56, raw.data()};
    pad.handle(m);
    CHECK(!updates);
    batch.device = 12;
    pad.handle(m);
    CHECK(state.axes[0] == -255 && state.buttons == 1);
    uint8_t delta[] = {0, 0, 1, 0, 0, 0, 0, 3};
    item.has_full_report = false;
    item.has_delta_report = item.has_delta_report_size = item.has_delta_report_crc = true;
    item.delta_report_size = 56;
    item.delta_report = {sizeof delta, delta};
    raw[16] = 3;
    item.delta_report_crc = crc32(0, raw.data(), raw.size());
    pad.handle(m);
    CHECK(state.buttons == 3 && state.axes[0] == -255);
    item.delta_report_crc++;
    pad.handle(m);
    CHECK(resyncs == 1 && !state.buttons && !state.axes[0]);
    item.delta_report.len = 2;
    pad.handle(m);
    CHECK(resyncs == 1);
    item.has_full_report = true;
    item.has_delta_report = false;
    pad.handle(m);
    CHECK(state.buttons == 3);
    raw[12] = 0x06;
    raw[13] = 0x04;
    raw[27] = 3;
    raw[28] = 0xff;
    raw[29] = 0xff;
    raw[34] = 0x42;
    raw[48] = 0x77;
    pad.handle(m);
    CHECK(state.gyro_present && state.accel_present && state.gyro[0] == -1);
    CHECK(state.accel[0] == 0x42 && state.sensor_time_us == 0x77);
    raw[13] = 0;
    pad.handle(m);
    CHECK(!state.gyro_present && !state.accel_present);
    list.n_devices = 0;
    m.command_case = CHIDMESSAGE_FROM_REMOTE__COMMAND_UPDATE_DEVICE_LIST;
    m.update_device_list = &list;
    pad.handle(m);
    CHECK(!state.buttons);
}
