#include "ns2_pro2_report.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>

#define CHECK(expr)                                                                        \
  do {                                                                                     \
    if (!(expr)) {                                                                         \
      std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__ << ": " #expr << '\n'; \
      std::exit(1);                                                                        \
    }                                                                                      \
  } while (false)

int main() {
  // 1. Neutral report
  {
    const auto report = switch2con::build_ns2_pro2_report(switch2con::idle_input(), 0x2A);
    CHECK(report.size() == 63);
    CHECK(report[0] == 0x2A);
    CHECK(report[1] == 0x20);
    CHECK(report[2] == 0x00);
    CHECK(report[3] == 0x00);
    CHECK(report[4] == 0x00);
    // Neutral sticks: round((0 + 100) * 4095 / 200) = 2048 = 0x800
    CHECK(report[5] == 0x00);
    CHECK(report[6] == 0x08);
    CHECK(report[7] == 0x80);
    CHECK(report[8] == 0x00);
    CHECK(report[9] == 0x08);
    CHECK(report[10] == 0x80);
    CHECK(report[11] == 0x38);
    CHECK(report[14] == 0x28);
  }

  // 2. Buttons and stick extremes
  {
    switch2con::ControllerInput input;
    input.set(S2C_BTN_A, true);
    input.set(S2C_BTN_ZR, true);
    input.set(S2C_BTN_DPAD_UP, true);
    input.set(S2C_BTN_HOME, true);
    input.lx = -100;  // 0x000
    input.ly = 100;   // 0xFFF
    input.rx = 100;   // 0xFFF
    input.ry = -100;  // 0x000

    const auto report = switch2con::build_ns2_pro2_report(input, 0xFF);
    CHECK(report[0] == 0xFF);
    CHECK(report[2] == (0x02 | 0x20));  // A + ZR
    CHECK(report[3] == 0x08);           // DPAD_UP
    CHECK(report[4] == 0x01);           // HOME
    // Left stick: x=0x000, y=0xFFF
    CHECK(report[5] == 0x00);
    CHECK(report[6] == 0xF0);
    CHECK(report[7] == 0xFF);
    // Right stick: x=0xFFF, y=0x000
    CHECK(report[8] == 0xFF);
    CHECK(report[9] == 0x0F);
    CHECK(report[10] == 0x00);
  }

  // 3. Binary WebSocket frame decoding
  {
    std::uint8_t frame[16] = {};
    frame[0] = 0x01;
    frame[1] = 0x02;  // S2C_BTN_A
    frame[5] = 0x64;  // lx = 100
    frame[13] = 200;  // lease_ms = 200
    frame[15] = 0x01; // ack = true
    switch2con::BinaryInputFrame decoded;
    std::string err;
    CHECK(switch2con::decode_binary_input_frame(frame, sizeof(frame), decoded, err));
    CHECK(decoded.input.has(S2C_BTN_A));
    CHECK(decoded.input.lx == 100);
    CHECK(decoded.lease_ms == 200);
    CHECK(decoded.request_ack);
  }

  // 4. Switch 2 extra buttons (GR, GL, C) and aliases
  {
    switch2con::ControllerInput input;
    input.set(S2C_BTN_GR, true);
    input.set(S2C_BTN_GL, true);
    input.set(S2C_BTN_C, true);
    const auto report = switch2con::build_ns2_pro2_report(input, 0x01);
    CHECK(report[4] == (0x04 | 0x08 | 0x10));

    CHECK(switch2con::parse_button_name("GR") == S2C_BTN_GR);
    CHECK(switch2con::parse_button_name("grip-right") == S2C_BTN_GR);
    CHECK(switch2con::parse_button_name("GL") == S2C_BTN_GL);
    CHECK(switch2con::parse_button_name("left_grip") == S2C_BTN_GL);
    CHECK(switch2con::parse_button_name("C") == S2C_BTN_C);
    CHECK(switch2con::parse_button_name("chat") == S2C_BTN_C);
  }

  // 5. Power/battery encoding & feature flag toggling
  {
    CHECK(switch2con::battery_percent_to_level(0) == 0);
    CHECK(switch2con::battery_percent_to_level(100) == 9);
    CHECK(switch2con::encode_power_byte(8, false, false) == 0x20);
    CHECK(switch2con::encode_power_byte(15, true, true) == ((9u << 2) | 0x03u));

    switch2con::Ns2Pro2ReportOptions opts;
    opts.battery_level = 9;
    opts.charging = true;
    opts.external_power = true;
    opts.enabled_features = switch2con::kFeatureButtons | switch2con::kFeatureSticks;
    const auto report = switch2con::build_ns2_pro2_report(switch2con::idle_input(), 0x07, opts);
    CHECK(report[1] == ((9u << 2) | 0x03u));
    CHECK(report[11] == 0x30);
    CHECK(report[14] == 0x00);
  }

  // 6. Live 30-byte IMU motion encoding & chart switching
  {
    switch2con::ControllerInput input;
    input.imu.enabled = true;
    input.imu.qw = 1.0f;
    input.imu.qx = 0.0f;
    input.imu.qy = 0.0f;
    input.imu.qz = 0.0f;
    input.imu.accel_x = 0.0f;
    input.imu.accel_y = 0.0f;
    input.imu.accel_z = 1.0f;
    input.imu.tick800 = 0x123;
    input.imu.elapsed_ticks = 5;

    std::uint8_t chart = 1;  // force chart switch to w (index 0)
    switch2con::Ns2Pro2ReportOptions opts;
    opts.imu_omitted_chart = &chart;
    const auto report = switch2con::build_ns2_pro2_report(input, 0x09, opts);
    CHECK(report[14] == 0x1E);
    CHECK(chart == 0);
    CHECK(report[15] == 0x23);
    CHECK(report[16] == 0x51);  // (5 << 4) | 0x01
    CHECK(report[17] == 0x00);
    CHECK(report[18] == 0x0C);
    CHECK(report[43] == 0x00);
    CHECK(report[44] == 0x02);
    // Az = 1g -> Q16.16 > 0 at bytes 15 + 24..27
    CHECK((report[39] | report[40] | report[41] | report[42]) != 0);
    // Remaining trailing bytes 45..62 stay zero
    for (std::size_t i = 45; i < report.size(); ++i) {
      CHECK(report[i] == 0x00);
    }
  }

  // 6b. Huge acceleration clamps cleanly to +INT32_MAX without float wraparound
  {
    switch2con::ControllerInput input;
    input.imu.enabled = true;
    input.imu.accel_z = 1e6f;
    const auto report = switch2con::build_ns2_pro2_report(input, 0x0A);
    const std::int32_t az = static_cast<std::int32_t>(
        static_cast<std::uint32_t>(report[39])
        | (static_cast<std::uint32_t>(report[40]) << 8)
        | (static_cast<std::uint32_t>(report[41]) << 16)
        | (static_cast<std::uint32_t>(report[42]) << 24));
    CHECK(az == 2147483647);
  }

  // 7. JSON parsing & serialization for C/GL/GR and IMU
  {
    const auto parsed = switch2con::controller_input_from_json(nlohmann::json{
        {"buttons", {{"C", true}, {"GL", true}, {"GR", true}}},
        {"imu", {
            {"quaternion", {{"w", 0.70710678f}, {"x", 0.70710678f}, {"y", 0.0f}, {"z", 0.0f}}},
            {"accel", {{"x", 0.0f}, {"y", -1.0f}, {"z", 0.0f}}},
            {"tick800", 42},
            {"elapsedTicks", 4},
        }},
    });
    CHECK(parsed.has(S2C_BTN_C));
    CHECK(parsed.has(S2C_BTN_GL));
    CHECK(parsed.has(S2C_BTN_GR));
    CHECK(parsed.imu.enabled);
    CHECK(parsed.imu.tick800 == 42);
    CHECK(parsed.imu.elapsed_ticks == 4);
    CHECK(!switch2con::is_neutral(parsed));

    const auto dumped = switch2con::controller_input_to_json(parsed);
    CHECK(dumped["buttons"]["C"] == true);
    CHECK(dumped["buttons"]["GL"] == true);
    CHECK(dumped["buttons"]["GR"] == true);
    CHECK(dumped["neutral"] == false);
    CHECK(dumped.contains("imu"));
    CHECK(dumped["imu"]["tick800"] == 42);
  }

  return 0;
}
