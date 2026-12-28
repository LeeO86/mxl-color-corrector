#include "api.hpp"
#include "color/simd.hpp"
#include "config.hpp"
#include "engine.hpp"
#include "http.hpp"
#include "metrics.hpp"
#include "mxl_source.hpp"
#include "nmos.hpp"
#include "store.hpp"
#include "util/log.hpp"
#include "util/taiclock.hpp"
#include "version.hpp"

#include "webui.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <thread>

namespace
{
std::atomic<int> gSignal{0};

void onSignal(int signal)
{
    gSignal.store(signal);
}

std::map<std::string, std::string> environment()
{
    std::map<std::string, std::string> env;
    for (char** item = environ; item && *item; ++item)
    {
        std::string text(*item);
        auto eq = text.find('=');
        if (eq == std::string::npos) continue;
        env.emplace(text.substr(0, eq), text.substr(eq + 1));
    }
    return env;
}
} // namespace

extern char** environ;

int main()
{
    std::signal(SIGTERM, onSignal);
    std::signal(SIGINT, onSignal);
    std::signal(SIGPIPE, SIG_IGN);
    cc::Config config;
    try
    {
        config = cc::loadConfigFromEnv(environment());
    }
    catch (cc::ConfigError const& ex)
    {
        std::cerr << "{\"level\":\"error\",\"msg\":\"" << ex.what() << "\"}\n";
        return 78;
    }
    cc::setLogLevel(config.logLevel);
    cc::logInfo(std::string("mxl-color-corrector ") + cc::kVersion + " channels " + std::to_string(config.channels));
    auto const cpu = cc::detectCpuSimd();
    auto const simd = cc::chooseSimd(config.simd, cpu);
    cc::setSimdLevel(simd.level);
    if (!simd.warning.empty())
    {
        cc::logWarn(simd.warning);
    }
    std::string const offered = cpu.avx512 ? "avx512 (" + cpu.family + ")" : cpu.avx2 ? "avx2" : "scalar";
    cc::logInfo(std::string("simd ") + cc::simdName(simd.level) + " (CC_SIMD=" + simd.requested + ", cpu " + offered + ")");
    if (!cc::timingTrusted())
    {
        cc::logError("timing_untrusted: the host's TAI offset is " + std::to_string(cc::hostTaiOffset()) + " s, expected " + std::to_string(cc::kTaiMinusUtc) +
                     " s; grain times are wrong until the host clock is fixed");
    }
    cc::ControlStore store(config);
    cc::RuntimeBoard runtime(config.channels);
    cc::NmosNode nmos(config);
    std::string ui(cc::webui::indexHtml());
    // The IS-04 and IS-05 APIs answer on WEB_PORT too: the UI's activation form is same-origin.
    std::atomic<bool> started{false};
    cc::Services services{&store, &runtime, &nmos, &ui, true, &started};
    cc::HttpServer web([&](cc::HttpRequest const& req, cc::HttpResponse& res) { cc::dispatchHttp(services, req, res); });
    web.setWebSocket(
        "/api/v1/events", [&](std::string const& message) { cc::handleEvent(services, message); }, [&] { return cc::eventsHello(services); });
    // Called on every control change (patch, bypass, A/B, reset, preset, import); 0 means all channels.
    store.setListener([&](int channel) {
        runtime.addSettingsChange(channel);
        web.broadcast(cc::eventsHello(services));
    });
    std::string error;
    if (!web.start(config.webPort, error))
    {
        cc::logError(error);
        return 75;
    }
    std::unique_ptr<cc::HttpServer> nmosHttp;
    if (config.nmosPort != config.webPort && config.nmosPort != 0)
    {
        nmosHttp = std::make_unique<cc::HttpServer>([&](cc::HttpRequest const& req, cc::HttpResponse& res) { nmos.handle(req, res); });
        if (!nmosHttp->start(config.nmosPort, error))
        {
            cc::logError(error);
            return 75;
        }
    }
    try
    {
        cc::Engine engine(config, store, runtime, nmos);
        nmos.start();
        engine.start();
        started = true;
        cc::logInfo("web port " + std::to_string(web.port()) + " nmos port " + std::to_string(config.nmosPort) + " address " + config.nmosHostAddress);
        std::string stuckBefore;
        while (gSignal.load() == 0)
        {
            if (auto const stuck = runtime.stuckThreads(services.stuckAfterS); stuck != stuckBefore)
            {
                if (stuck.empty()) cc::logWarn("media_thread_moves_again " + stuckBefore);
                else cc::logError("media_thread_stuck " + stuck + " has not moved for " + std::to_string(static_cast<int>(services.stuckAfterS)) + " s, /livez answers 503");
                stuckBefore = stuck;
            }
            web.broadcast(cc::eventsHello(services));
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(config.shutdownTimeoutS);
        engine.shutdown();
        nmos.stop();
        if (config.cleanupOnExit)
        {
            std::error_code ec;
            if (!cc::removableDomain(config.outputDomainDir, config.outputDomainId)) cc::logError("output domain " + config.outputDomainDir + " not removed: it has another id now or holds another domain");
            // The own writers are closed: a lock is another process with the same settings, for example the
            // replacement that started before this one ended.
            else if (cc::hasActiveWriter(config.outputDomainDir)) cc::logWarn("domain_cleanup_skipped path=" + config.outputDomainDir + ": another process writes a flow in it");
            else if (std::filesystem::remove_all(config.outputDomainDir, ec); ec) cc::logError("failed to remove output domain " + config.outputDomainDir + ": " + ec.message());
            else cc::logInfo("removed output domain " + config.outputDomainDir);
        }
        if (std::chrono::steady_clock::now() > deadline) cc::logWarn("shutdown exceeded SHUTDOWN_TIMEOUT_S");
    }
    catch (std::exception const& ex)
    {
        cc::logError(ex.what());
        nmos.stop();
        auto const message = std::string(ex.what());
        return message.find("domain_def.json") != std::string::npos ? 78 : 75;
    }
    web.stop();
    if (nmosHttp) nmosHttp->stop();
    return gSignal.load() == SIGTERM ? 143 : 0;
}
