#include <hiredis/hiredis.h>
#include <nlohmann/json.hpp>
#include <iostream>
#include <string>
#include <cstdlib>
#include <csignal>
#include <atomic>
#include <iomanip>
#include <cctype>

using json = nlohmann::json;

static std::atomic<bool> g_running(true);
static void SignalHandler(int) { g_running = false; }
static size_t g_msg_count = 0;

static void PrintSep(char ch = '=') {
    std::cout << std::string(62, ch) << std::endl;
}

static void PrintHeader(const std::string& channel) {
    ++g_msg_count;
    PrintSep('=');
    std::cout << "  #" << std::setw(4) << g_msg_count
              << "  MID360 Subscriber  |  " << channel << std::endl;
    PrintSep('=');
}

static void PrintField(const std::string& key, const std::string& val, int w = 14) {
    std::cout << "  " << std::left << std::setw(w) << key << ": " << val << std::endl;
}

static void PrintDivider() {
    std::cout << "  " << std::string(58, '-') << std::endl;
}

static std::string StatusLabel(const std::string& trigger_zone,
                               const std::string& trigger_display) {
    if (trigger_zone.empty() || trigger_zone == "none") {
        return "CLEAR (no obstacle)";
    }
    const std::string& label = trigger_display.empty() ? trigger_zone : trigger_display;
    std::string upper;
    upper.reserve(label.size());
    for (char ch : label) {
        upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }
    return upper;
}

static void PrintFormattedOutput(const std::string& channel, const std::string& payload) {
    json j;
    try {
        j = json::parse(payload);
    } catch (const std::exception& e) {
        std::cerr << "[ERR] JSON parse error on " << channel << ": " << e.what() << std::endl;
        return;
    }

    PrintHeader(channel);

    int coding = 0;
    int cluster_count = 0;
    float nearest = -1.f;
    std::string trigger_code_str = "NONE";
    std::string trigger_zone_str = "none";
    std::string trigger_display_str;

    if (j.contains("trigger")) {
        coding = j["trigger"].value("coding", 0);
        trigger_code_str = j["trigger"].value("trigger_code", "NONE");
        trigger_zone_str = j["trigger"].value("zone", std::string("none"));
        trigger_display_str = j["trigger"].value("display_name", std::string());
    }
    cluster_count = j.value("cluster_count", 0);
    nearest = j.value("nearest_obstacle_distance_m", -1.f);

    std::cout << "  Status     : " << StatusLabel(trigger_zone_str, trigger_display_str)
              << " (coding=" << coding << ")  [" << trigger_code_str << "]" << std::endl;

    std::cout << "  Clusters   : " << cluster_count;
    if (nearest >= 0.f) {
        std::cout << "              Nearest: "
                  << std::fixed << std::setprecision(3) << nearest << " m";
    }
    std::cout << std::endl;

    uint64_t ts = j.value("timestamp_ms", 0ULL);
    std::string frame = j.value("frame_id", "?");
    std::string roi_resolved = "?";
    if (j.contains("roi_frame")) {
        roi_resolved = j["roi_frame"].value("resolved", "?");
    }

    PrintField("Timestamp", std::to_string(ts));
    PrintField("Frame", frame);
    PrintField("ROI", roi_resolved);

    if (j.contains("clusters") && j["clusters"].is_array() && !j["clusters"].empty()) {
        PrintDivider();
        for (const auto& c : j["clusters"]) {
            int id   = c.value("id", 0);
            std::string czone = c.value("zone", "?");
            int pts  = c.value("point_count", 0);
            float dc = c.value("distance_center_m", 0.f);
            float dn = c.value("distance_nearest_m", 0.f);

            std::cout << "  Cluster #" << id << "  [" << czone << "]"
                      << "  pts=" << pts << std::endl;
            std::cout << "    Distance   center=" << std::fixed << std::setprecision(3)
                      << dc << " m   nearest=" << dn << " m" << std::endl;

            auto print_pt = [&](const std::string& label, const json& pt) {
                if (pt.is_object()) {
                    std::cout << "    " << label << " ("
                              << pt.value("x", 0.f) << ", "
                              << pt.value("y", 0.f) << ", "
                              << pt.value("z", 0.f) << ")" << std::endl;
                }
            };
            if (c.contains("center_lidar")) print_pt("Lidar frame:", c["center_lidar"]);
            if (c.contains("center_robot")) print_pt("Robot frame:", c["center_robot"]);
        }
    }

    if (j.contains("odom")) {
        PrintDivider();
        bool avail = j["odom"].value("available", false);
        if (avail) {
            std::cout << "  Odom       : available"
                      << "  x=" << std::fixed << std::setprecision(3)
                      << j["odom"].value("x", 0.0)
                      << "  y=" << j["odom"].value("y", 0.0)
                      << "  yaw=" << j["odom"].value("yaw", 0.0)
                      << "  age_ms=" << j["odom"].value("age_ms", -1.0)
                      << std::endl;
        } else {
            std::cout << "  Odom       : unavailable" << std::endl;
        }
    }

    PrintSep('=');
    std::cout << std::flush;
}

int main(int argc, char** argv) {
    std::string host = "127.0.0.1";
    int port = 6379;
    std::string channel_pattern = "mid360:*";
    std::string username;
    std::string password;

    if (argc >= 2) host = argv[1];
    if (argc >= 3) port = std::atoi(argv[2]);
    if (argc >= 4) channel_pattern = argv[3];
    if (argc >= 5) username = argv[4];
    if (argc >= 6) password = argv[5];

    signal(SIGINT, SignalHandler);
    signal(SIGTERM, SignalHandler);

    std::cout << "[INFO] redis_subscriber" << std::endl;
    std::cout << "[INFO] Redis: " << host << ":" << port << std::endl;
    std::cout << "[INFO] PSUBSCRIBE \"" << channel_pattern << "\"" << std::endl;
    std::cout << "[INFO] Listening... (Ctrl+C to stop)" << std::endl;

    redisContext* ctx = redisConnect(host.c_str(), port);
    if (!ctx || ctx->err) {
        std::cerr << "[ERR] Connect: " << (ctx ? ctx->errstr : "null") << std::endl;
        if (ctx) redisFree(ctx);
        return 1;
    }

    if (!password.empty()) {
        redisReply* r = nullptr;
        if (!username.empty())
            r = (redisReply*)redisCommand(ctx, "AUTH %s %s", username.c_str(), password.c_str());
        else
            r = (redisReply*)redisCommand(ctx, "AUTH %s", password.c_str());
        bool ok = (r && r->type == REDIS_REPLY_STATUS && r->str && std::string(r->str) == "OK");
        if (r) freeReplyObject(r);
        if (!ok) {
            std::cerr << "[ERR] AUTH failed" << std::endl;
            redisFree(ctx);
            return 1;
        }
    }

    redisReply* r = (redisReply*)redisCommand(ctx, "PSUBSCRIBE %s", channel_pattern.c_str());
    if (!r) {
        std::cerr << "[ERR] PSUBSCRIBE failed" << std::endl;
        redisFree(ctx);
        return 1;
    }
    freeReplyObject(r);

    while (g_running) {
        void* raw = nullptr;
        int rc = redisGetReply(ctx, &raw);
        if (rc != REDIS_OK || !raw) {
            if (g_running) {
                std::cerr << "[WARN] Connection lost, reconnecting..." << std::endl;
                redisFree(ctx);
                ctx = redisConnect(host.c_str(), port);
                if (!ctx || ctx->err) {
                    std::cerr << "[ERR] Reconnect failed" << std::endl;
                    if (ctx) redisFree(ctx);
                    break;
                }
                r = (redisReply*)redisCommand(ctx, "PSUBSCRIBE %s", channel_pattern.c_str());
                if (r) freeReplyObject(r);
            }
            continue;
        }

        r = (redisReply*)raw;
        if (r->type == REDIS_REPLY_ARRAY && r->elements >= 4 &&
            r->element[0] && r->element[0]->str &&
            std::string(r->element[0]->str) == "pmessage") {

            std::string ch = r->element[2] ? r->element[2]->str : "?";
            std::string payload = r->element[3] ? r->element[3]->str : "";
            std::cout << std::endl;
            PrintFormattedOutput(ch, payload);
        }
        freeReplyObject(r);
    }

    std::cout << std::endl << "[INFO] Shutdown." << std::endl;
    redisFree(ctx);
    return 0;
}
