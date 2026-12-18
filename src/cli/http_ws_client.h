#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace switch2con {

struct HttpResponse {
  int status_code = 0;
  std::string body;
  std::string transport_error;
};

HttpResponse http_request(
    const std::string& method,
    const std::string& url,
    const std::string& json_body = {},
    int timeout_ms = 30000);

/**
 * @brief Lightweight WinHTTP WebSocket client for CLI streaming and automated tests.
 */
class WsClient {
 public:
  WsClient() = default;
  ~WsClient();

  WsClient(const WsClient&) = delete;
  WsClient& operator=(const WsClient&) = delete;

  bool connect(const std::string& ws_url, std::string& error, int timeout_ms = 5000);
  bool send_text(const std::string& text, std::string& error);
  bool send_binary(const std::uint8_t* data, std::size_t size, std::string& error);
  bool receive_text(std::string& out_text, bool& closed, std::string& error);
  void cancel();
  void close();

 private:
  std::mutex handle_mutex_;
  void* session_ = nullptr;
  void* connection_ = nullptr;
  void* websocket_ = nullptr;
};

std::string http_to_ws_url(const std::string& base_http_url, const std::string& ws_path_and_query);

}  // namespace switch2con
