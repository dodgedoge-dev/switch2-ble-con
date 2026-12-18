#pragma once

#include "controller_input.h"
#include "ns2_pro2_codec.h"

#include <array>
#include <cstdint>

namespace switch2con {

using Ns2Pro2Report = std::array<std::uint8_t, 63>;

struct Ns2Pro2ReportOptions {
  std::uint8_t battery_level = 8;
  bool charging = false;
  bool external_power = false;
  std::uint8_t enabled_features = kDefaultFeatureMask;
  std::uint8_t* imu_omitted_chart = nullptr;
};

std::uint8_t battery_percent_to_level(std::uint8_t percent) noexcept;
std::uint8_t encode_power_byte(std::uint8_t battery_level, bool charging, bool external_power) noexcept;

void encode_ns2_motion30(std::uint8_t out[30], const ImuInput& imu, std::uint8_t& omitted_chart) noexcept;

/**
 * @brief Packs controller state into a 63-byte Nintendo Switch 2 Pro Controller BLE input report.
 */
Ns2Pro2Report build_ns2_pro2_report(
    const ControllerInput& input,
    std::uint8_t counter,
    const Ns2Pro2ReportOptions& options);

Ns2Pro2Report build_ns2_pro2_report(const ControllerInput& input, std::uint8_t counter);

}  // namespace switch2con
