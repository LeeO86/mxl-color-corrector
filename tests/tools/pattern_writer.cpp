#include "color/bt709.hpp"
#include "v210.hpp"

#include <mxl/flow.h>
#include <mxl/mxl.h>
#include <mxl/time.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

namespace
{
std::string arg(int argc, char** argv, std::string const& name, std::string const& fallback)
{
    for (int i = 1; i < argc - 1; ++i)
    {
        if (argv[i] == name) return argv[i + 1];
    }
    return fallback;
}

int argInt(int argc, char** argv, std::string const& name, int fallback)
{
    auto text = arg(argc, argv, name, "");
    return text.empty() ? fallback : std::stoi(text);
}

void putPixel(std::vector<std::uint16_t>& y, std::vector<std::uint16_t>& cb, std::vector<std::uint16_t>& cr, int x, double R, double G, double B)
{
    double Y, Cb, Cr;
    cc::bt709::rgbToCode(R, G, B, Y, Cb, Cr);
    y[static_cast<std::size_t>(x)] = static_cast<std::uint16_t>(std::lround(std::clamp(Y, 0.0, 1023.0)));
    if ((x % 2) == 0)
    {
        cb[static_cast<std::size_t>(x / 2)] = static_cast<std::uint16_t>(std::lround(std::clamp(Cb, 0.0, 1023.0)));
        cr[static_cast<std::size_t>(x / 2)] = static_cast<std::uint16_t>(std::lround(std::clamp(Cr, 0.0, 1023.0)));
    }
}
} // namespace

int main(int argc, char** argv)
{
    auto domain = arg(argc, argv, "--domain", "/tmp/mxl-cc-src");
    auto domainId = arg(argc, argv, "--domain-id", "11111111-1111-4111-8111-111111111111");
    auto flowId = arg(argc, argv, "--flow-id", "22222222-2222-4222-8222-222222222222");
    int width = argInt(argc, argv, "--width", 1920);
    int height = argInt(argc, argv, "--height", 1080);
    int rate = argInt(argc, argv, "--rate", 50);
    int sliceLines = argInt(argc, argv, "--slices", 16);
    int sleepUs = argInt(argc, argv, "--sleep-us", 50);
    int seconds = argInt(argc, argv, "--seconds", 8);
    // 1: write each grain at its time (a real-time source); 0: as fast as the slice sleeps allow.
    bool const paced = argInt(argc, argv, "--paced", 0) != 0;
    // Index grains this many grains behind the clock, as a gateway indexing by capture time does.
    int const lagGrains = argInt(argc, argv, "--lag-grains", 0);
    // Write domain_def.json only this long after the flow (a domain made again in that order).
    int const lateDomainDefMs = argInt(argc, argv, "--late-domain-def", 0);
    // interlaced_tff / interlaced_bff: --rate is the frame rate (25 or 30000/1001 as 30); each MXL
    // grain is one field (height / 2 lines) at twice it. Even indices are the first field: the top
    // field (even frame rows) for tff, the bottom field (odd rows) for bff. The bottom field's bars
    // run the other way (black first), so a reader can tell the fields apart.
    auto interlace = arg(argc, argv, "--interlace", "progressive");
    bool const interlaced = interlace == "interlaced_tff" || interlace == "interlaced_bff";
    // What each grain is, repeated from the first: V valid; I flagged invalid, its payload untouched;
    // M not written (MXL marks it invalid with 0 slices when the next grain is opened). A gateway that
    // loses packets writes such a flow.
    auto const grains = arg(argc, argv, "--grains", "V");
    // 1: the first luma sample of a grain is 64 + index % 800, so a reader can tell which grain it sees.
    bool const stamp = argInt(argc, argv, "--stamp", 0) != 0;
    if (grains.empty() || grains.find_first_not_of("VIM") != std::string::npos) return 2;
    if (width % 2 || width < 2 || height < 1 || sliceLines < 1 || (interlaced && height % 2)) return 2;

    std::filesystem::create_directories(domain);
    auto writeDomainDef = [&] {
        std::ofstream out(std::filesystem::path(domain) / "domain_def.json");
        out << "{\"id\":\"" << domainId << "\",\"label\":\"cc-pattern\"}\n";
    };
    if (lateDomainDefMs <= 0) writeDomainDef();
    {
        std::ofstream out(std::filesystem::path(domain) / "options.json");
        out << "{\"urn:x-mxl:option:history_duration/v1.0\": 200000000}\n";
    }
    auto* instance = mxlCreateInstance(domain.c_str(), nullptr);
    if (!instance)
    {
        std::cerr << "mxlCreateInstance failed\n";
        return 1;
    }
    int const rateNum = interlaced && rate == 30 ? 30000 : rate;
    int const rateDen = interlaced && rate == 30 ? 1001 : 1;
    std::string json = std::string("{\n  \"id\": \"") + flowId + "\",\n  \"label\": \"CC bars\",\n  \"description\": \"bars and ramp\",\n"
        "  \"format\": \"urn:x-nmos:format:video\",\n  \"media_type\": \"video/v210\",\n"
        "  \"tags\": {\"urn:x-nmos:tag:grouphint/v1.0\": [\"Bars:Video\"]},\n  \"grain_rate\": {\"numerator\": " +
        std::to_string(rateNum) + ", \"denominator\": " + std::to_string(rateDen) + "},\n  \"frame_width\": " + std::to_string(width) + ",\n  \"frame_height\": " + std::to_string(height) +
        ",\n  \"interlace_mode\": \"" + interlace + "\",\n  \"colorspace\": \"BT709\",\n  \"components\": [\n"
        "    {\"name\": \"Y\", \"width\": " + std::to_string(width) + ", \"height\": " + std::to_string(height) + ", \"bit_depth\": 10},\n"
        "    {\"name\": \"Cb\", \"width\": " + std::to_string(width / 2) + ", \"height\": " + std::to_string(height) + ", \"bit_depth\": 10},\n"
        "    {\"name\": \"Cr\", \"width\": " + std::to_string(width / 2) + ", \"height\": " + std::to_string(height) + ", \"bit_depth\": 10}\n  ]\n}\n";
    mxlFlowWriter writer = nullptr;
    bool created = false;
    if (mxlCreateFlowWriter(instance, json.c_str(), nullptr, &writer, nullptr, &created) != MXL_STATUS_OK)
    {
        std::cerr << "mxlCreateFlowWriter failed\n";
        return 1;
    }
    if (lateDomainDefMs > 0)
    {
        ::usleep(static_cast<useconds_t>(lateDomainDefMs) * 1000);
        writeDomainDef();
    }
    int const stride = cc::v210Stride(width);
    std::vector<std::uint8_t> frame(static_cast<std::size_t>(stride * height));
    double const bars[8][3] = {{1, 1, 1}, {1, 1, 0}, {0, 1, 1}, {0, 1, 0}, {1, 0, 1}, {1, 0, 0}, {0, 0, 1}, {0, 0, 0}};
    int const barW = std::max(1, width / 8);
    int const split = height * 2 / 3;
    for (int row = 0; row < height; ++row)
    {
        std::vector<std::uint16_t> y(static_cast<std::size_t>(width));
        std::vector<std::uint16_t> cb(static_cast<std::size_t>(width / 2), 512);
        std::vector<std::uint16_t> cr(static_cast<std::size_t>(width / 2), 512);
        for (int x = 0; x < width; ++x)
        {
            if (row < split)
            {
                int const band = interlaced && (row % 2) == 1 ? 7 - std::min(7, x / barW) : std::min(7, x / barW);
                putPixel(y, cb, cr, x, bars[band][0], bars[band][1], bars[band][2]);
            }
            else
            {
                double const t = width <= 1 ? 0 : static_cast<double>(x) / static_cast<double>(width - 1);
                putPixel(y, cb, cr, x, t, t, t);
            }
        }
        cc::packV210Line(frame.data() + static_cast<std::size_t>(row * stride), width, stride, y.data(), cb.data(), cr.data());
    }
    // MXL indexes an interlaced flow by field.
    mxlRational edit{interlaced ? rateNum * 2 : rateNum, rateDen};
    int const grainLines = interlaced ? height / 2 : height;
    auto index = mxlGetCurrentIndex(&edit) - static_cast<std::uint64_t>(std::max(lagGrains, 0));
    auto const until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    std::size_t count = 0;
    std::cerr << "{\"flow\":\"" << flowId << "\",\"domain\":\"" << domainId << "\",\"index\":" << index << "}\n";
    while (std::chrono::steady_clock::now() < until)
    {
        while (paced && mxlGetCurrentIndex(&edit) < index + static_cast<std::uint64_t>(std::max(lagGrains, 0)) && std::chrono::steady_clock::now() < until)
            ::usleep(1000);
        char const kind = grains[count++ % grains.size()];
        if (kind == 'M')
        {
            ++index;
            continue;
        }
        mxlGrainInfo info{};
        std::uint8_t* payload = nullptr;
        if (mxlFlowWriterOpenGrain(writer, index, &info, &payload) != MXL_STATUS_OK || payload == nullptr) break;
        if (info.grainSize < static_cast<std::size_t>(stride) * static_cast<std::size_t>(grainLines))
        {
            std::cerr << "grain of " << info.grainSize << " bytes is smaller than " << grainLines << " lines\n";
            mxlFlowWriterCancelGrain(writer);
            break;
        }
        if (kind == 'I')
        {
            info.index = index++;
            info.flags = MXL_GRAIN_FLAG_INVALID;
            info.validSlices = info.totalSlices;
            if (mxlFlowWriterCommitGrain(writer, &info) != MXL_STATUS_OK) break;
            continue;
        }
        // The frame rows of this grain: all of them, or one field's.
        int const parity = !interlaced ? 0 : ((index % 2 == 0) == (interlace == "interlaced_tff") ? 0 : 1);
        int const rowStep = interlaced ? 2 : 1;
        int written = 0;
        while (written < grainLines)
        {
            int const n = std::min(sliceLines, grainLines - written);
            for (int line = written; line < written + n; ++line)
            {
                std::memcpy(payload + static_cast<std::size_t>(line) * static_cast<std::size_t>(stride),
                    frame.data() + static_cast<std::size_t>(line * rowStep + parity) * static_cast<std::size_t>(stride), static_cast<std::size_t>(stride));
            }
            if (stamp && written == 0)
            {
                // v210: the first luma sample is bits 10-19 of the first word.
                std::uint32_t word = 0;
                std::memcpy(&word, payload, sizeof(word));
                word = (word & ~(0x3ffu << 10)) | (static_cast<std::uint32_t>(64 + index % 800) << 10);
                std::memcpy(payload, &word, sizeof(word));
            }
            written += n;
            info.index = index;
            info.flags = 0;
            info.validSlices = static_cast<std::uint16_t>(std::min(written, grainLines));
            if (mxlFlowWriterCommitGrain(writer, &info) != MXL_STATUS_OK) break;
            if (sleepUs > 0 && written < grainLines) ::usleep(static_cast<useconds_t>(sleepUs));
        }
        ++index;
    }
    mxlReleaseFlowWriter(instance, writer);
    mxlDestroyInstance(instance);
    return 0;
}
