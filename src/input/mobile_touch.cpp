#include "input/mobile_touch.hpp"
#include "protobuf/mobile_touch.pb-c.h"
#include "protobuf/remoteplay.pb-c.h"
#include <stdbool.h>
#include "protobuf/pb_utils.h"
#include <cstdio>
#include <vector>

namespace asl::mobile_touch {
namespace {
// Private layout cache key ("ASL1"), separate from Steam's desktop and game profiles.
constexpr uint32_t app_id = 0x41534c31;
constexpr uint32_t revision = 1;
constexpr int action_set = 0;

struct Binding {
    int source, mode, element;
    const char* label;
};
// Virtual controller source/mode/element ids, independent of the HID button mask.
constexpr Binding bindings[] = {
    {4, 3, 12, "A"}, {4, 3, 10, "B"}, {4, 3, 11, "X"}, {4, 3, 9, "Y"},
    {13, 1, 1, "Up"}, {13, 1, 5, "Down"}, {13, 1, 7, "Left"}, {13, 1, 3, "Right"},
    {3, 7, 0, "L"}, {12, 7, 0, "R"}, {3, 7, 13, "L3"}, {12, 7, 13, "R3"},
    {5, 3, 51, "Back"}, {5, 3, 52, "Start"}, {5, 3, 53, "LB"}, {5, 3, 54, "RB"},
    {5, 3, 61, "LT"}, {5, 3, 62, "RT"},
};

std::vector<uint8_t> pack(const ProtobufCMessage& msg) {
    std::vector<uint8_t> out(protobuf_c_message_get_packed_size(&msg));
    protobuf_c_message_pack(&msg, out.data());
    return out;
}
} // namespace

GamepadState decode(std::span<const uint8_t, report_size> raw) {
    // Mobile Touch reports start with a little-endian 64-bit Steam button mask.
    // Translate to the SDL order used by RemoteInput and the launcher.
    constexpr unsigned bits[] = {7, 5, 6, 4, 12, 13, 14, 22, 26, 3, 2, 8, 11, 10, 9};
    auto down = [&](unsigned bit) { return (raw[bit / 8] >> (bit % 8)) & 1; };
    GamepadState state;
    for (unsigned i = 0; i < std::size(bits); ++i)
        state.buttons |= down(bits[i]) << i;
    for (int i = 0; i < 4; ++i) {
        const int offset = 8 + i * 2;
        auto v = int16_t(raw[offset] | (raw[offset + 1] << 8));
        // Y is one's-complement inverted on the wire. Neutral may be 0 or -1.
        state.axes[i] = (i % 2 && v) ? int16_t(~v) : v;
    }
    state.axes[4] = down(1) ? 32767 : 0;
    state.axes[5] = down(0) ? 32767 : 0;
    return state;
}

void announce(const Send& send) {
    char name[] = "AnySteamLink";
    CSetActivityMsg activity = CSET_ACTIVITY_MSG__INIT;
    PROTOBUF_C_SET_VALUE(activity, activity, k_EStreamActivityGame);
    PROTOBUF_C_SET_VALUE(activity, appid, app_id);
    activity.game_name = name;
    send(k_EStreamControlSetActivity, activity.base);

    CTouchConfigActiveMsg active = CTOUCH_CONFIG_ACTIVE_MSG__INIT;
    PROTOBUF_C_SET_VALUE(active, appid, app_id);
    PROTOBUF_C_SET_VALUE(active, revision, revision);
    PROTOBUF_C_SET_VALUE(active, creator, 0);
    send(k_EStreamControlTouchConfigActive, active.base);

    CTouchActionSetActiveMsg actions = CTOUCH_ACTION_SET_ACTIVE_MSG__INIT;
    PROTOBUF_C_SET_VALUE(actions, appid, app_id);
    PROTOBUF_C_SET_VALUE(actions, actionset_id, action_set);
    send(k_EStreamControlTouchActionSetActive, actions.base);
    std::printf("[ASL/Input] Mobile Touch layout announced (revision=%u)\n", revision);
}

void handle_request(std::span<const uint8_t> bytes, const Send& send) {
    auto* request = cget_touch_config_data_msg__unpack(nullptr, bytes.size(), bytes.data());
    if (!request) return;
    const bool matches = request->has_appid && request->appid == app_id;
    cget_touch_config_data_msg__free_unpacked(request, nullptr);
    if (!matches) return;

    AslTouch__Control controls[std::size(bindings)];
    AslTouch__Control* pointers[std::size(bindings)];
    for (size_t i = 0; i < std::size(bindings); ++i) {
        const auto& binding = bindings[i];
        auto& control = controls[i];
        control = ASL_TOUCH__CONTROL__INIT;
        control.name = const_cast<char*>(binding.label);
        PROTOBUF_C_SET_VALUE(control, input_source, binding.source);
        PROTOBUF_C_SET_VALUE(control, input_mode, binding.mode);
        PROTOBUF_C_SET_VALUE(control, input_element, binding.element);
        pointers[i] = &control;
    }
    char name[] = "AnySteamLink Gamepad";
    AslTouch__ActionSet actions = ASL_TOUCH__ACTION_SET__INIT;
    PROTOBUF_C_SET_VALUE(actions, id, action_set);
    PROTOBUF_C_SET_VALUE(actions, parent_id, -1);
    actions.name = name;
    actions.n_controls = std::size(pointers);
    actions.controls = pointers;
    AslTouch__Config config = ASL_TOUCH__CONFIG__INIT;
    AslTouch__ActionSet* ptr = &actions;
    config.name = name;
    config.n_actionsets = 1;
    config.actionsets = &ptr;
    auto data = pack(config.base);

    AslTouch__Layouts layouts = ASL_TOUCH__LAYOUTS__INIT;
    PROTOBUF_C_SET_VALUE(layouts, input_mode, 2); // Controller
    PROTOBUF_C_SET_VALUE(layouts, mouse_mode, 2); // Absolute cursor
    auto layout = pack(layouts.base);

    CSetTouchConfigDataMsg response = CSET_TOUCH_CONFIG_DATA_MSG__INIT;
    PROTOBUF_C_SET_VALUE(response, appid, app_id);
    PROTOBUF_C_SET_VALUE(response, revision, revision);
    PROTOBUF_C_SET_VALUE(response, creator, 0);
    response.has_data = response.has_layout = true;
    response.data = {data.size(), data.data()};
    response.layout = {layout.size(), layout.data()};
    send(k_EStreamControlSetTouchConfigData, response.base);
    std::printf("[ASL/Input] Mobile Touch layout sent\n");
}
} // namespace asl::mobile_touch
