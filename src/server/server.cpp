#include "server.h"

#include "routes.h"
#include "ws_hub.h"

#include <crow.h>

#include <array>
#include <atomic>
#include <future>
#include <mutex>
#include <thread>

namespace switch2con {

struct Server::Impl {
  Impl(ISession& s, ServerConfig cfg)
      : session(s), config(std::move(cfg)), ws_hub(s) {
    app.loglevel(crow::LogLevel::Warning);
    ws_hub.register_routes(app);
  }

  void bind_callbacks(std::weak_ptr<Impl> weak_self) {
    register_rest_routes(
        app,
        session,
        [weak_self]() {
          if (auto self = weak_self.lock()) {
            self->stop();
          }
        },
        [weak_self]() {
          if (auto self = weak_self.lock()) {
            return self->shutting_down.load();
          }
          return true;
        });
    session.set_state_callback([weak_self](const nlohmann::json& event) {
      if (auto self = weak_self.lock()) {
        self->ws_hub.broadcast_state(event);
      }
    });
  }

  ~Impl() {
    session.set_state_callback(nullptr);
    stop();
  }

  void start_async() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    if (running.load()) return;

    shutting_down.store(false);
    stop_rumble_pump = false;
    rumble_thread = std::thread([this]() { run_rumble_pump(); });

    app.bindaddr(config.host).port(config.port).multithreaded();
    server_future = app.run_async().share();
    app.wait_for_server_start();
    actual_port.store(app.port());
    running.store(true);
  }

  void run() {
    start_async();
    std::shared_future<void> fut;
    {
      std::lock_guard<std::mutex> lock(lifecycle_mutex);
      fut = server_future;
    }
    if (fut.valid()) {
      fut.wait();
    }
  }

  void stop() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex);
    shutting_down.store(true);
    if (!running.exchange(false) && !rumble_thread.joinable()) {
      return;
    }
    stop_rumble_pump = true;
    ws_hub.close_all();
    app.stop();
    if (server_future.valid()) {
      server_future.wait();
    }
    if (rumble_thread.joinable()) {
      rumble_thread.join();
    }
  }

  void run_rumble_pump() {
    std::array<RumbleEvent, 64> batch{};
    while (!stop_rumble_pump.load()) {
      std::uint64_t overflow_count = 0;
      const int count = session.wait_rumble_events(batch.data(), static_cast<int>(batch.size()), 50, &overflow_count);
      if (count > 0 && !stop_rumble_pump.load()) {
        int start = 0;
        while (start < count) {
          int end = start + 1;
          while (end < count && batch[end].epoch == batch[start].epoch) {
            ++end;
          }
          ws_hub.broadcast_rumble_batch(batch[start].epoch, overflow_count, &batch[start], end - start);
          start = end;
        }
      }
    }
  }

  ISession& session;
  ServerConfig config;
  WsHub ws_hub;
  crow::SimpleApp app;
  std::mutex lifecycle_mutex;
  std::shared_future<void> server_future;
  std::thread rumble_thread;
  std::atomic<bool> stop_rumble_pump{false};
  std::atomic<bool> shutting_down{false};
  std::atomic<bool> running{false};
  std::atomic<std::uint16_t> actual_port{0};
};

Server::Server(ISession& session, ServerConfig config)
    : impl_(std::make_shared<Impl>(session, std::move(config))) {
  impl_->bind_callbacks(impl_);
}

Server::~Server() {
  if (impl_) {
    impl_->session.set_state_callback(nullptr);
    impl_->stop();
  }
}

void Server::start_async() {
  impl_->start_async();
}

void Server::run() {
  impl_->run();
}

void Server::stop() {
  impl_->stop();
}

std::uint16_t Server::bound_port() const {
  return impl_->actual_port.load();
}

bool Server::is_running() const {
  return impl_->running.load();
}

}  // namespace switch2con
