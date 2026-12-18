#pragma once

#include <string>
#include <vector>

namespace switch2con {

struct CliOptions {
  std::string server_url = "http://127.0.0.1:8720";
  bool json_output = false;
  int timeout_sec = 30;
};

int run_cli_command(
    const std::string& subcommand,
    const std::vector<std::string>& args,
    const CliOptions& opts);

}  // namespace switch2con
