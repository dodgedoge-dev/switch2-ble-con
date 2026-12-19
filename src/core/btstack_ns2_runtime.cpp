#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "btstack_ns2_runtime.h"

#include "input_lease.h"
#include "ns2_pro2_codec.h"
#include "ns2_pro2_report.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
#include <windows.h>
extern "C" {
#include "ble/att_db.h"
#include "ble/att_db_util.h"
#include "ble/att_server.h"
#include "ble/le_device_db_tlv.h"
#include "ble/sm.h"
#include "btstack.h"
#include "btstack_chipset_realtek.h"
#include "btstack_run_loop_windows.h"
#include "btstack_tlv.h"
#include "btstack_tlv_none.h"
#include "btstack_tlv_windows.h"
#include "gap.h"
#include "hci.h"
#include "hci_cmd.h"
#include "hci_dump.h"
#include "hci_transport_usb.h"
}
#endif

namespace switch2con {
namespace {

constexpr auto kStartTimeout = std::chrono::seconds(30);
constexpr int kDefaultWakeWatchdogMs = 10000;
constexpr std::size_t kRumbleQueueCapacity = 512;
constexpr std::size_t kStackErrorHistory = 30;
constexpr std::int64_t kAclRxStallMinConnectionMs = 500;

class StackLogFile {
 public:
  void open(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_ != nullptr || path.empty()) return;
    std::error_code ec;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
      std::filesystem::create_directories(parent, ec);
    }
    path_ = path;
    open_locked();
  }

  void write(char level, const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_ == nullptr) return;
    char timestamp[32] = {};
#if defined(_WIN32)
    SYSTEMTIME now{};
    GetLocalTime(&now);
    std::snprintf(timestamp, sizeof(timestamp), "%04u-%02u-%02uT%02u:%02u:%02u.%03u",
        now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
#endif
    const int count = std::fprintf(file_, "[%s] %c %s\n", timestamp, level, message.c_str());
    if (count > 0) bytes_ += static_cast<std::uint64_t>(count);
    if (level == 'E' || ++lines_since_flush_ >= 64) flush_locked();
    if (bytes_ > kMaxBytes) rotate_locked();
  }

  void flush() {
    std::lock_guard<std::mutex> lock(mutex_);
    flush_locked();
  }

  std::string path() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return file_ != nullptr ? path_ : std::string{};
  }

 private:
  static constexpr std::uint64_t kMaxBytes = 8ull * 1024 * 1024;

  void open_locked() {
    file_ = std::fopen(path_.c_str(), "ab");
    if (file_ == nullptr) return;
    std::fseek(file_, 0, SEEK_END);
    const long position = std::ftell(file_);
    bytes_ = position > 0 ? static_cast<std::uint64_t>(position) : 0;
  }

  void flush_locked() {
    if (file_ != nullptr) std::fflush(file_);
    lines_since_flush_ = 0;
  }

  void rotate_locked() {
    std::fclose(file_);
    file_ = nullptr;
    const std::string previous = path_ + ".1";
    std::remove(previous.c_str());
    std::rename(path_.c_str(), previous.c_str());
    open_locked();
  }

  mutable std::mutex mutex_;
  std::FILE* file_ = nullptr;
  std::string path_;
  std::uint64_t bytes_ = 0;
  int lines_since_flush_ = 0;
};

StackLogFile g_stack_log;
std::atomic<void*> g_active{nullptr};

std::string hex_preview(const std::vector<std::uint8_t>& value, std::size_t limit = 24) {
  static constexpr char digits[] = "0123456789ABCDEF";
  std::string out;
  const std::size_t count = std::min(value.size(), limit);
  out.reserve(count * 3 + 4);
  for (std::size_t i = 0; i < count; ++i) {
    if (i) out.push_back(' ');
    out.push_back(digits[value[i] >> 4]);
    out.push_back(digits[value[i] & 0x0f]);
  }
  if (value.size() > limit) out += " ...";
  return out;
}

std::string hex_word(std::uint16_t value) {
  std::ostringstream out;
  out << "0x" << std::hex << std::setw(4) << std::setfill('0') << value;
  return out.str();
}

std::vector<std::uint8_t> bytes(std::initializer_list<std::uint8_t> values) {
  return std::vector<std::uint8_t>(values);
}

bool validate_realtek_firmware_dir(const std::string& firmware_dir, std::string& error) {
  if (firmware_dir.empty()) {
    error = "firmwareDir is required and must contain rtl8761bu_fw and rtl8761bu_config.";
    return false;
  }
  const std::filesystem::path dir(firmware_dir);
  const std::filesystem::path fw_path = dir / "rtl8761bu_fw";
  const std::filesystem::path cfg_path = dir / "rtl8761bu_config";
  std::error_code ec;
  if (!std::filesystem::is_regular_file(fw_path, ec) || std::filesystem::file_size(fw_path, ec) == 0) {
    error = "Missing or empty Realtek firmware file: " + fw_path.string()
        + " (run scripts/setup-realtek-firmware.ps1).";
    return false;
  }
  if (!std::filesystem::is_regular_file(cfg_path, ec) || std::filesystem::file_size(cfg_path, ec) == 0) {
    error = "Missing or empty Realtek config file: " + cfg_path.string()
        + " (run scripts/setup-realtek-firmware.ps1).";
    return false;
  }
  return true;
}

#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)

constexpr std::uint16_t kHandleOffset = 0x0000;
constexpr std::uint16_t kInputValueHandle = kHandleOffset + 0x000e;
constexpr std::uint16_t kInputCccdHandle = kInputValueHandle + 1;
constexpr std::uint16_t kVibrationWriteHandle = kHandleOffset + 0x0012;
constexpr std::uint16_t kCommandWriteHandle = kHandleOffset + 0x0016;
constexpr std::uint16_t kCommandResponseHandle = kHandleOffset + 0x001e;
constexpr std::uint16_t kCommandResponseCccdHandle = kCommandResponseHandle + 1;

const char* advertising_command_name(std::uint16_t opcode) {
  if (opcode == 0xfc20) return "realtek_download_fw";
  if (opcode == 0xfc61) return "realtek_read_mem";
  if (opcode == 0xfc6d) return "realtek_read_rom_version";
  if (opcode == 0xfdbb) return "realtek_common";
  if (opcode == hci_le_set_random_address.opcode) return "hci_set_random_address";
  if (opcode == hci_le_set_advertising_parameters.opcode) return "hci_set_adv_params";
  if (opcode == hci_le_set_advertising_data.opcode) return "hci_set_adv_data";
  if (opcode == hci_le_set_scan_response_data.opcode) return "hci_set_scan_response";
  if (opcode == hci_le_read_advertising_channel_tx_power.opcode) return "hci_read_adv_tx_power";
  if (opcode == hci_le_set_advertise_enable.opcode) return "hci_adv_enable";
  return nullptr;
}

std::array<std::uint8_t, 16> uuid128(const char* text) {
  std::array<std::uint8_t, 16> out{};
  int pos = 0;
  for (char ch : std::string(text)) {
    if (ch == '-') continue;
    const int value = ch >= '0' && ch <= '9' ? ch - '0'
        : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
        : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10
        : -1;
    if (value < 0 || pos >= 32) return {};
    if ((pos & 1) == 0) out[static_cast<std::size_t>(pos / 2)] = static_cast<std::uint8_t>(value << 4);
    else out[static_cast<std::size_t>(pos / 2)] |= static_cast<std::uint8_t>(value);
    ++pos;
  }
  return pos == 32 ? out : std::array<std::uint8_t, 16>{};
}

std::vector<std::uint8_t> nintendo_manufacturer_payload() {
  return bytes({
      0x01, 0x00, 0x03,
      0x7E, 0x05,
      0x69, 0x20,
      0x00, 0x01,
      0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x0F,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
}

#endif

struct RuntimeStats {
  std::string state = "stopped";
  std::string error;
  std::string local_address;
  std::string last_connection;
  std::chrono::steady_clock::time_point state_entered_at = std::chrono::steady_clock::now();
  std::chrono::steady_clock::time_point connection_started_at = std::chrono::steady_clock::now();
  std::vector<std::pair<std::string, std::int64_t>> state_durations_ms;
  std::uint64_t state_transition_count = 0;
  bool stack_working = false;
  bool input_notify_enabled = false;
  bool input_ready = false;
  bool startup_final_response_sent = false;
  bool command_notify_enabled = false;
  bool connection_parameter_update_sent = false;
  bool fast_interval_ok = false;
  std::uint16_t connection_handle = 0xFFFF;
  std::uint16_t actual_interval = 0;
  std::uint64_t input_notify_count = 0;
  std::uint64_t command_notify_count = 0;
  std::uint64_t write_count = 0;
  std::uint64_t rumble_sequence = 0;
  std::uint64_t rumble_epoch = 1;
  std::uint64_t rumble_overflow_count = 0;
  double rumble_left_motor = 0.0;
  double rumble_right_motor = 0.0;
  std::uint64_t pairing_complete_count = 0;
  std::uint64_t pairing_error_count = 0;
  std::uint8_t last_input_counter = 0;
  std::vector<std::uint8_t> last_input_value;
  std::vector<std::uint8_t> last_command_value;
  std::vector<std::string> recent_events;
};

}  // namespace

struct BtstackNs2Runtime::Impl {
  enum class ControlOp {
    Pause,
    Resume,
    Wake,
    Unpair
  };

  explicit Impl(SessionOptions opts)
      : options(std::move(opts)),
        allow_pairing(options.allow_pairing),
        wake_console_requested(options.wake_console),
        wake_delay_ms(std::clamp(options.wake_delay_ms, 0, 60000)),
        lease_manager([this]() { on_lease_expired(); }) {
    const auto neutral = build_ns2_pro2_report(idle_input(), 0);
    stats.last_input_value.assign(neutral.begin(), neutral.end());
  }

  ~Impl() {
    stop();
  }

  SessionOptions options;
  Ns2Pro2Codec codec;
  bool allow_pairing = false;
  bool wake_console_requested = false;
  int wake_delay_ms = kDefaultWakeWatchdogMs;

  mutable std::mutex mutex;
  std::mutex submit_mutex;
  std::mutex control_mutex;
  std::condition_variable started;
  std::condition_variable rumble_available;
  std::condition_variable control_completed;

  RuntimeStats stats;
  ControllerInput current_input = idle_input();
  std::uint8_t imu_omitted_chart = 0;
  std::chrono::steady_clock::time_point last_imu_report_at{};
  std::uint16_t last_imu_tick800 = 0;
  std::uint64_t input_sequence = 0;
  std::string last_input_source = "system";
  std::string last_error;
  InputLeaseManager lease_manager;
  StateCallback state_callback;
  std::mutex callback_mutex;

  std::deque<RumbleEvent> rumble_events;
  std::deque<std::vector<std::uint8_t>> command_response_queue;
  bool start_requested = false;
  bool start_completed = false;
  bool stop_requested = false;
  bool desired_active = true;
  bool control_pending = false;
  ControlOp control_op = ControlOp::Pause;
  bool control_allow_pairing = false;
  bool control_wake_console = false;
  int control_wake_delay_ms = kDefaultWakeWatchdogMs;
  int control_result_code = S2C_OK;
  std::string control_error;

  bool input_send_requested = false;
  bool command_send_requested = false;
  bool pending_user_input_notify = false;
  bool first_user_input_notify_recorded = false;
  bool run_loop_initialized = false;
  bool hci_initialized = false;
  bool stack_initialized = false;

  std::vector<std::uint8_t> advertising_data;
  std::array<std::uint8_t, 31> advertising_packet{};
  std::array<std::uint8_t, 31> scan_response_packet{};
  std::array<std::uint8_t, 6> paired_host_address_le{};
  std::array<std::uint8_t, 16> pairing_ltk_internal{};
  bool paired_host_address_set = false;
  bool pairing_ltk_set = false;
  bool le_connection_established = false;
  std::uint16_t last_disconnected_handle = 0xFFFF;
  int raw_advertising_step = 0;
  std::string realtek_firmware_path;
  std::string realtek_config_path;
  std::thread thread;

  std::atomic<std::uint64_t> acl_in_total{0};
  std::atomic<std::uint64_t> acl_out_total{0};
  std::atomic<std::uint64_t> event_in_total{0};
  std::atomic<std::uint64_t> acl_in_connection{0};
  std::atomic<std::uint64_t> acl_out_connection{0};
  std::atomic<std::uint64_t> input_notify_connection{0};
  std::atomic<std::int64_t> last_acl_in_tick{0};
  std::atomic<std::uint64_t> stack_error_count{0};
  std::atomic<std::uint64_t> acl_rx_stall_count{0};
  mutable std::mutex stack_errors_mutex;
  std::deque<std::string> stack_errors;

#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  btstack_packet_callback_registration_t hci_events{};
  btstack_packet_callback_registration_t sm_events{};
  btstack_context_callback_registration_t stop_callback{};
  btstack_context_callback_registration_t control_callback{};
  btstack_context_callback_registration_t advertising_callback{};
  btstack_context_callback_registration_t input_request_callback{};
  btstack_context_callback_registration_t command_request_callback{};
  btstack_context_callback_registration_t input_callback{};
  btstack_context_callback_registration_t command_callback{};
  btstack_timer_source_t advertising_timer{};
  btstack_timer_source_t advertising_wake_watchdog_timer{};
  btstack_tlv_windows_t tlv_context{};
  const btstack_tlv_t* tlv_impl = nullptr;
  std::string tlv_path;
  bool advertising_wake_watchdog_active = false;
#endif

  static std::int64_t elapsed_ms(
      std::chrono::steady_clock::time_point from,
      std::chrono::steady_clock::time_point to = std::chrono::steady_clock::now()) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count();
  }

  static std::int64_t elapsed_us(
      std::chrono::steady_clock::time_point from,
      std::chrono::steady_clock::time_point to = std::chrono::steady_clock::now()) {
    return std::chrono::duration_cast<std::chrono::microseconds>(to - from).count();
  }

  void set_last_error(const std::string& msg) {
    std::lock_guard<std::mutex> lock(mutex);
    last_error = msg;
  }

  void add_state_duration_locked(const std::string& state, std::int64_t duration_ms) {
    if (duration_ms < 0) duration_ms = 0;
    for (auto& item : stats.state_durations_ms) {
      if (item.first == state) {
        item.second += duration_ms;
        return;
      }
    }
    stats.state_durations_ms.emplace_back(state, duration_ms);
  }

  void reset_state_timing_locked(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) {
    stats.state_durations_ms.clear();
    stats.state_transition_count = 0;
    stats.state_entered_at = now;
  }

  static bool is_high_frequency_event(const std::string& event) {
    return event.rfind("write handle=", 0) == 0 || event.rfind("command_response ", 0) == 0;
  }

  void record_event(const std::string& event) {
    std::string line;
    {
      std::lock_guard<std::mutex> lock(mutex);
      const auto prefix = stats.connection_handle == 0xFFFF
          ? std::string{}
          : "+" + std::to_string(elapsed_ms(stats.connection_started_at)) + "ms ";
      line = prefix + event;
      stats.recent_events.push_back(line);
      if (stats.recent_events.size() > 120) {
        stats.recent_events.erase(stats.recent_events.begin());
      }
    }
    if (!is_high_frequency_event(event)) g_stack_log.write('V', line);
  }

  void record_stack_error(const std::string& message) {
    stack_error_count.fetch_add(1);
    std::lock_guard<std::mutex> lock(stack_errors_mutex);
    stack_errors.push_back(message);
    if (stack_errors.size() > kStackErrorHistory) stack_errors.pop_front();
  }

  void clear_startup_stack_errors() {
    const auto count = stack_error_count.exchange(0);
    {
      std::lock_guard<std::mutex> lock(stack_errors_mutex);
      stack_errors.clear();
    }
    record_event("startup_stack_errors_cleared count=" + std::to_string(count));
  }

  void reset_connection_traffic() {
    acl_in_connection.store(0);
    acl_out_connection.store(0);
    input_notify_connection.store(0);
  }

  std::int64_t last_acl_in_ago_ms() const {
    const auto tick = last_acl_in_tick.load();
    if (tick == 0) return -1;
    const auto at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(tick));
    return elapsed_ms(at);
  }

  void emit_state_callback(const std::string& state, bool input_ready, const std::string& peer_addr, double interval_ms) {
    StateCallback cb;
    {
      std::lock_guard<std::mutex> lock(callback_mutex);
      cb = state_callback;
    }
    if (!cb) return;
    cb(nlohmann::json{
        {"type", "state"},
        {"state", state},
        {"inputReady", input_ready},
        {"peerAddress", peer_addr.empty() ? nlohmann::json(nullptr) : nlohmann::json(peer_addr)},
        {"actualIntervalMs", interval_ms > 0.0 ? nlohmann::json(interval_ms) : nlohmann::json(nullptr)},
    });
  }

  void set_state(std::string state, std::string error = {}, std::string last_connection = {}) {
    std::string transition;
    bool input_ready_snapshot = false;
    std::string peer_snapshot;
    double interval_ms = 0.0;
    bool changed = false;
    {
      std::lock_guard<std::mutex> lock(mutex);
      const auto now = std::chrono::steady_clock::now();
      if (stats.state != state) {
        add_state_duration_locked(stats.state, elapsed_ms(stats.state_entered_at, now));
        stats.state_entered_at = now;
        stats.state_transition_count += 1;
        transition = "state " + stats.state + " -> " + state;
        changed = true;
      }
      stats.state = state;
      stats.error = error;
      if (!error.empty()) {
        last_error = error;
      }
      if (!last_connection.empty()) stats.last_connection = last_connection;
      input_ready_snapshot = stats.input_ready;
      peer_snapshot = stats.last_connection;
      interval_ms = stats.actual_interval ? stats.actual_interval * 1.25 : 0.0;
    }
    if (!transition.empty()) g_stack_log.write('S', transition);
    if (changed) {
      emit_state_callback(state, input_ready_snapshot, peer_snapshot, interval_ms);
    }
  }

  void on_lease_expired() {
    std::lock_guard<std::mutex> submit_lock(submit_mutex);
    if (!lease_manager.is_expiration_current()) {
      return;
    }
    const auto neutral = idle_input();
    std::string err;
    if (submit_to_btstack(neutral, "lease_expired", err) != S2C_OK && !err.empty()) {
      set_last_error(err);
    }
  }

  int submit_to_btstack(
      const ControllerInput& controller_input,
      const std::string& source,
      std::string& error,
      bool is_user_input = false) {
    if (g_active.load() != this) {
      error = "BTstack session is not running.";
      return S2C_ERR_NOT_STARTED;
    }
    std::uint8_t next_seq = 0;
    {
      std::lock_guard<std::mutex> lock(mutex);
      next_seq = static_cast<std::uint8_t>(stats.last_input_counter + 1);
      ControllerInput effective_input = controller_input;
      if (effective_input.imu.enabled) {
        const auto now = std::chrono::steady_clock::now();
        if (effective_input.imu.tick800 == 0) {
          if (last_imu_report_at == std::chrono::steady_clock::time_point{}) {
            effective_input.imu.elapsed_ticks = 4;
            last_imu_tick800 = 4;
          } else {
            const auto dt_us = std::chrono::duration_cast<std::chrono::microseconds>(now - last_imu_report_at).count();
            const int delta_ticks = std::clamp(static_cast<int>((dt_us * 800 + 500000) / 1000000), 1, 15);
            last_imu_tick800 = static_cast<std::uint16_t>((last_imu_tick800 + delta_ticks) & 0x0FFFu);
            effective_input.imu.elapsed_ticks = static_cast<std::uint8_t>(delta_ticks);
          }
          effective_input.imu.tick800 = last_imu_tick800;
        } else {
          last_imu_tick800 = effective_input.imu.tick800;
        }
        last_imu_report_at = now;
      }
      Ns2Pro2ReportOptions report_options;
      report_options.enabled_features = codec.enabled_features();
      report_options.imu_omitted_chart = &imu_omitted_chart;
      const auto report = build_ns2_pro2_report(effective_input, next_seq, report_options);
      stats.last_input_value.assign(report.begin(), report.end());
      stats.last_input_counter = report[0];
      current_input = controller_input;
      input_sequence += 1;
      last_input_source = source;
      pending_user_input_notify = is_user_input && !first_user_input_notify_recorded;
    }
    request_input_notification();
    return S2C_OK;
  }

  int submit_input(
      const ControllerInput& input,
      std::optional<int> lease_ms,
      const std::string& source,
      std::string& error) {
    if (lease_ms.has_value() && !is_valid_lease_ms(*lease_ms)) {
      error = "leaseMs must be an integer from 50 through 600.";
      set_last_error(error);
      return S2C_ERR_INVALID_LEASE;
    }
    std::lock_guard<std::mutex> submit_lock(submit_mutex);
    const std::string effective_source = source.empty() ? "api" : source;
    const int code = submit_to_btstack(input, effective_source, error, true);
    if (code != S2C_OK) {
      set_last_error(error);
      lease_manager.clear();
      return code;
    }
    lease_manager.update(input, lease_ms, effective_source);
    set_last_error("");
    return S2C_OK;
  }

  int neutralize(std::string& error) {
    std::lock_guard<std::mutex> submit_lock(submit_mutex);
    lease_manager.clear();
    const int code = submit_to_btstack(idle_input(), "neutral", error);
    if (code != S2C_OK) {
      set_last_error(error);
      return code;
    }
    set_last_error("");
    return S2C_OK;
  }

  nlohmann::json status_json() const {
    std::lock_guard<std::mutex> lock(mutex);
    const auto now = std::chrono::steady_clock::now();
    return nlohmann::json{
        {"ok", true},
        {"state", stats.state},
        {"running", stats.state != "stopped" && stats.state != "error"},
        {"stackWorking", stats.stack_working},
        {"inputReady", stats.input_ready},
        {"pairingLtkReady", pairing_ltk_set},
        {"localAddress", stats.local_address.empty() ? nlohmann::json(nullptr) : nlohmann::json(stats.local_address)},
        {"peerAddress", stats.last_connection.empty() ? nlohmann::json(nullptr) : nlohmann::json(stats.last_connection)},
        {"connectionTiming", {
            {"requestedIntervalMs", 5.0},
            {"actualIntervalMs", stats.actual_interval ? nlohmann::json(stats.actual_interval * 1.25) : nlohmann::json(nullptr)},
            {"fastIntervalOk", stats.fast_interval_ok},
            {"stateElapsedMs", static_cast<long long>(elapsed_ms(stats.state_entered_at, now))},
        }},
        {"inputLease", lease_manager.snapshot_json()},
        {"rumble", {
            {"sequence", stats.rumble_sequence},
            {"epoch", stats.rumble_epoch},
            {"leftMotor", stats.rumble_left_motor},
            {"rightMotor", stats.rumble_right_motor},
            {"overflowCount", stats.rumble_overflow_count},
        }},
        {"error", stats.error.empty() ? nlohmann::json(nullptr) : nlohmann::json(stats.error)},
    };
  }

  nlohmann::json input_json() const {
    std::lock_guard<std::mutex> lock(mutex);
    auto j = controller_input_to_json(current_input);
    j["ok"] = true;
    j["sequence"] = input_sequence;
    j["source"] = last_input_source;
    j["inputLease"] = lease_manager.snapshot_json();
    return j;
  }

  nlohmann::json rumble_json() const {
    std::lock_guard<std::mutex> lock(mutex);
    return nlohmann::json{
        {"ok", true},
        {"sequence", stats.rumble_sequence},
        {"epoch", stats.rumble_epoch},
        {"leftMotor", stats.rumble_left_motor},
        {"rightMotor", stats.rumble_right_motor},
        {"overflowCount", stats.rumble_overflow_count},
    };
  }

  nlohmann::json diagnostics_json() const {
    std::lock_guard<std::mutex> lock(mutex);
    nlohmann::json state_durations = nlohmann::json::array();
    nlohmann::json state_durations_by_name = nlohmann::json::object();
    const auto now = std::chrono::steady_clock::now();
    for (const auto& item : stats.state_durations_ms) {
      auto duration_ms = item.second;
      if (item.first == stats.state) {
        duration_ms += elapsed_ms(stats.state_entered_at, now);
      }
      state_durations.push_back({{"state", item.first}, {"durationMs", static_cast<long long>(duration_ms)}});
      state_durations_by_name[item.first] = static_cast<long long>(duration_ms);
    }
    if (std::none_of(stats.state_durations_ms.begin(), stats.state_durations_ms.end(),
        [this](const auto& item) { return item.first == stats.state; })) {
      const auto duration_ms = elapsed_ms(stats.state_entered_at, now);
      state_durations.push_back({{"state", stats.state}, {"durationMs", static_cast<long long>(duration_ms)}});
      state_durations_by_name[stats.state] = static_cast<long long>(duration_ms);
    }
    nlohmann::json events = nlohmann::json::array();
    for (const auto& ev : stats.recent_events) events.push_back(ev);
    nlohmann::json stack_error_items = nlohmann::json::array();
    {
      std::lock_guard<std::mutex> errors_lock(stack_errors_mutex);
      for (const auto& item : stack_errors) stack_error_items.push_back(item);
    }
    const auto acl_in_ago_ms = last_acl_in_ago_ms();
    const auto stack_log_path = g_stack_log.path();
    return nlohmann::json{
        {"ok", true},
        {"available", BtstackNs2Runtime::is_available()},
        {"running", stats.state != "stopped" && stats.state != "error"},
        {"state", stats.state},
        {"stateElapsedMs", static_cast<long long>(elapsed_ms(stats.state_entered_at, now))},
        {"stateTransitionCount", stats.state_transition_count},
        {"stateDurations", state_durations},
        {"stateDurationsMs", state_durations_by_name},
        {"stackWorking", stats.stack_working},
        {"inputNotifyEnabled", stats.input_notify_enabled},
        {"inputReady", stats.input_ready},
        {"commandNotifyEnabled", stats.command_notify_enabled},
        {"inputNotifyCount", stats.input_notify_count},
        {"commandNotifyCount", stats.command_notify_count},
        {"writeCount", stats.write_count},
        {"rumbleSequence", stats.rumble_sequence},
        {"rumbleEpoch", stats.rumble_epoch},
        {"rumbleOverflowCount", stats.rumble_overflow_count},
        {"rumbleQueueDepth", rumble_events.size()},
        {"pairingCompleteCount", stats.pairing_complete_count},
        {"pairingErrorCount", stats.pairing_error_count},
        {"pairingLtkReady", pairing_ltk_set},
        {"connectionHandle", stats.connection_handle == 0xFFFF
            ? nlohmann::json(nullptr)
            : nlohmann::json(stats.connection_handle)},
        {"connectionParameterUpdateSent", stats.connection_parameter_update_sent},
        {"actualIntervalUnits", stats.actual_interval ? nlohmann::json(stats.actual_interval) : nlohmann::json(nullptr)},
        {"actualIntervalMs", stats.actual_interval ? nlohmann::json(stats.actual_interval * 1.25) : nlohmann::json(nullptr)},
        {"fastIntervalOk", stats.fast_interval_ok},
        {"lastInputReportCounter", stats.last_input_counter},
        {"lastInputReportHex", hex_preview(stats.last_input_value, stats.last_input_value.size())},
        {"lastCommandReportHex", hex_preview(stats.last_command_value)},
        {"localAddress", stats.local_address.empty() ? nlohmann::json(nullptr) : nlohmann::json(stats.local_address)},
        {"peerAddress", stats.last_connection.empty() ? nlohmann::json(nullptr) : nlohmann::json(stats.last_connection)},
        {"aclInCount", acl_in_total.load()},
        {"aclOutCount", acl_out_total.load()},
        {"hciEventInCount", event_in_total.load()},
        {"connectionAclInCount", acl_in_connection.load()},
        {"connectionAclOutCount", acl_out_connection.load()},
        {"connectionInputNotifyCount", input_notify_connection.load()},
        {"lastAclInAgoMs", acl_in_ago_ms < 0 ? nlohmann::json(nullptr) : nlohmann::json(acl_in_ago_ms)},
        {"aclRxStallCount", acl_rx_stall_count.load()},
        {"stackErrorCount", stack_error_count.load()},
        {"stackErrors", stack_error_items},
        {"logPath", stack_log_path.empty() ? nlohmann::json(nullptr) : nlohmann::json(stack_log_path)},
        {"recentEvents", events},
        {"error", stats.error.empty() ? nlohmann::json(nullptr) : nlohmann::json(stats.error)},
    };
  }

  int wait_rumble_events(
      RumbleEvent* out_events,
      int capacity,
      int timeout_ms,
      std::uint64_t* out_overflow_count) {
    if (!out_events || capacity <= 0) return 0;
    std::unique_lock<std::mutex> lock(mutex);
    rumble_available.wait_for(lock, std::chrono::milliseconds(std::max(0, timeout_ms)), [this] {
      return !rumble_events.empty() || stop_requested;
    });
    const int count = std::min(capacity, static_cast<int>(rumble_events.size()));
    for (int i = 0; i < count; ++i) {
      out_events[i] = rumble_events.front();
      rumble_events.pop_front();
    }
    if (out_overflow_count) {
      *out_overflow_count = stats.rumble_overflow_count;
    }
    return count;
  }

#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  static Impl* active() {
    return static_cast<Impl*>(g_active.load());
  }

  static void hci_dump_reset() {}

  static void hci_dump_log_packet(std::uint8_t packet_type, std::uint8_t in, std::uint8_t*, std::uint16_t) {
    Impl* self = active();
    if (self == nullptr) return;
    if (packet_type == HCI_ACL_DATA_PACKET) {
      if (in) {
        self->acl_in_total.fetch_add(1);
        self->acl_in_connection.fetch_add(1);
        self->last_acl_in_tick.store(std::chrono::steady_clock::now().time_since_epoch().count());
      } else {
        self->acl_out_total.fetch_add(1);
        self->acl_out_connection.fetch_add(1);
      }
    } else if (packet_type == HCI_EVENT_PACKET && in) {
      self->event_in_total.fetch_add(1);
    }
  }

  static void hci_dump_log_message(int log_level, const char* format, va_list argptr) {
    char buffer[512];
    std::vsnprintf(buffer, sizeof(buffer), format, argptr);
    const bool is_error = log_level == HCI_DUMP_LOG_LEVEL_ERROR;
    g_stack_log.write(is_error ? 'E' : (log_level == HCI_DUMP_LOG_LEVEL_INFO ? 'I' : 'D'),
        std::string("btstack ") + buffer);
    if (!is_error) return;
    if (Impl* self = active()) self->record_stack_error(buffer);
  }

  static const hci_dump_t* hci_dump_instance() {
    static const hci_dump_t instance = {
        &hci_dump_reset,
        &hci_dump_log_packet,
        &hci_dump_log_message,
    };
    return &instance;
  }

  static void bd_addr_from_le(const std::array<std::uint8_t, 6>& address_le, bd_addr_t out) {
    for (std::size_t i = 0; i < address_le.size(); ++i) {
      out[i] = address_le[address_le.size() - i - 1];
    }
  }

  static std::array<std::uint8_t, 6> bd_addr_to_le(const bd_addr_t address) {
    std::array<std::uint8_t, 6> out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
      out[i] = address[out.size() - i - 1];
    }
    return out;
  }

  static bool all_zero(const std::uint8_t* data, std::size_t size) {
    return std::all_of(data, data + size, [](std::uint8_t v) { return v == 0; });
  }

  void load_stored_pairing_info() {
    const int count = le_device_db_max_count();
    for (int index = 0; index < count; ++index) {
      int addr_type = BD_ADDR_TYPE_UNKNOWN;
      bd_addr_t host_addr;
      sm_key_t ltk;
      le_device_db_info(index, &addr_type, host_addr, nullptr);
      le_device_db_encryption_get(index, nullptr, nullptr, ltk, nullptr, nullptr, nullptr, nullptr);
      if (addr_type != BD_ADDR_TYPE_LE_PUBLIC || all_zero(ltk, sizeof(ltk))) continue;
      {
        std::lock_guard<std::mutex> lock(mutex);
        paired_host_address_le = bd_addr_to_le(host_addr);
        paired_host_address_set = true;
        std::copy(std::begin(ltk), std::end(ltk), pairing_ltk_internal.begin());
        pairing_ltk_set = true;
        stats.last_connection = bd_addr_to_str(host_addr);
      }
      record_event("ltk_loaded index=" + std::to_string(index) + " host=" + bd_addr_to_str(host_addr));
      return;
    }
  }

  void clear_stored_pairing_info() {
    const int count = le_device_db_max_count();
    for (int index = 0; index < count; ++index) {
      int addr_type = BD_ADDR_TYPE_UNKNOWN;
      bd_addr_t host_addr;
      le_device_db_info(index, &addr_type, host_addr, nullptr);
      if (addr_type == BD_ADDR_TYPE_UNKNOWN) continue;
      le_device_db_remove(index);
      record_event("ltk_removed index=" + std::to_string(index) + " host=" + bd_addr_to_str(host_addr));
    }
    std::lock_guard<std::mutex> lock(mutex);
    paired_host_address_le.fill(0);
    pairing_ltk_internal.fill(0);
    paired_host_address_set = false;
    pairing_ltk_set = false;
    stats.last_connection.clear();
  }

  void store_pairing_info(const Ns2Pro2PairingInfo& pairing_info) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      paired_host_address_le = pairing_info.peer_address_le;
      paired_host_address_set = true;
      for (std::size_t i = 0; i < pairing_info.ltk_le.size(); ++i) {
        pairing_ltk_internal[i] = pairing_info.ltk_le[pairing_info.ltk_le.size() - i - 1];
      }
      pairing_ltk_set = true;
    }

    bd_addr_t host_addr;
    bd_addr_from_le(pairing_info.peer_address_le, host_addr);
    sm_key_t zero_irk{};
    const int index = le_device_db_add(BD_ADDR_TYPE_LE_PUBLIC, host_addr, zero_irk);
    if (index < 0) {
      record_event(std::string("ltk_store_failed host=") + bd_addr_to_str(host_addr));
      return;
    }
    std::uint8_t zero_rand[8] = {};
    le_device_db_encryption_set(index, 0, zero_rand, pairing_ltk_internal.data(), 16, 1, 1, 1);
    record_event("ltk_stored index=" + std::to_string(index) + " host=" + bd_addr_to_str(host_addr));
  }

  static bool ltk_callback(hci_con_handle_t con_handle, std::uint8_t address_type, bd_addr_t addr, std::uint8_t* ltk) {
    auto* self = active();
    if (!self) return false;

    std::array<std::uint8_t, 16> ltk_internal{};
    std::array<std::uint8_t, 6> expected_le{};
    bool has_ltk = false;
    bool has_expected = false;
    {
      std::lock_guard<std::mutex> lock(self->mutex);
      has_ltk = self->pairing_ltk_set;
      has_expected = self->paired_host_address_set;
      ltk_internal = self->pairing_ltk_internal;
      expected_le = self->paired_host_address_le;
    }
    if (!has_ltk) {
      self->record_event("ltk_callback_no_key handle=" + std::to_string(con_handle));
      return false;
    }

    bd_addr_t expected_addr;
    bd_addr_from_le(expected_le, expected_addr);
    if (has_expected && (address_type != BD_ADDR_TYPE_LE_PUBLIC || std::memcmp(addr, expected_addr, sizeof(bd_addr_t)) != 0)) {
      self->record_event(std::string("ltk_callback_unmatched peer=") + bd_addr_to_str(addr));
      return false;
    }

    std::memcpy(ltk, ltk_internal.data(), ltk_internal.size());
    self->record_event("ltk_callback_supplied handle=" + std::to_string(con_handle));
    return true;
  }

  void build_att_db() {
    auto add_service = [](std::uint16_t handle, const char* uuid) {
      const auto id = uuid128(uuid);
      att_db_util_set_next_handle(handle);
      att_db_util_add_service_uuid128(id.data());
    };
    auto add_char = [](std::uint16_t value_handle, const char* uuid, std::uint16_t properties,
        const std::vector<std::uint8_t>& value = {}) {
      const auto id = uuid128(uuid);
      att_db_util_set_next_handle(static_cast<std::uint16_t>(value_handle - 1));
      auto mutable_value = value;
      att_db_util_add_characteristic_uuid128(
          id.data(),
          properties,
          ATT_SECURITY_NONE,
          ATT_SECURITY_NONE,
          mutable_value.empty() ? nullptr : mutable_value.data(),
          static_cast<std::uint16_t>(mutable_value.size()));
    };
    auto add_desc = [](std::uint16_t handle, const char* uuid, std::uint16_t properties) {
      const auto id = uuid128(uuid);
      att_db_util_set_next_handle(handle);
      att_db_util_add_descriptor_uuid128(id.data(), properties, ATT_SECURITY_NONE, ATT_SECURITY_NONE, nullptr, 0);
    };

    att_db_util_init();

    add_service(kHandleOffset + 0x0001, "00c5af5d-1964-4e30-8f51-1956f96bd280");
    add_char(kHandleOffset + 0x0003, "00c5af5d-1964-4e30-8f51-1956f96bd281",
        ATT_PROPERTY_READ | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x0005, "00c5af5d-1964-4e30-8f51-1956f96bd282",
        ATT_PROPERTY_WRITE | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x0007, "00c5af5d-1964-4e30-8f51-1956f96bd283",
        ATT_PROPERTY_READ, bytes({0x36, 0x80, 0x74, 0xee, 0xbb, 0x3d, 0x8e, 0x13}));

    add_service(kHandleOffset + 0x0008, "ab7de9be-89fe-49ad-828f-118f09df7fd0");
    add_char(kHandleOffset + 0x000a, "ab7de9be-89fe-49ad-828f-118f09df7fd2",
        ATT_PROPERTY_READ | ATT_PROPERTY_NOTIFY | ATT_PROPERTY_DYNAMIC);
    add_desc(kHandleOffset + 0x000c, "679d5510-5a24-4dee-9557-95df80486ecb",
        ATT_PROPERTY_READ | ATT_PROPERTY_WRITE | ATT_PROPERTY_DYNAMIC);
    add_char(kInputValueHandle, "7492866c-ec3e-4619-8258-32755ffcc0f8",
        ATT_PROPERTY_READ | ATT_PROPERTY_NOTIFY | ATT_PROPERTY_DYNAMIC);
    add_desc(kHandleOffset + 0x0010, "679d5510-5a24-4dee-9557-95df80486ecb",
        ATT_PROPERTY_READ | ATT_PROPERTY_WRITE | ATT_PROPERTY_DYNAMIC);
    add_char(kVibrationWriteHandle, "cc483f51-9258-427d-a939-630c31f72b05",
        ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x0014, "649d4ac9-8eb7-4e6c-af44-1ea54fe5f005",
        ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC);
    add_char(kCommandWriteHandle, "3dacbc7e-6955-40b5-8eaf-6f9809e8b379",
        ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x0018, "4147423d-fdae-4df7-a4f7-d23e5df59f8d",
        ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x001a, "c765a961-d9d8-4d36-a20a-5315b111836a",
        ATT_PROPERTY_NOTIFY | ATT_PROPERTY_DYNAMIC);
    add_desc(kHandleOffset + 0x001c, "b746df8c-f358-495b-9cd2-e3bbeda4f979",
        ATT_PROPERTY_READ | ATT_PROPERTY_WRITE | ATT_PROPERTY_DYNAMIC);
    add_char(kCommandResponseHandle, "506d9f7d-4278-4e95-a549-326ba77657e0",
        ATT_PROPERTY_NOTIFY | ATT_PROPERTY_DYNAMIC);
    add_desc(kHandleOffset + 0x0020, "b746df8c-f358-495b-9cd2-e3bbeda4f979",
        ATT_PROPERTY_READ | ATT_PROPERTY_WRITE | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x0022, "d3bd69d2-841c-4241-ab15-f86f406d2a80",
        ATT_PROPERTY_NOTIFY | ATT_PROPERTY_DYNAMIC);
    add_desc(kHandleOffset + 0x0024, "b746df8c-f358-495b-9cd2-e3bbeda4f979",
        ATT_PROPERTY_READ | ATT_PROPERTY_WRITE | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x0026, "ab7de9be-89fe-49ad-828f-118f09df7fde",
        ATT_PROPERTY_READ | ATT_PROPERTY_NOTIFY | ATT_PROPERTY_DYNAMIC);
    add_desc(kHandleOffset + 0x0028, "679d5510-5a24-4dee-9557-95df80486ecb",
        ATT_PROPERTY_READ | ATT_PROPERTY_WRITE | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x002a, "ab7de9be-89fe-49ad-828f-118f09df7fdf",
        ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x002c, "cc483f51-9258-427d-a939-630c31f72b06",
        ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x002e, "7492866c-ec3e-4619-8258-32755ffcc05f",
        ATT_PROPERTY_READ | ATT_PROPERTY_NOTIFY | ATT_PROPERTY_DYNAMIC);
    add_desc(kHandleOffset + 0x0030, "679d5510-5a24-4dee-9557-95df80486ecb",
        ATT_PROPERTY_READ | ATT_PROPERTY_DYNAMIC);
    add_char(kHandleOffset + 0x0032, "3dacbc7e-6955-40b5-8eaf-6f9809e8b380",
        ATT_PROPERTY_WRITE_WITHOUT_RESPONSE | ATT_PROPERTY_DYNAMIC);

    att_db_util_set_next_handle(0x0033);
    att_db_util_add_service_uuid16(0x1800);
    const auto name = bytes({'P', 'r', 'o', ' ', 'C', 'o', 'n', 't', 'r', 'o', 'l', 'l', 'e', 'r'});
    att_db_util_add_characteristic_uuid16(0x2a00, ATT_PROPERTY_READ, ATT_SECURITY_NONE, ATT_SECURITY_NONE,
        const_cast<std::uint8_t*>(name.data()), static_cast<std::uint16_t>(name.size()));
    auto appearance = bytes({0x81, 0x0a});
    att_db_util_add_characteristic_uuid16(0x2a01, ATT_PROPERTY_READ, ATT_SECURITY_NONE, ATT_SECURITY_NONE,
        appearance.data(), static_cast<std::uint16_t>(appearance.size()));
    att_db_util_set_next_handle(0x0038);
    att_db_util_add_service_uuid16(0x1801);
  }

  bool is_desired_active() const {
    std::lock_guard<std::mutex> lock(mutex);
    return desired_active;
  }

  void setup_advertising(bool wake_console = false) {
    if (!is_desired_active()) return;
    if (raw_advertising_step > 0) {
      record_event("adv_restart_skipped step=" + std::to_string(raw_advertising_step));
      return;
    }
    advertising_data = {0x02, BLUETOOTH_DATA_TYPE_FLAGS, 0x06};
    auto payload = nintendo_manufacturer_payload();
    if (wake_console) {
      payload[9] = 0x81;
    }
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (paired_host_address_set) {
        std::copy(paired_host_address_le.begin(), paired_host_address_le.end(), payload.begin() + 10);
      }
    }
    advertising_data.push_back(static_cast<std::uint8_t>(1 + 2 + payload.size()));
    advertising_data.push_back(BLUETOOTH_DATA_TYPE_MANUFACTURER_SPECIFIC_DATA);
    advertising_data.push_back(0x53);
    advertising_data.push_back(0x05);
    advertising_data.insert(advertising_data.end(), payload.begin(), payload.end());
    advertising_packet.fill(0);
    scan_response_packet.fill(0);
    std::copy(advertising_data.begin(), advertising_data.end(), advertising_packet.begin());
    record_event(std::string(wake_console ? "wake_adv_data" : "adv_data")
        + " len=" + std::to_string(advertising_data.size()) + " " + hex_preview(advertising_data));

    raw_advertising_step = 1;
    advertising_timer.context = this;
    btstack_run_loop_set_timer_handler(&advertising_timer, &start_raw_advertising_timer);
    btstack_run_loop_set_timer(&advertising_timer, 100);
    btstack_run_loop_add_timer(&advertising_timer);
  }

  static void start_raw_advertising_timer(btstack_timer_source_t* timer) {
    static_cast<Impl*>(timer->context)->request_next_raw_advertising_command();
  }

  void start_advertising_wake_watchdog() {
    int delay = kDefaultWakeWatchdogMs;
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!desired_active || !wake_console_requested || advertising_wake_watchdog_active) return;
      advertising_wake_watchdog_active = true;
      delay = wake_delay_ms;
    }
    advertising_wake_watchdog_timer.context = this;
    btstack_run_loop_set_timer_handler(&advertising_wake_watchdog_timer, &advertising_wake_watchdog_timer_fired);
    btstack_run_loop_set_timer(&advertising_wake_watchdog_timer, static_cast<std::uint32_t>(std::max(100, delay)));
    btstack_run_loop_add_timer(&advertising_wake_watchdog_timer);
    record_event("wake_watchdog_started timeout_ms=" + std::to_string(delay));
  }

  void stop_advertising_wake_watchdog() {
    if (!advertising_wake_watchdog_active) return;
    advertising_wake_watchdog_active = false;
    btstack_run_loop_remove_timer(&advertising_wake_watchdog_timer);
    record_event("wake_watchdog_stopped");
  }

  static void advertising_wake_watchdog_timer_fired(btstack_timer_source_t* timer) {
    static_cast<Impl*>(timer->context)->run_advertising_wake_up();
  }

  void run_advertising_wake_up() {
    advertising_wake_watchdog_active = false;
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!desired_active || stats.state != "advertising" || stats.connection_handle != 0xFFFF) return;
      wake_console_requested = false;
    }
    record_event("wake_watchdog_elapsed");
    set_state("wake_up");
    setup_advertising(true);
    set_state("advertising");
  }

  void request_next_raw_advertising_command() {
    if (!is_desired_active()) return;
    advertising_callback.callback = &send_next_raw_advertising_command_on_btstack_thread;
    advertising_callback.context = this;
    btstack_run_loop_execute_on_main_thread(&advertising_callback);
  }

  static void send_next_raw_advertising_command_on_btstack_thread(void* context) {
    static_cast<Impl*>(context)->send_next_raw_advertising_command();
  }

  void send_next_raw_advertising_command() {
    if (!is_desired_active()) {
      raw_advertising_step = 0;
      return;
    }
    bd_addr_t null_addr{};
    uint8_t status = ERROR_CODE_SUCCESS;
    switch (raw_advertising_step++) {
      case 1:
        status = hci_send_cmd(&hci_le_set_advertise_enable, 0);
        break;
      case 2:
        status = hci_send_cmd(&hci_le_set_advertising_parameters,
            0x0030, 0x0030, 0x00, 0x00, 0x00, null_addr, 0x07, 0x00);
        break;
      case 3:
        status = hci_send_cmd(&hci_le_set_advertising_data,
            static_cast<std::uint8_t>(advertising_data.size()), advertising_packet.data());
        break;
      case 4:
        status = hci_send_cmd(&hci_le_set_scan_response_data, 0, scan_response_packet.data());
        break;
      case 5:
        status = hci_send_cmd(&hci_le_read_advertising_channel_tx_power);
        break;
      case 6:
        status = hci_send_cmd(&hci_le_set_advertise_enable, 1);
        break;
      default:
        raw_advertising_step = 0;
        return;
    }
    if (status != ERROR_CODE_SUCCESS) {
      record_event("raw_adv_send_failed step=" + std::to_string(raw_advertising_step - 1) + " status=" + std::to_string(status));
      raw_advertising_step = 0;
    }
  }

  void setup_stack() {
    const btstack_tlv_t* none_tlv = btstack_tlv_none_init_instance();
    btstack_tlv_set_instance(none_tlv, nullptr);
    le_device_db_tlv_configure(none_tlv, nullptr);

    l2cap_init();
    sm_init();
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    sm_set_authentication_requirements(SM_AUTHREQ_SECURE_CONNECTION | SM_AUTHREQ_BONDING);
    sm_register_ltk_callback(&ltk_callback);
    gap_set_bondable_mode(1);

    le_connection_parameter_range_t range{};
    range.le_conn_interval_min = 4;
    range.le_conn_interval_max = 4;
    range.le_conn_latency_min = 0;
    range.le_conn_latency_max = 0;
    range.le_supervision_timeout_min = 10;
    range.le_supervision_timeout_max = 400;
    gap_set_connection_parameter_range(&range);

    build_att_db();
    att_server_init(att_db_util_get_address(), &read_callback, &write_callback);

    hci_events.callback = &packet_handler;
    hci_add_event_handler(&hci_events);
    sm_events.callback = &packet_handler;
    sm_add_event_handler(&sm_events);
    att_server_register_packet_handler(packet_handler);

    stack_initialized = true;
  }

  void setup_realtek_chipset() {
    realtek_firmware_path = options.firmware_dir;
    realtek_config_path = options.firmware_dir;
    btstack_chipset_realtek_set_product_id(0x8771);
    btstack_chipset_realtek_set_firmware_folder_path(realtek_firmware_path.c_str());
    btstack_chipset_realtek_set_config_folder_path(realtek_config_path.c_str());
    hci_set_chipset(btstack_chipset_realtek_instance());
    hci_enable_custom_pre_init();
    record_event("realtek_firmware_configured dir=" + realtek_firmware_path);
  }

  void teardown_stack() {
    if (stack_initialized) {
      sm_remove_event_handler(&sm_events);
      att_server_deinit();
      sm_deinit();
      l2cap_deinit();
      stack_initialized = false;
    }
    if (hci_initialized) {
      hci_remove_event_handler(&hci_events);
      hci_deinit();
      hci_initialized = false;
    }
    if (run_loop_initialized) {
      btstack_run_loop_deinit();
      run_loop_initialized = false;
    }
  }

  void run() {
    g_active.store(this);
    try {
      g_stack_log.open(options.log_path);
      g_stack_log.write('S', "btstack runtime starting pid=" + std::to_string(GetCurrentProcessId()));
      hci_dump_init(hci_dump_instance());
      btstack_memory_init();
      btstack_run_loop_init(btstack_run_loop_windows_get_instance());
      run_loop_initialized = true;
      hci_init(hci_transport_usb_instance(), nullptr);
      hci_initialized = true;
      setup_realtek_chipset();
      setup_stack();
      hci_power_control(HCI_POWER_ON);
      btstack_run_loop_execute();
    } catch (...) {
      set_state("error", "BTstack runtime crashed during startup.");
      std::lock_guard<std::mutex> lock(mutex);
      start_completed = true;
      started.notify_all();
    }
    g_active.store(nullptr);
    g_stack_log.flush();
  }

  int start(std::string& error) {
    if (!validate_realtek_firmware_dir(options.firmware_dir, error)) {
      set_state("error", error);
      return S2C_ERR_FIRMWARE_MISSING;
    }
    if (g_active.load() && g_active.load() != this) {
      error = "Another Windows BTstack session is already running.";
      set_last_error(error);
      return S2C_ERR_RUNTIME;
    }
    {
      std::unique_lock<std::mutex> lock(mutex);
      if (start_requested || thread.joinable()) {
        if (!started.wait_for(lock, kStartTimeout, [this]() { return start_completed; })) {
          error = "Timed out waiting for BTstack WinUSB controller startup.";
          return S2C_ERR_TIMEOUT;
        }
        if (!stats.error.empty()) {
          error = stats.error;
          return S2C_ERR_RUNTIME;
        }
        return S2C_OK;
      }
      start_requested = true;
      start_completed = false;
      stop_requested = false;
      desired_active = true;
      input_send_requested = false;
      command_send_requested = false;
      pending_user_input_notify = false;
      first_user_input_notify_recorded = false;
      le_connection_established = false;
      run_loop_initialized = false;
      hci_initialized = false;
      stack_initialized = false;
      stats.error.clear();
      stats.stack_working = false;
      stats.input_notify_enabled = false;
      stats.input_ready = false;
      stats.startup_final_response_sent = false;
      stats.command_notify_enabled = false;
      stats.connection_handle = HCI_CON_HANDLE_INVALID;
      command_response_queue.clear();
      imu_omitted_chart = 0;
      last_imu_report_at = {};
      last_imu_tick800 = 0;
      codec.reset_feature_state();
      reset_state_timing_locked();
    }
    set_state("initializing");
    thread = std::thread([this]() { run(); });
    std::unique_lock<std::mutex> lock(mutex);
    if (!started.wait_for(lock, kStartTimeout, [this]() { return start_completed; })) {
      stats.error = "Timed out waiting for BTstack WinUSB controller startup.";
      lock.unlock();
      stop();
      error = "Timed out waiting for BTstack WinUSB controller startup.";
      return S2C_ERR_TIMEOUT;
    }
    if (!stats.error.empty()) {
      error = stats.error;
      return S2C_ERR_RUNTIME;
    }
    return S2C_OK;
  }

  int execute_control(
      ControlOp op,
      bool arg_allow_pairing,
      bool arg_wake_console,
      int arg_wake_delay_ms,
      std::string& error) {
    std::lock_guard<std::mutex> control_lock(control_mutex);
    if (g_active.load() != this) {
      error = "BTstack session is not running.";
      return S2C_ERR_NOT_STARTED;
    }
    {
      std::lock_guard<std::mutex> lock(mutex);
      control_pending = true;
      control_op = op;
      control_allow_pairing = arg_allow_pairing;
      control_wake_console = arg_wake_console;
      control_wake_delay_ms = std::clamp(arg_wake_delay_ms, 0, 60000);
      control_result_code = S2C_OK;
      control_error.clear();
      control_callback.callback = &control_on_btstack_thread;
      control_callback.context = this;
    }
    btstack_run_loop_execute_on_main_thread(&control_callback);
    std::unique_lock<std::mutex> lock(mutex);
    if (!control_completed.wait_for(lock, std::chrono::seconds(5), [this]() { return !control_pending; })) {
      error = "Timed out waiting for BTstack control operation.";
      return S2C_ERR_TIMEOUT;
    }
    error = control_error;
    return control_result_code;
  }

  void stop() {
    lease_manager.clear();
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (stop_requested && !thread.joinable()) return;
      stop_requested = true;
      desired_active = false;
      wake_console_requested = false;
    }
    rumble_available.notify_all();
    if (g_active.load() == this) {
      stop_callback.callback = &stop_on_btstack_thread;
      stop_callback.context = this;
      btstack_run_loop_execute_on_main_thread(&stop_callback);
    }
    if (thread.joinable()) {
      thread.join();
    }
    teardown_stack();
    {
      std::lock_guard<std::mutex> lock(mutex);
      start_requested = false;
    }
    if (tlv_impl) {
      if (tlv_context.file != INVALID_HANDLE_VALUE) {
        CloseHandle(tlv_context.file);
        tlv_context.file = INVALID_HANDLE_VALUE;
      }
      btstack_tlv_windows_deinit(&tlv_context);
      tlv_impl = nullptr;
    }
    set_state("stopped");
  }

  void complete_start(bool ok, const std::string& error = {}) {
    if (!ok) {
      set_state("error", error);
    }
    std::lock_guard<std::mutex> lock(mutex);
    stats.error = error;
    start_completed = true;
    started.notify_all();
  }

  void request_input_notification() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!stats.input_ready || stats.connection_handle == HCI_CON_HANDLE_INVALID || input_send_requested) return;
      input_send_requested = true;
      input_request_callback.callback = &request_input_on_btstack_thread;
      input_request_callback.context = this;
    }
    btstack_run_loop_execute_on_main_thread(&input_request_callback);
  }

  void update_input_ready() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!desired_active || stats.input_ready || !stats.input_notify_enabled || !stats.startup_final_response_sent) return;
      stats.input_ready = true;
    }
    record_event("input_ready");
    set_state("connected");
    request_input_notification();
  }

  void request_command_notification() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!desired_active || !stats.command_notify_enabled || stats.connection_handle == HCI_CON_HANDLE_INVALID || command_send_requested) return;
      command_send_requested = true;
      command_request_callback.callback = &request_command_on_btstack_thread;
      command_request_callback.context = this;
    }
    btstack_run_loop_execute_on_main_thread(&command_request_callback);
  }

  int clear_offline_pairing_files(std::string& error) {
    const std::filesystem::path dir = options.tlv_dir.empty()
        ? std::filesystem::current_path()
        : std::filesystem::path(options.tlv_dir);
    std::error_code ec;
    if (std::filesystem::exists(dir, ec) && std::filesystem::is_directory(dir, ec)) {
      for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) {
          error = "Failed to enumerate TLV directory: " + ec.message();
          set_last_error(error);
          return S2C_ERR_RUNTIME;
        }
        if (!entry.is_regular_file(ec)) continue;
        const std::string name = entry.path().filename().string();
        if (name.rfind("switch2con_", 0) == 0 && name.size() > 4 && name.compare(name.size() - 4, 4, ".tlv") == 0) {
          std::filesystem::remove(entry.path(), ec);
          if (ec) {
            error = "Failed to remove TLV file " + entry.path().string() + ": " + ec.message();
            set_last_error(error);
            return S2C_ERR_RUNTIME;
          }
        }
      }
    } else if (ec) {
      error = "Failed to access TLV directory: " + ec.message();
      set_last_error(error);
      return S2C_ERR_RUNTIME;
    }
    {
      std::lock_guard<std::mutex> lock(mutex);
      paired_host_address_le.fill(0);
      pairing_ltk_internal.fill(0);
      paired_host_address_set = false;
      pairing_ltk_set = false;
      stats.last_connection.clear();
    }
    codec.reset_pairing_state();
    record_event("pairing_cleared_offline");
    set_last_error("");
    return S2C_OK;
  }

  static void stop_on_btstack_thread(void* context) {
    auto* self = static_cast<Impl*>(context);
    self->stop_advertising_wake_watchdog();
    gap_advertisements_enable(0);
    hci_power_control(HCI_POWER_OFF);
    btstack_run_loop_trigger_exit();
    self->record_event("stop_requested");
  }

  static void control_on_btstack_thread(void* context) {
    auto* self = static_cast<Impl*>(context);
    ControlOp op = ControlOp::Pause;
    bool arg_allow_pairing = false;
    bool arg_wake = false;
    int arg_wake_delay = kDefaultWakeWatchdogMs;
    hci_con_handle_t handle = HCI_CON_HANDLE_INVALID;
    {
      std::lock_guard<std::mutex> lock(self->mutex);
      op = self->control_op;
      arg_allow_pairing = self->control_allow_pairing;
      arg_wake = self->control_wake_console;
      arg_wake_delay = self->control_wake_delay_ms;
      handle = self->stats.connection_handle;
    }

    int code = S2C_OK;
    std::string err;

    if (op == ControlOp::Wake) {
      if (handle != HCI_CON_HANDLE_INVALID) {
        code = S2C_ERR_ALREADY_CONNECTED;
        err = "Already connected to Switch 2 console.";
      } else {
        {
          std::lock_guard<std::mutex> lock(self->mutex);
          self->desired_active = true;
          self->wake_console_requested = false;
        }
        self->stop_advertising_wake_watchdog();
        self->raw_advertising_step = 0;
        btstack_run_loop_remove_timer(&self->advertising_timer);
        gap_advertisements_enable(0);
        self->set_state("wake_up");
        self->setup_advertising(true);
        self->set_state("advertising");
        self->record_event("explicit_wake_adv_triggered");
      }
    } else if (op == ControlOp::Pause) {
      {
        std::lock_guard<std::mutex> lock(self->mutex);
        self->desired_active = false;
        self->wake_console_requested = false;
      }
      self->lease_manager.clear();
      self->stop_advertising_wake_watchdog();
      self->raw_advertising_step = 0;
      btstack_run_loop_remove_timer(&self->advertising_timer);
      gap_advertisements_enable(0);
      if (handle != HCI_CON_HANDLE_INVALID) gap_disconnect(handle);
      self->set_state("paused");
      self->record_event("session_paused");
    } else if (op == ControlOp::Unpair) {
      {
        std::lock_guard<std::mutex> lock(self->mutex);
        self->desired_active = false;
        self->wake_console_requested = false;
      }
      self->lease_manager.clear();
      self->stop_advertising_wake_watchdog();
      self->raw_advertising_step = 0;
      btstack_run_loop_remove_timer(&self->advertising_timer);
      gap_advertisements_enable(0);
      if (handle != HCI_CON_HANDLE_INVALID) gap_disconnect(handle);
      self->clear_stored_pairing_info();
      self->codec.reset_pairing_state();
      self->set_state("paused");
      self->record_event("pairing_cleared");
    } else {
      // Resume
      {
        std::lock_guard<std::mutex> lock(self->mutex);
        self->desired_active = true;
        self->allow_pairing = arg_allow_pairing;
        self->wake_console_requested = arg_wake && arg_wake_delay > 0;
        self->wake_delay_ms = arg_wake_delay;
      }
      self->stop_advertising_wake_watchdog();
      self->raw_advertising_step = 0;
      btstack_run_loop_remove_timer(&self->advertising_timer);
      gap_advertisements_enable(0);

      if (arg_allow_pairing) {
        self->clear_stored_pairing_info();
        self->codec.reset_pairing_state();
      } else {
        self->load_stored_pairing_info();
      }

      if (handle == HCI_CON_HANDLE_INVALID) {
        const bool immediate_wake = arg_wake && arg_wake_delay == 0;
        if (immediate_wake) {
          self->set_state("wake_up");
        }
        self->setup_advertising(immediate_wake);
        self->set_state("advertising");
        if (arg_wake && arg_wake_delay > 0) {
          self->start_advertising_wake_watchdog();
        }
        self->record_event(std::string("session_resumed allow_pairing=") + (arg_allow_pairing ? "true" : "false")
            + " wake_console=" + (arg_wake ? "true" : "false"));
      } else {
        self->record_event("session_resume_active_connection");
      }
    }

    {
      std::lock_guard<std::mutex> lock(self->mutex);
      self->control_result_code = code;
      self->control_error = err;
      self->control_pending = false;
    }
    self->control_completed.notify_all();
  }

  static void request_input_on_btstack_thread(void* context) {
    auto* self = static_cast<Impl*>(context);
    hci_con_handle_t handle = HCI_CON_HANDLE_INVALID;
    {
      std::lock_guard<std::mutex> lock(self->mutex);
      handle = self->stats.connection_handle;
      if (!self->desired_active || !self->stats.input_ready || handle == HCI_CON_HANDLE_INVALID) {
        self->input_send_requested = false;
        return;
      }
      self->input_callback.callback = &send_input_on_btstack_thread;
      self->input_callback.context = self;
    }
    const uint8_t status = att_server_request_to_send_notification(&self->input_callback, handle);
    if (status != ERROR_CODE_SUCCESS) {
      std::lock_guard<std::mutex> lock(self->mutex);
      self->input_send_requested = false;
      self->stats.error = "BTstack input notify request failed with status " + std::to_string(status);
    }
  }

  static void request_command_on_btstack_thread(void* context) {
    auto* self = static_cast<Impl*>(context);
    hci_con_handle_t handle = HCI_CON_HANDLE_INVALID;
    {
      std::lock_guard<std::mutex> lock(self->mutex);
      handle = self->stats.connection_handle;
      if (!self->desired_active || !self->stats.command_notify_enabled || handle == HCI_CON_HANDLE_INVALID) {
        self->command_send_requested = false;
        return;
      }
      self->command_callback.callback = &send_command_on_btstack_thread;
      self->command_callback.context = self;
    }
    const uint8_t status = att_server_request_to_send_notification(&self->command_callback, handle);
    if (status != ERROR_CODE_SUCCESS) {
      std::lock_guard<std::mutex> lock(self->mutex);
      self->command_send_requested = false;
      self->stats.error = "BTstack command notify request failed with status " + std::to_string(status);
    }
  }

  static void send_input_on_btstack_thread(void* context) {
    auto* self = static_cast<Impl*>(context);
    std::vector<std::uint8_t> value;
    hci_con_handle_t handle = HCI_CON_HANDLE_INVALID;
    {
      std::lock_guard<std::mutex> lock(self->mutex);
      self->input_send_requested = false;
      handle = self->stats.connection_handle;
      value = self->stats.last_input_value;
    }
    if (handle == HCI_CON_HANDLE_INVALID || value.empty()) return;
    const uint8_t status = att_server_notify(handle, kInputValueHandle, value.data(), static_cast<std::uint16_t>(value.size()));
    std::uint64_t conn_notifies = 0;
    bool record_first_user_input = false;
    {
      std::lock_guard<std::mutex> lock(self->mutex);
      if (status == ERROR_CODE_SUCCESS) {
        self->stats.input_notify_count += 1;
        conn_notifies = self->input_notify_connection.fetch_add(1) + 1;
        if (self->pending_user_input_notify && !self->first_user_input_notify_recorded) {
          self->pending_user_input_notify = false;
          self->first_user_input_notify_recorded = true;
          record_first_user_input = true;
        }
      } else {
        self->stats.error = "BTstack input notify failed with status " + std::to_string(status);
      }
    }
    if (conn_notifies == 1) {
      self->record_event("first_input_notify");
    }
    if (record_first_user_input) {
      self->record_event("first_user_input_notify");
    }
  }

  static void send_command_on_btstack_thread(void* context) {
    auto* self = static_cast<Impl*>(context);
    std::vector<std::uint8_t> value;
    hci_con_handle_t handle = HCI_CON_HANDLE_INVALID;
    {
      std::lock_guard<std::mutex> lock(self->mutex);
      self->command_send_requested = false;
      handle = self->stats.connection_handle;
      if (!self->command_response_queue.empty()) {
        value = std::move(self->command_response_queue.front());
        self->command_response_queue.pop_front();
      }
    }
    if (handle == HCI_CON_HANDLE_INVALID || value.empty()) return;
    const uint8_t status = att_server_notify(handle, kCommandResponseHandle, value.data(), static_cast<std::uint16_t>(value.size()));
    bool final_response_sent = false;
    bool has_more = false;
    {
      std::lock_guard<std::mutex> lock(self->mutex);
      if (status == ERROR_CODE_SUCCESS) {
        self->stats.command_notify_count += 1;
        final_response_sent = value.size() >= 18
            && value[14] == 0x18 && value[15] == 0x01 && value[16] == 0x01 && value[17] == 0x01;
        if (final_response_sent) self->stats.startup_final_response_sent = true;
      } else {
        self->stats.error = "BTstack command notify failed with status " + std::to_string(status);
      }
      has_more = !self->command_response_queue.empty();
    }
    if (final_response_sent) self->update_input_ready();
    if (has_more) self->request_command_notification();
  }

  static std::uint16_t read_callback(hci_con_handle_t, std::uint16_t handle, std::uint16_t offset, std::uint8_t* buffer, std::uint16_t buffer_size) {
    auto* self = active();
    if (!self) return 0;
    std::vector<std::uint8_t> value;
    if (handle == kHandleOffset + 0x0003) {
      const std::uint16_t write_handle = kHandleOffset + 0x0005;
      const std::uint16_t declaration_handle = static_cast<std::uint16_t>(write_handle - 1);
      value = bytes({
          static_cast<std::uint8_t>(declaration_handle & 0xff),
          static_cast<std::uint8_t>(declaration_handle >> 8),
          static_cast<std::uint8_t>(write_handle & 0xff),
          static_cast<std::uint8_t>(write_handle >> 8),
          0x01, 0x01, 0x00});
    } else if (handle == kInputValueHandle) {
      std::lock_guard<std::mutex> lock(self->mutex);
      value = self->stats.last_input_value;
    } else if (handle == kCommandResponseHandle) {
      std::lock_guard<std::mutex> lock(self->mutex);
      value = self->stats.last_command_value;
    }
    return att_read_callback_handle_blob(value.data(), static_cast<std::uint16_t>(value.size()), offset, buffer, buffer_size);
  }

  static int write_callback(hci_con_handle_t, std::uint16_t handle, std::uint16_t transaction_mode,
      std::uint16_t, std::uint8_t* buffer, std::uint16_t buffer_size) {
    if (transaction_mode != ATT_TRANSACTION_MODE_NONE) return 0;
    auto* self = active();
    if (!self) return 0;
    std::vector<std::uint8_t> payload(buffer, buffer + buffer_size);
    {
      std::lock_guard<std::mutex> lock(self->mutex);
      self->stats.write_count += 1;
    }
    if (handle == kVibrationWriteHandle) {
      Ns2Pro2Vibration vibration;
      if (Ns2Pro2Codec::decode_vibration(payload, vibration)) {
        {
          std::lock_guard<std::mutex> lock(self->mutex);
          self->stats.rumble_sequence += 1;
          self->stats.rumble_left_motor = vibration.left_motor;
          self->stats.rumble_right_motor = vibration.right_motor;
          const RumbleEvent event{
              self->stats.rumble_sequence,
              self->stats.rumble_epoch,
              elapsed_us(self->stats.connection_started_at),
              vibration.left_motor,
              vibration.right_motor};
          if (self->rumble_events.size() >= kRumbleQueueCapacity) {
            self->rumble_events.clear();
            self->stats.rumble_overflow_count += 1;
            self->rumble_events.push_back(RumbleEvent{
                event.sequence, event.epoch, event.timestamp_us, 0.0, 0.0});
          }
          self->rumble_events.push_back(event);
        }
        self->rumble_available.notify_one();
      }
      return 0;
    }
    auto diagnostic_payload = payload;
    if (handle == kCommandWriteHandle && diagnostic_payload.size() >= 0x21 + 4) {
      diagnostic_payload.erase(diagnostic_payload.begin(), diagnostic_payload.begin() + 0x21);
    }
    self->record_event("write handle=" + hex_word(handle)
        + " size=" + std::to_string(payload.size())
        + " data=" + hex_preview(diagnostic_payload, std::min<std::size_t>(diagnostic_payload.size(), 9)));
    if (handle == kInputCccdHandle) {
      const bool enabled = buffer_size >= 2 && little_endian_read_16(buffer, 0) == GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION;
      {
        std::lock_guard<std::mutex> lock(self->mutex);
        self->stats.input_notify_enabled = enabled;
        if (!enabled) self->stats.input_ready = false;
      }
      self->record_event(enabled ? "input_notify_enabled" : "input_notify_disabled");
      if (enabled) self->update_input_ready();
      else self->set_state("le_connected");
      return 0;
    }
    if (handle == kCommandResponseCccdHandle) {
      const bool enabled = buffer_size >= 2 && little_endian_read_16(buffer, 0) == GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION;
      {
        std::lock_guard<std::mutex> lock(self->mutex);
        self->stats.command_notify_enabled = enabled;
      }
      self->record_event(enabled ? "command_notify_enabled" : "command_notify_disabled");
      return 0;
    }
    if (handle == kCommandWriteHandle) {
      std::vector<std::uint8_t> response = self->codec.process_command(std::move(payload));
      {
        std::lock_guard<std::mutex> lock(self->mutex);
        self->stats.command_notify_enabled = true;
        self->stats.last_command_value = response;
        if (!response.empty()) {
          self->command_response_queue.push_back(response);
        }
      }
      Ns2Pro2PairingInfo pairing_info;
      if (self->codec.take_pairing_info(pairing_info)) {
        bd_addr_t host_addr;
        bd_addr_from_le(pairing_info.peer_address_le, host_addr);
        self->store_pairing_info(pairing_info);
        self->record_event(std::string("pairing_complete host=") + bd_addr_to_str(host_addr));
        std::lock_guard<std::mutex> lock(self->mutex);
        self->stats.pairing_complete_count += 1;
      }
      if (!response.empty()) {
        self->record_event("command_response " + hex_preview(response));
        self->request_command_notification();
      }
    }
    return 0;
  }

  void push_disconnect_rumble_reset_locked() {
    if (stats.connection_handle == HCI_CON_HANDLE_INVALID) return;
    stats.rumble_epoch += 1;
    stats.rumble_sequence += 1;
    stats.rumble_left_motor = 0.0;
    stats.rumble_right_motor = 0.0;
    rumble_events.clear();
    rumble_events.push_back(RumbleEvent{
        stats.rumble_sequence,
        stats.rumble_epoch,
        elapsed_us(stats.connection_started_at),
        0.0,
        0.0});
  }

  bool reset_connection_state_locked() {
    const bool was_connected = stats.connection_handle != HCI_CON_HANDLE_INVALID;
    push_disconnect_rumble_reset_locked();
    stats.connection_handle = HCI_CON_HANDLE_INVALID;
    stats.input_notify_enabled = false;
    stats.input_ready = false;
    stats.startup_final_response_sent = false;
    stats.command_notify_enabled = false;
    stats.connection_parameter_update_sent = false;
    command_response_queue.clear();
    input_send_requested = false;
    command_send_requested = false;
    pending_user_input_notify = false;
    first_user_input_notify_recorded = false;
    imu_omitted_chart = 0;
    last_imu_report_at = {};
    last_imu_tick800 = 0;
    return was_connected;
  }

  static void packet_handler(std::uint8_t packet_type, std::uint16_t, std::uint8_t* packet, std::uint16_t size) {
    if (packet_type != HCI_EVENT_PACKET) return;
    auto* self = active();
    if (!self) return;
    switch (hci_event_packet_get_type(packet)) {
      case HCI_EVENT_COMMAND_COMPLETE:
        {
          const std::uint16_t opcode = hci_event_command_complete_get_command_opcode(packet);
          const char* name = advertising_command_name(opcode);
          if (name && size > OFFSET_OF_DATA_IN_COMMAND_COMPLETE) {
            const auto status = packet[OFFSET_OF_DATA_IN_COMMAND_COMPLETE];
            self->record_event(std::string(name) + " complete status=" + std::to_string(status));
            if (opcode == hci_le_read_advertising_channel_tx_power.opcode
                && status == ERROR_CODE_SUCCESS
                && size > OFFSET_OF_DATA_IN_COMMAND_COMPLETE + 1) {
              self->record_event("adv_tx_power_dbm=" + std::to_string(static_cast<int>(static_cast<std::int8_t>(packet[OFFSET_OF_DATA_IN_COMMAND_COMPLETE + 1]))));
            }
            if (self->is_desired_active()
                && self->raw_advertising_step > 0
                && (opcode == hci_le_set_advertise_enable.opcode
                    || opcode == hci_le_set_advertising_parameters.opcode
                    || opcode == hci_le_set_advertising_data.opcode
                    || opcode == hci_le_set_scan_response_data.opcode
                    || opcode == hci_le_read_advertising_channel_tx_power.opcode)) {
              self->request_next_raw_advertising_command();
            }
          }
        }
        break;
      case HCI_EVENT_COMMAND_STATUS:
        {
          const char* name = advertising_command_name(hci_event_command_status_get_command_opcode(packet));
          if (name) {
            self->record_event(std::string(name) + " status=" + std::to_string(hci_event_command_status_get_status(packet)));
          }
        }
        break;
      case BTSTACK_EVENT_STATE:
        if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
          bd_addr_t local_addr;
          gap_local_bd_addr(local_addr);
          const std::string local_addr_text = bd_addr_to_str(local_addr);
          self->codec.set_controller_address(bd_addr_to_le(local_addr));

          char tlv_name[96] = {};
          std::snprintf(tlv_name, sizeof(tlv_name), "switch2con_%s.tlv", bd_addr_to_str_with_delimiter(local_addr, '-'));
          const std::filesystem::path tlv_dir = self->options.tlv_dir.empty()
              ? std::filesystem::current_path()
              : std::filesystem::path(self->options.tlv_dir);
          std::error_code ec;
          std::filesystem::create_directories(tlv_dir, ec);
          self->tlv_path = (tlv_dir / tlv_name).string();
          self->record_event("tlv_path=" + self->tlv_path);

          self->tlv_impl = btstack_tlv_windows_init_instance(&self->tlv_context, self->tlv_path.c_str());
          btstack_tlv_set_instance(self->tlv_impl, &self->tlv_context);
          le_device_db_tlv_configure(self->tlv_impl, &self->tlv_context);

          if (self->allow_pairing) {
            self->clear_stored_pairing_info();
          } else {
            self->load_stored_pairing_info();
          }
          const bool immediate_wake = self->wake_console_requested && self->wake_delay_ms == 0;
          if (immediate_wake) {
            self->wake_console_requested = false;
            self->set_state("wake_up");
          }
          self->setup_advertising(immediate_wake);
          {
            std::lock_guard<std::mutex> lock(self->mutex);
            self->stats.stack_working = true;
            self->stats.local_address = local_addr_text;
          }
          self->set_state("advertising");
          if (self->wake_console_requested && self->wake_delay_ms > 0) {
            self->start_advertising_wake_watchdog();
          }
          self->record_event("hci_working advertising_addr=" + local_addr_text);
          self->clear_startup_stack_errors();
          self->complete_start(true);
        } else if (btstack_event_state_get_state(packet) == HCI_STATE_OFF) {
          self->record_event("hci_off");
        }
        break;
      case HCI_EVENT_META_GAP:
        if (hci_event_gap_meta_get_subevent_code(packet) == GAP_SUBEVENT_LE_CONNECTION_COMPLETE) {
          const std::uint8_t status = gap_subevent_le_connection_complete_get_status(packet);
          const hci_con_handle_t handle = gap_subevent_le_connection_complete_get_connection_handle(packet);
          const std::uint16_t interval = gap_subevent_le_connection_complete_get_conn_interval(packet);
          bd_addr_t peer_addr;
          gap_subevent_le_connection_complete_get_peer_address(packet, peer_addr);
          const std::string peer_addr_text = bd_addr_to_str(peer_addr);
          if (status != ERROR_CODE_SUCCESS) {
            self->record_event("le_connect_failed status=" + std::to_string(status) + " peer=" + peer_addr_text);
            if (self->is_desired_active()) {
              self->set_state("advertising");
              self->start_advertising_wake_watchdog();
            } else {
              self->set_state("paused");
            }
            break;
          }
          {
            std::lock_guard<std::mutex> lock(self->mutex);
            self->raw_advertising_step = 0;
            self->le_connection_established = true;
            self->pending_user_input_notify = false;
            self->first_user_input_notify_recorded = false;
            self->stats.connection_handle = handle;
            self->stats.connection_started_at = std::chrono::steady_clock::now();
            self->reset_connection_traffic();
            self->stats.rumble_epoch += 1;
            self->stats.input_ready = false;
            self->stats.startup_final_response_sent = false;
            self->stats.last_command_value.clear();
            self->command_response_queue.clear();
            self->stats.actual_interval = interval;
            self->stats.fast_interval_ok = interval == 4;
            self->stats.last_connection = peer_addr_text;
            self->wake_console_requested = false;
          }
          self->last_disconnected_handle = HCI_CON_HANDLE_INVALID;
          self->stop_advertising_wake_watchdog();
          const bool active = self->is_desired_active();
          self->set_state(active ? "le_connected" : "paused", {}, peer_addr_text);
          if (active) gap_request_connection_parameter_update(handle, 4, 4, 0, 400);
          else gap_disconnect(handle);
          {
            std::lock_guard<std::mutex> lock(self->mutex);
            self->stats.connection_parameter_update_sent = active;
          }
          self->record_event("le_connected status=" + std::to_string(status)
              + " handle=" + std::to_string(handle)
              + " peer=" + peer_addr_text
              + " interval_units=" + std::to_string(interval));
        }
        break;
      case HCI_EVENT_LE_META:
        if (hci_event_le_meta_get_subevent_code(packet) == HCI_SUBEVENT_LE_CONNECTION_UPDATE_COMPLETE) {
          const std::uint8_t status = hci_subevent_le_connection_update_complete_get_status(packet);
          const std::uint16_t interval = hci_subevent_le_connection_update_complete_get_conn_interval(packet);
          {
            std::lock_guard<std::mutex> lock(self->mutex);
            self->stats.actual_interval = interval;
            self->stats.fast_interval_ok = status == ERROR_CODE_SUCCESS && interval == 4;
          }
          self->record_event("conn_update status=" + std::to_string(status) + " interval_units=" + std::to_string(interval));
        } else if (hci_event_le_meta_get_subevent_code(packet) == HCI_SUBEVENT_LE_DATA_LENGTH_CHANGE) {
          if (size >= 13) {
            self->record_event("dle_change max_tx_octets="
                + std::to_string(hci_subevent_le_data_length_change_get_max_tx_octets(packet))
                + " max_tx_time=" + std::to_string(hci_subevent_le_data_length_change_get_max_tx_time(packet))
                + " max_rx_octets=" + std::to_string(hci_subevent_le_data_length_change_get_max_rx_octets(packet))
                + " max_rx_time=" + std::to_string(hci_subevent_le_data_length_change_get_max_rx_time(packet)));
          }
        } else if (hci_event_le_meta_get_subevent_code(packet) == HCI_SUBEVENT_LE_PHY_UPDATE_COMPLETE) {
          if (size >= 8) {
            self->record_event("phy_update status="
                + std::to_string(hci_subevent_le_phy_update_complete_get_status(packet))
                + " tx_phy=" + std::to_string(hci_subevent_le_phy_update_complete_get_tx_phy(packet))
                + " rx_phy=" + std::to_string(packet[7]));
          }
        } else if (hci_event_le_meta_get_subevent_code(packet) == HCI_SUBEVENT_LE_LONG_TERM_KEY_REQUEST) {
          const auto* random = hci_subevent_le_long_term_key_request_get_random_number(packet);
          const auto random_value = std::vector<std::uint8_t>(random, random + 8);
          self->record_event("ltk_request handle="
              + std::to_string(hci_subevent_le_long_term_key_request_get_connection_handle(packet))
              + " ediv=" + hex_word(hci_subevent_le_long_term_key_request_get_encryption_diversifier(packet))
              + " rand=" + hex_preview(random_value, random_value.size()));
        }
        break;
      case HCI_EVENT_DISCONNECTION_COMPLETE:
        {
          const std::uint8_t status = hci_event_disconnection_complete_get_status(packet);
          const std::uint8_t reason = hci_event_disconnection_complete_get_reason(packet);
          const hci_con_handle_t handle = hci_event_disconnection_complete_get_connection_handle(packet);
          bool had_established_connection = false;
          {
            std::lock_guard<std::mutex> lock(self->mutex);
            had_established_connection = self->le_connection_established;
            self->le_connection_established = false;
          }
          if (!had_established_connection) {
            self->record_event("stale_hci_disconnected status=" + std::to_string(status)
                + " reason=0x" + hex_preview(bytes({reason}))
                + " handle=" + std::to_string(handle));
            g_stack_log.flush();
            break;
          }
          if (handle == self->last_disconnected_handle) {
            self->record_event("duplicate_hci_disconnected handle=" + std::to_string(handle));
            break;
          }
          self->last_disconnected_handle = handle;
          std::int64_t connection_ms = 0;
          bool rumble_reset = false;
          bool stack_working = false;
          {
            std::lock_guard<std::mutex> lock(self->mutex);
            connection_ms = elapsed_ms(self->stats.connection_started_at);
            rumble_reset = self->reset_connection_state_locked();
            stack_working = self->stats.stack_working;
          }
          self->codec.reset_feature_state();
          if (rumble_reset) self->rumble_available.notify_one();
          const auto connection_acl_in = self->acl_in_connection.load();
          const auto connection_acl_out = self->acl_out_connection.load();
          const auto connection_input_notifies = self->input_notify_connection.load();
          const bool active = self->is_desired_active();
          self->set_state(active ? "advertising" : "paused");
          if (active) self->start_advertising_wake_watchdog();
          self->record_event("hci_disconnected status=" + std::to_string(status)
              + " reason=0x" + hex_preview(bytes({reason}))
              + " handle=" + std::to_string(handle)
              + " connection_ms=" + std::to_string(connection_ms)
              + " acl_in=" + std::to_string(connection_acl_in)
              + " acl_out=" + std::to_string(connection_acl_out)
              + " input_notifies=" + std::to_string(connection_input_notifies));
          if (connection_acl_in == 0 && connection_ms >= kAclRxStallMinConnectionMs) {
            self->acl_rx_stall_count.fetch_add(1);
            const auto ago_ms = self->last_acl_in_ago_ms();
            self->record_event("acl_rx_stall connection_ms=" + std::to_string(connection_ms)
                + " acl_out=" + std::to_string(connection_acl_out)
                + " hci_events=" + std::to_string(self->event_in_total.load())
                + " last_acl_in_ago_ms=" + std::to_string(ago_ms));
          }
          g_stack_log.flush();
          if (active && stack_working) self->setup_advertising();
        }
        break;
      case ATT_EVENT_DISCONNECTED:
        {
          bool had_connection = false;
          bool stack_working = false;
          {
            std::lock_guard<std::mutex> lock(self->mutex);
            had_connection = self->reset_connection_state_locked();
            stack_working = self->stats.stack_working;
          }
          self->codec.reset_feature_state();
          if (had_connection) {
            self->rumble_available.notify_one();
            if (self->is_desired_active()) {
              self->set_state("advertising");
              if (stack_working) self->setup_advertising();
              self->start_advertising_wake_watchdog();
            } else {
              self->set_state("paused");
            }
          }
          self->record_event("att_disconnected");
        }
        break;
      case ATT_EVENT_CONNECTED:
        {
          self->codec.reset_feature_state();
          std::lock_guard<std::mutex> lock(self->mutex);
          self->raw_advertising_step = 0;
          self->stats.connection_handle = att_event_connected_get_handle(packet);
          self->imu_omitted_chart = 0;
          self->last_imu_report_at = {};
          self->last_imu_tick800 = 0;
          self->wake_console_requested = false;
        }
        self->stop_advertising_wake_watchdog();
        if (self->is_desired_active()) {
          self->set_state("le_connected");
        } else {
          gap_disconnect(att_event_connected_get_handle(packet));
          self->set_state("paused");
        }
        break;
      case SM_EVENT_JUST_WORKS_REQUEST:
        sm_just_works_confirm(sm_event_just_works_request_get_handle(packet));
        self->record_event("sm_just_works_confirmed");
        break;
      case SM_EVENT_NUMERIC_COMPARISON_REQUEST:
        sm_numeric_comparison_confirm(sm_event_numeric_comparison_request_get_handle(packet));
        self->record_event("sm_numeric_comparison_confirmed");
        break;
      case SM_EVENT_PAIRING_COMPLETE:
        if (sm_event_pairing_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
          std::lock_guard<std::mutex> lock(self->mutex);
          self->stats.pairing_complete_count += 1;
        } else {
          std::lock_guard<std::mutex> lock(self->mutex);
          self->stats.pairing_error_count += 1;
          self->stats.error = "SM pairing failed with status " + std::to_string(sm_event_pairing_complete_get_status(packet));
        }
        break;
      default:
        break;
    }
  }
#endif
};

BtstackNs2Runtime::BtstackNs2Runtime(SessionOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

BtstackNs2Runtime::~BtstackNs2Runtime() = default;

int BtstackNs2Runtime::start(std::string& error) {
#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  return impl_->start(error);
#else
  error = "BTstack WinUSB runtime is not available in this build.";
  return S2C_ERR_RUNTIME;
#endif
}

int BtstackNs2Runtime::connect(bool arg_allow_pairing, bool arg_wake_console, int arg_wake_delay_ms, std::string& error) {
#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  if (!has_started()) {
    {
      std::lock_guard<std::mutex> lock(impl_->mutex);
      impl_->allow_pairing = arg_allow_pairing;
      impl_->wake_console_requested = arg_wake_console;
      impl_->wake_delay_ms = std::clamp(arg_wake_delay_ms, 0, 60000);
    }
    return impl_->start(error);
  }
  return resume(arg_allow_pairing, arg_wake_console, arg_wake_delay_ms, error);
#else
  (void)arg_allow_pairing;
  (void)arg_wake_console;
  (void)arg_wake_delay_ms;
  error = "BTstack WinUSB runtime is not available in this build.";
  return S2C_ERR_RUNTIME;
#endif
}

int BtstackNs2Runtime::pause(std::string& error) {
#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  return impl_->execute_control(Impl::ControlOp::Pause, false, false, 0, error);
#else
  error = "BTstack WinUSB runtime is not available in this build.";
  return S2C_ERR_RUNTIME;
#endif
}

int BtstackNs2Runtime::resume(bool allow_pairing, bool wake_console, int wake_delay_ms, std::string& error) {
#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  return impl_->execute_control(Impl::ControlOp::Resume, allow_pairing, wake_console, wake_delay_ms, error);
#else
  error = "BTstack WinUSB runtime is not available in this build.";
  return S2C_ERR_RUNTIME;
#endif
}

int BtstackNs2Runtime::wake(std::string& error) {
#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  return impl_->execute_control(Impl::ControlOp::Wake, false, true, 0, error);
#else
  error = "BTstack WinUSB runtime is not available in this build.";
  return S2C_ERR_RUNTIME;
#endif
}

int BtstackNs2Runtime::unpair(std::string& error) {
#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  if (!has_started()) {
    return impl_->clear_offline_pairing_files(error);
  }
  return impl_->execute_control(Impl::ControlOp::Unpair, false, false, 0, error);
#else
  error = "BTstack WinUSB runtime is not available in this build.";
  return S2C_ERR_RUNTIME;
#endif
}

void BtstackNs2Runtime::stop() {
#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  impl_->stop();
#endif
}

bool BtstackNs2Runtime::has_started() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->start_requested || g_active.load() == impl_.get();
}

bool BtstackNs2Runtime::is_input_ready() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->stats.input_ready;
}

std::string BtstackNs2Runtime::state_name() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->stats.state;
}

int BtstackNs2Runtime::submit_input(
    const ControllerInput& input,
    std::optional<int> lease_ms,
    const std::string& source,
    std::string& error) {
#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  return impl_->submit_input(input, lease_ms, source, error);
#else
  error = "BTstack WinUSB runtime is not available in this build.";
  return S2C_ERR_RUNTIME;
#endif
}

int BtstackNs2Runtime::neutralize(std::string& error) {
#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  return impl_->neutralize(error);
#else
  error = "BTstack WinUSB runtime is not available in this build.";
  return S2C_ERR_RUNTIME;
#endif
}

nlohmann::json BtstackNs2Runtime::status_json() const {
  return impl_->status_json();
}

nlohmann::json BtstackNs2Runtime::input_json() const {
  return impl_->input_json();
}

nlohmann::json BtstackNs2Runtime::rumble_json() const {
  return impl_->rumble_json();
}

nlohmann::json BtstackNs2Runtime::diagnostics_json() const {
  return impl_->diagnostics_json();
}

int BtstackNs2Runtime::wait_rumble_events(
    RumbleEvent* out_events,
    int capacity,
    int timeout_ms,
    std::uint64_t* out_overflow_count) {
  return impl_->wait_rumble_events(out_events, capacity, timeout_ms, out_overflow_count);
}

void BtstackNs2Runtime::set_state_callback(StateCallback callback) {
  std::lock_guard<std::mutex> lock(impl_->callback_mutex);
  impl_->state_callback = std::move(callback);
}

std::string BtstackNs2Runtime::last_error() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->last_error;
}

bool BtstackNs2Runtime::is_available() noexcept {
#if defined(SWITCH2CON_HAS_BTSTACK) && defined(_WIN32)
  return true;
#else
  return false;
#endif
}

}  // namespace switch2con
