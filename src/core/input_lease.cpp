#include "input_lease.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace switch2con {

double unix_time_seconds() noexcept {
  return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

bool is_valid_lease_ms(int lease_ms) noexcept {
  return lease_ms >= 50 && lease_ms <= 600;
}

std::optional<int> parse_optional_lease_ms(const nlohmann::json& json) {
  if (!json.is_object()) {
    return std::nullopt;
  }
  auto it = json.find("leaseMs");
  if (it == json.end() || it->is_null()) {
    return std::nullopt;
  }
  if (!it->is_number()) {
    throw std::invalid_argument("leaseMs must be an integer from 50 through 600.");
  }
  const double num = it->get<double>();
  if (std::floor(num) != num || num < 50.0 || num > 600.0) {
    throw std::invalid_argument("leaseMs must be an integer from 50 through 600.");
  }
  return static_cast<int>(num);
}

InputLeaseManager::InputLeaseManager(ExpireCallback on_expire)
    : on_expire_(std::move(on_expire)) {
  worker_ = std::thread([this]() { run_worker(); });
}

InputLeaseManager::~InputLeaseManager() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_worker_ = true;
    active_ = false;
  }
  changed_.notify_all();
  if (worker_.joinable()) {
    worker_.join();
  }
}

void InputLeaseManager::update(const ControllerInput& input, std::optional<int> lease_ms, const std::string& source) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    sequence_ += 1;
    source_ = source;
    active_ = !is_neutral(input) && lease_ms.has_value();
    duration_ms_ = active_ ? *lease_ms : 0;
    if (active_) {
      deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(*lease_ms);
    }
  }
  changed_.notify_all();
}

void InputLeaseManager::clear() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    sequence_ += 1;
    active_ = false;
    duration_ms_ = 0;
  }
  changed_.notify_all();
}

bool InputLeaseManager::is_expiration_current() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return !active_ && sequence_ != 0 && sequence_ == last_expired_sequence_;
}

nlohmann::json InputLeaseManager::snapshot_json() const {
  std::lock_guard<std::mutex> lock(mutex_);
  nlohmann::json remaining = nullptr;
  if (active_) {
    const auto diff = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline_ - std::chrono::steady_clock::now()).count();
    remaining = std::max<long long>(0, diff);
  }
  return nlohmann::json{
      {"supported", true},
      {"active", active_},
      {"sequence", sequence_},
      {"source", source_.empty() ? nlohmann::json(nullptr) : nlohmann::json(source_)},
      {"durationMs", duration_ms_ > 0 ? nlohmann::json(duration_ms_) : nlohmann::json(nullptr)},
      {"remainingMs", remaining},
      {"expirationCount", expiration_count_},
      {"lastExpiredAt", last_expired_at_ > 0.0 ? nlohmann::json(last_expired_at_) : nlohmann::json(nullptr)},
  };
}

void InputLeaseManager::run_worker() {
  while (true) {
    std::uint64_t expected_seq = 0;
    std::chrono::steady_clock::time_point expected_deadline{};
    {
      std::unique_lock<std::mutex> lock(mutex_);
      changed_.wait(lock, [this]() { return stop_worker_ || active_; });
      if (stop_worker_) return;
      expected_seq = sequence_;
      expected_deadline = deadline_;
      if (changed_.wait_until(lock, expected_deadline, [this, expected_seq]() {
            return stop_worker_ || !active_ || sequence_ != expected_seq;
          })) {
        if (stop_worker_) return;
        continue;
      }
      if (!active_ || sequence_ != expected_seq || std::chrono::steady_clock::now() < deadline_) {
        continue;
      }
      active_ = false;
      duration_ms_ = 0;
      last_expired_sequence_ = expected_seq;
      expiration_count_ += 1;
      last_expired_at_ = unix_time_seconds();
    }
    if (on_expire_) {
      on_expire_();
    }
  }
}

}  // namespace switch2con
