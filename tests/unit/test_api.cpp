#include "api.hpp"
#include "http.hpp"
#include "util/atomic_file.hpp"
#include "version.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <sstream>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

#include "doctest/doctest.h"

using namespace cc;

namespace
{
// A directory of its own per test, removed at the end.
struct TempDir
{
    std::filesystem::path path;
    TempDir()
    {
        auto name = (std::filesystem::temp_directory_path() / "mxl-cc-test-XXXXXX").string();
        REQUIRE(::mkdtemp(name.data()) != nullptr);
        path = name;
    }
    ~TempDir() { std::filesystem::remove_all(path); }
    TempDir(TempDir const&) = delete;
    TempDir& operator=(TempDir const&) = delete;
};
} // namespace

namespace
{
std::string httpGet(int port, std::string const& method, std::string const& path, std::string const& body = {}, std::string const& headers = {})
{
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0)
    {
        ::close(fd);
        return {};
    }
    std::string req = method + " " + path + " HTTP/1.1\r\nHost: localhost\r\n" + headers + "Content-Length: " + std::to_string(body.size()) +
                      "\r\nConnection: close\r\n\r\n" + body;
    ::send(fd, req.data(), req.size(), 0);
    std::string out;
    char buf[4096];
    while (true)
    {
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        out.append(buf, buf + n);
    }
    ::close(fd);
    return out;
}

// "200" from "HTTP/1.1 200 OK".
std::string statusOf(std::string const& response)
{
    return response.size() > 12 ? response.substr(9, 3) : std::string();
}

bool hasHeader(std::string const& response, std::string const& line)
{
    return response.substr(0, response.find("\r\n\r\n") + 2).find("\r\n" + line) != std::string::npos;
}
} // namespace

TEST_CASE("http api validates controls and serves health")
{
    auto dir = std::filesystem::temp_directory_path() / "mxl-cc-api-test";
    std::filesystem::remove_all(dir);
    auto cfg = loadConfig({{"CC_CHANNELS", "1"}, {"CC_STATE_DIR", dir.string()}, {"NMOS_SEED", "api-test"}}, {});
    ControlStore store(cfg);
    RuntimeBoard runtime(1);
    NmosNode nmos(cfg);
    std::string ui = "<!doctype html><title>cc</title>";
    Services services{&store, &runtime, &nmos, &ui, true};
    HttpServer server([&](HttpRequest const& req, HttpResponse& res) { dispatchHttp(services, req, res); });
    std::string error;
    REQUIRE(server.start(0, error));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    auto live = httpGet(server.port(), "GET", "/livez");
    CHECK(live.find("200") != std::string::npos);
    CHECK(live.find("ok") != std::string::npos);
    auto bad = httpGet(server.port(), "PATCH", "/api/v1/channels/1/controls", "{\"gain\":400}");
    CHECK(bad.find("400") != std::string::npos);
    auto ok = httpGet(server.port(), "PATCH", "/api/v1/channels/1/controls", "{\"gain\":50,\"saturation\":0}");
    CHECK(ok.find("200") != std::string::npos);
    CHECK(store.live(1).gain == 50);
    CHECK(store.live(1).saturation == 0);
    auto ready = httpGet(server.port(), "GET", "/readyz");
    CHECK(ready.find("200") != std::string::npos);
    auto exported = httpGet(server.port(), "GET", "/api/v1/config/export");
    CHECK(exported.find("\"version\":") != std::string::npos);
    CHECK(exported.find("\"routes\"") != std::string::npos);
    auto imported = httpGet(server.port(), "POST", "/api/v1/config/import",
        "{\"channels\":[{\"active\":\"a\",\"a\":{\"gain\":70},\"b\":{\"gain\":100}}],\"presets\":[],\"routes\":[{\"channel\":1,\"master_enable\":true,\"mxl_domain_id\":\"11111111-1111-4111-8111-111111111111\",\"mxl_flow_id\":\"22222222-2222-4222-8222-222222222222\"}]}");
    CHECK(imported.find("200") != std::string::npos);
    CHECK(store.live(1).gain == 70);
    CHECK(nmos.route(1).enable);
    CHECK(nmos.route(1).flowId == "22222222-2222-4222-8222-222222222222");
    auto page = httpGet(server.port(), "GET", "/");
    CHECK(page.find("text/html") != std::string::npos);
    auto metrics = httpGet(server.port(), "GET", "/metrics");
    CHECK(metrics.find("mxl_color_corrector_channel_state") != std::string::npos);
    auto nmosBody = httpGet(server.port(), "GET", "/x-nmos/node/v1.3/self");
    CHECK(nmosBody.find(nmos.nodeId()) != std::string::npos);
    auto devices = httpGet(server.port(), "GET", "/x-nmos/node/v1.3/devices");
    CHECK(devices.find("{\"href\":\"http://" + cfg.nmosHostAddress + ":" + std::to_string(cfg.nmosPort) + "/x-nmos/connection/v1.1/\",\"type\":\"urn:x-nmos:control:sr-ctrl/v1.1\"}") != std::string::npos);
    auto staged = httpGet(server.port(), "PATCH", "/x-nmos/connection/v1.1/single/receivers/" + [&] {
        auto summary = nmos.summary();
        return summary.find("channels")->a[0].find("receiver_id")->text();
    }() + "/staged",
        "{\"master_enable\":true,\"sender_id\":null,\"activation\":{\"mode\":\"activate_immediate\"},\"transport_params\":[{\"mxl_domain_id\":\"11111111-1111-4111-8111-111111111111\",\"mxl_flow_id\":\"22222222-2222-4222-8222-222222222222\"}]}");
    CHECK(staged.find("200") != std::string::npos);
    auto route = nmos.route(1);
    CHECK(route.enable);
    CHECK(route.domainId == "11111111-1111-4111-8111-111111111111");
    CHECK(route.flowId == "22222222-2222-4222-8222-222222222222");
    auto receiverId = nmos.summary().find("channels")->a[0].find("receiver_id")->text();
    auto off = httpGet(server.port(), "PATCH", "/x-nmos/connection/v1.1/single/receivers/" + receiverId + "/staged",
        "{\"master_enable\":false,\"activation\":{\"mode\":\"activate_immediate\"}}");
    CHECK(off.find("200") != std::string::npos);
    CHECK_FALSE(nmos.route(1).enable);
    server.stop();
    std::filesystem::remove_all(dir);
}

TEST_CASE("widgets: the list with CORS for listed origins, the pages with CSP frame-ancestors")
{
    auto dir = std::filesystem::temp_directory_path() / "mxl-cc-widget-test";
    std::filesystem::remove_all(dir);
    auto cfg = loadConfig({{"CC_CHANNELS", "2"}, {"CC_STATE_DIR", dir.string()}, {"NMOS_SEED", "widget-test"},
                              {"WIDGET_FRAME_ANCESTORS", "'self' https://designer.example"}},
        {});
    ControlStore store(cfg);
    RuntimeBoard runtime(2);
    NmosNode nmos(cfg);
    std::string ui = "<!doctype html><title>cc</title>";
    Services services{&store, &runtime, &nmos, &ui, true};
    HttpServer server([&](HttpRequest const& req, HttpResponse& res) { dispatchHttp(services, req, res); });
    std::string error;
    REQUIRE(server.start(0, error));
    int const port = server.port();

    auto const list = httpGet(port, "GET", "/widgets", {}, "Origin: https://designer.example\r\n");
    CHECK(statusOf(list) == "200");
    CHECK(hasHeader(list, "Access-Control-Allow-Origin: https://designer.example\r\n"));
    CHECK(hasHeader(list, "Vary: Origin\r\n"));
    auto const body = parseJson(list.substr(list.find("\r\n\r\n") + 4));
    REQUIRE(body.isArray());
    REQUIRE(body.a.size() == 2);
    CHECK(body.a[0].find("id")->text() == "controls");
    CHECK(body.a[0].find("min_size")->find("w")->num() == 480);
    CHECK(body.a[0].find("min_size")->find("h")->num() == 360);
    CHECK(body.a[0].find("params")->find("properties")->find("channel")->find("maximum")->num() == 2);
    CHECK(body.a[0].find("params")->find("required")->a[0].text() == "channel");
    CHECK(body.a[0].find("version")->text() == kVersion);
    CHECK(body.a[1].find("id")->text() == "bypass");
    auto const evil = httpGet(port, "GET", "/widgets", {}, "Origin: https://evil.example\r\n");
    CHECK(statusOf(evil) == "200");
    CHECK(evil.find("Access-Control-Allow-Origin") == std::string::npos);
    CHECK(httpGet(port, "GET", "/widgets").find("Access-Control-Allow-Origin") == std::string::npos);
    CHECK(statusOf(httpGet(port, "POST", "/widgets", "{}")) == "405");
    CHECK(statusOf(httpGet(port, "OPTIONS", "/widgets")) == "405");

    auto const page = httpGet(port, "GET", "/widget/controls?channel=2&theme=transparent");
    CHECK(statusOf(page) == "200");
    CHECK(hasHeader(page, "Content-Type: text/html"));
    CHECK(hasHeader(page, "Content-Security-Policy: frame-ancestors 'self' https://designer.example\r\n"));
    CHECK(page.find("X-Frame-Options") == std::string::npos);
    CHECK(page.find("Access-Control-Allow-Origin") == std::string::npos);
    CHECK(page.find("<title>cc</title>") != std::string::npos);
    CHECK(statusOf(httpGet(port, "GET", "/widget/bypass?channel=1&theme=light")) == "200");
    CHECK(statusOf(httpGet(port, "GET", "/widget/controls")) == "400");
    CHECK(statusOf(httpGet(port, "GET", "/widget/controls?channel=0")) == "400");
    CHECK(statusOf(httpGet(port, "GET", "/widget/controls?channel=3")) == "400");
    CHECK(statusOf(httpGet(port, "GET", "/widget/controls?channel=x")) == "400");
    CHECK(statusOf(httpGet(port, "GET", "/widget/bypass?channel=1&theme=pink")) == "400");
    CHECK(statusOf(httpGet(port, "GET", "/widget/tally?channel=1")) == "404");
    // The rest of the API keeps its CORS.
    CHECK(hasHeader(httpGet(port, "GET", "/livez"), "Access-Control-Allow-Origin: *\r\n"));
    server.stop();
    std::filesystem::remove_all(dir);
}

TEST_CASE("a WebSocket client that vanishes does not break the server")
{
    // 1.0.5: broadcast() closed a dead client's socket while its thread kept reading the number, so a new
    // HTTP connection on that number lost its request to the thread (empty answers, a spinning thread).
    HttpServer server([](HttpRequest const& req, HttpResponse& res) {
        res.contentType = "text/plain";
        res.body = "ok\n";
    });
    server.setWebSocket("/api/v1/events", [](std::string const&) {}, [] { return std::string("{\"type\":\"state\"}"); });
    std::string error;
    REQUIRE(server.start(0, error));
    for (int client = 0; client < 4; ++client)
    {
        int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(server.port()));
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        REQUIRE(::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        std::string const upgrade = "GET /api/v1/events HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
        ::send(fd, upgrade.data(), upgrade.size(), 0);
        char buf[512];
        CHECK(::recv(fd, buf, sizeof(buf), 0) > 0);
        linger const reset{1, 0};
        ::setsockopt(fd, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset));
        ::close(fd); // gone without a close frame
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    int answered = 0;
    for (int i = 0; i < 40; ++i)
    {
        server.broadcast(std::string(2000, 'x'));
        answered += statusOf(httpGet(server.port(), "GET", "/livez")) == "200" ? 1 : 0;
    }
    CHECK(answered == 40);
    server.stop();
}

TEST_CASE("http api: widened ranges, setting origins, status version, preset names with spaces")
{
    auto dir = std::filesystem::temp_directory_path() / "mxl-cc-range-test";
    std::filesystem::remove_all(dir);
    auto cfg = loadConfig({{"CC_CHANNELS", "1"}, {"CC_STATE_DIR", dir.string()}, {"NMOS_SEED", "range-test"}}, {});
    ControlStore store(cfg);
    RuntimeBoard runtime(1);
    NmosNode nmos(cfg);
    Services services{&store, &runtime, &nmos, nullptr, true};
    HttpServer server([&](HttpRequest const& req, HttpResponse& res) { dispatchHttp(services, req, res); });
    std::string error;
    REQUIRE(server.start(0, error));
    int const port = server.port();
    auto const patch = [&](std::string const& body) { return statusOf(httpGet(port, "PATCH", "/api/v1/channels/1/controls", body)); };

    CHECK(patch(R"({"pedestal":100,"brightness":-100})") == "200");
    CHECK(store.live(1).pedestal == 100);
    CHECK(store.live(1).brightness == -100);
    CHECK(patch(R"({"black":{"r":-100},"white":{"g":100}})") == "200");
    CHECK(store.live(1).black.r == -100);
    CHECK(store.live(1).white.g == 100);
    CHECK(patch(R"({"pedestal":-100.5})") == "400");
    CHECK(patch(R"({"brightness":101})") == "400");
    CHECK(patch(R"({"white":{"b":-101}})") == "400");
    CHECK(patch(R"({"black":{"g":100.01}})") == "400");
    CHECK(store.live(1).pedestal == 100);

    auto const config = httpGet(port, "GET", "/api/v1/config");
    CHECK(statusOf(config) == "200");
    CHECK(config.find(R"({"key":"CC_CHANNELS","value":"1","source":"environment"})") != std::string::npos);
    CHECK(config.find(R"({"key":"CC_CLIP","value":"legal","source":"default"})") != std::string::npos);
    CHECK(config.find(R"({"key":"WIDGET_FRAME_ANCESTORS","value":"'self'","source":"default"})") != std::string::npos);
    auto const status = httpGet(port, "GET", "/api/v1/status");
    CHECK(status.find(std::string(R"("version":")") + kVersion + "\"") != std::string::npos);
    CHECK(status.find(R"("mxl_revision":")") != std::string::npos);

    CHECK(statusOf(httpGet(port, "POST", "/api/v1/channels/1/presets", R"({"name":"warm look"})")) == "200");
    CHECK(patch(R"({"pedestal":0})") == "200");
    CHECK(statusOf(httpGet(port, "POST", "/api/v1/channels/1/presets/warm%20look/recall")) == "200");
    CHECK(store.live(1).pedestal == 100);
    CHECK(statusOf(httpGet(port, "DELETE", "/api/v1/channels/1/presets/warm%20look")) == "200");
    server.stop();
    std::filesystem::remove_all(dir);
}

TEST_CASE("a slow UI client does not hold up the media threads")
{
    TempDir const temp;
    auto const& dir = temp.path;
    Config config = loadConfig({{"CC_CHANNELS", "1"}, {"CC_STATE_DIR", dir.string()}, {"NMOS_HOST_ADDRESS", "192.0.2.10"}}, {});
    ControlStore store(config);
    std::atomic<bool> sending{false};
    // The change is sent to the UI clients from the listener; a client that does not read takes its time.
    store.setListener([&](int) {
        sending = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
    });
    std::thread ui([&] {
        std::string error;
        Json body = Json::object();
        body["gain"] = Json::number(120);
        store.patch(1, body, error);
    });
    while (!sending) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    auto const start = std::chrono::steady_clock::now();
    (void)store.matrix(1);
    auto const waited = std::chrono::steady_clock::now() - start;
    ui.join();
    CHECK(waited < std::chrono::milliseconds(100));
}

TEST_CASE("a refused import keeps the routes")
{
    TempDir const temp;
    auto const& dir = temp.path;
    Config config = loadConfig({{"CC_CHANNELS", "1"}, {"CC_STATE_DIR", dir.string()}, {"NMOS_HOST_ADDRESS", "192.0.2.10"}}, {});
    NmosNode nmos(config);
    std::string error;
    auto const flow = std::string("22222222-2222-4222-8222-222222222222");
    auto routes = [&](std::string const& flowId) {
        return parseJson("[{\"channel\":1,\"master_enable\":true,\"mxl_domain_id\":\"11111111-1111-4111-8111-111111111111\",\"mxl_flow_id\":\"" + flowId + "\"}]");
    };
    REQUIRE(nmos.importRoutes(routes(flow), error));
    CHECK_FALSE(nmos.importRoutes(routes("not-a-uuid"), error));
    CHECK(nmos.route(1).enable);
    CHECK(nmos.route(1).flowId == flow);
}

TEST_CASE("a refused import changes neither channels, presets nor routes")
{
    TempDir const temp;
    Config const config = loadConfig({{"CC_CHANNELS", "1"}, {"CC_STATE_DIR", temp.path.string()}, {"NMOS_HOST_ADDRESS", "192.0.2.10"}}, {});
    ControlStore store(config);
    RuntimeBoard runtime(1);
    NmosNode nmos(config);
    auto call = [&](std::string const& method, std::string const& path, std::string const& body) {
        HttpRequest req;
        req.method = method;
        req.path = path;
        req.body = body;
        HttpResponse res;
        dispatchHttp(Services{&store, &runtime, &nmos, nullptr, false}, req, res);
        return std::to_string(res.status) + " " + res.body;
    };
    auto const before = call("GET", "/api/v1/config/export", "");
    std::string const channels = "\"channels\":[{\"a\":{\"gain\":150}}]";
    CHECK(call("POST", "/api/v1/config/import", "{" + channels + ",\"presets\":[{\"name\":\"x\",\"channel\":1}]}").rfind("400 ", 0) == 0);
    CHECK(call("POST", "/api/v1/config/import", "{" + channels + ",\"routes\":[{\"channel\":9}]}").rfind("400 ", 0) == 0);
    CHECK(call("GET", "/api/v1/config/export", "") == before);
    CHECK(call("POST", "/api/v1/config/import", "{" + channels + "}").rfind("200 ", 0) == 0);
    CHECK(store.live(1).gain == doctest::Approx(150));
}

TEST_CASE("readyz: starting, and not registered yet")
{
    TempDir const temp;
    auto const& dir = temp.path;
    std::map<std::string, std::string> env{{"CC_CHANNELS", "2"}, {"CC_STATE_DIR", dir.string()}, {"NMOS_HOST_ADDRESS", "192.0.2.10"}};
    auto readyz = [&](std::map<std::string, std::string> const& with, bool running) {
        Config config = loadConfig(with, {});
        ControlStore store(config);
        RuntimeBoard runtime(2);
        NmosNode nmos(config);
        std::atomic<bool> started{running};
        HttpRequest req;
        req.method = "GET";
        req.path = "/readyz";
        HttpResponse res;
        dispatchHttp(Services{&store, &runtime, &nmos, nullptr, false, &started}, req, res);
        return std::to_string(res.status) + " " + res.body;
    };
    auto const starting = readyz(env, false);
    CHECK(starting.rfind("503 ", 0) == 0);
    CHECK(starting.find("\"status\":\"starting\"") != std::string::npos);
    auto const alone = readyz(env, true);
    CHECK(alone.rfind("200 ", 0) == 0);
    CHECK(alone.find("nmos_registered") == std::string::npos);
    env["NMOS_REGISTRY_ADDRESS"] = "192.0.2.1";
    auto const waiting = readyz(env, true);
    CHECK(waiting.rfind("503 ", 0) == 0);
    CHECK(waiting.find("\"nmos_registered\":false") != std::string::npos);
}

TEST_CASE("livez: 503 names a media thread that does not move, not during the start or a stop")
{
    TempDir const temp;
    Config config = loadConfig({{"CC_CHANNELS", "2"}, {"CC_STATE_DIR", temp.path.string()}, {"NMOS_HOST_ADDRESS", "192.0.2.10"}}, {});
    ControlStore store(config);
    RuntimeBoard runtime(2);
    NmosNode nmos(config);
    auto livez = [&](double limit) {
        Services services{&store, &runtime, &nmos, nullptr, false};
        services.stuckAfterS = limit;
        HttpRequest req;
        req.method = "GET";
        req.path = "/livez";
        HttpResponse res;
        dispatchHttp(services, req, res);
        return std::to_string(res.status) + " " + res.body;
    };
    CHECK(livez(0.02) == "200 ok\n"); // no channel has started yet
    runtime.beat(1);
    runtime.beat(2);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    runtime.beat(1);
    CHECK(livez(10) == "200 ok\n");
    auto const stuck = livez(0.02);
    CHECK(stuck.rfind("503 ", 0) == 0);
    CHECK(stuck.find("cc-ch2") != std::string::npos);
    CHECK(stuck.find("cc-ch1") == std::string::npos);
    runtime.beat(2);
    CHECK(livez(0.02) == "200 ok\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    runtime.stopWatch();
    CHECK(livez(0.02) == "200 ok\n");
}

TEST_CASE("metrics: one TYPE line per name")
{
    RuntimeBoard runtime(3);
    std::istringstream lines(runtime.render(0));
    std::map<std::string, int> types;
    std::string line;
    while (std::getline(lines, line))
    {
        if (line.rfind("# TYPE ", 0) == 0) ++types[line];
    }
    CHECK(types.size() > 10);
    for (auto const& [name, count] : types)
    {
        CAPTURE(name);
        CHECK(count == 1);
    }
}

TEST_CASE("a state file survives a full volume")
{
    TempDir const temp;
    auto const& dir = temp.path;
    auto const path = (dir / "state.json").string();
    REQUIRE(writeFileAtomic(path, "good").empty());
    std::filesystem::remove(path + ".tmp");
    std::filesystem::create_symlink("/dev/full", path + ".tmp"); // every write fails with ENOSPC
    CHECK_FALSE(writeFileAtomic(path, "new").empty());
    std::ifstream in(path);
    std::string text;
    in >> text;
    CHECK(text == "good");
}

TEST_CASE("a refused receiver PATCH changes nothing")
{
    TempDir const temp;
    auto const& dir = temp.path;
    NmosNode nmos(loadConfig({{"CC_CHANNELS", "1"}, {"CC_STATE_DIR", dir.string()}, {"NMOS_HOST_ADDRESS", "192.0.2.10"}}, {}));
    HttpRequest req;
    req.method = "GET";
    req.path = "/x-nmos/connection/v1.1/single/receivers/" + nmos.summary().find("channels")->a[0].find("receiver_id")->text() + "/staged";
    HttpResponse before;
    nmos.handle(req, before);
    auto patch = [&](std::string const& body) {
        req.method = "PATCH";
        req.body = body;
        HttpResponse res;
        nmos.handle(req, res);
        return res.status;
    };
    CHECK(patch("{\"master_enable\":true,\"transport_params\":[{\"mxl_flow_id\":\"nope\"}]}") == 400);
    CHECK(patch("{\"master_enable\":true,\"activation\":{\"mode\":\"activate_scheduled_absolute\"}}") == 400);
    HttpResponse after;
    req.method = "GET";
    nmos.handle(req, after);
    CHECK(after.body == before.body);
}

namespace
{
// A node of one channel, asked without a network.
struct TestNode
{
    TempDir temp;
    NmosNode nmos;
    std::string sender;
    std::string receiver;

    explicit TestNode(std::map<std::string, std::string> env = {})
        : nmos(config(temp, std::move(env)))
    {
        auto const row = nmos.summary().find("channels")->a[0];
        sender = "/x-nmos/connection/v1.2/single/senders/" + row.find("sender_id")->s;
        receiver = "/x-nmos/connection/v1.2/single/receivers/" + row.find("receiver_id")->s;
    }
    static Config config(TempDir const& temp, std::map<std::string, std::string> env)
    {
        env.insert({{"CC_CHANNELS", "1"}, {"CC_STATE_DIR", temp.path.string()}, {"NMOS_HOST_ADDRESS", "192.0.2.10"}});
        return loadConfig(env, {});
    }
    HttpResponse ask(std::string const& method, std::string const& path, std::string const& body = {})
    {
        HttpRequest req;
        req.method = method;
        req.path = path;
        req.body = body;
        HttpResponse res;
        nmos.handle(req, res);
        return res;
    }
    Json get(std::string const& path) { return parseJson(ask("GET", path).body); }
};

bool waitFor(std::function<bool()> const& done, int ms = 3000)
{
    for (int i = 0; i < ms / 10 && !done(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return done();
}

std::string const kOn = R"({"master_enable":true,"activation":{"mode":"activate_immediate"}})";
std::string const kOff = R"({"master_enable":false,"activation":{"mode":"activate_immediate"}})";
} // namespace

TEST_CASE("nmos: the lists and the errors have the shape the APIs ask for")
{
    TestNode node;
    CHECK(node.ask("GET", "/x-nmos/").body == R"(["node/","connection/"])");
    CHECK(node.ask("GET", "/x-nmos/connection/").body == R"(["v1.1/","v1.2/"])");
    CHECK(node.ask("GET", "/x-nmos/connection/v1.2/").body == R"(["bulk/","single/"])");
    auto const id = node.sender.substr(node.sender.rfind('/') + 1);
    CHECK(node.ask("GET", "/x-nmos/connection/v1.2/single/senders/").body == "[\"" + id + "/\"]");
    CHECK(node.ask("GET", node.sender + "/").body == R"(["constraints/","staged/","active/","transportfile/","transporttype/"])");
    CHECK(node.ask("GET", node.receiver + "/transporttype").body == "\"urn:x-nmos:transport:mxl\"");
    CHECK(node.ask("GET", node.sender + "/transportfile").status == 404);
    for (std::string const kind : {"devices", "sources", "flows", "senders", "receivers"})
    {
        auto const list = node.get("/x-nmos/node/v1.3/" + kind);
        REQUIRE(list.a.size() == 1);
        CHECK(node.get("/x-nmos/node/v1.3/" + kind + "/" + list.a[0].find("id")->s).dump() == list.a[0].dump());
    }
    auto const missing = node.ask("GET", "/x-nmos/node/v1.3/flows/" + id);
    CHECK(missing.status == 404);
    CHECK(parseJson(missing.body).find("code")->n == 404);
    CHECK(node.ask("OPTIONS", node.sender + "/staged").status == 200);
    CHECK(node.ask("POST", node.sender + "/active").status == 405);
    CHECK(node.ask("GET", "/x-nmos/connection/v1.2/bulk/senders").status == 405);
}

TEST_CASE("nmos: sender and receiver have different roles in their group")
{
    TestNode node;
    auto const hint = [&](std::string const& kind) {
        return node.get("/x-nmos/node/v1.3/" + kind).a[0].find("tags")->find("urn:x-nmos:tag:grouphint/v1.0")->a[0].s;
    };
    CHECK(hint("senders") == "CC 1:Video");
    CHECK(hint("receivers") == "CC 1:Video In");
}

TEST_CASE("nmos: the sender's master_enable switches the output, in every place and over a restart")
{
    TestNode node;
    auto const flow = node.nmos.output(1).flowId;
    REQUIRE(node.nmos.route(1).senderEnable);
    auto const version = node.get("/x-nmos/node/v1.3/senders").a[0].find("version")->s;
    CHECK(node.ask("PATCH", node.sender + "/staged", kOff).status == 200);
    CHECK(node.ask("PATCH", node.sender + "/staged", kOff).status == 200);
    CHECK_FALSE(node.nmos.route(1).senderEnable);
    CHECK_FALSE(node.get(node.sender + "/active").find("master_enable")->b);
    CHECK_FALSE(node.get(node.sender + "/staged").find("master_enable")->b);
    auto const resource = node.get("/x-nmos/node/v1.3/senders").a[0];
    CHECK_FALSE(resource.find("subscription")->find("active")->b);
    CHECK(resource.find("flow_id")->s == flow);
    CHECK(resource.find("version")->s != version);
    // The format changes while it is off: the staged flow follows.
    OutputFormat other;
    other.flowId = "22222222-2222-4222-8222-222222222222";
    node.nmos.setOutput(1, other);
    for (std::string const part : {"/staged", "/active"})
    {
        CHECK(node.get(node.sender + part).find("transport_params")->a[0].find("mxl_flow_id")->s == other.flowId);
    }
    // An import without the key, as an earlier version writes it, leaves the sender off.
    auto exported = node.nmos.exportRoutes();
    std::string error;
    REQUIRE(node.nmos.importRoutes(parseJson(R"([{"channel":1,"master_enable":false}])"), error));
    CHECK_FALSE(node.nmos.route(1).senderEnable);
    CHECK_FALSE(node.nmos.importRoutes(parseJson(R"([{"channel":1,"sender_master_enable":"no"}])"), error));
    NmosNode restarted(TestNode::config(node.temp, {}));
    CHECK_FALSE(restarted.route(1).senderEnable);
    CHECK(node.ask("PATCH", node.sender + "/staged", kOn).status == 200);
    CHECK(node.nmos.route(1).senderEnable);
    REQUIRE(node.nmos.importRoutes(exported, error));
    CHECK_FALSE(node.nmos.route(1).senderEnable);
}

TEST_CASE("nmos: a state volume that hangs holds no media thread, and the last activation is the one on the disk")
{
    TestNode node;
    auto const route = [&](std::string const& flow) {
        return node.ask("PATCH", node.receiver + "/staged",
            R"({"master_enable":true,"activation":{"mode":"activate_immediate"},"transport_params":[{"mxl_domain_id":"77777777-7777-4777-8777-777777777777","mxl_flow_id":")" + flow + "\"}]}");
    };
    std::string const first = "11111111-1111-4111-8111-111111111111";
    std::string const last = "22222222-2222-4222-8222-222222222222";
    // The write waits in write() while the FIFO is full. Not in open(): Intel SDE stops every thread then.
    auto const fifo = (node.temp.path / "routes.json.tmp").string();
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);
    int const pipe = ::open(fifo.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    REQUIRE(pipe >= 0);
    std::array<char, 4096> page{};
    while (::write(pipe, page.data(), page.size()) > 0) {}
    int const opens = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    REQUIRE(::inotify_add_watch(opens, fifo.c_str(), IN_OPEN) >= 0);

    int const limit = 20'000; // only used up by a failure
    std::atomic<int> done{0};
    std::atomic<bool> opened{false};
    std::thread one([&] { route(first); ++done; });
    // From here on the first write has its text, so the second activation needs a write of its own.
    pollfd event{opens, POLLIN, 0};
    CHECK(::poll(&event, 1, limit) == 1);
    std::thread media([&] {
        OutputFormat format;
        format.flowId = "33333333-3333-4333-8333-333333333333";
        node.nmos.setOutput(1, format);
        opened = true;
        ++done;
    });
    CHECK(waitFor([&] { return opened.load(); }, limit));
    std::thread two([&] { route(last); ++done; });
    CHECK(waitFor([&] { return node.nmos.route(1).flowId == last; }, limit));
    CHECK(done == 1); // both activations still wait for the volume
    while (::read(pipe, page.data(), page.size()) > 0) {}
    REQUIRE(waitFor([&] { return done == 3; }, limit)); // a dead lock ends the run here
    one.join();
    two.join();
    media.join();
    ::close(opens);
    ::close(pipe);
    REQUIRE(std::filesystem::is_regular_file(node.temp.path / "routes.json"));
    NmosNode restarted(TestNode::config(node.temp, {}));
    CHECK(restarted.route(1).flowId == last);
}

TEST_CASE("nmos: a PATCH is checked whole, and a refused one changes nothing")
{
    TestNode node;
    for (auto const& path : {node.sender, node.receiver})
    {
        auto const before = node.ask("GET", path + "/staged").body;
        for (std::string const body : {"[]", "{", R"({"master_enable":"true"})", R"({"master_enable":false,"nope":1})", R"({"activation":{"mode":"now"}})",
                 R"({"master_enable":false,"activation":{"mode":"activate_scheduled_relative","requested_time":"soon"}})",
                 R"({"transport_params":[{"mxl_flow_id":"nope"}]})", R"({"transport_params":[{"nope":null}]})", R"({"transport_params":[{},{}]})"})
        {
            CAPTURE(body);
            auto const res = node.ask("PATCH", path + "/staged", body);
            CHECK(res.status == 400);
            CHECK(node.ask("GET", path + "/staged").body == before);
        }
        CHECK(node.ask("PATCH", path + "/staged", "{}").status == 200);
    }
    // A sender has one flow: "auto" and null are that one.
    CHECK(node.ask("PATCH", node.sender + "/staged", R"({"transport_params":[{"mxl_flow_id":"auto","mxl_domain_id":null}],"activation":{"mode":"activate_immediate"}})").status == 200);
    CHECK(node.get(node.sender + "/active").find("transport_params")->a[0].find("mxl_flow_id")->s == node.nmos.output(1).flowId);
}

TEST_CASE("nmos: ids in capital letters are the same ids")
{
    TestNode node;
    auto const upper = [](std::string text) {
        for (auto& c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return text;
    };
    auto const flow = node.nmos.output(1).flowId;
    CHECK(node.ask("PATCH", node.sender + "/staged", "{\"transport_params\":[{\"mxl_flow_id\":\"" + upper(flow) + "\"}]}").status == 200);
    CHECK(node.get(node.sender + "/staged").find("transport_params")->a[0].find("mxl_flow_id")->s == flow);
    std::string const source = "abcdefab-cdef-4abc-8def-abcdefabcdef";
    CHECK(node.ask("PATCH", node.receiver + "/staged",
              "{\"master_enable\":true,\"activation\":{\"mode\":\"activate_immediate\"},\"transport_params\":[{\"mxl_flow_id\":\"" + upper(source) + "\"}]}").status == 200);
    CHECK(node.nmos.route(1).flowId == source);
    std::string error;
    REQUIRE(node.nmos.importRoutes(parseJson("[{\"channel\":1,\"master_enable\":true,\"mxl_flow_id\":\"" + upper(source) + "\"}]"), error));
    CHECK(node.nmos.route(1).flowId == source);
}

TEST_CASE("nmos: scheduled activations wait, lock and can be cancelled")
{
    TestNode node;
    node.nmos.start();
    auto const relative = [](std::string const& time) {
        return R"({"master_enable":false,"activation":{"mode":"activate_scheduled_relative","requested_time":")" + time + "\"}}";
    };
    auto const accepted = node.ask("PATCH", node.sender + "/staged", relative("60:0"));
    CHECK(accepted.status == 202);
    CHECK(parseJson(accepted.body).find("activation")->find("requested_time")->s == "60:0");
    CHECK(node.ask("PATCH", node.sender + "/staged", kOff).status == 423);
    CHECK(node.nmos.route(1).senderEnable);
    CHECK(node.ask("PATCH", node.sender + "/staged", R"({"activation":{"mode":null}})").status == 200);
    CHECK(node.ask("PATCH", node.sender + "/staged", relative("0:100000000")).status == 202);
    CHECK(node.nmos.route(1).senderEnable);
    CHECK(waitFor([&] { return !node.nmos.route(1).senderEnable; }));
    // Further away than the clock counts: it waits.
    auto const far = node.ask("PATCH", node.sender + "/staged",
        R"({"master_enable":true,"activation":{"mode":"activate_scheduled_relative","requested_time":"9999999999:999999999"}})");
    CHECK(far.status == 202);
    CHECK(parseJson(far.body).find("activation")->find("activation_time")->s.front() != '-');
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK_FALSE(node.nmos.route(1).senderEnable);
    // An import that does not name the sender leaves its scheduled activation.
    std::string error;
    REQUIRE(node.nmos.importRoutes(parseJson(R"([{"channel":1,"master_enable":false}])"), error));
    CHECK(node.ask("PATCH", node.sender + "/staged", kOff).status == 423);
    CHECK(node.ask("PATCH", node.sender + "/staged", R"({"activation":{"mode":null}})").status == 200);
    // So does the receiver, stopped and started before the time.
    CHECK(node.ask("PATCH", node.sender + "/staged", kOn).status == 200);
    CHECK(node.ask("PATCH", node.sender + "/staged", relative("0:200000000")).status == 202);
    CHECK(node.ask("PATCH", node.receiver + "/staged", kOff).status == 200);
    CHECK(node.ask("PATCH", node.receiver + "/staged", kOn).status == 200);
    CHECK(waitFor([&] { return !node.nmos.route(1).senderEnable; }));
    CHECK(node.get(node.sender + "/active").find("activation")->find("mode")->s == "activate_scheduled_relative");
    CHECK(node.get(node.sender + "/staged").find("activation")->find("mode")->isNull());
}

TEST_CASE("nmos: a bulk request answers for each resource")
{
    TestNode node;
    auto const id = node.sender.substr(node.sender.rfind('/') + 1);
    std::string const other = "22222222-2222-4222-8222-222222222222";
    auto const res = node.ask("POST", "/x-nmos/connection/v1.2/bulk/senders", "[{\"id\":\"" + id + "\",\"params\":" + kOff + "},{\"id\":\"" + other + "\",\"params\":{}}]");
    CHECK(res.status == 200);
    auto const list = parseJson(res.body);
    REQUIRE(list.a.size() == 2);
    CHECK(list.a[0].find("code")->n == 200);
    CHECK(list.a[1].find("code")->n == 404);
    CHECK_FALSE(node.nmos.route(1).senderEnable);
    CHECK(node.ask("POST", "/x-nmos/connection/v1.2/bulk/senders", "{}").status == 400);
}

TEST_CASE("nmos: the registry has what the Node API shows, and gets only what changed")
{
    std::mutex mu;
    std::map<std::string, std::string> held; // id: resource
    std::vector<std::string> posts;
    int deleted = 0;
    // The node of an earlier run is still there, and the Query API shows a node only later.
    std::chrono::steady_clock::time_point shownAt{};
    HttpServer registry([&](HttpRequest const& req, HttpResponse& res) {
        std::lock_guard lock(mu);
        auto const id = req.path.substr(req.path.rfind('/') + 1);
        if (req.method == "POST" && id == "resource")
        {
            auto const doc = parseJson(req.body);
            auto const* data = doc.find("data");
            posts.push_back(doc.find("type")->s);
            // As a registry does: a resource needs its parent.
            auto const* parent = data->find(posts.back() == "device" ? "node_id" : "device_id");
            res.status = parent != nullptr && held.count(parent->s) == 0 ? 400 : held.count(data->find("id")->s) != 0 ? 200 : 201;
            if (res.status != 400) held[data->find("id")->s] = data->dump();
            if (posts.back() == "node") shownAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
            return;
        }
        if (req.path.find("/query/") != std::string::npos && std::chrono::steady_clock::now() < shownAt)
        {
            res.status = 404;
            return;
        }
        if (req.method == "DELETE" && req.path.find("/nodes/") != std::string::npos) ++deleted;
        res.status = held.count(id) == 0 ? 404 : req.method == "DELETE" ? 204 : 200;
        if (req.method == "DELETE") held.erase(id);
    });
    std::string error;
    REQUIRE(registry.start(0, error));
    auto const port = std::to_string(registry.port());
    TestNode node({{"NMOS_REGISTRY_ADDRESS", "127.0.0.1"}, {"NMOS_REGISTRY_PORT", port}, {"NMOS_QUERY_PORT", port}});
    auto const same = [&] {
        std::lock_guard lock(mu);
        std::size_t count = 2;
        auto const has = [&](std::string const& id) { return held.count(id) != 0 ? held.at(id) : std::string(); };
        if (has(node.nmos.nodeId()) != node.ask("GET", "/x-nmos/node/v1.3/self").body) return false;
        for (std::string const kind : {"devices", "sources", "flows", "senders", "receivers"})
        {
            auto const resource = node.get("/x-nmos/node/v1.3/" + kind).a[0];
            if (has(resource.find("id")->s) != resource.dump()) return false;
            if (kind != "devices") ++count;
        }
        return held.size() == count;
    };
    auto const clear = [&](bool all) {
        std::lock_guard lock(mu);
        posts.clear();
        if (all) held.clear();
    };
    held[node.nmos.nodeId()] = "earlier run";
    node.nmos.start();
    CHECK(waitFor([&] { return node.nmos.registered(); }, 8000));
    CHECK(same());
    CHECK(deleted == 1);
    CHECK(posts.size() == 7); // the node twice, everything else once
    clear(false);
    node.ask("PATCH", node.sender + "/staged", kOff);
    CHECK(waitFor(same));
    CHECK(posts == std::vector<std::string>{"sender"});
    // Another format has another flow id: the old flow leaves the registry.
    OutputFormat other;
    other.flowId = "22222222-2222-4222-8222-222222222222";
    node.nmos.setOutput(1, other);
    CHECK(waitFor(same));
    // The registry starts again empty, and a resource changes before the next heartbeat.
    clear(true);
    node.ask("PATCH", node.sender + "/staged", kOn);
    CHECK(waitFor(same));
    node.nmos.stop();
    CHECK(held.count(node.nmos.nodeId()) == 0);
}
