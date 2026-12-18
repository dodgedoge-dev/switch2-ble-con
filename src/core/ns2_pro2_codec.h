#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace switch2con {

inline constexpr std::uint8_t kFeatureButtons = 0x01;
inline constexpr std::uint8_t kFeatureSticks = 0x02;
inline constexpr std::uint8_t kFeatureImu = 0x04;
inline constexpr std::uint8_t kFeatureMouse = 0x10;
inline constexpr std::uint8_t kFeatureRumble = 0x20;
inline constexpr std::uint8_t kFeatureMagnetometer = 0x80;
inline constexpr std::uint8_t kDefaultFeatureMask = 0x2F;

struct Ns2Pro2PairingInfo {
  std::array<std::uint8_t, 6> peer_address_le{};
  std::array<std::uint8_t, 16> ltk_le{};
};

struct Ns2Pro2Vibration {
  double left_motor = 0.0;
  double right_motor = 0.0;
};

/**
 * @brief Stateful Switch 2 Pro Controller GATT command, pairing, virtual flash, and HD Rumble 2 codec.
 */
class Ns2Pro2Codec {
 public:
  void set_controller_address(std::array<std::uint8_t, 6> little_endian_address);
  void reset_pairing_state();
  void reset_feature_state();
  bool take_pairing_info(Ns2Pro2PairingInfo& out);
  std::vector<std::uint8_t> process_command(std::vector<std::uint8_t> write_payload);

  std::uint8_t feature_mask() const noexcept { return feature_mask_.load(std::memory_order_relaxed); }
  std::uint8_t enabled_features() const noexcept { return enabled_features_.load(std::memory_order_relaxed); }

  static bool decode_vibration(const std::vector<std::uint8_t>& payload, Ns2Pro2Vibration& out);

 private:
  std::vector<std::uint8_t> handle_command(const std::vector<std::uint8_t>& command);

  std::array<std::uint8_t, 6> controller_address_le_{};
  std::array<std::uint8_t, 6> peer_address_le_{};
  std::array<std::uint8_t, 16> ltk_{};
  bool pairing_info_ready_ = false;
  std::atomic<std::uint8_t> feature_mask_{kDefaultFeatureMask};
  std::atomic<std::uint8_t> enabled_features_{kDefaultFeatureMask};
};

}  // namespace switch2con
