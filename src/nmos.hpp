#pragma once

#include "config.hpp"
#include "http.hpp"
#include "util/json.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cc
{

struct NmosRoute
{
    bool enable = false;
    std::string domainId;
    std::string flowId;
    std::string senderId;
    bool senderEnable = true; // master_enable of the channel's own sender
};

struct OutputFormat
{
    std::string flowId;
    int width = 1920;
    int height = 1080;
    int rateNum = 50;
    int rateDen = 1;
    bool interlaced = false;
    // IS-04 interlace_mode, as the input's flow_def (interlaced_tff or interlaced_bff). grain_rate
    // stays the declared frame rate, as IS-04 has it for interlaced video; MXL's grains are fields.
    std::string interlaceMode = "progressive";
    std::string colorspace = "BT709";
    bool operator==(OutputFormat const&) const = default;
};

class NmosNode
{
public:
    explicit NmosNode(Config config);
    ~NmosNode();

    void start();
    void stop();
    void handle(HttpRequest const& req, HttpResponse& res);
    [[nodiscard]] NmosRoute route(int channel) const;
    void setOutput(int channel, OutputFormat format);
    [[nodiscard]] OutputFormat output(int channel) const;
    [[nodiscard]] Json summary() const;
    [[nodiscard]] std::string nodeId() const { return nodeId_; }
    [[nodiscard]] std::string deviceId() const { return deviceId_; }
    [[nodiscard]] bool registered() const { return registered_.load(); }
    [[nodiscard]] bool hasRegistry() const { return !config_.nmosRegistryAddress.empty(); }
    [[nodiscard]] bool ready() const;
    [[nodiscard]] Json exportRoutes() const;
    // apply false: only checks the routes.
    bool importRoutes(Json const& routes, std::string& error, bool apply = true);

private:
    // The staged or active state of an IS-05 sender or receiver. Empty strings are null; a sender's
    // staged parameters can also be "auto".
    struct Leg
    {
        bool master = false;
        std::string domainId;
        std::string flowId;
        std::string peerId; // sender_id of a receiver, receiver_id of a sender
        std::string mode;   // the activation: pending on /staged, the last one on /active
        std::string requestedTime;
        std::string activationTime;
    };
    struct Port
    {
        std::string id;
        std::string version; // IS-04
        Leg staged;
        Leg active;
        std::int64_t due = 0; // TAI ns of a scheduled activation, 0 for none
        std::string client;   // the address that sent the last PATCH, for the log
    };
    struct Channel
    {
        Port receiver;
        Port sender;
        std::string sourceId;
        std::string essenceVersion; // of the Source and the Flow
        OutputFormat format;
    };
    struct Resource
    {
        std::string type; // node, device, source, flow, sender or receiver
        Json data;
    };

    [[nodiscard]] std::string nextVersion();
    [[nodiscard]] Json nodeJson() const;
    [[nodiscard]] Json deviceJson() const;
    [[nodiscard]] Json sourceJson(std::size_t index) const;
    [[nodiscard]] Json flowJson(std::size_t index) const;
    [[nodiscard]] Json senderJson(std::size_t index) const;
    [[nodiscard]] Json receiverJson(std::size_t index) const;
    [[nodiscard]] std::vector<Resource> resources() const;
    [[nodiscard]] Json tagsJson() const;
    void answer(HttpRequest const& req, std::string const& method, HttpResponse& res);
    void answerNode(std::string const& method, std::vector<std::string> const& path, HttpResponse& res) const;
    void answerConnection(HttpRequest const& req, std::string const& method, std::vector<std::string> const& path, HttpResponse& res);
    [[nodiscard]] Port* findPort(bool sender, std::string const& id, std::size_t& index);
    // A PATCH on /staged: the status code, and the answer or the error text.
    int patch(std::size_t index, bool sender, std::string const& client, Json const& body, Json& answer, std::string& error);
    void activate(std::size_t index, bool sender, std::string const& mode, std::int64_t at);
    void logSender(std::size_t index, bool on, std::string const& client) const;
    void activationLoop();
    void registryLoop();
    void waitRegistry();
    [[nodiscard]] int registration(std::string const& method, std::string const& path, std::string const& body = {}) const;
    void loadRoutes();
    void saveRoutes();
    void publishRoutesUnlocked();
    [[nodiscard]] std::string origin() const;
    [[nodiscard]] std::string deviceLabel() const;

    Config config_;
    std::string nodeId_;
    std::string deviceId_;
    std::string startVersion_; // of the resources that never change
    std::int64_t lastVersion_ = 0;
    std::vector<Channel> channels_;
    mutable std::mutex mu_;
    // The active routes as the media threads read them, under their own lock: mu_ is held while a
    // request is answered.
    mutable std::mutex routesMu_;
    std::vector<NmosRoute> routes_;
    std::mutex fileMu_;          // one writer of routes.json at a time; taken before mu_
    bool routesUnsaved_ = false; // under mu_
    std::thread registry_;
    std::thread activations_; // scheduled activations
    std::condition_variable scheduled_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> registered_{false};
    std::atomic<bool> everRegistered_{false};
    std::atomic<bool> changed_{false}; // a route or output format the registry does not have yet
};

} // namespace cc
