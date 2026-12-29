#include "nmos.hpp"

#include "util/atomic_file.hpp"
#include "util/log.hpp"
#include "util/taiclock.hpp"
#include "util/uuid.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <utility>

namespace cc
{
namespace
{
constexpr char kTransport[] = "urn:x-nmos:transport:mxl";
constexpr char kGroupHint[] = "urn:x-nmos:tag:grouphint/v1.0";
constexpr char kImmediate[] = "activate_immediate";
constexpr char kAbsolute[] = "activate_scheduled_absolute";
constexpr char kRelative[] = "activate_scheduled_relative";

std::string httpExchange(std::string const& host, int port, std::string const& method, std::string const& path, std::string const& body)
{
    if (host.empty()) return {};
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || res == nullptr) return {};
    int fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0)
    {
        freeaddrinfo(res);
        return {};
    }
    int flags = ::fcntl(fd, F_GETFL, 0);
    ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = ::connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc != 0 && errno != EINPROGRESS)
    {
        ::close(fd);
        return {};
    }
    if (rc != 0)
    {
        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        if (::poll(&pfd, 1, 2000) <= 0)
        {
            ::close(fd);
            return {};
        }
        int so = 0;
        socklen_t len = sizeof(so);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so, &len) != 0 || so != 0)
        {
            ::close(fd);
            return {};
        }
    }
    ::fcntl(fd, F_SETFL, flags);
    timeval tv{};
    tv.tv_sec = 2;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    std::string req = method + " " + path + " HTTP/1.1\r\nHost: " + host + "\r\nContent-Type: application/json\r\nContent-Length: " +
                      std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    if (::send(fd, req.data(), req.size(), MSG_NOSIGNAL) < 0)
    {
        ::close(fd);
        return {};
    }
    std::string out;
    char buf[2048];
    while (true)
    {
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        out.append(buf, buf + n);
    }
    ::close(fd);
    return out;
}

// The status code of an HTTP answer, 0 when there was none.
int statusOf(std::string const& response)
{
    auto const space = response.find(' ');
    return response.rfind("HTTP/", 0) == 0 && space != std::string::npos ? std::atoi(response.c_str() + space) : 0;
}

std::string labelFor(std::size_t index)
{
    return "CC " + std::to_string(index + 1);
}

std::int64_t taiNow()
{
    timespec ts{};
    ::clock_gettime(CLOCK_TAI, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

std::string timeText(std::int64_t ns)
{
    return std::to_string(ns / 1'000'000'000) + ":" + std::to_string(ns % 1'000'000'000);
}

// <seconds>:<nanoseconds>, -1 when it is something else.
std::int64_t parseTime(std::string const& text)
{
    auto const colon = text.find(':');
    if (colon == std::string::npos) return -1;
    auto const seconds = text.substr(0, colon);
    auto const nanos = text.substr(colon + 1);
    auto const digits = [](std::string const& part, std::size_t most) {
        return !part.empty() && part.size() <= most && part.find_first_not_of("0123456789") == std::string::npos;
    };
    if (!digits(seconds, 10) || !digits(nanos, 9)) return -1;
    auto const whole = std::stoll(seconds);
    constexpr auto kMost = std::numeric_limits<std::int64_t>::max();
    return whole >= kMost / 1'000'000'000 ? kMost : whole * 1'000'000'000 + std::stoll(nanos);
}

Json orNull(std::string const& text)
{
    return text.empty() ? Json::nul() : Json::str(text);
}

Json strings(std::vector<std::string> const& items)
{
    Json list = Json::array();
    for (auto const& item : items) list.push(Json::str(item));
    return list;
}

Json rateJson(int numerator, int denominator)
{
    Json rate = Json::object();
    rate["numerator"] = Json::number(numerator);
    rate["denominator"] = Json::number(denominator);
    return rate;
}

Json groupHint(std::string const& hint)
{
    Json tags = Json::object();
    tags[kGroupHint] = strings({hint});
    return tags;
}

// What every IS-04 resource starts with.
Json resourceJson(std::string const& id, std::string const& version, std::string const& label, std::string const& description, Json tags)
{
    Json doc = Json::object();
    doc["id"] = Json::str(id);
    doc["version"] = Json::str(version);
    doc["label"] = Json::str(label);
    doc["description"] = Json::str(description);
    doc["tags"] = std::move(tags);
    return doc;
}

void reply(HttpResponse& res, Json const& body, int status = 200)
{
    res.status = status;
    res.contentType = "application/json";
    res.body = body.dump();
}

Json errorJson(int code, std::string const& error)
{
    Json body = Json::object();
    body["code"] = Json::number(code);
    body["error"] = Json::str(error);
    body["debug"] = Json::nul();
    return body;
}

void replyError(HttpResponse& res, int code, std::string const& error)
{
    reply(res, errorJson(code, error), code);
}

// True for the methods a resource has; otherwise the answer is 405.
bool allowed(std::string const& method, std::string const& methods, HttpResponse& res)
{
    if ((", " + methods + ",").find(", " + method + ",") != std::string::npos) return true;
    replyError(res, 405, method + " is not allowed here");
    res.headers.emplace_back("Allow", methods + ", OPTIONS");
    return false;
}

constexpr char kRead[] = "GET, HEAD";
} // namespace

NmosNode::NmosNode(Config config)
    : config_(std::move(config))
{
    nodeId_ = uuidV5("mxl-color-corrector/" + config_.nmosSeed + "/node");
    deviceId_ = uuidV5("mxl-color-corrector/" + config_.nmosSeed + "/device");
    startVersion_ = nextVersion();
    channels_.resize(static_cast<std::size_t>(config_.channels));
    for (int i = 0; i < config_.channels; ++i)
    {
        auto& channel = channels_[static_cast<std::size_t>(i)];
        auto base = "mxl-color-corrector/" + config_.nmosSeed + "/ch/" + std::to_string(i + 1);
        channel.receiver.id = uuidV5(base + "/receiver");
        channel.sourceId = uuidV5(base + "/source");
        channel.sender.id = uuidV5(base + "/sender");
        channel.format.flowId = uuidV5(base + "/flow/1920x1080@50/1/progressive");
        channel.receiver.version = channel.sender.version = channel.essenceVersion = startVersion_;
        channel.sender.staged.master = true;
        channel.sender.staged.domainId = config_.outputDomainId;
        channel.sender.staged.flowId = channel.format.flowId;
        channel.sender.active = channel.sender.staged;
    }
    loadRoutes();
    publishRoutesUnlocked();
}

bool NmosNode::ready() const
{
    if (config_.nmosRegistryAddress.empty()) return true;
    // Registered once since the start: a registry lost later does not take the function out of service.
    return everRegistered_.load();
}

std::string NmosNode::origin() const
{
    return "http://" + config_.nmosHostAddress + ":" + std::to_string(config_.nmosPort);
}

std::string NmosNode::deviceLabel() const
{
    if (config_.nmosLabel == "MXL Color Corrector") return config_.nmosLabel;
    return config_.nmosLabel + " Color Corrector";
}

Json NmosNode::tagsJson() const
{
    Json tags = Json::object();
    for (auto const& [key, values] : config_.nmosTags) tags[key] = strings(values);
    return tags;
}

NmosNode::~NmosNode()
{
    stop();
}

void NmosNode::start()
{
    if (config_.nmosDnsSd)
    {
        logWarn("NMOS_DNS_SD is set; this build uses the static registry only");
    }
    stop_ = false;
    activations_ = std::thread([this] {
        pthread_setname_np(pthread_self(), "cc-nmos-act");
        activationLoop();
    });
    if (!config_.nmosRegistryAddress.empty())
    {
        registry_ = std::thread([this] {
            pthread_setname_np(pthread_self(), "cc-nmos");
            registryLoop();
        });
    }
}

void NmosNode::stop()
{
    {
        std::lock_guard lock(mu_);
        stop_ = true;
    }
    scheduled_.notify_all();
    if (activations_.joinable()) activations_.join();
    if (registry_.joinable()) registry_.join();
    if (hasRegistry()) (void)registration("DELETE", "resource/nodes/" + nodeId_);
    registered_ = false;
}

// A TAI time stamp for IS-04, later than every one before.
std::string NmosNode::nextVersion()
{
    lastVersion_ = std::max(taiNow(), lastVersion_ + 1);
    return timeText(lastVersion_);
}

NmosRoute NmosNode::route(int channel) const
{
    std::lock_guard lock(routesMu_);
    if (channel < 1 || channel > static_cast<int>(routes_.size())) return {};
    return routes_[static_cast<std::size_t>(channel - 1)];
}

void NmosNode::publishRoutesUnlocked()
{
    std::vector<NmosRoute> routes;
    for (auto const& channel : channels_)
    {
        auto const& leg = channel.receiver.active;
        routes.push_back({leg.master && !leg.flowId.empty(), leg.domainId, leg.flowId, leg.peerId, channel.sender.active.master});
    }
    std::lock_guard lock(routesMu_);
    routes_ = std::move(routes);
}

void NmosNode::setOutput(int channel, OutputFormat format)
{
    std::lock_guard lock(mu_);
    if (channel < 1 || channel > static_cast<int>(channels_.size())) return;
    auto& slot = channels_[static_cast<std::size_t>(channel - 1)];
    if (slot.format == format) return;
    auto& sender = slot.sender;
    if (sender.staged.flowId == slot.format.flowId) sender.staged.flowId = format.flowId;
    sender.active.flowId = format.flowId;
    slot.format = std::move(format);
    slot.essenceVersion = sender.version = nextVersion();
    changed_ = true;
}

OutputFormat NmosNode::output(int channel) const
{
    std::lock_guard lock(mu_);
    if (channel < 1 || channel > static_cast<int>(channels_.size())) return {};
    return channels_[static_cast<std::size_t>(channel - 1)].format;
}

void NmosNode::logSender(std::size_t index, bool on, std::string const& client) const
{
    logInfo(std::string(on ? "sender_enabled" : "sender_disabled") + " channel=" + std::to_string(index + 1) + " sender=" + channels_[index].sender.id +
            " client=" + client);
}

void NmosNode::activate(std::size_t index, bool sender, std::string const& mode, std::int64_t at)
{
    auto& channel = channels_[index];
    auto& port = sender ? channel.sender : channel.receiver;
    if (sender && port.staged.master != port.active.master) logSender(index, port.staged.master, port.client);
    port.active = port.staged;
    port.active.mode = mode;
    port.active.activationTime = timeText(at);
    if (sender)
    {
        // A sender has one domain and one flow: null and "auto" become these.
        port.active.domainId = config_.outputDomainId;
        port.active.flowId = channel.format.flowId;
    }
    port.staged.mode.clear();
    port.staged.requestedTime.clear();
    port.staged.activationTime.clear();
    port.due = 0;
    port.version = nextVersion();
    publishRoutesUnlocked();
    changed_ = true;
    routesUnsaved_ = true;
    logInfo(std::string("nmos ") + (sender ? "sender " : "receiver ") + port.id + " activated, master_enable " + (port.active.master ? "true" : "false"));
}

void NmosNode::activationLoop()
{
    std::unique_lock lock(mu_);
    while (!stop_)
    {
        std::int64_t next = 0;
        for (std::size_t i = 0; i < channels_.size(); ++i)
        {
            for (bool const sender : {false, true})
            {
                auto const& port = sender ? channels_[i].sender : channels_[i].receiver;
                if (port.due == 0) continue;
                if (port.due <= taiNow()) activate(i, sender, port.staged.mode, taiNow());
                else if (next == 0 || port.due < next) next = port.due;
            }
        }
        if (routesUnsaved_)
        {
            lock.unlock();
            saveRoutes();
            lock.lock();
            continue; // what came in meanwhile
        }
        // At most a second at a time: the clock can be set in between.
        if (next == 0) scheduled_.wait(lock);
        else scheduled_.wait_for(lock, std::chrono::nanoseconds(std::clamp<std::int64_t>(next - taiNow(), 0, 1'000'000'000)));
    }
}

Json NmosNode::summary() const
{
    std::lock_guard lock(mu_);
    Json obj = Json::object();
    obj["node_id"] = Json::str(nodeId_);
    obj["device_id"] = Json::str(deviceId_);
    obj["registered"] = Json::boolean(registered_);
    obj["registry"] = Json::str(config_.nmosRegistryAddress);
    obj["port"] = Json::number(config_.nmosPort);
    obj["dns_sd"] = Json::boolean(config_.nmosDnsSd);
    Json receivers = Json::array();
    for (std::size_t i = 0; i < channels_.size(); ++i)
    {
        auto const& channel = channels_[i];
        auto const& active = channel.receiver.active;
        Json row = Json::object();
        row["channel"] = Json::number(static_cast<double>(i + 1));
        row["receiver_id"] = Json::str(channel.receiver.id);
        row["sender_id"] = Json::str(channel.sender.id);
        row["flow_id"] = Json::str(channel.format.flowId);
        row["master_enable"] = Json::boolean(active.master);
        row["sender_master_enable"] = Json::boolean(channel.sender.active.master);
        row["mxl_domain_id"] = orNull(active.domainId);
        row["mxl_flow_id"] = orNull(active.flowId);
        row["subscription_sender"] = orNull(active.peerId);
        receivers.push(std::move(row));
    }
    obj["channels"] = std::move(receivers);
    return obj;
}

Json NmosNode::nodeJson() const
{
    Json node = resourceJson(nodeId_, startVersion_, config_.nmosLabel, "MXL Color Corrector", tagsJson());
    node["href"] = Json::str(origin() + "/");
    node["hostname"] = Json::str(config_.nmosHostAddress);
    Json endpoint = Json::object();
    endpoint["host"] = Json::str(config_.nmosHostAddress);
    endpoint["port"] = Json::number(config_.nmosPort);
    endpoint["protocol"] = Json::str("http");
    node["api"] = Json::object();
    node["api"]["versions"] = strings({"v1.3"});
    node["api"]["endpoints"] = Json::array();
    node["api"]["endpoints"].push(std::move(endpoint));
    node["caps"] = Json::object();
    node["services"] = Json::array();
    Json clock = Json::object();
    clock["name"] = Json::str("clk0");
    clock["ref_type"] = Json::str("internal");
    node["clocks"] = Json::array();
    node["clocks"].push(std::move(clock));
    node["interfaces"] = Json::array();
    return node;
}

Json NmosNode::deviceJson() const
{
    Json device = resourceJson(deviceId_, startVersion_, deviceLabel(), "Live RGB gain and pedestal corrector", tagsJson());
    device["type"] = Json::str("urn:x-nmos:device:generic");
    device["node_id"] = Json::str(nodeId_);
    device["senders"] = Json::array();
    device["receivers"] = Json::array();
    for (auto const& channel : channels_)
    {
        device["senders"].push(Json::str(channel.sender.id));
        device["receivers"].push(Json::str(channel.receiver.id));
    }
    // A controller finds the Connection API of a sender or receiver through these.
    device["controls"] = Json::array();
    for (std::string const version : {"v1.1", "v1.2"})
    {
        Json control = Json::object();
        control["href"] = Json::str(origin() + "/x-nmos/connection/" + version + "/");
        control["type"] = Json::str("urn:x-nmos:control:sr-ctrl/" + version);
        device["controls"].push(std::move(control));
    }
    return device;
}

Json NmosNode::sourceJson(std::size_t index) const
{
    auto const& channel = channels_[index];
    Json source = resourceJson(channel.sourceId, channel.essenceVersion, labelFor(index) + " Video", "Corrected video", groupHint(labelFor(index) + ":Video"));
    source["format"] = Json::str("urn:x-nmos:format:video");
    source["caps"] = Json::object();
    source["device_id"] = Json::str(deviceId_);
    source["parents"] = Json::array();
    source["clock_name"] = Json::str("clk0");
    source["grain_rate"] = rateJson(channel.format.rateNum, channel.format.rateDen);
    return source;
}

Json NmosNode::flowJson(std::size_t index) const
{
    auto const& channel = channels_[index];
    auto const& format = channel.format;
    Json flow = resourceJson(format.flowId, channel.essenceVersion, labelFor(index) + " Video", "Corrected video", groupHint(labelFor(index) + ":Video"));
    flow["format"] = Json::str("urn:x-nmos:format:video");
    flow["media_type"] = Json::str("video/v210");
    flow["source_id"] = Json::str(channel.sourceId);
    flow["device_id"] = Json::str(deviceId_);
    flow["parents"] = Json::array();
    flow["grain_rate"] = rateJson(format.rateNum, format.rateDen);
    flow["frame_width"] = Json::number(format.width);
    flow["frame_height"] = Json::number(format.height);
    flow["interlace_mode"] = Json::str(format.interlaceMode);
    flow["colorspace"] = Json::str(format.colorspace);
    flow["components"] = Json::array();
    for (std::string const name : {"Y", "Cb", "Cr"})
    {
        Json component = Json::object();
        component["name"] = Json::str(name);
        component["width"] = Json::number(name == "Y" ? format.width : format.width / 2);
        component["height"] = Json::number(format.height);
        component["bit_depth"] = Json::number(10);
        flow["components"].push(std::move(component));
    }
    return flow;
}

Json NmosNode::senderJson(std::size_t index) const
{
    auto const& channel = channels_[index];
    auto const& active = channel.sender.active;
    Json sender = resourceJson(channel.sender.id, channel.sender.version, labelFor(index) + " Video", "MXL colour corrector video sender",
        groupHint(labelFor(index) + ":Video"));
    sender["flow_id"] = Json::str(channel.format.flowId);
    sender["transport"] = Json::str(kTransport);
    sender["device_id"] = Json::str(deviceId_);
    sender["manifest_href"] = Json::nul();
    sender["interface_bindings"] = Json::array();
    sender["subscription"] = Json::object();
    sender["subscription"]["receiver_id"] = active.master ? orNull(active.peerId) : Json::nul();
    sender["subscription"]["active"] = Json::boolean(active.master);
    return sender;
}

Json NmosNode::receiverJson(std::size_t index) const
{
    auto const& channel = channels_[index];
    auto const& active = channel.receiver.active;
    // The sender has the role "Video" in the same group, and a role is there only once.
    Json receiver = resourceJson(channel.receiver.id, channel.receiver.version, labelFor(index) + " Video", "MXL colour corrector video receiver",
        groupHint(labelFor(index) + ":Video In"));
    receiver["format"] = Json::str("urn:x-nmos:format:video");
    receiver["transport"] = Json::str(kTransport);
    receiver["device_id"] = Json::str(deviceId_);
    receiver["interface_bindings"] = Json::array();
    receiver["subscription"] = Json::object();
    receiver["subscription"]["sender_id"] = active.master ? orNull(active.peerId) : Json::nul();
    receiver["subscription"]["active"] = Json::boolean(active.master);

    // Two constraint sets: progressive at any of these rates; interlaced (tff or bff, the modes MXL
    // carries, as fields) at the frame rates MXL allows for it, 25 and 30000/1001 (1080i50, 1080i59.94).
    auto const constraints = [](std::vector<std::pair<int, int>> const& rates, std::vector<std::string> const& modes) {
        auto const oneOf = [](Json values) {
            Json entry = Json::object();
            entry["enum"] = std::move(values);
            return entry;
        };
        auto const range = [](int least, int most) {
            Json entry = Json::object();
            entry["minimum"] = Json::number(least);
            entry["maximum"] = Json::number(most);
            return entry;
        };
        Json rateList = Json::array();
        for (auto const& [numerator, denominator] : rates) rateList.push(rateJson(numerator, denominator));
        Json depth = Json::array();
        depth.push(Json::number(10));
        Json set = Json::object();
        set["urn:x-nmos:cap:format:media_type"] = oneOf(strings({"video/v210"}));
        set["urn:x-nmos:cap:format:grain_rate"] = oneOf(std::move(rateList));
        set["urn:x-nmos:cap:format:frame_width"] = range(2, 3840);
        set["urn:x-nmos:cap:format:frame_height"] = range(2, 2160);
        set["urn:x-nmos:cap:format:color_sampling"] = oneOf(strings({"YCbCr-4:2:2"}));
        set["urn:x-nmos:cap:format:component_depth"] = oneOf(std::move(depth));
        set["urn:x-nmos:cap:format:interlace_mode"] = oneOf(strings(modes));
        return set;
    };
    receiver["caps"] = Json::object();
    receiver["caps"]["media_types"] = strings({"video/v210"});
    receiver["caps"]["constraint_sets"] = Json::array();
    receiver["caps"]["constraint_sets"].push(
        constraints({{24000, 1001}, {24, 1}, {25, 1}, {30000, 1001}, {30, 1}, {50, 1}, {60000, 1001}, {60, 1}}, {"progressive"}));
    receiver["caps"]["constraint_sets"].push(constraints({{25, 1}, {30000, 1001}}, {"interlaced_tff", "interlaced_bff"}));
    receiver["caps"]["version"] = Json::str(startVersion_);
    return receiver;
}

// Everything the registry gets, in the order it needs.
std::vector<NmosNode::Resource> NmosNode::resources() const
{
    std::vector<Resource> list{{"node", nodeJson()}, {"device", deviceJson()}};
    for (std::size_t i = 0; i < channels_.size(); ++i)
    {
        list.push_back({"source", sourceJson(i)});
        list.push_back({"flow", flowJson(i)});
        list.push_back({"sender", senderJson(i)});
        list.push_back({"receiver", receiverJson(i)});
    }
    return list;
}

void NmosNode::loadRoutes()
{
    std::ifstream in(config_.stateDir + "/routes.json");
    if (!in) return;
    std::stringstream buffer;
    buffer << in.rdbuf();
    if (buffer.str().empty()) return;
    try
    {
        auto doc = parseJson(buffer.str());
        auto const* list = doc.isArray() ? &doc : doc.find("routes");
        if (list == nullptr || !list->isArray()) return;
        for (auto const& item : list->a)
        {
            if (!item.isObject() || item.find("channel") == nullptr) continue;
            int const channel = static_cast<int>(item.find("channel")->num());
            if (channel < 1 || channel > static_cast<int>(channels_.size())) continue;
            auto& slot = channels_[static_cast<std::size_t>(channel - 1)];
            Leg leg;
            if (auto const* master = item.find("master_enable"); master && master->isBool()) leg.master = master->b;
            if (auto const* domain = item.find("mxl_domain_id"); domain && domain->isString()) leg.domainId = canonicalUuid(domain->s);
            if (auto const* flow = item.find("mxl_flow_id"); flow && flow->isString()) leg.flowId = canonicalUuid(flow->s);
            if (auto const* sender = item.find("sender_id"); sender && sender->isString()) leg.peerId = canonicalUuid(sender->s);
            slot.receiver.staged = leg;
            slot.receiver.active = leg;
            // Only written when it is off; an earlier version does not know it.
            if (auto const* on = item.find("sender_master_enable"); on && on->isBool()) slot.sender.staged.master = slot.sender.active.master = on->b;
        }
    }
    catch (JsonError const&)
    {
    }
}

// Writes routes.json after a change. Without mu_ during the write: the media threads take it when they open a
// source, and a volume can hang. The text is made under fileMu_, so the last write has the newest routes.
void NmosNode::saveRoutes()
{
    namespace fs = std::filesystem;
    std::lock_guard file(fileMu_);
    Json list = Json::array();
    {
        std::lock_guard lock(mu_);
        if (!std::exchange(routesUnsaved_, false)) return; // the writer before had this change too
        for (std::size_t i = 0; i < channels_.size(); ++i)
        {
            auto const& leg = channels_[i].receiver.active;
            bool const senderOn = channels_[i].sender.active.master;
            if (senderOn && !leg.master && leg.flowId.empty() && leg.domainId.empty()) continue;
            Json item = Json::object();
            item["channel"] = Json::number(static_cast<double>(i + 1));
            item["master_enable"] = Json::boolean(leg.master);
            item["mxl_domain_id"] = orNull(leg.domainId);
            item["mxl_flow_id"] = orNull(leg.flowId);
            item["sender_id"] = orNull(leg.peerId);
            if (!senderOn) item["sender_master_enable"] = Json::boolean(false);
            list.push(std::move(item));
        }
    }
    std::error_code ec;
    fs::create_directories(config_.stateDir, ec);
    if (ec) return;
    if (auto const error = writeFileAtomic(config_.stateDir + "/routes.json", list.dump()); !error.empty()) logWarn(error);
}

Json NmosNode::exportRoutes() const
{
    std::lock_guard lock(mu_);
    Json list = Json::array();
    for (std::size_t i = 0; i < channels_.size(); ++i)
    {
        auto const& leg = channels_[i].receiver.active;
        bool const senderOn = channels_[i].sender.active.master;
        Json item = Json::object();
        item["channel"] = Json::number(static_cast<double>(i + 1));
        item["master_enable"] = Json::boolean(leg.master);
        item["mxl_domain_id"] = orNull(leg.domainId);
        item["mxl_flow_id"] = orNull(leg.flowId);
        item["sender_id"] = orNull(leg.peerId);
        item["sender_master_enable"] = Json::boolean(senderOn);
        list.push(std::move(item));
    }
    return list;
}

bool NmosNode::importRoutes(Json const& routes, std::string& error, bool apply)
{
    auto const* list = routes.isArray() ? &routes : routes.find("routes");
    if (list == nullptr || !list->isArray())
    {
        error = "routes must be an array";
        return false;
    }
    std::unique_lock lock(mu_);
    std::vector<Leg> legs(channels_.size()); // a refused import changes nothing
    std::vector<std::optional<bool>> senders(channels_.size()); // a file of an earlier version leaves them as they are
    for (auto const& item : list->a)
    {
        if (!item.isObject() || item.find("channel") == nullptr)
        {
            error = "route needs a channel";
            return false;
        }
        int const channel = static_cast<int>(item.find("channel")->num());
        if (channel < 1 || channel > static_cast<int>(channels_.size()))
        {
            error = "route channel is out of range";
            return false;
        }
        Leg leg;
        if (auto const* master = item.find("master_enable"); master)
        {
            if (!master->isBool())
            {
                error = "master_enable must be a boolean";
                return false;
            }
            leg.master = master->b;
        }
        if (auto const* domain = item.find("mxl_domain_id"); domain && !domain->isNull())
        {
            if (!domain->isString() || !isUuid(domain->s))
            {
                error = "mxl_domain_id must be a UUID";
                return false;
            }
            leg.domainId = canonicalUuid(domain->s);
        }
        if (auto const* flow = item.find("mxl_flow_id"); flow && !flow->isNull())
        {
            if (!flow->isString() || !isUuid(flow->s))
            {
                error = "mxl_flow_id must be a UUID";
                return false;
            }
            leg.flowId = canonicalUuid(flow->s);
        }
        if (auto const* sender = item.find("sender_id"); sender && !sender->isNull())
        {
            if (!sender->isString() || !isUuid(sender->s))
            {
                error = "sender_id must be a UUID";
                return false;
            }
            leg.peerId = canonicalUuid(sender->s);
        }
        if (auto const* on = item.find("sender_master_enable"); on)
        {
            if (!on->isBool())
            {
                error = "sender_master_enable must be a boolean";
                return false;
            }
            senders[static_cast<std::size_t>(channel - 1)] = on->b;
        }
        legs[static_cast<std::size_t>(channel - 1)] = leg;
    }
    if (!apply) return true;
    for (std::size_t i = 0; i < channels_.size(); ++i)
    {
        auto& receiver = channels_[i].receiver;
        receiver.staged = receiver.active = legs[i];
        receiver.due = 0;
        receiver.version = nextVersion();
        if (!senders[i]) continue;
        auto& sender = channels_[i].sender;
        if (*senders[i] != sender.active.master) logSender(i, *senders[i], "config_import");
        sender.staged = sender.active;
        sender.staged.mode = sender.staged.requestedTime = sender.staged.activationTime = "";
        sender.staged.master = sender.active.master = *senders[i];
        sender.due = 0;
        sender.version = nextVersion();
    }
    publishRoutesUnlocked();
    changed_ = true;
    routesUnsaved_ = true;
    lock.unlock();
    saveRoutes();
    return true;
}

// A request to the Registration API: the status code, 0 without an answer.
int NmosNode::registration(std::string const& method, std::string const& path, std::string const& body) const
{
    return statusOf(httpExchange(config_.nmosRegistryAddress, config_.nmosRegistryPort, method, "/x-nmos/registration/v1.3/" + path, body));
}

// Sends the registry what it does not have yet, removes what is gone (the flow of an earlier format),
// and a heartbeat every 5 s. A registry that lost the node gets everything again.
void NmosNode::registryLoop()
{
    std::map<std::pair<std::string, std::string>, std::string> known; // type and id: the version the registry has
    bool cleaned = false;
    bool again = false;
    while (!stop_)
    {
        std::vector<Resource> list;
        {
            std::lock_guard lock(mu_);
            changed_ = false;
            list = resources();
        }
        auto const post = [&](Resource const& resource) {
            Json body = Json::object();
            body["type"] = Json::str(resource.type);
            body["data"] = resource.data;
            return registration("POST", "resource", body.dump());
        };
        bool ok = true;
        bool reachable = true;
        std::map<std::pair<std::string, std::string>, std::string> current;
        for (auto const& resource : list)
        {
            auto const key = std::make_pair(resource.type, resource.data.find("id")->s);
            auto const version = resource.data.find("version")->s;
            current[key] = version;
            if (auto const it = known.find(key); it != known.end() && it->second == version) continue;
            auto code = post(resource);
            if (code == 200 && resource.type == "node" && !cleaned)
            {
                // Left from an earlier run, perhaps with resources that do not exist any more. Only once:
                // a node that is there later is this one.
                (void)registration("DELETE", "resource/nodes/" + nodeId_);
                code = post(resource);
            }
            if (code == 200 || code == 201)
            {
                known[key] = version;
                cleaned = true;
            }
            else ok = false;
            reachable = code != 0;
            // Each request to a registry that does not answer waits seconds: give up at the first one, and
            // at a stop, so the shutdown keeps its time.
            if (stop_ || !reachable || (!ok && (resource.type == "node" || resource.type == "device"))) break;
        }
        for (auto it = known.begin(); ok && !stop_ && it != known.end();)
        {
            if (current.count(it->first) != 0)
            {
                ++it;
                continue;
            }
            auto const code = registration("DELETE", "resource/" + it->first.first + "s/" + it->first.second);
            ok = code == 204 || code == 404;
            if (ok) it = known.erase(it);
        }
        if (stop_) break;
        if (reachable)
        {
            auto const health = registration("POST", "health/nodes/" + nodeId_);
            auto const queryHost = config_.nmosQueryAddress.empty() ? config_.nmosRegistryAddress : config_.nmosQueryAddress;
            auto const query = health == 200 ? statusOf(httpExchange(queryHost, config_.nmosQueryPort, "GET", "/x-nmos/query/v1.3/nodes/" + nodeId_, "")) : 0;
            ok = ok && health == 200 && query == 200;
            // The Query API can be behind the registration: only a 404 to the heartbeat means the node is gone.
            if (health == 404)
            {
                known.clear();
                if (std::exchange(again, true) == false)
                {
                    registered_ = false;
                    continue;
                }
            }
        }
        registered_ = ok;
        if (ok)
        {
            everRegistered_ = true;
            again = false;
        }
        waitRegistry();
    }
}

// Until the next update of the registry: 5 s, or at once when a route or an output format changed.
void NmosNode::waitRegistry()
{
    for (int i = 0; i < 50 && !stop_ && !changed_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

void NmosNode::handle(HttpRequest const& req, HttpResponse& res)
{
    if (req.method != "OPTIONS")
    {
        {
            std::lock_guard lock(mu_);
            answer(req, req.method, res);
        }
        if (req.method == "PATCH" || req.method == "POST") saveRoutes();
        return;
    }
    std::lock_guard lock(mu_);
    // A CORS pre-flight: 200 for every resource there is.
    answer(req, "GET", res);
    if (res.status == 404) return;
    res = HttpResponse{};
    res.contentType = "application/json";
}

void NmosNode::answer(HttpRequest const& req, std::string const& method, HttpResponse& res)
{
    std::vector<std::string> path;
    std::istringstream segments(req.path);
    for (std::string segment; std::getline(segments, segment, '/');)
    {
        if (!segment.empty()) path.push_back(segment);
    }
    if (!path.empty()) path.erase(path.begin()); // x-nmos
    if (path.empty())
    {
        if (allowed(method, kRead, res)) reply(res, strings({"node/", "connection/"}));
        return;
    }
    auto const api = path[0];
    std::vector<std::string> const versions = api == "node" ? std::vector<std::string>{"v1.3"} : std::vector<std::string>{"v1.1", "v1.2"};
    if (api == "node" || api == "connection")
    {
        if (path.size() == 1)
        {
            std::vector<std::string> list;
            for (auto const& version : versions) list.push_back(version + "/");
            if (allowed(method, kRead, res)) reply(res, strings(list));
            return;
        }
        if (std::find(versions.begin(), versions.end(), path[1]) != versions.end())
        {
            path.erase(path.begin(), path.begin() + 2);
            if (api == "node") answerNode(method, path, res);
            else answerConnection(req, method, path, res);
            return;
        }
    }
    replyError(res, 404, "not found");
}

void NmosNode::answerNode(std::string const& method, std::vector<std::string> const& path, HttpResponse& res) const
{
    if (path.size() == 3 && path[0] == "receivers" && path[2] == "target")
    {
        for (auto const& channel : channels_)
        {
            if (channel.receiver.id != path[1]) continue;
            if (allowed(method, "PUT", res)) replyError(res, 501, "use the Connection API");
            return;
        }
    }
    if (path.empty())
    {
        if (allowed(method, kRead, res)) reply(res, strings({"self/", "sources/", "flows/", "devices/", "senders/", "receivers/"}));
        return;
    }
    if (path.size() == 1 && path[0] == "self")
    {
        if (allowed(method, kRead, res)) reply(res, nodeJson());
        return;
    }
    static std::map<std::string, std::string> const types{
        {"devices", "device"}, {"sources", "source"}, {"flows", "flow"}, {"senders", "sender"}, {"receivers", "receiver"}};
    auto const type = types.find(path[0]);
    if (type != types.end() && path.size() <= 2)
    {
        Json list = Json::array();
        for (auto& resource : resources())
        {
            if (resource.type != type->second) continue;
            if (path.size() == 1) list.push(std::move(resource.data));
            else if (resource.data.find("id")->s == path[1])
            {
                if (allowed(method, kRead, res)) reply(res, resource.data);
                return;
            }
        }
        if (path.size() == 1)
        {
            if (allowed(method, kRead, res)) reply(res, list);
            return;
        }
    }
    replyError(res, 404, "not found");
}

NmosNode::Port* NmosNode::findPort(bool sender, std::string const& id, std::size_t& index)
{
    for (index = 0; index < channels_.size(); ++index)
    {
        auto& port = sender ? channels_[index].sender : channels_[index].receiver;
        if (port.id == id) return &port;
    }
    return nullptr;
}

namespace
{
template<typename Leg>
Json legJson(bool sender, Leg const& leg)
{
    Json doc = Json::object();
    doc[sender ? "receiver_id" : "sender_id"] = orNull(leg.peerId);
    doc["master_enable"] = Json::boolean(leg.master);
    doc["activation"] = Json::object();
    doc["activation"]["mode"] = orNull(leg.mode);
    doc["activation"]["requested_time"] = orNull(leg.requestedTime);
    doc["activation"]["activation_time"] = orNull(leg.activationTime);
    if (!sender)
    {
        doc["transport_file"] = Json::object();
        doc["transport_file"]["data"] = Json::nul();
        doc["transport_file"]["type"] = Json::nul();
    }
    Json params = Json::object();
    params["mxl_domain_id"] = orNull(leg.domainId);
    params["mxl_flow_id"] = orNull(leg.flowId);
    doc["transport_params"] = Json::array();
    doc["transport_params"].push(std::move(params));
    return doc;
}
} // namespace

int NmosNode::patch(std::size_t index, bool sender, std::string const& client, Json const& body, Json& answer, std::string& error)
{
    auto& channel = channels_[index];
    auto& port = sender ? channel.sender : channel.receiver;
    auto const refuse = [&](std::string const& why) {
        error = why;
        return 400;
    };
    if (!body.isObject()) return refuse("the body must be a JSON object");
    auto const* activation = body.find("activation");
    auto const* mode = activation != nullptr && activation->isObject() ? activation->find("mode") : nullptr;
    if (port.due != 0 && (mode == nullptr || !mode->isNull()))
    {
        error = "an activation is scheduled; set activation.mode to null to cancel it";
        return 423;
    }
    // A request that is refused leaves the staged parameters as they were.
    Leg staged = port.staged;
    std::int64_t due = 0;
    auto const now = taiNow();
    for (auto const& [key, value] : body.o)
    {
        if (key == "master_enable")
        {
            if (!value.isBool()) return refuse("master_enable must be true or false");
            staged.master = value.b;
        }
        else if (key == (sender ? "receiver_id" : "sender_id"))
        {
            if (!value.isNull() && (!value.isString() || !isUuid(value.s))) return refuse(key + " must be a UUID or null");
            staged.peerId = canonicalUuid(value.s);
        }
        else if (key == "transport_file" && !sender)
        {
            for (auto const& [name, item] : value.o)
            {
                if ((name != "data" && name != "type") || !item.isNull()) return refuse("an MXL receiver takes no transport_file");
            }
            if (!value.isObject()) return refuse("transport_file must be an object");
        }
        else if (key == "transport_params")
        {
            if (!value.isArray() || value.a.size() > 1 || (value.a.size() == 1 && !value.a[0].isObject()))
            {
                return refuse("transport_params must be an array of one object");
            }
            if (value.a.empty()) continue;
            for (auto const& [name, item] : value.a[0].o)
            {
                if (name != "mxl_domain_id" && name != "mxl_flow_id") return refuse("unknown transport parameter " + name);
                bool const isFlow = name == "mxl_flow_id";
                if (!item.isNull() && !item.isString()) return refuse(name + " must be a string or null");
                if (sender)
                {
                    auto const& own = isFlow ? channel.format.flowId : config_.outputDomainId;
                    if (!item.isNull() && item.s != "auto" && canonicalUuid(item.s) != canonicalUuid(own)) return refuse(name + " must be " + own + ", auto or null");
                }
                else if (!item.isNull() && !isUuid(item.s))
                {
                    return refuse(name + " must be a UUID or null");
                }
                (isFlow ? staged.flowId : staged.domainId) = canonicalUuid(item.s);
            }
        }
        else if (key == "activation")
        {
            if (mode == nullptr || (!mode->isNull() && !mode->isString())) return refuse("activation needs a mode");
            for (auto const& [name, item] : value.o)
            {
                if (name != "mode" && name != "requested_time") return refuse("unknown activation parameter " + name);
                if (!item.isNull() && !item.isString()) return refuse(name + " must be a string or null");
            }
            auto const* requested = value.find("requested_time");
            staged.mode = mode->s;
            staged.requestedTime.clear();
            staged.activationTime.clear();
            if (mode->isNull() || mode->s == kImmediate) continue;
            if (mode->s != kAbsolute && mode->s != kRelative) return refuse("unknown activation mode " + mode->s);
            auto const time = requested != nullptr ? parseTime(requested->s) : -1;
            if (time < 0) return refuse("requested_time must be <seconds>:<nanoseconds>");
            due = mode->s == kRelative ? now + std::min(time, std::numeric_limits<std::int64_t>::max() - now) : std::max<std::int64_t>(time, 1);
            staged.requestedTime = requested->s;
            staged.activationTime = timeText(due);
        }
        else
        {
            return refuse("unknown parameter " + key);
        }
    }
    port.staged = staged;
    port.due = due;
    port.client = client;
    if (staged.mode == kImmediate)
    {
        activate(index, sender, staged.mode, now);
        staged.activationTime = port.active.activationTime;
    }
    else if (due != 0)
    {
        scheduled_.notify_all();
    }
    answer = legJson(sender, staged);
    return due != 0 ? 202 : 200;
}

void NmosNode::answerConnection(HttpRequest const& req, std::string const& method, std::vector<std::string> const& path, HttpResponse& res)
{
    auto const list = [&](std::vector<std::string> const& items) {
        if (allowed(method, kRead, res)) reply(res, strings(items));
    };
    auto const body = [&](Json& doc) {
        try
        {
            doc = parseJson(req.body);
            return true;
        }
        catch (JsonError const& ex)
        {
            replyError(res, 400, std::string("invalid JSON: ") + ex.what());
            return false;
        }
    };
    if (path.empty()) return list({"bulk/", "single/"});
    bool const bulk = path[0] == "bulk";
    if ((!bulk && path[0] != "single") || path.size() > 4) return replyError(res, 404, "not found");
    if (path.size() == 1) return list({"senders/", "receivers/"});
    bool const sender = path[1] == "senders";
    if (!sender && path[1] != "receivers") return replyError(res, 404, "not found");
    if (bulk)
    {
        if (path.size() > 2) return replyError(res, 404, "not found");
        Json items;
        if (!allowed(method, "POST", res) || !body(items)) return;
        bool valid = items.isArray();
        for (auto const& item : items.a)
        {
            auto const* id = item.find("id");
            valid = valid && item.isObject() && item.o.size() == 2 && id != nullptr && id->isString() && isUuid(id->s) && item.find("params") != nullptr;
        }
        if (!valid) return replyError(res, 400, "the body must be an array of objects with id and params");
        Json results = Json::array();
        for (auto const& item : items.a)
        {
            auto const& id = item.find("id")->s;
            std::size_t index = 0;
            Json ignored;
            std::string error = "not found";
            int const code = findPort(sender, id, index) == nullptr ? 404 : patch(index, sender, req.client, *item.find("params"), ignored, error);
            Json result = code >= 400 ? errorJson(code, error) : Json::object();
            result["id"] = Json::str(id);
            result["code"] = Json::number(code);
            results.push(std::move(result));
        }
        return reply(res, results);
    }
    if (path.size() == 2)
    {
        std::vector<std::string> ids;
        for (auto const& channel : channels_) ids.push_back((sender ? channel.sender.id : channel.receiver.id) + "/");
        return list(ids);
    }
    std::size_t index = 0;
    auto* port = findPort(sender, path[2], index);
    if (port == nullptr) return replyError(res, 404, "not found");
    if (path.size() == 3)
    {
        std::vector<std::string> parts{"constraints/", "staged/", "active/"};
        if (sender) parts.push_back("transportfile/");
        parts.push_back("transporttype/");
        return list(parts);
    }
    auto const& part = path[3];
    if (part == "staged" && (method == "PATCH" || method == "PUT"))
    {
        Json request;
        if (!body(request)) return;
        Json answer;
        std::string error;
        int const code = patch(index, sender, req.client, request, answer, error);
        if (code >= 400) return replyError(res, code, error);
        return reply(res, answer, code);
    }
    if (part == "staged")
    {
        if (allowed(method, "GET, HEAD, PATCH", res)) reply(res, legJson(sender, port->staged));
        return;
    }
    if (part != "active" && part != "constraints" && part != "transporttype") return replyError(res, 404, sender && part == "transportfile" ? "MXL has no transport file" : "not found");
    if (!allowed(method, kRead, res)) return;
    if (part == "active") return reply(res, legJson(sender, port->active));
    if (part == "transporttype") return reply(res, Json::str(kTransport));
    Json params = Json::object();
    params["mxl_domain_id"] = Json::object();
    params["mxl_flow_id"] = Json::object();
    if (sender)
    {
        params["mxl_domain_id"]["enum"] = strings({config_.outputDomainId});
        params["mxl_flow_id"]["enum"] = strings({channels_[index].format.flowId});
    }
    Json constraints = Json::array();
    constraints.push(std::move(params));
    reply(res, constraints);
}

} // namespace cc
