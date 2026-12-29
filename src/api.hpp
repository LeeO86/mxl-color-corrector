#pragma once

#include "http.hpp"
#include "metrics.hpp"
#include "nmos.hpp"
#include "store.hpp"

#include <atomic>
#include <string>

namespace cc
{

struct Services
{
    ControlStore* store = nullptr;
    RuntimeBoard* runtime = nullptr;
    NmosNode* nmos = nullptr;
    std::string const* ui = nullptr;
    bool serveNmos = false;
    // Set once the output domain is there and the channels run; null: not checked (tests).
    std::atomic<bool> const* started = nullptr;
    // /livez answers 503 when a media thread has not moved for this long.
    double stuckAfterS = 10;
};

void dispatchHttp(Services const& services, HttpRequest const& req, HttpResponse& res);
[[nodiscard]] std::string eventsHello(Services const& services);
void handleEvent(Services const& services, std::string const& text);

} // namespace cc
