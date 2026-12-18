#pragma once

#include "session_interface.h"

#include <cstdint>
#include <memory>
#include <string>

namespace switch2con {

struct ServerConfig {
  std::string host = "127.0.0.1";
  std::uint16_t port = 8720;
};

/**
 * @brief Resident HTTP REST + WebSocket server wrapping an ISession instance.
 */
class Server {
 public:
  Server(ISession& session, ServerConfig config = {});
  ~Server();

  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;

  void start_async();
  void run();
  void stop();

  std::uint16_t bound_port() const;
  bool is_running() const;

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
};

}  // namespace switch2con
