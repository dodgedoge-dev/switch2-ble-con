#include "ns2_pro2_report.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace switch2con {
namespace {

constexpr std::size_t kMotionPdu30Length = 30u;
constexpr std::uint32_t kMotionOrientationMask = 0x03FFFFFFu;
constexpr float kInvSqrt2 = 0.70710678118654752440f;
constexpr float kComponentEpsilon = 0.00001f;
constexpr double kAccelCountsPerG = 4096.0;
constexpr double kAccelQ16PerCount = 68963.0;

std::uint16_t axis_to_12bit(int value) {
  return static_cast<std::uint16_t>(std::lround((clamp_axis(value) + 100) * 4095.0 / 200.0));
}

void pack_stick(Ns2Pro2Report& report, std::size_t offset, int x, int y) {
  const std::uint16_t packed_x = axis_to_12bit(x);
  const std::uint16_t packed_y = axis_to_12bit(y);
  report[offset] = static_cast<std::uint8_t>(packed_x & 0xFF);
  report[offset + 1] = static_cast<std::uint8_t>(((packed_y & 0x0F) << 4) | ((packed_x >> 8) & 0x0F));
  report[offset + 2] = static_cast<std::uint8_t>((packed_y >> 4) & 0xFF);
}

// The 30-byte live IMU motion carrier encoder below is derived from
// notsosaelin/PicoSwitch2 (https://github.com/notsosaelin/PicoSwitch2):
//   - firmware/src/motion/ns2_ds5_motion.c
//   - firmware/src/motion/ns2_motion_pdu.c
// Licensed under the Apache License, Version 2.0 (see THIRD_PARTY_NOTICES.md).
// Modified and adapted to C++20 for switch2-ble-con to accept normalized
// ImuInput quaternions, g-unit acceleration converted with 4096.0 * 68963.0
// and clamped to int32_t, and explicit tick800 / elapsed_ticks fields.

void write_le32(std::uint8_t* out, std::int32_t value) noexcept {
  const std::uint32_t u = static_cast<std::uint32_t>(value);
  out[0] = static_cast<std::uint8_t>(u);
  out[1] = static_cast<std::uint8_t>(u >> 8);
  out[2] = static_cast<std::uint8_t>(u >> 16);
  out[3] = static_cast<std::uint8_t>(u >> 24);
}

std::uint32_t encode_switch2_g0(float value) noexcept {
  const float scaled = (value * kInvSqrt2 + 0.5f) * 67108864.0f;
  if (scaled <= 0.0f) return 0;
  if (scaled >= 67108863.0f) return 0x03FFFFFFu;
  return static_cast<std::uint32_t>(scaled + 0.5f);
}

std::uint32_t encode_switch2_g1(float value) noexcept {
  const float scaled = (value * kInvSqrt2 + 0.5f) * 33554432.0f;
  if (scaled <= 0.0f) return 0;
  if (scaled >= 33554431.0f) return 0x01FFFFFFu;
  return static_cast<std::uint32_t>(scaled + 0.5f);
}

std::uint32_t encode_switch2_g2(float value) noexcept {
  const float scaled = (value * kInvSqrt2 + 0.5f) * 16777216.0f;
  if (scaled <= 0.0f) return 0;
  if (scaled >= 16777215.0f) return 0x00FFFFFFu;
  return static_cast<std::uint32_t>(scaled + 0.5f);
}

bool pack_switch2_smallest_three(
    float qw,
    float qx,
    float qy,
    float qz,
    std::uint8_t& omitted_chart,
    std::uint32_t orientation[3]) noexcept {
  float wire[4] = {qw, qx, qy, qz};
  const float norm_sq =
      wire[0] * wire[0] + wire[1] * wire[1] + wire[2] * wire[2] + wire[3] * wire[3];
  if (!std::isfinite(norm_sq) || norm_sq <= 1e-12f) {
    wire[0] = 1.0f;
    wire[1] = 0.0f;
    wire[2] = 0.0f;
    wire[3] = 0.0f;
  } else {
    const float inv_norm = 1.0f / std::sqrt(norm_sq);
    for (float& component : wire) {
      component *= inv_norm;
    }
  }

  unsigned omitted = omitted_chart & 3u;
  bool boundary_reached = false;
  for (unsigned i = 0; i < 4; ++i) {
    if (i != omitted && std::fabs(wire[i]) > kInvSqrt2) {
      boundary_reached = true;
      break;
    }
  }
  if (boundary_reached) {
    omitted = 0;
    for (unsigned i = 1; i < 4; ++i) {
      if (std::fabs(wire[i]) > std::fabs(wire[omitted])) {
        omitted = i;
      }
    }
    omitted_chart = static_cast<std::uint8_t>(omitted);
  }

  const float sign = wire[omitted] < 0.0f ? -1.0f : 1.0f;
  const float c0 = wire[(omitted + 1u) & 3u] * sign;
  const float c1 = wire[(omitted + 2u) & 3u] * sign;
  const float c2 = wire[(omitted + 3u) & 3u] * sign;

  if (!std::isfinite(c0) || !std::isfinite(c1) || !std::isfinite(c2) ||
      c0 < -kInvSqrt2 - kComponentEpsilon || c0 > kInvSqrt2 + kComponentEpsilon ||
      c1 < -kInvSqrt2 - kComponentEpsilon || c1 > kInvSqrt2 + kComponentEpsilon ||
      c2 < -kInvSqrt2 - kComponentEpsilon || c2 > kInvSqrt2 + kComponentEpsilon) {
    return false;
  }

  orientation[0] = encode_switch2_g0(c0);
  orientation[1] = encode_switch2_g1(c1);
  orientation[2] = (static_cast<std::uint32_t>(omitted) << 24) | encode_switch2_g2(c2);
  return true;
}

void set_motion_pdu30_orientation(
    std::uint8_t pdu[kMotionPdu30Length],
    const std::uint32_t values[3]) noexcept {
  const std::uint32_t g0 = values[0] & kMotionOrientationMask;
  const std::uint32_t g1 = values[1] & kMotionOrientationMask;
  const std::uint32_t g2 = values[2] & kMotionOrientationMask;

  pdu[5] = static_cast<std::uint8_t>(g0);
  pdu[6] = static_cast<std::uint8_t>(g0 >> 8);
  pdu[7] = static_cast<std::uint8_t>(g0 >> 16);
  pdu[8] = static_cast<std::uint8_t>((pdu[8] & 0xFCu) | ((g0 >> 24) & 0x03u));

  pdu[9] = static_cast<std::uint8_t>(g1);
  pdu[10] = static_cast<std::uint8_t>(g1 >> 8);
  pdu[11] = static_cast<std::uint8_t>(g1 >> 16);
  pdu[12] = static_cast<std::uint8_t>((pdu[12] & 0xFCu) | ((g1 >> 24) & 0x03u));

  pdu[13] = static_cast<std::uint8_t>(g2);
  pdu[14] = static_cast<std::uint8_t>(g2 >> 8);
  pdu[15] = static_cast<std::uint8_t>(g2 >> 16);
  pdu[4] = static_cast<std::uint8_t>((pdu[4] & 0xFCu) | ((g2 >> 24) & 0x03u));
}

}  // namespace

std::uint8_t battery_percent_to_level(std::uint8_t percent) noexcept {
  const std::uint8_t pct = percent > 100 ? 100 : percent;
  return static_cast<std::uint8_t>((static_cast<std::uint16_t>(pct) * 9 + 50) / 100);
}

std::uint8_t encode_power_byte(std::uint8_t battery_level, bool charging, bool external_power) noexcept {
  const std::uint8_t level = battery_level > 9 ? 9 : battery_level;
  return static_cast<std::uint8_t>((level << 2) | (charging ? 0x02 : 0x00) | (external_power ? 0x01 : 0x00));
}

void encode_ns2_motion30(std::uint8_t out[30], const ImuInput& imu, std::uint8_t& omitted_chart) noexcept {
  std::memset(out, 0, kMotionPdu30Length);

  const std::uint16_t timing = static_cast<std::uint16_t>(
      (imu.tick800 & 0x0FFFu) | ((static_cast<std::uint16_t>(imu.elapsed_ticks) & 0x0Fu) << 12));
  out[0] = static_cast<std::uint8_t>(timing & 0xFF);
  out[1] = static_cast<std::uint8_t>(timing >> 8);
  out[2] = 0x00;
  out[3] = 0x0C;

  std::uint32_t orientation[3]{};
  if (pack_switch2_smallest_three(imu.qw, imu.qx, imu.qy, imu.qz, omitted_chart, orientation)) {
    set_motion_pdu30_orientation(out, orientation);
  }

  const float accel[3] = {imu.accel_x, imu.accel_y, imu.accel_z};
  for (unsigned axis = 0; axis < 3; ++axis) {
    double scaled = static_cast<double>(accel[axis]) * kAccelCountsPerG * kAccelQ16PerCount;
    if (!std::isfinite(scaled)) scaled = 0.0;
    scaled = std::clamp(scaled, -2147483648.0, 2147483647.0);
    const std::int32_t iv = static_cast<std::int32_t>(std::llround(scaled));
    write_le32(&out[16 + axis * 4], iv);
  }

  out[28] = 0x00;
  out[29] = 0x02;
}

Ns2Pro2Report build_ns2_pro2_report(
    const ControllerInput& input,
    std::uint8_t counter,
    const Ns2Pro2ReportOptions& options) {
  Ns2Pro2Report report{};
  report[0] = counter;
  report[1] = encode_power_byte(options.battery_level, options.charging, options.external_power);

  if (input.has(S2C_BTN_B)) report[2] |= 0x01;
  if (input.has(S2C_BTN_A)) report[2] |= 0x02;
  if (input.has(S2C_BTN_Y)) report[2] |= 0x04;
  if (input.has(S2C_BTN_X)) report[2] |= 0x08;
  if (input.has(S2C_BTN_R)) report[2] |= 0x10;
  if (input.has(S2C_BTN_ZR)) report[2] |= 0x20;
  if (input.has(S2C_BTN_PLUS)) report[2] |= 0x40;
  if (input.has(S2C_BTN_R_STICK_PRESS)) report[2] |= 0x80;

  if (input.has(S2C_BTN_DPAD_DOWN)) report[3] |= 0x01;
  if (input.has(S2C_BTN_DPAD_RIGHT)) report[3] |= 0x02;
  if (input.has(S2C_BTN_DPAD_LEFT)) report[3] |= 0x04;
  if (input.has(S2C_BTN_DPAD_UP)) report[3] |= 0x08;
  if (input.has(S2C_BTN_L)) report[3] |= 0x10;
  if (input.has(S2C_BTN_ZL)) report[3] |= 0x20;
  if (input.has(S2C_BTN_MINUS)) report[3] |= 0x40;
  if (input.has(S2C_BTN_L_STICK_PRESS)) report[3] |= 0x80;

  if (input.has(S2C_BTN_HOME)) report[4] |= 0x01;
  if (input.has(S2C_BTN_CAPTURE)) report[4] |= 0x02;
  if (input.has(S2C_BTN_GR)) report[4] |= 0x04;
  if (input.has(S2C_BTN_GL)) report[4] |= 0x08;
  if (input.has(S2C_BTN_C)) report[4] |= 0x10;

  pack_stick(report, 5, input.lx, input.ly);
  pack_stick(report, 8, input.rx, input.ry);

  report[11] = (options.enabled_features & kFeatureRumble) ? 0x38 : 0x30;
  if ((options.enabled_features & kFeatureImu) != 0) {
    if (input.imu.enabled) {
      report[14] = 0x1E;
      std::uint8_t local_chart = 0;
      std::uint8_t& chart_ref = options.imu_omitted_chart ? *options.imu_omitted_chart : local_chart;
      encode_ns2_motion30(&report[15], input.imu, chart_ref);
    } else {
      report[14] = 0x28;
    }
  } else {
    report[14] = 0x00;
  }
  return report;
}

Ns2Pro2Report build_ns2_pro2_report(const ControllerInput& input, std::uint8_t counter) {
  return build_ns2_pro2_report(input, counter, Ns2Pro2ReportOptions{});
}

}  // namespace switch2con
