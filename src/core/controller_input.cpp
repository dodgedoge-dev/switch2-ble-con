#include "controller_input.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <stdexcept>

namespace switch2con {
namespace {

struct ButtonMapping {
  const char* canonical;
  s2c_button_mask mask;
};

constexpr std::array<ButtonMapping, 21> kButtonMappings{{
    {"A", S2C_BTN_A},
    {"B", S2C_BTN_B},
    {"X", S2C_BTN_X},
    {"Y", S2C_BTN_Y},
    {"L", S2C_BTN_L},
    {"R", S2C_BTN_R},
    {"ZL", S2C_BTN_ZL},
    {"ZR", S2C_BTN_ZR},
    {"PLUS", S2C_BTN_PLUS},
    {"MINUS", S2C_BTN_MINUS},
    {"HOME", S2C_BTN_HOME},
    {"CAPTURE", S2C_BTN_CAPTURE},
    {"GR", S2C_BTN_GR},
    {"GL", S2C_BTN_GL},
    {"C", S2C_BTN_C},
    {"L_STICK_PRESS", S2C_BTN_L_STICK_PRESS},
    {"R_STICK_PRESS", S2C_BTN_R_STICK_PRESS},
    {"DPAD_UP", S2C_BTN_DPAD_UP},
    {"DPAD_DOWN", S2C_BTN_DPAD_DOWN},
    {"DPAD_LEFT", S2C_BTN_DPAD_LEFT},
    {"DPAD_RIGHT", S2C_BTN_DPAD_RIGHT},
}};

std::string to_upper_ascii(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (unsigned char ch : text) {
    if (ch == '-' || ch == ' ') {
      out.push_back('_');
    } else {
      out.push_back(static_cast<char>(std::toupper(ch)));
    }
  }
  return out;
}

std::int16_t read_axis(const nlohmann::json& stick, const char* key) {
  auto it = stick.find(key);
  if (it == stick.end() || it->is_null()) {
    return 0;
  }
  if (!it->is_number()) {
    throw std::invalid_argument(std::string("stick axis '") + key + "' must be a number.");
  }
  const double raw = it->get<double>();
  if (!std::isfinite(raw)) {
    throw std::invalid_argument(std::string("stick axis '") + key + "' must be finite.");
  }
  const double clamped = std::max(-100.0, std::min(100.0, raw));
  return static_cast<std::int16_t>(std::lround(clamped));
}

void parse_stick_object(const nlohmann::json& root, const char* key, std::int16_t& out_x, std::int16_t& out_y) {
  auto it = root.find(key);
  if (it == root.end() || it->is_null()) {
    return;
  }
  if (!it->is_object()) {
    throw std::invalid_argument(std::string("'") + key + "' must be an object.");
  }
  out_x = read_axis(*it, "x");
  out_y = read_axis(*it, "y");
}

float read_float_field(const nlohmann::json& obj, const char* key, float fallback) {
  auto it = obj.find(key);
  if (it == obj.end() || it->is_null()) {
    return fallback;
  }
  if (!it->is_number()) {
    throw std::invalid_argument(std::string("imu field '") + key + "' must be a number.");
  }
  const float val = it->get<float>();
  if (!std::isfinite(val)) {
    throw std::invalid_argument(std::string("imu field '") + key + "' must be finite.");
  }
  return val;
}

void parse_imu_object(const nlohmann::json& root, ImuInput& imu) {
  auto it = root.find("imu");
  if (it == root.end() || it->is_null()) {
    return;
  }
  if (!it->is_object()) {
    throw std::invalid_argument("'imu' must be an object.");
  }
  const auto& obj = *it;
  imu.enabled = true;

  if (auto q_it = obj.find("quaternion"); q_it != obj.end() && !q_it->is_null()) {
    if (!q_it->is_object()) {
      throw std::invalid_argument("'imu.quaternion' must be an object.");
    }
    imu.qw = read_float_field(*q_it, "w", 1.0f);
    imu.qx = read_float_field(*q_it, "x", 0.0f);
    imu.qy = read_float_field(*q_it, "y", 0.0f);
    imu.qz = read_float_field(*q_it, "z", 0.0f);
  }

  if (auto a_it = obj.find("accel"); a_it != obj.end() && !a_it->is_null()) {
    if (!a_it->is_object()) {
      throw std::invalid_argument("'imu.accel' must be an object.");
    }
    imu.accel_x = read_float_field(*a_it, "x", 0.0f);
    imu.accel_y = read_float_field(*a_it, "y", 0.0f);
    imu.accel_z = read_float_field(*a_it, "z", 1.0f);
  }

  if (auto tick_it = obj.find("tick800"); tick_it != obj.end() && !tick_it->is_null()) {
    if (!tick_it->is_number_integer()) {
      throw std::invalid_argument("'imu.tick800' must be an integer.");
    }
    const int tick_val = tick_it->get<int>();
    if (tick_val < 0 || tick_val > 4095) {
      throw std::invalid_argument("'imu.tick800' must be in [0, 4095].");
    }
    imu.tick800 = static_cast<std::uint16_t>(tick_val);
  }

  if (auto elapsed_it = obj.find("elapsedTicks"); elapsed_it != obj.end() && !elapsed_it->is_null()) {
    if (!elapsed_it->is_number_integer()) {
      throw std::invalid_argument("'imu.elapsedTicks' must be an integer.");
    }
    const int elapsed_val = elapsed_it->get<int>();
    if (elapsed_val < 0 || elapsed_val > 15) {
      throw std::invalid_argument("'imu.elapsedTicks' must be in [0, 15].");
    }
    imu.elapsed_ticks = static_cast<std::uint8_t>(elapsed_val);
  }
}

std::uint16_t read_u16_le(const std::uint8_t* p) {
  return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t read_u32_le(const std::uint8_t* p) {
  return static_cast<std::uint32_t>(p[0])
      | (static_cast<std::uint32_t>(p[1]) << 8)
      | (static_cast<std::uint32_t>(p[2]) << 16)
      | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::int16_t read_i16_le(const std::uint8_t* p) {
  return static_cast<std::int16_t>(read_u16_le(p));
}

}  // namespace

int clamp_axis(int value) noexcept {
  return std::max(-100, std::min(100, value));
}

ControllerInput idle_input() noexcept {
  return ControllerInput{};
}

bool is_neutral(const ControllerInput& input) noexcept {
  return input.buttons == 0 && input.lx == 0 && input.ly == 0 && input.rx == 0 && input.ry == 0
      && !input.imu.enabled;
}

ControllerInput controller_input_from_c(const s2c_input& c_input) noexcept {
  ControllerInput out;
  out.buttons = c_input.buttons;
  out.lx = static_cast<std::int16_t>(clamp_axis(c_input.lx));
  out.ly = static_cast<std::int16_t>(clamp_axis(c_input.ly));
  out.rx = static_cast<std::int16_t>(clamp_axis(c_input.rx));
  out.ry = static_cast<std::int16_t>(clamp_axis(c_input.ry));
  return out;
}

ControllerInput controller_input_from_c_ex(const s2c_input& c_input, const s2c_imu* c_imu) noexcept {
  ControllerInput out = controller_input_from_c(c_input);
  if (c_imu && c_imu->enabled != 0) {
    out.imu.enabled = true;
    out.imu.qw = std::isfinite(c_imu->qw) ? c_imu->qw : 1.0f;
    out.imu.qx = std::isfinite(c_imu->qx) ? c_imu->qx : 0.0f;
    out.imu.qy = std::isfinite(c_imu->qy) ? c_imu->qy : 0.0f;
    out.imu.qz = std::isfinite(c_imu->qz) ? c_imu->qz : 0.0f;
    out.imu.accel_x = std::isfinite(c_imu->accel_x) ? c_imu->accel_x : 0.0f;
    out.imu.accel_y = std::isfinite(c_imu->accel_y) ? c_imu->accel_y : 0.0f;
    out.imu.accel_z = std::isfinite(c_imu->accel_z) ? c_imu->accel_z : 1.0f;
    out.imu.tick800 = static_cast<std::uint16_t>(c_imu->tick800 & 0x0FFFu);
    out.imu.elapsed_ticks = static_cast<std::uint8_t>(c_imu->elapsed_ticks & 0x0Fu);
  }
  return out;
}

s2c_input controller_input_to_c(const ControllerInput& input, int lease_ms) noexcept {
  s2c_input out{};
  out.buttons = input.buttons;
  out.lx = input.lx;
  out.ly = input.ly;
  out.rx = input.rx;
  out.ry = input.ry;
  out.lease_ms = lease_ms;
  return out;
}

std::optional<s2c_button_mask> parse_button_name(const std::string& name) {
  const std::string upper = to_upper_ascii(name);
  for (const auto& entry : kButtonMappings) {
    if (upper == entry.canonical) {
      return entry.mask;
    }
  }
  if (upper == "UP") return S2C_BTN_DPAD_UP;
  if (upper == "DOWN") return S2C_BTN_DPAD_DOWN;
  if (upper == "LEFT") return S2C_BTN_DPAD_LEFT;
  if (upper == "RIGHT") return S2C_BTN_DPAD_RIGHT;
  if (upper == "LSTICK" || upper == "L3" || upper == "LS") return S2C_BTN_L_STICK_PRESS;
  if (upper == "RSTICK" || upper == "R3" || upper == "RS") return S2C_BTN_R_STICK_PRESS;
  if (upper == "START") return S2C_BTN_PLUS;
  if (upper == "SELECT") return S2C_BTN_MINUS;
  if (upper == "CHAT") return S2C_BTN_C;
  if (upper == "GRIP_LEFT" || upper == "LEFT_GRIP") return S2C_BTN_GL;
  if (upper == "GRIP_RIGHT" || upper == "RIGHT_GRIP") return S2C_BTN_GR;
  return std::nullopt;
}

ControllerInput controller_input_from_json(const nlohmann::json& json) {
  if (!json.is_object()) {
    throw std::invalid_argument("Input payload must be a JSON object.");
  }

  ControllerInput input;
  if (auto it = json.find("buttons"); it != json.end() && !it->is_null()) {
    if (!it->is_object()) {
      throw std::invalid_argument("'buttons' must be a JSON object.");
    }
    for (const auto& [key, val] : it->items()) {
      if (!val.is_boolean()) {
        throw std::invalid_argument("Button '" + key + "' value must be a boolean.");
      }
      const auto mask = parse_button_name(key);
      if (!mask.has_value()) {
        throw std::invalid_argument("Unknown button name: " + key);
      }
      if (val.get<bool>()) {
        input.set(*mask, true);
      }
    }
  }

  parse_stick_object(json, "leftStick", input.lx, input.ly);
  parse_stick_object(json, "rightStick", input.rx, input.ry);
  parse_imu_object(json, input.imu);
  return input;
}

nlohmann::json controller_input_to_json(const ControllerInput& input) {
  nlohmann::json buttons = nlohmann::json::object();
  for (const auto& entry : kButtonMappings) {
    buttons[entry.canonical] = input.has(entry.mask);
  }
  nlohmann::json out{
      {"buttons", std::move(buttons)},
      {"leftStick", {{"x", input.lx}, {"y", input.ly}}},
      {"rightStick", {{"x", input.rx}, {"y", input.ry}}},
      {"neutral", is_neutral(input)},
  };
  if (input.imu.enabled) {
    out["imu"] = {
        {"quaternion", {
            {"w", input.imu.qw},
            {"x", input.imu.qx},
            {"y", input.imu.qy},
            {"z", input.imu.qz},
        }},
        {"accel", {
            {"x", input.imu.accel_x},
            {"y", input.imu.accel_y},
            {"z", input.imu.accel_z},
        }},
        {"tick800", input.imu.tick800},
        {"elapsedTicks", input.imu.elapsed_ticks},
    };
  }
  return out;
}

std::vector<std::string> active_button_names(const ControllerInput& input) {
  std::vector<std::string> names;
  for (const auto& entry : kButtonMappings) {
    if (input.has(entry.mask)) {
      names.emplace_back(entry.canonical);
    }
  }
  return names;
}

bool decode_binary_input_frame(const std::uint8_t* data, std::size_t size, BinaryInputFrame& out, std::string& error) {
  if (!data || size != 16) {
    error = "Binary input frame must be exactly 16 bytes.";
    return false;
  }
  if (data[0] != 0x01) {
    error = "Unsupported binary input frame version.";
    return false;
  }
  out.input.buttons = read_u32_le(data + 1);
  out.input.lx = static_cast<std::int16_t>(clamp_axis(read_i16_le(data + 5)));
  out.input.ly = static_cast<std::int16_t>(clamp_axis(read_i16_le(data + 7)));
  out.input.rx = static_cast<std::int16_t>(clamp_axis(read_i16_le(data + 9)));
  out.input.ry = static_cast<std::int16_t>(clamp_axis(read_i16_le(data + 11)));
  const std::uint16_t raw_lease = read_u16_le(data + 13);
  if (raw_lease == 0) {
    out.lease_ms = std::nullopt;
  } else if (raw_lease < 50 || raw_lease > 600) {
    error = "leaseMs must be an integer from 50 through 600.";
    return false;
  } else {
    out.lease_ms = static_cast<int>(raw_lease);
  }
  out.request_ack = (data[15] & 0x01) != 0;
  out.seq = 0;
  return true;
}

}  // namespace switch2con
