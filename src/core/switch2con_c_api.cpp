#include "switch2con.h"

#include "btstack_ns2_runtime.h"
#include "input_lease.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

struct s2c_session {
  explicit s2c_session(switch2con::SessionOptions opts)
      : runtime(std::make_unique<switch2con::BtstackNs2Runtime>(std::move(opts))) {}

  std::unique_ptr<switch2con::BtstackNs2Runtime> runtime;
  mutable std::mutex error_mutex;
  std::string last_error;
};

namespace {

constexpr int kMaxRumbleBatch = 64;

int write_utf8(const std::string& text, char* buf, int buf_len) {
  if (!buf || buf_len <= 0) return S2C_ERR_BUFFER_TOO_SMALL;
  if (static_cast<int>(text.size()) + 1 > buf_len) {
    const int copy_len = buf_len - 1;
    if (copy_len > 0) {
      std::memcpy(buf, text.data(), static_cast<std::size_t>(copy_len));
    }
    buf[copy_len] = '\0';
    return S2C_ERR_BUFFER_TOO_SMALL;
  }
  std::memcpy(buf, text.data(), text.size());
  buf[text.size()] = '\0';
  return S2C_OK;
}

void set_error(s2c_session_t session, const std::string& message) {
  if (!session) return;
  std::lock_guard<std::mutex> lock(session->error_mutex);
  session->last_error = message;
}

}  // namespace

extern "C" {

int s2c_create(const s2c_options* options, s2c_session_t* out_session) {
  if (!options || !out_session) return S2C_ERR_INVALID_ARGUMENT;
  *out_session = nullptr;
  try {
    switch2con::SessionOptions opts;
    opts.firmware_dir = options->firmware_dir ? options->firmware_dir : "";
    opts.tlv_dir = options->tlv_dir ? options->tlv_dir : "";
    opts.log_path = options->log_path ? options->log_path : "";
    opts.allow_pairing = options->allow_pairing != 0;
    opts.wake_console = options->wake_console != 0;
    opts.wake_delay_ms = options->wake_delay_ms >= 0 ? options->wake_delay_ms : 10000;
    *out_session = new s2c_session(std::move(opts));
    return S2C_OK;
  } catch (...) {
    return S2C_ERR_RUNTIME;
  }
}

int s2c_start(s2c_session_t session) {
  if (!session || !session->runtime) return S2C_ERR_INVALID_ARGUMENT;
  try {
    std::string err;
    const int code = session->runtime->start(err);
    set_error(session, err);
    return code;
  } catch (...) {
    set_error(session, "Unexpected runtime exception.");
    return S2C_ERR_RUNTIME;
  }
}

int s2c_pause(s2c_session_t session) {
  if (!session || !session->runtime) return S2C_ERR_INVALID_ARGUMENT;
  try {
    std::string err;
    const int code = session->runtime->pause(err);
    set_error(session, err);
    return code;
  } catch (...) {
    set_error(session, "Unexpected runtime exception.");
    return S2C_ERR_RUNTIME;
  }
}

int s2c_resume(s2c_session_t session, int allow_pairing, int wake_console, int wake_delay_ms) {
  if (!session || !session->runtime) return S2C_ERR_INVALID_ARGUMENT;
  try {
    std::string err;
    const int code = session->runtime->resume(allow_pairing != 0, wake_console != 0, wake_delay_ms, err);
    set_error(session, err);
    return code;
  } catch (...) {
    set_error(session, "Unexpected runtime exception.");
    return S2C_ERR_RUNTIME;
  }
}

int s2c_wake(s2c_session_t session) {
  if (!session || !session->runtime) return S2C_ERR_INVALID_ARGUMENT;
  try {
    std::string err;
    const int code = session->runtime->wake(err);
    set_error(session, err);
    return code;
  } catch (...) {
    set_error(session, "Unexpected runtime exception.");
    return S2C_ERR_RUNTIME;
  }
}

int s2c_unpair(s2c_session_t session) {
  if (!session || !session->runtime) return S2C_ERR_INVALID_ARGUMENT;
  try {
    std::string err;
    const int code = session->runtime->unpair(err);
    set_error(session, err);
    return code;
  } catch (...) {
    set_error(session, "Unexpected runtime exception.");
    return S2C_ERR_RUNTIME;
  }
}

int s2c_stop(s2c_session_t session) {
  if (!session || !session->runtime) return S2C_ERR_INVALID_ARGUMENT;
  try {
    session->runtime->stop();
    set_error(session, "");
    return S2C_OK;
  } catch (...) {
    set_error(session, "Unexpected runtime exception.");
    return S2C_ERR_RUNTIME;
  }
}

void s2c_destroy(s2c_session_t session) {
  delete session;
}

int s2c_submit_input(s2c_session_t session, const s2c_input* input, const char* source) {
  return s2c_submit_input_ex(session, input, nullptr, source);
}

int s2c_submit_input_ex(
    s2c_session_t session,
    const s2c_input* input,
    const s2c_imu* imu,
    const char* source) {
  if (!session || !session->runtime || !input) return S2C_ERR_INVALID_ARGUMENT;
  try {
    std::optional<int> lease_ms;
    if (input->lease_ms != 0) {
      if (input->lease_ms < 0 || !switch2con::is_valid_lease_ms(input->lease_ms)) {
        set_error(session, "leaseMs must be an integer from 50 through 600.");
        return S2C_ERR_INVALID_LEASE;
      }
      lease_ms = input->lease_ms;
    }
    const auto converted = switch2con::controller_input_from_c_ex(*input, imu);
    std::string err;
    const int code = session->runtime->submit_input(converted, lease_ms, source ? source : "c_api", err);
    set_error(session, err);
    return code;
  } catch (...) {
    set_error(session, "Unexpected runtime exception.");
    return S2C_ERR_RUNTIME;
  }
}

int s2c_neutralize(s2c_session_t session) {
  if (!session || !session->runtime) return S2C_ERR_INVALID_ARGUMENT;
  try {
    std::string err;
    const int code = session->runtime->neutralize(err);
    set_error(session, err);
    return code;
  } catch (...) {
    set_error(session, "Unexpected runtime exception.");
    return S2C_ERR_RUNTIME;
  }
}

int s2c_get_status_json(s2c_session_t session, char* buf, int buf_len) {
  if (!session || !session->runtime) return S2C_ERR_INVALID_ARGUMENT;
  try {
    return write_utf8(session->runtime->status_json().dump(), buf, buf_len);
  } catch (...) {
    return S2C_ERR_RUNTIME;
  }
}

int s2c_get_diagnostics_json(s2c_session_t session, char* buf, int buf_len) {
  if (!session || !session->runtime) return S2C_ERR_INVALID_ARGUMENT;
  try {
    return write_utf8(session->runtime->diagnostics_json().dump(), buf, buf_len);
  } catch (...) {
    return S2C_ERR_RUNTIME;
  }
}

int s2c_wait_rumble_events(
    s2c_session_t session,
    s2c_rumble_event* out_events,
    int capacity,
    int timeout_ms,
    int* out_count) {
  if (!session || !session->runtime || !out_events || capacity <= 0 || !out_count) {
    return S2C_ERR_INVALID_ARGUMENT;
  }
  try {
    const int batch_cap = std::min(capacity, kMaxRumbleBatch);
    std::array<switch2con::RumbleEvent, kMaxRumbleBatch> batch{};
    const int count = session->runtime->wait_rumble_events(batch.data(), batch_cap, timeout_ms, nullptr);
    for (int i = 0; i < count; ++i) {
      out_events[i] = s2c_rumble_event{
          batch[i].sequence,
          batch[i].epoch,
          batch[i].timestamp_us,
          batch[i].left_motor,
          batch[i].right_motor};
    }
    *out_count = count;
    return S2C_OK;
  } catch (...) {
    return S2C_ERR_RUNTIME;
  }
}

int s2c_get_last_error(s2c_session_t session, char* buf, int buf_len) {
  if (!session) return S2C_ERR_INVALID_ARGUMENT;
  try {
    std::lock_guard<std::mutex> lock(session->error_mutex);
    const std::string msg = !session->last_error.empty()
        ? session->last_error
        : (session->runtime ? session->runtime->last_error() : std::string{});
    return write_utf8(msg, buf, buf_len);
  } catch (...) {
    return S2C_ERR_RUNTIME;
  }
}

}  // extern "C"
