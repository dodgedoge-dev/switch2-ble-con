#pragma once

#include "session_interface.h"

#include <crow.h>

#include <functional>

namespace switch2con {

void register_rest_routes(
    crow::SimpleApp& app,
    ISession& session,
    std::function<void()> on_shutdown_requested,
    std::function<bool()> is_shutting_down = nullptr);

}  // namespace switch2con
