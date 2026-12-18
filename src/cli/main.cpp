#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "btstack_ns2_runtime.h"
#include "commands.h"
#include "server.h"

#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#ifndef SWITCH2CON_VERSION
#define SWITCH2CON_VERSION "1.0.0"
#endif

namespace {

std::atomic<switch2con::Server*> g_running_server{nullptr};

BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
  if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT || ctrl_type == CTRL_CLOSE_EVENT) {
    if (auto* srv = g_running_server.load()) {
      srv->stop();
    }
    return TRUE;
  }
  return FALSE;
}

std::filesystem::path executable_directory() {
  std::wstring buf(MAX_PATH, L'\0');
  for (;;) {
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0) {
      return std::filesystem::current_path();
    }
    if (len < buf.size() - 1) {
      buf.resize(len);
      return std::filesystem::path(buf).parent_path();
    }
    if (buf.size() >= 32768) {
      return std::filesystem::current_path();
    }
    buf.resize(buf.size() * 2);
  }
}

std::string format_url_host(const std::string& host) {
  if (host.find(':') != std::string::npos && host.front() != '[') {
    return "[" + host + "]";
  }
  return host;
}

bool parse_positive_timeout_sec(const std::string& s, int& out) {
  try {
    std::size_t idx = 0;
    const long long val = std::stoll(s, &idx, 10);
    if (idx != s.size() || val < 1 || val > 86400) return false;
    out = static_cast<int>(val);
    return true;
  } catch (...) {
    return false;
  }
}

struct ConsoleCtrlGuard {
  explicit ConsoleCtrlGuard(switch2con::Server* srv) {
    g_running_server.store(srv);
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
  }
  ~ConsoleCtrlGuard() {
    SetConsoleCtrlHandler(console_ctrl_handler, FALSE);
    g_running_server.store(nullptr);
  }
};

void print_usage() {
  std::cout << "switch2con " << SWITCH2CON_VERSION << " - Pure Switch 2 Pro Controller (Windows BTstack + WinUSB)\n\n"
            << "Usage:\n"
            << "  switch2con serve [options]       Start the resident HTTP/WebSocket server\n"
            << "  switch2con <command> [options]   Send a command to the running server\n\n"
            << "Server Options (for 'serve'):\n"
            << "  --host <addr>           Bind address (default: 127.0.0.1)\n"
            << "  --port <port>           Listen port (default: 8720)\n"
            << "  --data-dir <dir>        Base runtime data directory (default: <exe>/data)\n"
            << "  --firmware-dir <dir>    Realtek FW directory (default: <data-dir>/firmware)\n"
            << "  --tlv-dir <dir>         BTstack pairing TLV directory (default: <data-dir>/tlv)\n"
            << "  --log-path <file>       BTstack log file path (default: <data-dir>/logs/btstack.log)\n"
            << "  --auto-connect          Start BTstack advertising immediately on server startup\n"
            << "  --wake                  With --auto-connect, send wake advertisement\n"
            << "  --open                  Open the test Web GUI in the default browser\n\n"
            << "CLI Global Options:\n"
            << "  --server <url>          Server URL (default: $SWITCH2CON_SERVER or http://127.0.0.1:8720)\n"
            << "  --json                  Output raw JSON\n"
            << "  --timeout <sec>         HTTP/wait timeout in seconds (default: 30)\n"
            << "  -h, --help              Show this help\n"
            << "  -v, --version           Show version\n\n"
            << "CLI Commands:\n"
            << "  pair [--wait]                                  Start initial pairing\n"
            << "  connect [--wake] [--wake-delay-ms N] [--wait]  Connect with saved pairing\n"
            << "  wake [--wait]                                  Send immediate 0x81 wake packet\n"
            << "  disconnect                                     Disconnect and pause (keep HCI alive)\n"
            << "  unpair                                         Disconnect and delete saved pairing keys\n"
            << "  status                                         Show connection, lease, and rumble status\n"
            << "  diagnostics                                    Show BTstack ACL counters and recent events\n"
            << "  press <buttons...> [--ms 100] [--lease-ms N]   Press button(s) then return neutral\n"
            << "  stick <left|right> <x> <y> [--ms 300] [--lease-ms N]  Tilt stick (-100..100) then return neutral\n"
            << "  neutral                                        Reset all buttons and sticks\n"
            << "  rumble [--watch]                               Show or stream HD Rumble 2 events\n"
            << "  gui                                            Open the test Web GUI in the default browser\n"
            << "  shutdown                                       Stop the resident server\n";
}

bool parse_port(const std::string& s, std::uint16_t& out) {
  try {
    std::size_t idx = 0;
    const unsigned long v = std::stoul(s, &idx, 10);
    if (idx != s.size() || v == 0 || v > 65535) return false;
    out = static_cast<std::uint16_t>(v);
    return true;
  } catch (...) {
    return false;
  }
}

int run_serve(const std::vector<std::string>& args) {
  switch2con::ServerConfig server_cfg;
  std::filesystem::path data_dir = executable_directory() / "data";
  std::string firmware_dir;
  std::string tlv_dir;
  std::string log_path;
  bool auto_connect = false;
  bool auto_wake = false;
  bool open_gui = false;

  for (std::size_t i = 0; i < args.size(); ++i) {
    const auto& a = args[i];
    auto require_value = [&](const char* opt) -> bool {
      if (i + 1 >= args.size()) {
        std::cerr << "Option " << opt << " requires a value.\n";
        return false;
      }
      return true;
    };
    if (a == "-h" || a == "--help") {
      print_usage();
      return 0;
    } else if (a == "--host") {
      if (!require_value("--host")) return 2;
      server_cfg.host = args[++i];
    } else if (a == "--port") {
      if (!require_value("--port")) return 2;
      if (!parse_port(args[++i], server_cfg.port)) {
        std::cerr << "Invalid --port value.\n";
        return 2;
      }
    } else if (a == "--data-dir") {
      if (!require_value("--data-dir")) return 2;
      data_dir = args[++i];
    } else if (a == "--firmware-dir") {
      if (!require_value("--firmware-dir")) return 2;
      firmware_dir = args[++i];
    } else if (a == "--tlv-dir") {
      if (!require_value("--tlv-dir")) return 2;
      tlv_dir = args[++i];
    } else if (a == "--log-path") {
      if (!require_value("--log-path")) return 2;
      log_path = args[++i];
    } else if (a == "--auto-connect") {
      auto_connect = true;
    } else if (a == "--wake") {
      auto_wake = true;
    } else if (a == "--open") {
      open_gui = true;
    } else {
      std::cerr << "Unknown option for serve: " << a << '\n';
      return 2;
    }
  }

  switch2con::SessionOptions session_opts;
  session_opts.firmware_dir = firmware_dir.empty() ? (data_dir / "firmware").string() : firmware_dir;
  session_opts.tlv_dir = tlv_dir.empty() ? (data_dir / "tlv").string() : tlv_dir;
  session_opts.log_path = log_path.empty() ? (data_dir / "logs" / "btstack.log").string() : log_path;
  session_opts.wake_console = auto_wake;

  switch2con::BtstackNs2Runtime runtime(session_opts);
  if (auto_connect) {
    std::string err;
    if (runtime.connect(false, auto_wake, auto_wake ? 0 : 10000, err) != S2C_OK) {
      std::cerr << "Failed to auto-connect BTstack runtime: " << err << '\n';
      return 1;
    }
  }

  switch2con::Server server(runtime, server_cfg);
  {
    ConsoleCtrlGuard ctrl_guard(&server);

    server.start_async();
    const std::string gui_host = (server_cfg.host == "0.0.0.0" || server_cfg.host == "::") ? "127.0.0.1" : server_cfg.host;
    const std::string gui_url = "http://" + format_url_host(gui_host) + ":" + std::to_string(server.bound_port()) + "/";
    std::cout << "switch2con server listening on http://" << format_url_host(server_cfg.host) << ":" << server.bound_port() << '\n'
              << "  GUI:         " << gui_url << '\n'
              << "  firmwareDir: " << session_opts.firmware_dir << '\n'
              << "  tlvDir:      " << session_opts.tlv_dir << '\n'
              << "  logPath:     " << session_opts.log_path << '\n'
              << "Press Ctrl+C or POST /api/v1/shutdown to exit." << std::endl;

    if (open_gui) {
      ShellExecuteA(nullptr, "open", gui_url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    while (server.is_running()) {
      Sleep(100);
    }
    server.stop();
  }
  runtime.stop();
  return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
  switch2con::CliOptions cli_opts;
  if (const char* env_server = std::getenv("SWITCH2CON_SERVER"); env_server && *env_server != '\0') {
    cli_opts.server_url = env_server;
  }

  std::string subcommand;
  std::vector<std::string> sub_args;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (subcommand.empty()) {
      if (arg == "-h" || arg == "--help") {
        print_usage();
        return 0;
      }
      if (arg == "-v" || arg == "--version") {
        std::cout << "switch2con " << SWITCH2CON_VERSION << '\n';
        return 0;
      }
      if (arg == "--server") {
        if (i + 1 >= argc) {
          std::cerr << "Option --server requires a value.\n";
          return 2;
        }
        cli_opts.server_url = argv[++i];
      } else if (arg == "--json") {
        cli_opts.json_output = true;
      } else if (arg == "--timeout") {
        if (i + 1 >= argc) {
          std::cerr << "Option --timeout requires a value.\n";
          return 2;
        }
        if (!parse_positive_timeout_sec(argv[++i], cli_opts.timeout_sec)) {
          std::cerr << "Invalid --timeout value (must be integer 1..86400).\n";
          return 2;
        }
      } else if (!arg.empty() && arg[0] == '-') {
        std::cerr << "Unknown global option: " << arg << '\n';
        return 2;
      } else {
        subcommand = arg;
      }
    } else {
      if (arg == "-h" || arg == "--help") {
        print_usage();
        return 0;
      }
      if (subcommand != "serve") {
        if (arg == "--json") {
          cli_opts.json_output = true;
          continue;
        }
        if (arg == "--server") {
          if (i + 1 >= argc) {
            std::cerr << "Option --server requires a value.\n";
            return 2;
          }
          cli_opts.server_url = argv[++i];
          continue;
        }
        if (arg == "--timeout") {
          if (i + 1 >= argc) {
            std::cerr << "Option --timeout requires a value.\n";
            return 2;
          }
          if (!parse_positive_timeout_sec(argv[++i], cli_opts.timeout_sec)) {
            std::cerr << "Invalid --timeout value (must be integer 1..86400).\n";
            return 2;
          }
          continue;
        }
      }
      sub_args.push_back(arg);
    }
  }

  if (subcommand.empty()) {
    print_usage();
    return 0;
  }

  if (subcommand == "serve") {
    return run_serve(sub_args);
  }
  return switch2con::run_cli_command(subcommand, sub_args, cli_opts);
}
