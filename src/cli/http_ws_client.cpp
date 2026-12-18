#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "http_ws_client.h"

#include <windows.h>
#include <winhttp.h>

#include <string>
#include <vector>

namespace switch2con {
namespace {

std::wstring utf8_to_wide(const std::string& utf8) {
  if (utf8.empty()) return {};
  const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  if (len <= 0) return {};
  std::wstring out(static_cast<std::size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
  return out;
}

std::string format_win32_error(const std::string& prefix, DWORD code) {
  return prefix + " (WinHTTP error " + std::to_string(code) + ")";
}

struct CrackedUrl {
  std::wstring host;
  INTERNET_PORT port = 80;
  std::wstring path_and_query;
  bool is_secure = false;
};

bool crack_url(const std::string& raw_url, bool expect_ws, CrackedUrl& out, std::string& error) {
  std::string normalized = raw_url;
  if (expect_ws) {
    if (normalized.rfind("ws://", 0) == 0) {
      normalized.replace(0, 5, "http://");
    } else if (normalized.rfind("wss://", 0) == 0) {
      normalized.replace(0, 6, "https://");
    }
  }
  const std::wstring wurl = utf8_to_wide(normalized);
  URL_COMPONENTS uc{};
  uc.dwStructSize = sizeof(uc);
  uc.dwHostNameLength = static_cast<DWORD>(-1);
  uc.dwUrlPathLength = static_cast<DWORD>(-1);
  uc.dwExtraInfoLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
    error = format_win32_error("Invalid URL: " + raw_url, GetLastError());
    return false;
  }
  out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
  out.port = uc.nPort;
  out.is_secure = (uc.nScheme == INTERNET_SCHEME_HTTPS);
  if (uc.dwUrlPathLength > 0) {
    out.path_and_query.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
  } else {
    out.path_and_query = L"/";
  }
  if (uc.dwExtraInfoLength > 0) {
    out.path_and_query.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
  }
  return true;
}

}  // namespace

std::string http_to_ws_url(const std::string& base_http_url, const std::string& ws_path_and_query) {
  std::string base = base_http_url;
  while (!base.empty() && base.back() == '/') base.pop_back();
  if (base.rfind("https://", 0) == 0) {
    base.replace(0, 8, "wss://");
  } else if (base.rfind("http://", 0) == 0) {
    base.replace(0, 7, "ws://");
  }
  if (!ws_path_and_query.empty() && ws_path_and_query.front() != '/') {
    return base + "/" + ws_path_and_query;
  }
  return base + ws_path_and_query;
}

HttpResponse http_request(
    const std::string& method,
    const std::string& url,
    const std::string& json_body,
    int timeout_ms) {
  HttpResponse result;
  CrackedUrl parts;
  if (!crack_url(url, false, parts, result.transport_error)) {
    return result;
  }

  HINTERNET session = WinHttpOpen(L"switch2con-cli/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    result.transport_error = format_win32_error("WinHttpOpen failed", GetLastError());
    return result;
  }

  WinHttpSetTimeouts(session, timeout_ms, timeout_ms, timeout_ms, timeout_ms);

  HINTERNET connect = WinHttpConnect(session, parts.host.c_str(), parts.port, 0);
  if (!connect) {
    result.transport_error = format_win32_error("WinHttpConnect failed", GetLastError());
    WinHttpCloseHandle(session);
    return result;
  }

  const std::wstring wmethod = utf8_to_wide(method);
  const DWORD flags = parts.is_secure ? WINHTTP_FLAG_SECURE : 0;
  HINTERNET request = WinHttpOpenRequest(
      connect, wmethod.c_str(), parts.path_and_query.c_str(), nullptr,
      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
  if (!request) {
    result.transport_error = format_win32_error("WinHttpOpenRequest failed", GetLastError());
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return result;
  }

  LPCWSTR headers = json_body.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : L"Content-Type: application/json; charset=utf-8\r\n";
  const DWORD header_len = json_body.empty() ? 0 : static_cast<DWORD>(-1L);
  LPVOID body_ptr = json_body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(json_body.data());
  const DWORD body_len = static_cast<DWORD>(json_body.size());

  if (!WinHttpSendRequest(request, headers, header_len, body_ptr, body_len, body_len, 0)
      || !WinHttpReceiveResponse(request, nullptr)) {
    result.transport_error = format_win32_error("HTTP request failed (is 'switch2con serve' running?)", GetLastError());
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return result;
  }

  DWORD status_code = 0;
  DWORD status_size = sizeof(status_code);
  if (!WinHttpQueryHeaders(
          request,
          WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
          WINHTTP_HEADER_NAME_BY_INDEX,
          &status_code,
          &status_size,
          WINHTTP_NO_HEADER_INDEX)) {
    result.transport_error = format_win32_error("WinHttpQueryHeaders failed", GetLastError());
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return result;
  }
  result.status_code = static_cast<int>(status_code);

  for (;;) {
    DWORD available = 0;
    if (!WinHttpQueryDataAvailable(request, &available)) {
      result.transport_error = format_win32_error("WinHttpQueryDataAvailable failed", GetLastError());
      break;
    }
    if (available == 0) {
      break;
    }
    std::string chunk(available, '\0');
    DWORD downloaded = 0;
    if (!WinHttpReadData(request, chunk.data(), available, &downloaded)) {
      result.transport_error = format_win32_error("WinHttpReadData failed", GetLastError());
      break;
    }
    chunk.resize(downloaded);
    result.body += chunk;
  }

  WinHttpCloseHandle(request);
  WinHttpCloseHandle(connect);
  WinHttpCloseHandle(session);
  return result;
}

WsClient::~WsClient() {
  close();
}

bool WsClient::connect(const std::string& ws_url, std::string& error, int timeout_ms) {
  close();
  CrackedUrl parts;
  if (!crack_url(ws_url, true, parts, error)) {
    return false;
  }

  HINTERNET session = WinHttpOpen(L"switch2con-cli/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    error = format_win32_error("WinHttpOpen failed", GetLastError());
    return false;
  }
  WinHttpSetTimeouts(session, timeout_ms, timeout_ms, timeout_ms, timeout_ms);

  HINTERNET conn = WinHttpConnect(session, parts.host.c_str(), parts.port, 0);
  if (!conn) {
    error = format_win32_error("WinHttpConnect failed", GetLastError());
    WinHttpCloseHandle(session);
    return false;
  }

  const DWORD flags = parts.is_secure ? WINHTTP_FLAG_SECURE : 0;
  HINTERNET req = WinHttpOpenRequest(
      conn, L"GET", parts.path_and_query.c_str(), nullptr,
      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
  if (!req) {
    error = format_win32_error("WinHttpOpenRequest failed", GetLastError());
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return false;
  }

  if (!WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0)
      || !WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0)
      || !WinHttpReceiveResponse(req, nullptr)) {
    error = format_win32_error("WebSocket handshake failed", GetLastError());
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return false;
  }

  HINTERNET ws = WinHttpWebSocketCompleteUpgrade(req, 0);
  WinHttpCloseHandle(req);
  if (!ws) {
    error = format_win32_error("WinHttpWebSocketCompleteUpgrade failed", GetLastError());
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return false;
  }

  std::lock_guard<std::mutex> lock(handle_mutex_);
  session_ = session;
  connection_ = conn;
  websocket_ = ws;
  return true;
}

bool WsClient::send_text(const std::string& text, std::string& error) {
  HINTERNET ws = nullptr;
  {
    std::lock_guard<std::mutex> lock(handle_mutex_);
    ws = static_cast<HINTERNET>(websocket_);
  }
  if (!ws) {
    error = "WebSocket is not connected.";
    return false;
  }
  const DWORD rc = WinHttpWebSocketSend(
      ws,
      WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
      const_cast<char*>(text.data()),
      static_cast<DWORD>(text.size()));
  if (rc != ERROR_SUCCESS) {
    error = format_win32_error("WinHttpWebSocketSend failed", rc);
    return false;
  }
  return true;
}

bool WsClient::send_binary(const std::uint8_t* data, std::size_t size, std::string& error) {
  HINTERNET ws = nullptr;
  {
    std::lock_guard<std::mutex> lock(handle_mutex_);
    ws = static_cast<HINTERNET>(websocket_);
  }
  if (!ws) {
    error = "WebSocket is not connected.";
    return false;
  }
  const DWORD rc = WinHttpWebSocketSend(
      ws,
      WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE,
      const_cast<std::uint8_t*>(data),
      static_cast<DWORD>(size));
  if (rc != ERROR_SUCCESS) {
    error = format_win32_error("WinHttpWebSocketSend(binary) failed", rc);
    return false;
  }
  return true;
}

bool WsClient::receive_text(std::string& out_text, bool& closed, std::string& error) {
  out_text.clear();
  closed = false;
  HINTERNET ws = nullptr;
  {
    std::lock_guard<std::mutex> lock(handle_mutex_);
    ws = static_cast<HINTERNET>(websocket_);
  }
  if (!ws) {
    error = "WebSocket is not connected.";
    return false;
  }
  std::vector<char> buf(4096);
  for (;;) {
    DWORD bytes_read = 0;
    WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
    const DWORD rc = WinHttpWebSocketReceive(
        ws,
        buf.data(),
        static_cast<DWORD>(buf.size()),
        &bytes_read,
        &type);
    if (rc != ERROR_SUCCESS) {
      error = format_win32_error("WinHttpWebSocketReceive failed", rc);
      return false;
    }
    if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
      closed = true;
      return true;
    }
    if (bytes_read > 0) {
      out_text.append(buf.data(), bytes_read);
    }
    if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
      return true;
    }
  }
}

void WsClient::cancel() {
  HINTERNET ws = nullptr;
  {
    std::lock_guard<std::mutex> lock(handle_mutex_);
    ws = static_cast<HINTERNET>(websocket_);
    websocket_ = nullptr;
  }
  if (ws) {
    WinHttpCloseHandle(ws);
  }
}

void WsClient::close() {
  HINTERNET ws = nullptr;
  HINTERNET conn = nullptr;
  HINTERNET session = nullptr;
  {
    std::lock_guard<std::mutex> lock(handle_mutex_);
    ws = static_cast<HINTERNET>(websocket_);
    conn = static_cast<HINTERNET>(connection_);
    session = static_cast<HINTERNET>(session_);
    websocket_ = nullptr;
    connection_ = nullptr;
    session_ = nullptr;
  }
  if (ws) {
    WinHttpWebSocketClose(ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
    WinHttpCloseHandle(ws);
  }
  if (conn) {
    WinHttpCloseHandle(conn);
  }
  if (session) {
    WinHttpCloseHandle(session);
  }
}

}  // namespace switch2con
