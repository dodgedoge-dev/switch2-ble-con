#pragma once

#include "controller_input.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace switch2con {

/**
 * @brief Validates leaseMs against [50, 600] when provided.
 */
std::optional<int> parse_optional_lease_ms(const nlohmann::json& json);
bool is_valid_lease_ms(int lease_ms) noexcept;

/**
 * @brief Tracks input leases and invokes an expiration callback to neutralize stuck inputs.
 */
class InputLeaseManager {
 public:
  using ExpireCallback = std::function<void()>;

  explicit InputLeaseManager(ExpireCallback on_expire);
  ~InputLeaseManager();

  InputLeaseManager(const InputLeaseManager&) = delete;
  InputLeaseManager& operator=(const InputLeaseManager&) = delete;

  void update(const ControllerInput& input, std::optional<int> lease_ms, const std::string& source);
  void clear();
  bool is_expiration_current() const;
  nlohmann::json snapshot_json() const;

 private:
  void run_worker();

  ExpireCallback on_expire_;
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  std::thread worker_;
  bool stop_worker_ = false;

  bool active_ = false;
  std::uint64_t sequence_ = 0;
  std::uint64_t last_expired_sequence_ = 0;
  std::string source_;
  int duration_ms_ = 0;
  std::chrono::steady_clock::time_point deadline_{};
  std::uint64_t expiration_count_ = 0;
  double last_expired_at_ = 0.0;
};

double unix_time_seconds() noexcept;

}  // namespace switch2con
