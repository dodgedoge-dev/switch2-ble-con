#pragma once

#include <stdint.h>

#if defined(_WIN32) && defined(S2C_SHARED)
#ifdef S2C_EXPORTS
#define S2C_API __declspec(dllexport)
#else
#define S2C_API __declspec(dllimport)
#endif
#else
#define S2C_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct s2c_session* s2c_session_t;

enum s2c_error_code {
  S2C_OK = 0,
  S2C_ERR_INVALID_ARGUMENT = 1,
  S2C_ERR_BUFFER_TOO_SMALL = 2,
  S2C_ERR_RUNTIME = 3,
  S2C_ERR_FIRMWARE_MISSING = 4,
  S2C_ERR_NOT_STARTED = 5,
  S2C_ERR_ALREADY_CONNECTED = 6,
  S2C_ERR_INVALID_LEASE = 7,
  S2C_ERR_TIMEOUT = 8
};

enum s2c_button_mask {
  S2C_BTN_B = 1u << 0,
  S2C_BTN_A = 1u << 1,
  S2C_BTN_Y = 1u << 2,
  S2C_BTN_X = 1u << 3,
  S2C_BTN_R = 1u << 4,
  S2C_BTN_ZR = 1u << 5,
  S2C_BTN_PLUS = 1u << 6,
  S2C_BTN_R_STICK_PRESS = 1u << 7,
  S2C_BTN_DPAD_DOWN = 1u << 8,
  S2C_BTN_DPAD_RIGHT = 1u << 9,
  S2C_BTN_DPAD_LEFT = 1u << 10,
  S2C_BTN_DPAD_UP = 1u << 11,
  S2C_BTN_L = 1u << 12,
  S2C_BTN_ZL = 1u << 13,
  S2C_BTN_MINUS = 1u << 14,
  S2C_BTN_L_STICK_PRESS = 1u << 15,
  S2C_BTN_HOME = 1u << 16,
  S2C_BTN_CAPTURE = 1u << 17,
  S2C_BTN_GR = 1u << 18,
  S2C_BTN_GL = 1u << 19,
  S2C_BTN_C = 1u << 20
};

typedef struct s2c_options {
  const char* firmware_dir;
  const char* tlv_dir;
  const char* log_path;
  int allow_pairing;
  int wake_console;
  int wake_delay_ms;
} s2c_options;

typedef struct s2c_input {
  uint32_t buttons;
  int16_t lx;
  int16_t ly;
  int16_t rx;
  int16_t ry;
  int32_t lease_ms;
} s2c_input;

typedef struct s2c_imu {
  int enabled;
  float qw;
  float qx;
  float qy;
  float qz;
  float accel_x;
  float accel_y;
  float accel_z;
  uint16_t tick800;
  uint8_t elapsed_ticks;
} s2c_imu;

typedef struct s2c_rumble_event {
  uint64_t sequence;
  uint64_t epoch;
  int64_t timestamp_us;
  double left_motor;
  double right_motor;
} s2c_rumble_event;

S2C_API int s2c_create(const s2c_options* options, s2c_session_t* out_session);
S2C_API int s2c_start(s2c_session_t session);
S2C_API int s2c_pause(s2c_session_t session);
S2C_API int s2c_resume(s2c_session_t session, int allow_pairing, int wake_console, int wake_delay_ms);
S2C_API int s2c_wake(s2c_session_t session);
S2C_API int s2c_unpair(s2c_session_t session);
S2C_API int s2c_stop(s2c_session_t session);
S2C_API void s2c_destroy(s2c_session_t session);

S2C_API int s2c_submit_input(s2c_session_t session, const s2c_input* input, const char* source);
S2C_API int s2c_submit_input_ex(
    s2c_session_t session,
    const s2c_input* input,
    const s2c_imu* imu,
    const char* source);
S2C_API int s2c_neutralize(s2c_session_t session);

S2C_API int s2c_get_status_json(s2c_session_t session, char* buf, int buf_len);
S2C_API int s2c_get_diagnostics_json(s2c_session_t session, char* buf, int buf_len);
S2C_API int s2c_wait_rumble_events(
    s2c_session_t session,
    s2c_rumble_event* out_events,
    int capacity,
    int timeout_ms,
    int* out_count);
S2C_API int s2c_get_last_error(s2c_session_t session, char* buf, int buf_len);

#ifdef __cplusplus
}
#endif
