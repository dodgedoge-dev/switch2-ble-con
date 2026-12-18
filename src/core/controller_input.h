#pragma once

#include "switch2con.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace switch2con {

struct ImuInput {
  bool enabled = false;
  float qw = 1.0f;
  float qx = 0.0f;
  float qy = 0.0f;
  float qz = 0.0f;
  float accel_x = 0.0f;
  float accel_y = 0.0f;
  float accel_z = 1.0f;
  std::uint16_t tick800 = 0;
  std::uint8_t elapsed_ticks = 4;
};

/**
 * @brief Normalized Nintendo Switch 2 Pro Controller state.
 * Sticks use the range [-100, 100].
 */
struct ControllerInput {
  std::uint32_t buttons = 0;
  std::int16_t lx = 0;
  std::int16_t ly = 0;
  std::int16_t rx = 0;
  std::int16_t ry = 0;
  ImuInput imu{};

  bool has(s2c_button_mask mask) const noexcept {
    return (buttons & static_cast<std::uint32_t>(mask)) != 0;
  }

  void set(s2c_button_mask mask, bool pressed = true) noexcept {
    if (pressed) {
      buttons |= static_cast<std::uint32_t>(mask);
    } else {
      buttons &= ~static_cast<std::uint32_t>(mask);
    }
  }
};

struct BinaryInputFrame {
  ControllerInput input;
  std::optional<int> lease_ms;
  bool request_ack = false;
  std::uint32_t seq = 0;
};

int clamp_axis(int value) noexcept;
ControllerInput idle_input() noexcept;
bool is_neutral(const ControllerInput& input) noexcept;

ControllerInput controller_input_from_c(const s2c_input& c_input) noexcept;
ControllerInput controller_input_from_c_ex(const s2c_input& c_input, const s2c_imu* c_imu) noexcept;
s2c_input controller_input_to_c(const ControllerInput& input, int lease_ms = 0) noexcept;

/**
 * @brief Parses JSON input matching /api/v1/input schema.
 * Throws std::invalid_argument on malformed types.
 */
ControllerInput controller_input_from_json(const nlohmann::json& json);
nlohmann::json controller_input_to_json(const ControllerInput& input);

std::vector<std::string> active_button_names(const ControllerInput& input);
std::optional<s2c_button_mask> parse_button_name(const std::string& name);

/**
 * @brief Decodes the 16-byte binary WebSocket input frame format.
 * Layout: [0x01][uint32 buttons LE][int16 lx LE][int16 ly LE][int16 rx LE][int16 ry LE][uint16 lease_ms LE][uint8 flags]
 */
bool decode_binary_input_frame(const std::uint8_t* data, std::size_t size, BinaryInputFrame& out, std::string& error);

}  // namespace switch2con
