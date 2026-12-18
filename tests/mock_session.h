#pragma once

#include "input_lease.h"
#include "session_interface.h"

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace switch2con {

class MockSession final : public ISession {
 public:
  MockSession()
      : lease_manager_([this]() {
          std::lock_guard<std::mutex> lock(mutex_);
          last_input_ = idle_input();
          input_history_.push_back(last_input_);
          input_sequence_ += 1;
          last_source_ = "lease_expired";
        }) {}

  int start(std::string& error) override {
    return connect(false, false, 10000, error);
  }

  int connect(bool allow_pairing, bool wake_console, int wake_delay_ms, std::string& error) override {
    (void)error;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      started_ = true;
      last_allow_pairing_ = allow_pairing;
      last_wake_console_ = wake_console;
      last_wake_delay_ms_ = wake_delay_ms;
      state_ = "connected";
      input_ready_ = true;
      pairing_ltk_ready_ = true;
    }
    emit_state();
    return S2C_OK;
  }

  int pause(std::string& error) override {
    (void)error;
    lease_manager_.clear();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      state_ = "paused";
      input_ready_ = false;
    }
    emit_state();
    return S2C_OK;
  }

  int resume(bool allow_pairing, bool wake_console, int wake_delay_ms, std::string& error) override {
    return connect(allow_pairing, wake_console, wake_delay_ms, error);
  }

  int wake(std::string& error) override {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!started_) {
        error = "Not started.";
        return S2C_ERR_NOT_STARTED;
      }
      if (state_ == "connected" || state_ == "le_connected") {
        error = "Already connected.";
        return S2C_ERR_ALREADY_CONNECTED;
      }
      wake_count_ += 1;
      state_ = "connected";
      input_ready_ = true;
    }
    emit_state();
    return S2C_OK;
  }

  int unpair(std::string& error) override {
    (void)error;
    lease_manager_.clear();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      pairing_ltk_ready_ = false;
      input_ready_ = false;
      state_ = started_ ? "paused" : "stopped";
      unpair_count_ += 1;
    }
    emit_state();
    return S2C_OK;
  }

  void stop() override {
    lease_manager_.clear();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopped_ = true;
      started_ = false;
      state_ = "stopped";
      input_ready_ = false;
    }
    rumble_cv_.notify_all();
  }

  bool has_started() const override {
    std::lock_guard<std::mutex> lock(mutex_);
    return started_;
  }

  bool is_input_ready() const override {
    std::lock_guard<std::mutex> lock(mutex_);
    return input_ready_;
  }

  std::string state_name() const override {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
  }

  int submit_input(
      const ControllerInput& input,
      std::optional<int> lease_ms,
      const std::string& source,
      std::string& error) override {
    if (lease_ms.has_value() && !is_valid_lease_ms(*lease_ms)) {
      error = "leaseMs must be an integer from 50 through 600.";
      return S2C_ERR_INVALID_LEASE;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      last_input_ = input;
      input_history_.push_back(input);
      input_sequence_ += 1;
      last_source_ = source;
    }
    lease_manager_.update(input, lease_ms, source);
    return S2C_OK;
  }

  int neutralize(std::string& error) override {
    (void)error;
    lease_manager_.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    last_input_ = idle_input();
    input_history_.push_back(last_input_);
    input_sequence_ += 1;
    last_source_ = "neutral";
    return S2C_OK;
  }

  nlohmann::json status_json() const override {
    std::lock_guard<std::mutex> lock(mutex_);
    return nlohmann::json{
        {"ok", true},
        {"state", state_},
        {"running", started_},
        {"inputReady", input_ready_},
        {"pairingLtkReady", pairing_ltk_ready_},
        {"localAddress", "AA:BB:CC:DD:EE:FF"},
        {"peerAddress", pairing_ltk_ready_ ? nlohmann::json("11:22:33:44:55:66") : nlohmann::json(nullptr)},
        {"connectionTiming", {
            {"requestedIntervalMs", 5.0},
            {"actualIntervalMs", 5.0},
            {"fastIntervalOk", true},
            {"stateElapsedMs", 10},
        }},
        {"inputLease", lease_manager_.snapshot_json()},
        {"rumble", {
            {"sequence", rumble_seq_},
            {"epoch", rumble_epoch_},
            {"leftMotor", last_left_},
            {"rightMotor", last_right_},
            {"overflowCount", 0},
        }},
    };
  }

  nlohmann::json input_json() const override {
    std::lock_guard<std::mutex> lock(mutex_);
    auto j = controller_input_to_json(last_input_);
    j["ok"] = true;
    j["sequence"] = input_sequence_;
    j["source"] = last_source_;
    j["inputLease"] = lease_manager_.snapshot_json();
    return j;
  }

  nlohmann::json rumble_json() const override {
    std::lock_guard<std::mutex> lock(mutex_);
    return nlohmann::json{
        {"ok", true},
        {"sequence", rumble_seq_},
        {"epoch", rumble_epoch_},
        {"leftMotor", last_left_},
        {"rightMotor", last_right_},
        {"overflowCount", 0},
    };
  }

  nlohmann::json diagnostics_json() const override {
    std::lock_guard<std::mutex> lock(mutex_);
    return nlohmann::json{
        {"ok", true},
        {"state", state_},
        {"aclInCount", 12},
        {"aclOutCount", 34},
        {"aclRxStallCount", 0},
        {"recentEvents", nlohmann::json::array({"mock_ready"})},
    };
  }

  int wait_rumble_events(
      RumbleEvent* out_events,
      int capacity,
      int timeout_ms,
      std::uint64_t* out_overflow_count) override {
    std::unique_lock<std::mutex> lock(mutex_);
    rumble_cv_.wait_for(lock, std::chrono::milliseconds(std::max(0, timeout_ms)), [this]() {
      return !rumble_queue_.empty() || stopped_;
    });
    const int count = std::min(capacity, static_cast<int>(rumble_queue_.size()));
    for (int i = 0; i < count; ++i) {
      out_events[i] = rumble_queue_.front();
      rumble_queue_.pop_front();
    }
    if (out_overflow_count) *out_overflow_count = 0;
    return count;
  }

  void set_state_callback(StateCallback callback) override {
    std::lock_guard<std::mutex> lock(mutex_);
    state_cb_ = std::move(callback);
  }

  void inject_rumble(double left, double right) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      rumble_seq_ += 1;
      last_left_ = left;
      last_right_ = right;
      rumble_queue_.push_back(RumbleEvent{rumble_seq_, rumble_epoch_, 123456, left, right});
    }
    rumble_cv_.notify_one();
  }

  ControllerInput last_input() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_input_;
  }

  std::vector<ControllerInput> input_history() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return input_history_;
  }

  bool last_allow_pairing() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_allow_pairing_;
  }

  int wake_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return wake_count_;
  }

  int unpair_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return unpair_count_;
  }

 private:
  void emit_state() {
    StateCallback cb;
    nlohmann::json ev;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      cb = state_cb_;
      ev = nlohmann::json{
          {"type", "state"},
          {"state", state_},
          {"inputReady", input_ready_},
          {"peerAddress", "11:22:33:44:55:66"},
          {"actualIntervalMs", 5.0},
      };
    }
    if (cb) cb(ev);
  }

  mutable std::mutex mutex_;
  std::condition_variable rumble_cv_;
  InputLeaseManager lease_manager_;
  StateCallback state_cb_;

  bool started_ = false;
  bool stopped_ = false;
  bool input_ready_ = false;
  bool pairing_ltk_ready_ = false;
  bool last_allow_pairing_ = false;
  bool last_wake_console_ = false;
  int last_wake_delay_ms_ = 10000;
  int wake_count_ = 0;
  int unpair_count_ = 0;
  std::string state_ = "stopped";

  ControllerInput last_input_{};
  std::vector<ControllerInput> input_history_;
  std::uint64_t input_sequence_ = 0;
  std::string last_source_ = "none";

  std::uint64_t rumble_seq_ = 0;
  std::uint64_t rumble_epoch_ = 1;
  double last_left_ = 0.0;
  double last_right_ = 0.0;
  std::deque<RumbleEvent> rumble_queue_;
};

}  // namespace switch2con
