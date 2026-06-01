#define PCL_NO_PRECOMPILE

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <WinSock2.h>
#include <Windows.h>
#include <WS2tcpip.h>
#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif
#endif

#include "livox_lidar_api.h"
#include "livox_lidar_def.h"

#include <cstdint>
#include <array>
#include <mutex>
#include <atomic>
#include <thread>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>
#include <limits>
#include <filesystem>
#include <system_error>

#include <pcl/point_cloud.h>
#include <pcl/point_types.h>
#include <pcl/register_point_struct.h>
#include <pcl/visualization/pcl_visualizer.h>
#include <pcl/filters/voxel_grid.h>
#include <pcl/search/kdtree.h>
#include <pcl/segmentation/extract_clusters.h>
#include <pcl/common/centroid.h>
#include <pcl/common/common.h>

#include <hiredis/hiredis.h>
#include <nlohmann/json.hpp>

#include "logger.h"

using json = nlohmann::json;
namespace fs = std::filesystem;

// =========================
// 原始点类型（含 Livox tag）
// =========================
struct EIGEN_ALIGN16 PointXYZITag {
    PCL_ADD_POINT4D;
    float intensity;
    std::uint8_t tag;
    std::uint8_t conf_glue;       // bit 0~1
    std::uint8_t conf_particle;   // bit 2~3
    std::uint8_t conf_other;      // bit 4~5
    std::uint8_t reserved_bits;   // bit 6~7
    EIGEN_MAKE_ALIGNED_OPERATOR_NEW
};

POINT_CLOUD_REGISTER_POINT_STRUCT(PointXYZITag,
    (float, x, x)
    (float, y, y)
    (float, z, z)
    (float, intensity, intensity)
    (std::uint8_t, tag, tag)
    (std::uint8_t, conf_glue, conf_glue)
    (std::uint8_t, conf_particle, conf_particle)
    (std::uint8_t, conf_other, conf_other)
    (std::uint8_t, reserved_bits, reserved_bits)
)

using RawPointT = PointXYZITag;
using RawCloudT = pcl::PointCloud<RawPointT>;
using ProcPointT = pcl::PointXYZI;
using ProcCloudT = pcl::PointCloud<ProcPointT>;

// =========================
// 点云缓冲辅助
// =========================
static RawCloudT::Ptr MakeEmptyRawCloud() {
    auto cloud = RawCloudT::Ptr(new RawCloudT());
    cloud->points.clear();
    cloud->width = 0;
    cloud->height = 1;
    cloud->is_dense = false;
    return cloud;
}

static void ResetRawCloud(const RawCloudT::Ptr& cloud) {
    if (!cloud) return;
    cloud->points.clear();
    cloud->width = 0;
    cloud->height = 1;
    cloud->is_dense = false;
}

// =========================
// tag 位解析
// =========================
static inline uint8_t GetGlueConfidence(uint8_t tag) {
    return tag & 0x03;
}

static inline uint8_t GetParticleConfidence(uint8_t tag) {
    return (tag >> 2) & 0x03;
}

static inline uint8_t GetOtherConfidence(uint8_t tag) {
    return (tag >> 4) & 0x03;
}

static inline uint8_t GetReservedBits(uint8_t tag) {
    return (tag >> 6) & 0x03;
}

static inline const char* ConfToText(uint8_t c) {
    switch (c) {
    case 0: return "  ";
    case 1: return "  ";
    case 2: return "  ";
    default: return "    ";
    }
}

// =========================
// 全局缓存：双缓冲版
// g_write_cloud: 回调线程写入
// g_read_cloud : 主线程读取/处理
// =========================
static std::mutex g_mtx;
static RawCloudT::Ptr g_write_cloud = MakeEmptyRawCloud();
static RawCloudT::Ptr g_read_cloud = MakeEmptyRawCloud();
static std::atomic<bool> g_has_new(false);
static std::atomic<uint64_t> g_packet_count(0);
static std::atomic<uint32_t> g_last_data_type(0);
static std::atomic<int> g_lidar_online_count(0);

// =========================
// 配置结构
// =========================
struct ZoneDef {
    int id = 0;
    std::string name;
    std::string display_name;
    float min_v = 0.f;
    float max_v = 0.f;
    int color_r = 255, color_g = 255, color_b = 255;
    std::string trigger_code;
    int priority = 0;
    // Assigned in LoadZoneConfig after sorting zones by min_v ascending:
    // 0 = closest to lidar, 1 = next, ... N-1 = farthest. -1 = uninitialized.
    int coding = -1;
};

struct TagFilterConfig {
    bool enable = false;

    bool check_glue = true;
    bool check_particle = false;
    bool check_other = false;

    std::array<bool, 4> keep_glue = { true, true, true, false };
    std::array<bool, 4> keep_particle = { true, true, true, false };
    std::array<bool, 4> keep_other = { true, true, true, false };
};

struct Config {
    // frame
    std::string lidar_frame_id = "mid360_lidar";
    std::string robot_frame_id = "base_link";
    std::string forward_axis = "x";

    // roi
    std::string roi_frame = "robot";
    float roi_x_min = 0.f, roi_x_max = 15.f;
    float roi_y_min = -2.f, roi_y_max = 2.f;
    float roi_z_min = -1.f, roi_z_max = 2.f;

    // preprocess
    bool enable_voxel = true;
    float voxel_leaf_size = 0.08f;
    float near_blind_distance_m = 0.30f;

    // clustering
    float cluster_tolerance = 0.25f;
    int min_cluster_size = 8;
    int max_cluster_size = 10000;

    // visualization
    int point_size = 2;
    bool show_roi_box = true;
    int roi_box_color_r = 0, roi_box_color_g = 255, roi_box_color_b = 255;
    bool show_zone_boxes = true;
    bool show_cluster_boxes = true;
    bool show_status_text = true;
    int viewer_fps_limit = 30;
    int shape_update_interval_ms = 200;

    // output
    bool print_json_to_cmd = false;
    bool print_only_when_changed = false;
    int print_interval_ms = 200;

    // redis publish
    bool redis_enable = false;
    std::string redis_host = "127.0.0.1";
    int redis_port = 6379;
    std::string redis_username = "";
    std::string redis_password = "";
    int redis_db = 0;
    std::string redis_channel = "mid360:clusters";
    // Default false so the publisher emits a heartbeat (coding=0 + monotonic
    // timestamp_ms) every frame even when no obstacle is present. zone_config
    // can still override; keeping false here avoids a "silent on idle" trap if
    // the field is omitted from a future config.
    bool redis_publish_only_when_has_clusters = false;
    int redis_connect_timeout_ms = 1000;
    int redis_reconnect_interval_ms = 1000;

    // extrinsic
    bool extrinsic_enable = false;
    float t_xyz[3] = { 0.f, 0.f, 0.f };
    float rpy_deg[3] = { 0.f, 0.f, 0.f };
    std::string mount_tilt_axis = "pitch";
    // Extra yaw applied AFTER the rpy rotation (xy-plane rotation about robot +Z).
    // Use this to spin the lidar's forward axis 90/-90 degrees without touching
    // the install pitch in rpy_deg. Math: yaw_total = rpy_deg[2] + extra_yaw_deg.
    float extra_yaw_deg = 0.f;

    // odom subscribe
    bool odom_enable = true;
    std::string odom_redis_host = "127.0.0.1";
    int odom_redis_port = 6379;
    std::string odom_redis_username = "";
    std::string odom_redis_password = "";
    int odom_redis_db = 0;
    std::string odom_redis_channel = "robot:odom:2d";
    int odom_reconnect_interval_ms = 1000;

    // tag
    TagFilterConfig tag_filter;

    std::vector<ZoneDef> zones;

    // debug (zone_config.json "debug" section)
    bool debug_print_extrinsic_on_load = false;
    bool debug_log_zone_classification = false;
    bool debug_log_roi_counts = false;
    int debug_log_roi_interval_ms = 1000;
};

// =========================
// 结果结构
// =========================
struct Vec3 {
    float x = 0.f, y = 0.f, z = 0.f;
};

struct ClusterResult {
    int id = 0;
    std::string zone;
    std::string zone_display;
    int point_count = 0;

    Vec3 center_lidar;
    Vec3 center_robot;
    Vec3 center_world;

    float distance_center_m = 0.f;
    float distance_nearest_m = 0.f;

    Vec3 min_pt;
    Vec3 max_pt;
    int color_r = 0, color_g = 255, color_b = 255;
};

struct DetectionOutput {
    uint64_t timestamp_ms = 0;
    std::string frame_id;
    std::string roi_frame_requested = "robot";
    std::string roi_frame_resolved = "robot";
    std::string trigger_zone = "none";
    std::string trigger_display = "none";
    std::string trigger_code = "NONE";
    // -1 = no trigger (heartbeat); 0..N-1 = zone coding (0 = closest to lidar)
    int trigger_coding = -1;
    // Total zones from config; on heartbeat, output coding = zone_count
    int zone_count = 0;
    int cluster_count = 0;
    float nearest_obstacle_distance_m = -1.f;

    bool odom_available = false;
    double odom_x = 0.0;
    double odom_y = 0.0;
    double odom_yaw = 0.0;
    double odom_age_ms = -1.0;

    std::vector<ClusterResult> clusters;
};

struct Odom2D {
    uint64_t timestamp_ns = 0;
    double x = 0.0;
    double y = 0.0;
    double yaw = 0.0;
    bool valid = false;
};

static std::mutex g_odom_mtx;
static Odom2D g_latest_odom;

// =========================
// Windows / 路径 / 进程
// =========================
static fs::path GetExePath() {
#ifdef _WIN32
    char buffer[MAX_PATH] = { 0 };
    DWORD len = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return fs::current_path() / "livox_pcl_demo.exe";
    }
    return fs::path(buffer);
#else
    return fs::current_path() / "livox_pcl_demo.exe";
#endif
}

static fs::path GetExeDir() {
    return GetExePath().parent_path();
}

static bool FileExists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec) && fs::is_regular_file(p, ec);
}

static bool DirExists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec) && fs::is_directory(p, ec);
}

#ifdef _WIN32
static std::string QuoteArg(const std::string& s) {
    return "\"" + s + "\"";
}

static bool StartDetachedProcess(const std::string& cmdline, const std::string& workdir = "") {
    STARTUPINFOA si{};
    PROCESS_INFORMATION pi{};
    si.cb = sizeof(si);

    std::string mutable_cmd = cmdline;

    BOOL ok = CreateProcessA(
        nullptr,
        mutable_cmd.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NEW_CONSOLE,
        nullptr,
        workdir.empty() ? nullptr : workdir.c_str(),
        &si,
        &pi
    );

    if (!ok) {
        Logger::Warn("CreateProcess failed, err=" + std::to_string(GetLastError())
            + ", cmd=" + cmdline);
        return false;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
#endif

static void PrintResolvedPaths(const fs::path& exe_dir,
    const fs::path& livox_cfg,
    const fs::path& zone_cfg) {
    Logger::Info("exe_dir        : " + exe_dir.string());
    Logger::Info("livox config   : " + livox_cfg.string());
    Logger::Info("zone config    : " + zone_cfg.string());
}

// =========================
// 基础工具
// =========================
static uint64_t NowSteadyNs() {
    using namespace std::chrono;
    return (uint64_t)duration_cast<nanoseconds>(
        steady_clock::now().time_since_epoch()).count();
}

static uint64_t NowMs() {
    return NowSteadyNs() / 1000000ull;
}

static float Deg2Rad(float d) { return d * 3.1415926535f / 180.f; }
static float Rad2Deg(float r) { return r * 180.f / 3.1415926535f; }

static bool IsFinite3(float x, float y, float z) {
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
}

static std::string ToLowerAscii(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
}

static bool WantsWorldFrame(const std::string& frame_name) {
    const std::string name = ToLowerAscii(frame_name);
    return name == "world" || name == "map";
}

static const char* ReferenceFrameName(bool use_world_frame) {
    return use_world_frame ? "world" : "robot";
}

static bool HasObstacle(const DetectionOutput& out) {
    return out.cluster_count > 0 && out.nearest_obstacle_distance_m >= 0.f;
}

static bool IsHigherRiskOutput(const DetectionOutput& candidate, const DetectionOutput& current) {
    const bool candidate_has_obstacle = HasObstacle(candidate);
    const bool current_has_obstacle = HasObstacle(current);

    if (candidate_has_obstacle != current_has_obstacle) {
        return candidate_has_obstacle;
    }
    if (!candidate_has_obstacle) {
        return false;
    }

    const int candidate_priority = candidate.trigger_coding >= 0 ? candidate.trigger_coding : 999;
    const int current_priority = current.trigger_coding >= 0 ? current.trigger_coding : 999;
    if (candidate_priority != current_priority) {
        return candidate_priority < current_priority;
    }

    return candidate.nearest_obstacle_distance_m < current.nearest_obstacle_distance_m;
}

static void SortClustersForStablePublish(DetectionOutput& out) {
    std::sort(out.clusters.begin(), out.clusters.end(), [](const ClusterResult& a, const ClusterResult& b) {
        if (a.distance_nearest_m != b.distance_nearest_m) {
            return a.distance_nearest_m < b.distance_nearest_m;
        }
        if (a.zone != b.zone) {
            return a.zone < b.zone;
        }
        return a.id < b.id;
        });
}

static int MountAxisToRpyIndex(const std::string& axis_name) {
    const std::string axis = ToLowerAscii(axis_name);
    if (axis == "roll" || axis == "x") return 0;
    if (axis == "yaw" || axis == "z") return 2;
    return 1;
}

static float AxisInclinationToGroundDeg(float x, float y, float z) {
    return Rad2Deg(std::atan2(z, std::sqrt(x * x + y * y)));
}

static float GetForwardValue(const Vec3& p, const Config& cfg) {
    if (cfg.forward_axis == "x" || cfg.forward_axis == "X") return p.x;
    if (cfg.forward_axis == "y" || cfg.forward_axis == "Y") return p.y;
    if (cfg.forward_axis == "z" || cfg.forward_axis == "Z") return p.z;
    return p.x;
}

static void BuildLidarToRobotR(const Config& cfg, float R[3][3]) {
    float roll = Deg2Rad(cfg.rpy_deg[0]);
    float pitch = Deg2Rad(cfg.rpy_deg[1]);
    // RPY uses ZYX intrinsic order: R = Rz(yaw) * Ry(pitch) * Rx(roll).
    // Adding extra_yaw_deg here is equivalent to left-multiplying the whole
    // matrix by Rz(extra_yaw_deg), i.e. an "after the install pose" horizontal
    // rotation in the robot xy-plane. Kept as a separate config field so users
    // can flip ±90° without touching install pitch in rpy_deg.
    float yaw = Deg2Rad(cfg.rpy_deg[2] + cfg.extra_yaw_deg);

    float cr = std::cos(roll), sr = std::sin(roll);
    float cp = std::cos(pitch), sp = std::sin(pitch);
    float cy = std::cos(yaw), sy = std::sin(yaw);

    R[0][0] = cy * cp;
    R[0][1] = cy * sp * sr - sy * cr;
    R[0][2] = cy * sp * cr + sy * sr;
    R[1][0] = sy * cp;
    R[1][1] = sy * sp * sr + cy * cr;
    R[1][2] = sy * sp * cr - cy * sr;
    R[2][0] = -sp;
    R[2][1] = cp * sr;
    R[2][2] = cp * cr;
}

static Vec3 TransformLidarToRobot(const Vec3& p, const Config& cfg) {
    if (!cfg.extrinsic_enable) return p;

    float R[3][3];
    BuildLidarToRobotR(cfg, R);

    Vec3 out;
    out.x = R[0][0] * p.x + R[0][1] * p.y + R[0][2] * p.z + cfg.t_xyz[0];
    out.y = R[1][0] * p.x + R[1][1] * p.y + R[1][2] * p.z + cfg.t_xyz[1];
    out.z = R[2][0] * p.x + R[2][1] * p.y + R[2][2] * p.z + cfg.t_xyz[2];
    return out;
}

// Inverse of TransformLidarToRobot: p_lidar = R^T * (p_robot - t)
static Vec3 TransformRobotToLidar(const Vec3& p, const Config& cfg) {
    if (!cfg.extrinsic_enable) return p;

    float R[3][3];
    BuildLidarToRobotR(cfg, R);

    float vx = p.x - cfg.t_xyz[0];
    float vy = p.y - cfg.t_xyz[1];
    float vz = p.z - cfg.t_xyz[2];

    Vec3 out;
    out.x = R[0][0] * vx + R[1][0] * vy + R[2][0] * vz;
    out.y = R[0][1] * vx + R[1][1] * vy + R[2][1] * vz;
    out.z = R[0][2] * vx + R[1][2] * vy + R[2][2] * vz;
    return out;
}

static void PrintExtrinsicDebugSummary(const Config& cfg) {
    if (!cfg.extrinsic_enable) {
        Logger::Debug("extrinsic: disabled (ROI/zones in lidar frame)");
        return;
    }
    float R[3][3];
    BuildLidarToRobotR(cfg, R);
    float zz = R[2][2];
    zz = std::max(-1.f, std::min(1.f, zz));
    float angle_deg = Rad2Deg(std::acos(zz));
    const float x_ground_deg = AxisInclinationToGroundDeg(R[0][0], R[1][0], R[2][0]);
    const float z_ground_deg = AxisInclinationToGroundDeg(R[0][2], R[1][2], R[2][2]);

    Logger::Debug("extrinsic: enabled | t_m=[" + std::to_string(cfg.t_xyz[0]) + "," + std::to_string(cfg.t_xyz[1]) + "," + std::to_string(cfg.t_xyz[2])
        + "] rpy_deg=[" + std::to_string(cfg.rpy_deg[0]) + "," + std::to_string(cfg.rpy_deg[1]) + "," + std::to_string(cfg.rpy_deg[2]) + "]"
        + " extra_yaw_deg=" + std::to_string(cfg.extra_yaw_deg));
    Logger::Debug("mount tilt axis: " + cfg.mount_tilt_axis
        + " | requested roi.frame=" + cfg.roi_frame);
    Logger::Debug(std::string("lidar +X in robot frame (unit): [")
        + std::to_string(R[0][0]) + "," + std::to_string(R[1][0]) + "," + std::to_string(R[2][0])
        + "] | angle(lidar_x, ground_plane)=" + std::to_string(x_ground_deg) + " deg");
    Logger::Debug(std::string("lidar +Z in robot frame (unit): [")
        + std::to_string(R[0][2]) + "," + std::to_string(R[1][2]) + "," + std::to_string(R[2][2])
        + "] | angle(lidar_z, robot_z)=" + std::to_string(angle_deg)
        + " deg | angle(lidar_z, ground_plane)=" + std::to_string(z_ground_deg) + " deg");
    Logger::Debug("ROI and zone AABBs follow roi.frame; use roi.frame=robot to keep the box horizontal in front of the vehicle.");
}

static float DistanceNorm(const Vec3& p) {
    return std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
}

static const ZoneDef* ClassifyZoneByForward(const Vec3& center, const Config& cfg) {
    float v = GetForwardValue(center, cfg);
    for (const auto& z : cfg.zones) {
        if (v >= z.min_v && v < z.max_v) {
            return &z;
        }
    }
    return nullptr;
}

static std::string KeepLevelsToString(const std::array<bool, 4>& keep) {
    std::ostringstream oss;
    bool first = true;
    for (int i = 0; i < 4; ++i) {
        if (keep[i]) {
            if (!first) oss << ",";
            oss << i;
            first = false;
        }
    }
    if (first) return "(none)";
    return oss.str();
}

static std::array<bool, 4> ParseKeepLevels(const json& arr,
    const std::array<bool, 4>& fallback) {
    if (!arr.is_array()) return fallback;

    std::array<bool, 4> keep = { false, false, false, false };
    for (const auto& v : arr) {
        int lv = -1;
        try {
            lv = v.get<int>();
        }
        catch (...) {
            continue;
        }
        if (lv >= 0 && lv <= 3) {
            keep[lv] = true;
        }
    }

    bool any = false;
    for (bool b : keep) {
        if (b) {
            any = true;
            break;
        }
    }
    return any ? keep : fallback;
}

static double NormalizeAngle(double a) {
    while (a > 3.14159265358979323846) a -= 2.0 * 3.14159265358979323846;
    while (a < -3.14159265358979323846) a += 2.0 * 3.14159265358979323846;
    return a;
}

static bool GetLatestOdom(Odom2D& out) {
    std::lock_guard<std::mutex> lk(g_odom_mtx);
    if (!g_latest_odom.valid) return false;
    out = g_latest_odom;
    return true;
}

static void SetLatestOdom(const Odom2D& odom) {
    std::lock_guard<std::mutex> lk(g_odom_mtx);
    g_latest_odom = odom;
}

static Vec3 TransformRobotToWorld(const Vec3& p, const Odom2D& odom) {
    const double c = std::cos(odom.yaw);
    const double s = std::sin(odom.yaw);

    Vec3 out;
    out.x = (float)(c * p.x - s * p.y + odom.x);
    out.y = (float)(s * p.x + c * p.y + odom.y);
    out.z = p.z;
    return out;
}

static Vec3 TransformWorldToRobot(const Vec3& p, const Odom2D& odom) {
    const double c = std::cos(odom.yaw);
    const double s = std::sin(odom.yaw);

    const double dx = p.x - odom.x;
    const double dy = p.y - odom.y;

    Vec3 out;
    out.x = static_cast<float>(c * dx + s * dy);
    out.y = static_cast<float>(-s * dx + c * dy);
    out.z = p.z;
    return out;
}

static Vec3 TransformRobotToReferenceFrame(const Vec3& p,
    bool use_world_frame,
    const Odom2D* odom) {
    if (use_world_frame && odom) {
        return TransformRobotToWorld(p, *odom);
    }
    return p;
}

static Vec3 TransformReferenceFrameToRobot(const Vec3& p,
    bool use_world_frame,
    const Odom2D* odom) {
    if (use_world_frame && odom) {
        return TransformWorldToRobot(p, *odom);
    }
    return p;
}

// =========================
// 双缓冲取帧：50ms 到时主线程调用
// 把写缓存和读缓存交换，返回当前要处理的那一帧
// =========================
static RawCloudT::Ptr TakeFrameCloudBySwap() {
    std::lock_guard<std::mutex> lk(g_mtx);

    if (!g_write_cloud) g_write_cloud = MakeEmptyRawCloud();
    if (!g_read_cloud) g_read_cloud = MakeEmptyRawCloud();

    std::swap(g_write_cloud, g_read_cloud);

    // 交换后，g_write_cloud 成为旧的读缓存，清空后继续接收新点
    ResetRawCloud(g_write_cloud);

    g_has_new = false;
    return g_read_cloud;
}

static void LoadTagFilterSectionObject(const json& obj, TagFilterConfig& tf) {
    tf.enable = obj.value("enable", tf.enable);
    tf.check_glue = obj.value("check_glue", tf.check_glue);
    tf.check_particle = obj.value("check_particle", tf.check_particle);
    tf.check_other = obj.value("check_other", tf.check_other);

    if (obj.contains("keep_glue_levels")) {
        tf.keep_glue = ParseKeepLevels(obj["keep_glue_levels"], tf.keep_glue);
    }
    if (obj.contains("keep_particle_levels")) {
        tf.keep_particle = ParseKeepLevels(obj["keep_particle_levels"], tf.keep_particle);
    }
    if (obj.contains("keep_other_levels")) {
        tf.keep_other = ParseKeepLevels(obj["keep_other_levels"], tf.keep_other);
    }
}

static void PrintTagFilterConfig(const TagFilterConfig& tf, const std::string& source_name) {
    std::ostringstream oss;
    oss << "Tag filter loaded from " << source_name
        << " | enable=" << (tf.enable ? "true" : "false")
        << " | check_glue=" << (tf.check_glue ? "true" : "false")
        << " | check_particle=" << (tf.check_particle ? "true" : "false")
        << " | check_other=" << (tf.check_other ? "true" : "false");
    Logger::Info(oss.str());

    Logger::Info("       keep_glue_levels    = [" + KeepLevelsToString(tf.keep_glue) + "]");
    Logger::Info("       keep_particle_levels= [" + KeepLevelsToString(tf.keep_particle) + "]");
    Logger::Info("       keep_other_levels   = [" + KeepLevelsToString(tf.keep_other) + "]");
}

static bool LoadZoneConfig(const std::string& path, Config& cfg) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        Logger::Error("Cannot open zone config: " + path);
        return false;
    }

    json j;
    try {
        ifs >> j;
    }
    catch (const std::exception& e) {
        Logger::Error("Parse zone config json failed: " + std::string(e.what()));
        return false;
    }

    try {
        if (j.contains("frame") && j["frame"].is_object()) {
            cfg.lidar_frame_id = j["frame"].value("lidar_frame_id", cfg.lidar_frame_id);
            cfg.robot_frame_id = j["frame"].value("robot_frame_id", cfg.robot_frame_id);
            cfg.forward_axis = j["frame"].value("forward_axis", cfg.forward_axis);
        }

        if (j.contains("roi") && j["roi"].is_object()) {
            cfg.roi_frame = j["roi"].value("frame", cfg.roi_frame);
            cfg.roi_x_min = j["roi"].value("x_min", cfg.roi_x_min);
            cfg.roi_x_max = j["roi"].value("x_max", cfg.roi_x_max);
            cfg.roi_y_min = j["roi"].value("y_min", cfg.roi_y_min);
            cfg.roi_y_max = j["roi"].value("y_max", cfg.roi_y_max);
            cfg.roi_z_min = j["roi"].value("z_min", cfg.roi_z_min);
            cfg.roi_z_max = j["roi"].value("z_max", cfg.roi_z_max);
        }

        if (j.contains("preprocess") && j["preprocess"].is_object()) {
            cfg.enable_voxel = j["preprocess"].value("enable_voxel", cfg.enable_voxel);
            cfg.voxel_leaf_size = j["preprocess"].value("voxel_leaf_size", cfg.voxel_leaf_size);
            cfg.near_blind_distance_m = j["preprocess"].value("near_blind_distance_m", cfg.near_blind_distance_m);
        }

        if (j.contains("clustering") && j["clustering"].is_object()) {
            cfg.cluster_tolerance = j["clustering"].value("cluster_tolerance", cfg.cluster_tolerance);
            cfg.min_cluster_size = j["clustering"].value("min_cluster_size", cfg.min_cluster_size);
            cfg.max_cluster_size = j["clustering"].value("max_cluster_size", cfg.max_cluster_size);
        }

        if (j.contains("visualization") && j["visualization"].is_object()) {
            cfg.point_size = j["visualization"].value("point_size", cfg.point_size);
            cfg.show_roi_box = j["visualization"].value("show_roi_box", cfg.show_roi_box);
            cfg.show_zone_boxes = j["visualization"].value("show_zone_boxes", cfg.show_zone_boxes);
            cfg.show_cluster_boxes = j["visualization"].value("show_cluster_boxes", cfg.show_cluster_boxes);
            cfg.show_status_text = j["visualization"].value("show_status_text", cfg.show_status_text);
            cfg.viewer_fps_limit = j["visualization"].value("viewer_fps_limit", cfg.viewer_fps_limit);
            cfg.shape_update_interval_ms = j["visualization"].value("shape_update_interval_ms", cfg.shape_update_interval_ms);
            if (j["visualization"].contains("roi_box_color_rgb")) {
                auto c = j["visualization"]["roi_box_color_rgb"];
                if (c.is_array() && c.size() >= 3) {
                    cfg.roi_box_color_r = c.at(0).get<int>();
                    cfg.roi_box_color_g = c.at(1).get<int>();
                    cfg.roi_box_color_b = c.at(2).get<int>();
                }
            }
        }

        if (j.contains("output") && j["output"].is_object()) {
            cfg.print_json_to_cmd = j["output"].value("print_json_to_cmd", cfg.print_json_to_cmd);
            cfg.print_only_when_changed = j["output"].value("print_only_when_changed", cfg.print_only_when_changed);
            cfg.print_interval_ms = j["output"].value("print_interval_ms", cfg.print_interval_ms);
        }

        if (j.contains("redis") && j["redis"].is_object()) {
            cfg.redis_enable = j["redis"].value("enable", cfg.redis_enable);
            cfg.redis_host = j["redis"].value("host", cfg.redis_host);
            cfg.redis_port = j["redis"].value("port", cfg.redis_port);
            cfg.redis_username = j["redis"].value("username", cfg.redis_username);
            cfg.redis_password = j["redis"].value("password", cfg.redis_password);
            cfg.redis_db = j["redis"].value("db", cfg.redis_db);
            cfg.redis_channel = j["redis"].value("channel", cfg.redis_channel);
            cfg.redis_publish_only_when_has_clusters =
                j["redis"].value("publish_only_when_has_clusters", cfg.redis_publish_only_when_has_clusters);
            cfg.redis_connect_timeout_ms =
                j["redis"].value("connect_timeout_ms", cfg.redis_connect_timeout_ms);
            cfg.redis_reconnect_interval_ms =
                j["redis"].value("reconnect_interval_ms", cfg.redis_reconnect_interval_ms);
        }

        if (j.contains("odom") && j["odom"].is_object()) {
            cfg.odom_enable = j["odom"].value("enable", cfg.odom_enable);
            cfg.odom_redis_host = j["odom"].value("redis_host", cfg.odom_redis_host);
            cfg.odom_redis_port = j["odom"].value("redis_port", cfg.odom_redis_port);
            cfg.odom_redis_username = j["odom"].value("redis_username", cfg.odom_redis_username);
            cfg.odom_redis_password = j["odom"].value("redis_password", cfg.odom_redis_password);
            cfg.odom_redis_db = j["odom"].value("redis_db", cfg.odom_redis_db);
            cfg.odom_redis_channel = j["odom"].value("redis_channel", cfg.odom_redis_channel);
            cfg.odom_reconnect_interval_ms =
                j["odom"].value("reconnect_interval_ms", cfg.odom_reconnect_interval_ms);
        }

        if (j.contains("extrinsic_lidar_to_robot") && j["extrinsic_lidar_to_robot"].is_object()) {
            cfg.extrinsic_enable = j["extrinsic_lidar_to_robot"].value("enable", cfg.extrinsic_enable);

            if (j["extrinsic_lidar_to_robot"].contains("translation_xyz_m")) {
                auto t = j["extrinsic_lidar_to_robot"]["translation_xyz_m"];
                if (t.is_array() && t.size() >= 3) {
                    cfg.t_xyz[0] = t.at(0).get<float>();
                    cfg.t_xyz[1] = t.at(1).get<float>();
                    cfg.t_xyz[2] = t.at(2).get<float>();
                }
            }

            if (j["extrinsic_lidar_to_robot"].contains("rotation_rpy_deg")) {
                auto r = j["extrinsic_lidar_to_robot"]["rotation_rpy_deg"];
                if (r.is_array() && r.size() >= 3) {
                    cfg.rpy_deg[0] = r.at(0).get<float>();
                    cfg.rpy_deg[1] = r.at(1).get<float>();
                    cfg.rpy_deg[2] = r.at(2).get<float>();
                }
            }

            // Extra horizontal (yaw) rotation applied AFTER rotation_rpy_deg.
            // Typical values: 0 (default), 90, -90, 180. Use this to spin the
            // lidar's forward axis without re-deriving the install pitch.
            cfg.extra_yaw_deg =
                j["extrinsic_lidar_to_robot"].value("extra_yaw_deg", cfg.extra_yaw_deg);
        }

        // Optional: set pitch so lidar +Z tilts vs robot +Z (yaw=roll=0 → angle equals |pitch|)
        if (cfg.extrinsic_enable && j.contains("mount") && j["mount"].is_object()) {
            const auto& m = j["mount"];
            cfg.mount_tilt_axis = m.value("tilt_axis", cfg.mount_tilt_axis);
            if (m.contains("pitch_deg")) {
                cfg.rpy_deg[1] = m["pitch_deg"].get<float>();
            }
            if (m.contains("rotation_about_y_deg")) {
                cfg.rpy_deg[1] = m["rotation_about_y_deg"].get<float>();
            }
            if (m.contains("lidar_x_ground_inclination_deg")) {
                cfg.rpy_deg[1] = -m["lidar_x_ground_inclination_deg"].get<float>();
            }
            if (m.contains("lidar_z_world_inclination_deg")) {
                const float angle_deg = m["lidar_z_world_inclination_deg"].get<float>();
                cfg.rpy_deg[MountAxisToRpyIndex(cfg.mount_tilt_axis)] = angle_deg;
            }
        }

        if (j.contains("debug") && j["debug"].is_object()) {
            const auto& d = j["debug"];
            cfg.debug_print_extrinsic_on_load =
                d.value("print_extrinsic_on_load", cfg.debug_print_extrinsic_on_load);
            cfg.debug_log_zone_classification =
                d.value("log_zone_classification", cfg.debug_log_zone_classification);
            cfg.debug_log_roi_counts = d.value("log_roi_counts", cfg.debug_log_roi_counts);
            cfg.debug_log_roi_interval_ms =
                d.value("log_roi_interval_ms", cfg.debug_log_roi_interval_ms);
        }

        if (j.contains("point_tag_filter") && j["point_tag_filter"].is_object()) {
            LoadTagFilterSectionObject(j["point_tag_filter"], cfg.tag_filter);
            PrintTagFilterConfig(cfg.tag_filter, "zone_config.json:point_tag_filter");
        }

        cfg.zones.clear();
        if (j.contains("zones") && j["zones"].is_array()) {
            for (const auto& z : j["zones"]) {
                ZoneDef zd;
                zd.id = z.value("id", 0);
                zd.name = z.value("name", "");
                zd.display_name = z.value("display_name", zd.name);

                zd.min_v = z.value("x_min", 0.0f);
                zd.max_v = z.value("x_max", 0.0f);

                if (z.contains("color_rgb") && z["color_rgb"].is_array() && z["color_rgb"].size() >= 3) {
                    zd.color_r = z["color_rgb"].at(0).get<int>();
                    zd.color_g = z["color_rgb"].at(1).get<int>();
                    zd.color_b = z["color_rgb"].at(2).get<int>();
                }

                zd.trigger_code = z.value("trigger_code", "NONE");
                zd.priority = z.value("priority", 0);
                cfg.zones.push_back(zd);
            }
        }

        // Coding is derived from distance: smaller min_v (closer to lidar) gets
        // smaller coding. JSON's "id"/"priority" fields are loaded but ignored
        // for ordering. stable_sort keeps insertion order for zones with equal
        // min_v.
        std::stable_sort(cfg.zones.begin(), cfg.zones.end(),
            [](const ZoneDef& a, const ZoneDef& b) { return a.min_v < b.min_v; });
        for (size_t i = 0; i < cfg.zones.size(); ++i) {
            cfg.zones[i].coding = static_cast<int>(i);
        }

        if (!j.contains("odom")) {
            cfg.odom_redis_host = cfg.redis_host;
            cfg.odom_redis_port = cfg.redis_port;
            cfg.odom_redis_username = cfg.redis_username;
            cfg.odom_redis_password = cfg.redis_password;
            cfg.odom_redis_db = cfg.redis_db;
        }
    }
    catch (const std::exception& e) {
        Logger::Error("Invalid zone config fields: " + std::string(e.what()));
        return false;
    }

    Logger::Info("Loaded zone config: " + path
        + ", zones=" + std::to_string(cfg.zones.size())
        + ", forward_axis=" + cfg.forward_axis
        + ", roi.frame=" + cfg.roi_frame);

    if (cfg.debug_print_extrinsic_on_load) {
        PrintExtrinsicDebugSummary(cfg);
    }
    else if (cfg.extrinsic_enable) {
        Logger::Info("extrinsic enabled: ROI/zones/clustering use roi.frame="
            + cfg.roi_frame + " (see debug.print_extrinsic_on_load)");
    }

    return true;
}

static bool LoadTagFilterFromLivoxConfig(const std::string& path, Config& cfg) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        Logger::Warn("Cannot open livox config for app tag filter: " + path);
        return false;
    }

    json j;
    try {
        ifs >> j;
    }
    catch (const std::exception& e) {
        Logger::Warn("Parse livox config for app tag filter failed: " + std::string(e.what()));
        return false;
    }

    try {
        if (j.contains("app_point_tag_filter") && j["app_point_tag_filter"].is_object()) {
            LoadTagFilterSectionObject(j["app_point_tag_filter"], cfg.tag_filter);
            PrintTagFilterConfig(cfg.tag_filter, "mid360_config.json:app_point_tag_filter");
            return true;
        }
    }
    catch (const std::exception& e) {
        Logger::Warn("Invalid app_point_tag_filter in livox config: " + std::string(e.what()));
        return false;
    }

    return false;
}

static json BuildOutputJson(const DetectionOutput& out) {
    json j;
    j["timestamp_ms"] = out.timestamp_ms;
    j["frame_id"] = out.frame_id;
    j["roi_frame"] = {
        {"requested", out.roi_frame_requested},
        {"resolved", out.roi_frame_resolved}
    };
    j["trigger"] = {
        {"zone", out.trigger_zone},
        {"display_name", out.trigger_display},
        {"trigger_code", out.trigger_code},
        // No-trigger heartbeat outputs coding = zone_count (i.e., last zone's
        // coding + 1). With N zones, valid trigger codings are 0..N-1.
        {"coding", out.trigger_coding >= 0 ? out.trigger_coding : out.zone_count}
    };
    j["cluster_count"] = out.cluster_count;
    j["nearest_obstacle_distance_m"] = out.nearest_obstacle_distance_m;
    j["odom"] = {
        {"available", out.odom_available},
        {"x", out.odom_x},
        {"y", out.odom_y},
        {"yaw", out.odom_yaw},
        {"age_ms", out.odom_age_ms}
    };

    j["clusters"] = json::array();
    for (const auto& c : out.clusters) {
        j["clusters"].push_back({
            {"id", c.id},
            {"zone", c.zone},
            {"zone_display", c.zone_display},
            {"point_count", c.point_count},
            {"center_lidar", {{"x", c.center_lidar.x}, {"y", c.center_lidar.y}, {"z", c.center_lidar.z}}},
            {"center_robot", {{"x", c.center_robot.x}, {"y", c.center_robot.y}, {"z", c.center_robot.z}}},
            {"center_world", {{"x", c.center_world.x}, {"y", c.center_world.y}, {"z", c.center_world.z}}},
            {"distance_center_m", c.distance_center_m},
            {"distance_nearest_m", c.distance_nearest_m}
            });
    }
    return j;
}

class RedisPublisher {
public:
    RedisPublisher() = default;
    ~RedisPublisher() { Disconnect(); }

    bool InitFromConfig(const Config& cfg) {
        enable_ = cfg.redis_enable;
        host_ = cfg.redis_host;
        port_ = cfg.redis_port;
        username_ = cfg.redis_username;
        password_ = cfg.redis_password;
        db_ = cfg.redis_db;
        channel_ = cfg.redis_channel;
        connect_timeout_ms_ = cfg.redis_connect_timeout_ms;
        reconnect_interval_ms_ = cfg.redis_reconnect_interval_ms;
        return true;
    }

    bool Enabled() const { return enable_; }

    bool EnsureConnected() {
        if (!enable_) return false;
        if (ctx_ && ctx_->err == 0) return true;

        auto now = std::chrono::steady_clock::now();
        if (now - last_reconnect_attempt_ < std::chrono::milliseconds(reconnect_interval_ms_)) {
            return false;
        }
        last_reconnect_attempt_ = now;

        Disconnect();

        struct timeval tv;
        tv.tv_sec = connect_timeout_ms_ / 1000;
        tv.tv_usec = (connect_timeout_ms_ % 1000) * 1000;

        ctx_ = redisConnectWithTimeout(host_.c_str(), port_, tv);
        if (!ctx_) {
            Logger::Error("[REDIS] redisConnectWithTimeout returned null");
            return false;
        }
        if (ctx_->err) {
            Logger::Error("[REDIS] connect error: " + std::string(ctx_->errstr ? ctx_->errstr : "unknown"));
            Disconnect();
            return false;
        }

        if (!password_.empty()) {
            redisReply* reply = nullptr;
            if (!username_.empty()) {
                reply = (redisReply*)redisCommand(ctx_, "AUTH %s %s", username_.c_str(), password_.c_str());
            }
            else {
                reply = (redisReply*)redisCommand(ctx_, "AUTH %s", password_.c_str());
            }
            if (!reply) {
                Logger::Error("[REDIS] AUTH failed (no reply)");
                Disconnect();
                return false;
            }
            bool ok = (reply->type == REDIS_REPLY_STATUS && reply->str && std::string(reply->str) == "OK");
            if (!ok) {
                Logger::Error("[REDIS] AUTH failed: type=" + std::to_string(reply->type)
                    + " msg=" + (reply->str ? reply->str : ""));
                freeReplyObject(reply);
                Disconnect();
                return false;
            }
            freeReplyObject(reply);
        }

        if (db_ != 0) {
            redisReply* reply = (redisReply*)redisCommand(ctx_, "SELECT %d", db_);
            if (!reply) {
                Logger::Error("[REDIS] SELECT failed (no reply)");
                Disconnect();
                return false;
            }
            bool ok = (reply->type == REDIS_REPLY_STATUS && reply->str && std::string(reply->str) == "OK");
            if (!ok) {
                Logger::Error("[REDIS] SELECT failed: type=" + std::to_string(reply->type)
                    + " msg=" + (reply->str ? reply->str : ""));
                freeReplyObject(reply);
                Disconnect();
                return false;
            }
            freeReplyObject(reply);
        }

        Logger::Info("[REDIS] Connected to " + host_ + ":" + std::to_string(port_)
            + ", db=" + std::to_string(db_) + ", channel=" + channel_);
        return true;
    }

    bool PublishJson(const std::string& payload) {
        if (!enable_) return false;
        if (!EnsureConnected()) return false;

        redisReply* reply = (redisReply*)redisCommand(
            ctx_, "PUBLISH %s %b", channel_.c_str(), payload.data(), (size_t)payload.size());

        if (!reply) {
            Logger::Error("[REDIS] PUBLISH failed (no reply), reconnecting...");
            Disconnect();
            return false;
        }

        bool ok = (reply->type == REDIS_REPLY_INTEGER);
        if (!ok) {
            Logger::Error("[REDIS] PUBLISH unexpected reply type=" + std::to_string(reply->type));
        }
        freeReplyObject(reply);
        return ok;
    }

    void Disconnect() {
        if (ctx_) {
            redisFree(ctx_);
            ctx_ = nullptr;
        }
    }

private:
    bool enable_ = false;
    std::string host_ = "127.0.0.1";
    int port_ = 6379;
    std::string username_;
    std::string password_;
    int db_ = 0;
    std::string channel_ = "mid360:clusters";
    int connect_timeout_ms_ = 1000;
    int reconnect_interval_ms_ = 1000;

    redisContext* ctx_ = nullptr;
    std::chrono::steady_clock::time_point last_reconnect_attempt_ =
        std::chrono::steady_clock::now() - std::chrono::hours(1);
};

class RedisOdomSubscriber {
public:
    RedisOdomSubscriber() = default;
    ~RedisOdomSubscriber() { Stop(); }

    void InitFromConfig(const Config& cfg) {
        enable_ = cfg.odom_enable;
        host_ = cfg.odom_redis_host;
        port_ = cfg.odom_redis_port;
        username_ = cfg.odom_redis_username;
        password_ = cfg.odom_redis_password;
        db_ = cfg.odom_redis_db;
        channel_ = cfg.odom_redis_channel;
        reconnect_interval_ms_ = cfg.odom_reconnect_interval_ms;
    }

    void Start() {
        if (!enable_) return;
        running_ = true;
        worker_ = std::thread(&RedisOdomSubscriber::Loop, this);
    }

    void Stop() {
        running_ = false;
        Disconnect();
        if (worker_.joinable()) {
            worker_.join();
        }
    }

private:
    void Disconnect() {
        std::lock_guard<std::mutex> lk(ctx_mtx_);
        if (ctx_) {
            redisFree(ctx_);
            ctx_ = nullptr;
        }
    }

    bool EnsureConnected() {
        std::lock_guard<std::mutex> lk(ctx_mtx_);
        if (ctx_ && ctx_->err == 0) return true;

        auto now = std::chrono::steady_clock::now();
        if (now - last_reconnect_attempt_ < std::chrono::milliseconds(reconnect_interval_ms_)) {
            return false;
        }
        last_reconnect_attempt_ = now;

        if (ctx_) {
            redisFree(ctx_);
            ctx_ = nullptr;
        }

        struct timeval tv;
        tv.tv_sec = 1;
        tv.tv_usec = 0;

        ctx_ = redisConnectWithTimeout(host_.c_str(), port_, tv);
        if (!ctx_) return false;
        if (ctx_->err) {
            redisFree(ctx_);
            ctx_ = nullptr;
            return false;
        }

        if (!password_.empty()) {
            redisReply* reply = nullptr;
            if (!username_.empty()) {
                reply = (redisReply*)redisCommand(ctx_, "AUTH %s %s", username_.c_str(), password_.c_str());
            }
            else {
                reply = (redisReply*)redisCommand(ctx_, "AUTH %s", password_.c_str());
            }
            if (!reply) {
                redisFree(ctx_);
                ctx_ = nullptr;
                return false;
            }
            bool ok = (reply->type == REDIS_REPLY_STATUS &&
                reply->str && std::string(reply->str) == "OK");
            freeReplyObject(reply);
            if (!ok) {
                redisFree(ctx_);
                ctx_ = nullptr;
                return false;
            }
        }

        if (db_ != 0) {
            redisReply* reply = (redisReply*)redisCommand(ctx_, "SELECT %d", db_);
            if (!reply) {
                redisFree(ctx_);
                ctx_ = nullptr;
                return false;
            }
            bool ok = (reply->type == REDIS_REPLY_STATUS &&
                reply->str && std::string(reply->str) == "OK");
            freeReplyObject(reply);
            if (!ok) {
                redisFree(ctx_);
                ctx_ = nullptr;
                return false;
            }
        }

        redisReply* reply = (redisReply*)redisCommand(ctx_, "SUBSCRIBE %s", channel_.c_str());
        if (!reply) {
            redisFree(ctx_);
            ctx_ = nullptr;
            return false;
        }
        freeReplyObject(reply);

        Logger::Info("[ODOM] Subscribed channel: " + channel_
            + " @ " + host_ + ":" + std::to_string(port_) + " db=" + std::to_string(db_));
        return true;
    }

    static bool ParseOdomJson(const std::string& s, Odom2D& odom) {
        json j;
        try {
            j = json::parse(s);
        }
        catch (...) {
            return false;
        }

        try {
            odom.timestamp_ns = j.value("timestamp_ns", NowSteadyNs());
            odom.x = j.value("x", 0.0);
            odom.y = j.value("y", 0.0);

            if (j.contains("yaw")) {
                odom.yaw = j["yaw"].get<double>();
            }
            else if (j.contains("qz") && j.contains("qw")) {
                double qz = j["qz"].get<double>();
                double qw = j["qw"].get<double>();
                odom.yaw = 2.0 * std::atan2(qz, qw);
            }
            else {
                odom.yaw = 0.0;
            }

            odom.yaw = NormalizeAngle(odom.yaw);
            odom.valid = true;
            return true;
        }
        catch (...) {
            return false;
        }
    }

    void Loop() {
        while (running_) {
            if (!EnsureConnected()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                continue;
            }

            redisContext* local_ctx = nullptr;
            {
                std::lock_guard<std::mutex> lk(ctx_mtx_);
                local_ctx = ctx_;
            }
            if (!local_ctx) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }

            void* r = nullptr;
            int rc = redisGetReply(local_ctx, &r);
            if (rc != REDIS_OK || !r) {
                Disconnect();
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }

            redisReply* reply = (redisReply*)r;
            if (reply->type == REDIS_REPLY_ARRAY && reply->elements >= 3) {
                if (reply->element[0] && reply->element[0]->str &&
                    std::string(reply->element[0]->str) == "message") {
                    if (reply->element[2] && reply->element[2]->str) {
                        Odom2D odom;
                        if (ParseOdomJson(reply->element[2]->str, odom)) {
                            SetLatestOdom(odom);
                        }
                    }
                }
            }
            freeReplyObject(reply);
        }
    }

private:
    bool enable_ = false;
    std::atomic<bool> running_{ false };
    std::thread worker_;

    std::string host_ = "127.0.0.1";
    int port_ = 6379;
    std::string username_;
    std::string password_;
    int db_ = 0;
    std::string channel_ = "robot:odom:2d";
    int reconnect_interval_ms_ = 1000;

    std::mutex ctx_mtx_;
    redisContext* ctx_ = nullptr;
    std::chrono::steady_clock::time_point last_reconnect_attempt_ =
        std::chrono::steady_clock::now() - std::chrono::hours(1);
};

// =========================
// Livox 回调
// =========================
void PointCloudCallback(uint32_t handle, const uint8_t dev_type,
    LivoxLidarEthernetPacket* data, void* client_data) {
    (void)handle;
    (void)dev_type;
    (void)client_data;

    if (!data) return;

    g_packet_count++;
    g_last_data_type = data->data_type;

    if (data->data_type != kLivoxLidarCartesianCoordinateHighData) return;

    auto* p = reinterpret_cast<LivoxLidarCartesianHighRawPoint*>(data->data);

    RawCloudT::Ptr tmp(new RawCloudT());
    tmp->points.reserve(data->dot_num);

    for (uint32_t i = 0; i < data->dot_num; ++i) {
        RawPointT pt{};
        pt.x = static_cast<float>(p[i].x) * 0.001f;
        pt.y = static_cast<float>(p[i].y) * 0.001f;
        pt.z = static_cast<float>(p[i].z) * 0.001f;
        pt.data[3] = 1.0f;

        pt.intensity = static_cast<float>(p[i].reflectivity);
        pt.tag = p[i].tag;
        pt.conf_glue = GetGlueConfidence(pt.tag);
        pt.conf_particle = GetParticleConfidence(pt.tag);
        pt.conf_other = GetOtherConfidence(pt.tag);
        pt.reserved_bits = GetReservedBits(pt.tag);

        tmp->points.push_back(pt);
    }

    tmp->width = static_cast<uint32_t>(tmp->points.size());
    tmp->height = 1;
    tmp->is_dense = false;

    {
        std::lock_guard<std::mutex> lk(g_mtx);

        if (!g_write_cloud) {
            g_write_cloud = MakeEmptyRawCloud();
        }

        g_write_cloud->points.insert(
            g_write_cloud->points.end(),
            tmp->points.begin(),
            tmp->points.end());

        g_write_cloud->width = static_cast<uint32_t>(g_write_cloud->points.size());
        g_write_cloud->height = 1;
        g_write_cloud->is_dense = false;
        g_has_new = true;
    }
}

void LidarInfoChangeCallback(const uint32_t handle, const LivoxLidarInfo* info, void* client_data) {
    (void)client_data;
    if (!info) return;
    g_lidar_online_count.fetch_add(1, std::memory_order_relaxed);
    Logger::Info("Lidar online. handle=" + std::to_string(handle));
    SetLivoxLidarWorkMode(handle, kLivoxLidarNormal, nullptr, nullptr);
}

// =========================
// 可视化
// =========================
static void DrawZoneBoxes(pcl::visualization::PCLVisualizer::Ptr viewer, const Config& cfg) {
    viewer->removeShape("roi_box");
    if (cfg.show_roi_box) {
        viewer->addCube(
            cfg.roi_x_min, cfg.roi_x_max,
            cfg.roi_y_min, cfg.roi_y_max,
            cfg.roi_z_min, cfg.roi_z_max,
            cfg.roi_box_color_r / 255.0, cfg.roi_box_color_g / 255.0, cfg.roi_box_color_b / 255.0,
            "roi_box"
        );
        viewer->setShapeRenderingProperties(
            pcl::visualization::PCL_VISUALIZER_REPRESENTATION,
            pcl::visualization::PCL_VISUALIZER_REPRESENTATION_WIREFRAME, "roi_box");
        viewer->setShapeRenderingProperties(
            pcl::visualization::PCL_VISUALIZER_LINE_WIDTH, 1.5, "roi_box");
    }

    for (size_t i = 0; i < cfg.zones.size(); ++i) {
        viewer->removeShape("zone_box_" + std::to_string(i));
    }

    if (!cfg.show_zone_boxes) return;

    for (size_t i = 0; i < cfg.zones.size(); ++i) {
        const auto& z = cfg.zones[i];
        std::string id = "zone_box_" + std::to_string(i);

        float x_min = cfg.roi_x_min, x_max = cfg.roi_x_max;
        float y_min = cfg.roi_y_min, y_max = cfg.roi_y_max;
        float z_min = cfg.roi_z_min, z_max = cfg.roi_z_max;

        if (cfg.forward_axis == "x" || cfg.forward_axis == "X") {
            x_min = z.min_v; x_max = z.max_v;
        }
        else if (cfg.forward_axis == "y" || cfg.forward_axis == "Y") {
            y_min = z.min_v; y_max = z.max_v;
        }
        else if (cfg.forward_axis == "z" || cfg.forward_axis == "Z") {
            z_min = z.min_v; z_max = z.max_v;
        }

        viewer->addCube(
            x_min, x_max,
            y_min, y_max,
            z_min, z_max,
            z.color_r / 255.0, z.color_g / 255.0, z.color_b / 255.0,
            id
        );
        viewer->setShapeRenderingProperties(
            pcl::visualization::PCL_VISUALIZER_REPRESENTATION,
            pcl::visualization::PCL_VISUALIZER_REPRESENTATION_WIREFRAME, id);
        viewer->setShapeRenderingProperties(
            pcl::visualization::PCL_VISUALIZER_LINE_WIDTH, 2, id);
    }
}

static void UpdateStatusText(pcl::visualization::PCLVisualizer::Ptr viewer,
    const DetectionOutput& out, const Config& cfg) {
    if (!cfg.show_status_text) return;

    std::ostringstream oss;
    oss << "Trigger Zone: " << out.trigger_display
        << " | Clusters: " << out.cluster_count
        << " | ROI Frame: " << out.roi_frame_resolved;
    if (ToLowerAscii(out.roi_frame_requested) != ToLowerAscii(out.roi_frame_resolved)) {
        oss << " (req " << out.roi_frame_requested << ")";
    }
    oss
        << " | Nearest: ";

    if (out.nearest_obstacle_distance_m < 0) oss << "N/A";
    else oss << out.nearest_obstacle_distance_m << " m";

    oss << " | Odom: " << (out.odom_available ? "Y" : "N");
    if (out.odom_available) {
        oss << " x=" << out.odom_x
            << " y=" << out.odom_y
            << " yaw=" << out.odom_yaw
            << " age_ms=" << out.odom_age_ms;
    }

    std::string text = oss.str();

    if (!viewer->updateText(text, 10, 10, 18, 1.0, 1.0, 1.0, "status_text")) {
        viewer->addText(text, 10, 10, 18, 1.0, 1.0, 1.0, "status_text");
    }

    std::string text2 = "Packets: " + std::to_string(g_packet_count.load()) +
        " | data_type: " + std::to_string(g_last_data_type.load());
    if (!viewer->updateText(text2, 10, 35, 14, 0.8, 0.8, 0.8, "status_text2")) {
        viewer->addText(text2, 10, 35, 14, 0.8, 0.8, 0.8, "status_text2");
    }
}

static size_t g_last_drawn_cluster_count = 0;

static void ClearClusterShapes(pcl::visualization::PCLVisualizer::Ptr viewer, size_t count_to_clear) {
    for (size_t i = 0; i < count_to_clear; ++i) {
        viewer->removeShape("cluster_box_" + std::to_string(i));
        viewer->removeShape("cluster_center_" + std::to_string(i));
    }
}

static void DrawClusterShapes(pcl::visualization::PCLVisualizer::Ptr viewer,
    const DetectionOutput& out, const Config& cfg) {
    size_t clear_n = std::max(g_last_drawn_cluster_count, out.clusters.size());
    ClearClusterShapes(viewer, clear_n);

    if (!cfg.show_cluster_boxes) {
        g_last_drawn_cluster_count = 0;
        return;
    }

    const size_t draw_n = std::min<size_t>(out.clusters.size(), 16);

    for (size_t i = 0; i < draw_n; ++i) {
        const auto& c = out.clusters[i];

        if (!IsFinite3(c.min_pt.x, c.min_pt.y, c.min_pt.z) ||
            !IsFinite3(c.max_pt.x, c.max_pt.y, c.max_pt.z)) {
            continue;
        }
        if (c.max_pt.x <= c.min_pt.x || c.max_pt.y <= c.min_pt.y || c.max_pt.z <= c.min_pt.z) {
            continue;
        }

        std::string box_id = "cluster_box_" + std::to_string(i);
        viewer->addCube(
            c.min_pt.x, c.max_pt.x,
            c.min_pt.y, c.max_pt.y,
            c.min_pt.z, c.max_pt.z,
            c.color_r / 255.0, c.color_g / 255.0, c.color_b / 255.0,
            box_id
        );
        viewer->setShapeRenderingProperties(
            pcl::visualization::PCL_VISUALIZER_REPRESENTATION,
            pcl::visualization::PCL_VISUALIZER_REPRESENTATION_WIREFRAME, box_id);
        viewer->setShapeRenderingProperties(
            pcl::visualization::PCL_VISUALIZER_LINE_WIDTH, 2, box_id);

        std::string center_id = "cluster_center_" + std::to_string(i);
        const Vec3& center_ref = WantsWorldFrame(out.roi_frame_resolved) ? c.center_world : c.center_robot;
        viewer->addSphere(
            pcl::PointXYZ(center_ref.x, center_ref.y, center_ref.z),
            0.08, 0.0, 1.0, 1.0, center_id
        );
    }

    g_last_drawn_cluster_count = draw_n;
}

// =========================
// 点云处理
// =========================
static bool PassTagFilter(const RawPointT& p, const TagFilterConfig& tf) {
    if (!tf.enable) return true;

    if (tf.check_glue) {
        if (p.conf_glue > 3 || !tf.keep_glue[p.conf_glue]) return false;
    }
    if (tf.check_particle) {
        if (p.conf_particle > 3 || !tf.keep_particle[p.conf_particle]) return false;
    }
    if (tf.check_other) {
        if (p.conf_other > 3 || !tf.keep_other[p.conf_other]) return false;
    }
    return true;
}

static RawCloudT::Ptr BuildFilteredRawCloud(
    const RawCloudT::Ptr& in,
    const Config& cfg,
    const Odom2D* odom_now,
    bool use_world_frame) {
    auto out = RawCloudT::Ptr(new RawCloudT());
    if (!in || in->empty()) return out;

    out->points.reserve(in->points.size());

    const float min_d2 = cfg.near_blind_distance_m * cfg.near_blind_distance_m;

    for (const auto& p : in->points) {
        if (!IsFinite3(p.x, p.y, p.z)) continue;

        Vec3 pl{ p.x, p.y, p.z };
        const float d2 = pl.x * pl.x + pl.y * pl.y + pl.z * pl.z;
        if (d2 < min_d2) continue;

        Vec3 pr = TransformLidarToRobot(pl, cfg);
        Vec3 pref = TransformRobotToReferenceFrame(pr, use_world_frame, odom_now);

        if (pref.x < cfg.roi_x_min || pref.x > cfg.roi_x_max) continue;
        if (pref.y < cfg.roi_y_min || pref.y > cfg.roi_y_max) continue;
        if (pref.z < cfg.roi_z_min || pref.z > cfg.roi_z_max) continue;

        if (!PassTagFilter(p, cfg.tag_filter)) continue;

        RawPointT q = p;
        q.x = pref.x;
        q.y = pref.y;
        q.z = pref.z;
        out->points.push_back(q);
    }

    out->width = static_cast<uint32_t>(out->points.size());
    out->height = 1;
    out->is_dense = false;
    return out;
}

static ProcCloudT::Ptr ConvertRawToProcessCloud(const RawCloudT::Ptr& in) {
    auto out = ProcCloudT::Ptr(new ProcCloudT());
    if (!in || in->empty()) return out;

    out->points.reserve(in->points.size());
    for (const auto& p : in->points) {
        ProcPointT q;
        q.x = p.x;
        q.y = p.y;
        q.z = p.z;
        q.intensity = p.intensity;
        out->points.push_back(q);
    }

    out->width = static_cast<uint32_t>(out->points.size());
    out->height = 1;
    out->is_dense = false;
    return out;
}

static ProcCloudT::Ptr DownsampleProcessCloud(
    const ProcCloudT::Ptr& in, const Config& cfg) {
    if (!in) return ProcCloudT::Ptr(new ProcCloudT());
    if (!cfg.enable_voxel || in->empty()) return in;

    pcl::VoxelGrid<ProcPointT> vg;
    vg.setInputCloud(in);
    vg.setLeafSize(cfg.voxel_leaf_size, cfg.voxel_leaf_size, cfg.voxel_leaf_size);

    auto out = ProcCloudT::Ptr(new ProcCloudT());
    vg.filter(*out);
    return out;
}

static DetectionOutput AnalyzeCloud(
    const ProcCloudT::Ptr& cloud_roi,
    const Config& cfg,
    const Odom2D* odom_now,
    bool odom_available,
    bool use_world_frame) {
    DetectionOutput out;
    out.timestamp_ms = NowMs();
    out.frame_id = use_world_frame ? "world" : cfg.robot_frame_id;
    out.roi_frame_requested = cfg.roi_frame;
    out.roi_frame_resolved = ReferenceFrameName(use_world_frame);
    out.cluster_count = 0;
    out.nearest_obstacle_distance_m = -1.f;
    out.zone_count = static_cast<int>(cfg.zones.size());

    out.odom_available = odom_available;
    if (out.odom_available) {
        out.odom_x = odom_now->x;
        out.odom_y = odom_now->y;
        out.odom_yaw = odom_now->yaw;

        uint64_t now_ns = NowSteadyNs();
        if (now_ns >= odom_now->timestamp_ns) {
            out.odom_age_ms = double(now_ns - odom_now->timestamp_ns) / 1e6;
        }
    }

    if (!cloud_roi || cloud_roi->empty()) {
        return out;
    }

    auto tree = pcl::search::KdTree<ProcPointT>::Ptr(new pcl::search::KdTree<ProcPointT>());
    tree->setInputCloud(cloud_roi);

    std::vector<pcl::PointIndices> cluster_indices;
    pcl::EuclideanClusterExtraction<ProcPointT> ec;
    ec.setClusterTolerance(cfg.cluster_tolerance);
    ec.setMinClusterSize(cfg.min_cluster_size);
    ec.setMaxClusterSize(cfg.max_cluster_size);
    ec.setSearchMethod(tree);
    ec.setInputCloud(cloud_roi);
    ec.extract(cluster_indices);

    int cid = 0;
    for (const auto& indices : cluster_indices) {
        if (indices.indices.empty()) continue;

        ClusterResult cr;
        cr.id = ++cid;
        cr.point_count = static_cast<int>(indices.indices.size());

        ProcCloudT::Ptr cluster_cloud(new ProcCloudT());
        cluster_cloud->points.reserve(indices.indices.size());

        float min_dist = std::numeric_limits<float>::max();

        for (int idx : indices.indices) {
            const auto& pt = cloud_roi->points[idx];
            cluster_cloud->points.push_back(pt);

            Vec3 pref{ pt.x, pt.y, pt.z };
            Vec3 pr = TransformReferenceFrameToRobot(pref, use_world_frame, odom_now);
            Vec3 pl = TransformRobotToLidar(pr, cfg);
            float d = DistanceNorm(pl);
            if (d < min_dist) min_dist = d;
        }

        Eigen::Vector4f centroid;
        pcl::compute3DCentroid(*cluster_cloud, centroid);

        ProcPointT min_pt, max_pt;
        pcl::getMinMax3D(*cluster_cloud, min_pt, max_pt);

        Vec3 c_det{ centroid[0], centroid[1], centroid[2] };
        cr.center_robot = TransformReferenceFrameToRobot(c_det, use_world_frame, odom_now);
        cr.center_lidar = TransformRobotToLidar(cr.center_robot, cfg);
        cr.center_world = out.odom_available ? TransformRobotToWorld(cr.center_robot, *odom_now)
            : cr.center_robot;

        cr.distance_center_m = DistanceNorm(cr.center_lidar);
        cr.distance_nearest_m = min_dist;
        cr.min_pt = { min_pt.x, min_pt.y, min_pt.z };
        cr.max_pt = { max_pt.x, max_pt.y, max_pt.z };

        const ZoneDef* z = ClassifyZoneByForward(c_det, cfg);
        if (!z) {
            continue;
        }

        if (cfg.debug_log_zone_classification) {
            std::ostringstream dbg;
            dbg << "cluster id=" << cr.id << " zone=" << z->name
                << " center_ref=(" << c_det.x << "," << c_det.y << "," << c_det.z
                << ") ref_frame=" << ReferenceFrameName(use_world_frame)
                << " forward_axis=" << cfg.forward_axis;
            Logger::Debug(dbg.str());
        }

        cr.zone = z->name;
        cr.zone_display = z->display_name;
        cr.color_r = z->color_r;
        cr.color_g = z->color_g;
        cr.color_b = z->color_b;

        const bool has_trigger = out.trigger_coding >= 0;
        const bool candidate_valid = z->coding >= 0;
        if (candidate_valid && (!has_trigger || z->coding < out.trigger_coding)) {
            out.trigger_coding = z->coding;
            out.trigger_zone = z->name;
            out.trigger_display = z->display_name;
            out.trigger_code = z->trigger_code;
        }

        if (out.nearest_obstacle_distance_m < 0 ||
            cr.distance_nearest_m < out.nearest_obstacle_distance_m) {
            out.nearest_obstacle_distance_m = cr.distance_nearest_m;
        }

        out.clusters.push_back(cr);
    }

    out.cluster_count = static_cast<int>(out.clusters.size());
    return out;
}

// =========================
// 启动路径
// =========================
static void ResolveConfigPaths(int argc, const char* argv[],
    fs::path& livox_cfg_path,
    fs::path& zone_cfg_path,
    bool& selfcheck_only,
    bool& selfcheck_log_enabled) {
    fs::path exe_dir = GetExeDir();

    selfcheck_only = false;
    selfcheck_log_enabled = true;

    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i] ? argv[i] : "";
        if (a == "--selfcheck-only" || a == "--selfcheck") {
            selfcheck_only = true;
        } else if (a == "--selfcheck-no-log" || a == "--no-selfcheck-log") {
            selfcheck_log_enabled = false;
        } else if (!a.empty()) {
            positional.push_back(a);
        }
    }

    if (positional.size() >= 2) {
        livox_cfg_path = fs::path(positional[0]);
        zone_cfg_path = fs::path(positional[1]);
    }
    else {
        livox_cfg_path = exe_dir / "mid360_config.json";
        zone_cfg_path = exe_dir / "zone_config.json";
    }

    livox_cfg_path = fs::absolute(livox_cfg_path);
    zone_cfg_path = fs::absolute(zone_cfg_path);
}

static bool ValidateStartupFiles(const fs::path& livox_cfg_path,
    const fs::path& zone_cfg_path) {
    bool ok = true;

    if (!FileExists(livox_cfg_path)) {
        Logger::Error("Missing file: " + livox_cfg_path.string());
        ok = false;
    }
    if (!FileExists(zone_cfg_path)) {
        Logger::Error("Missing file: " + zone_cfg_path.string());
        ok = false;
    }

    if (!ok) {
        Logger::Error("\nExpected layout example:\n"
            "  livox_pcl_demo.exe\n"
            "  mid360_config.json\n"
            "  zone_config.json\n"
            "  Redis/redis-server.exe");
    }

    return ok;
}

static void TryStartRedisServer(const fs::path& exe_dir) {
#ifdef _WIN32
    fs::path redis_dir = exe_dir / "Redis";
    fs::path redis_server = redis_dir / "redis-server.exe";
    fs::path redis_conf = redis_dir / "redis.windows.conf";

    if (!DirExists(redis_dir)) {
        Logger::Info("Redis dir not found, skip auto start: " + redis_dir.string());
        return;
    }

    if (!FileExists(redis_server)) {
        Logger::Info("redis-server.exe not found, skip auto start: " + redis_server.string());
        return;
    }

    std::string cmd = QuoteArg(redis_server.string());
    if (FileExists(redis_conf)) {
        cmd += " " + QuoteArg(redis_conf.string());
    }

    Logger::Info("Trying to start Redis server...");
    if (StartDetachedProcess(cmd, redis_dir.string())) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    }
#else
    (void)exe_dir;
#endif
}

// =========================
// 开机自检
// =========================
struct LidarNetInfo {
    std::string lidar_ip;
    std::string host_ip;
    uint16_t cmd_data_port = 0;
    uint16_t push_msg_port = 0;
    uint16_t point_data_port = 0;
    uint16_t imu_data_port = 0;
    uint16_t log_data_port = 0;
};

enum class CheckStatus { Pass, Warn, Fail };

struct CheckItem {
    std::string name;
    CheckStatus status = CheckStatus::Pass;
    std::vector<std::string> detail_lines;
    std::string action_hint;
};

struct SelfCheckReport {
    std::vector<CheckItem> items;

    bool has_fatal() const {
        for (const auto& it : items) {
            if (it.status == CheckStatus::Fail) return true;
        }
        return false;
    }
    int warn_count() const {
        int n = 0;
        for (const auto& it : items) if (it.status == CheckStatus::Warn) ++n;
        return n;
    }
    int fail_count() const {
        int n = 0;
        for (const auto& it : items) if (it.status == CheckStatus::Fail) ++n;
        return n;
    }
};

#ifdef _WIN32
// WSAStartup 在自检中按需调用；RAII 保证 cleanup
class WsaGuard {
public:
    WsaGuard() {
        WSADATA d{};
        ok_ = (WSAStartup(MAKEWORD(2, 2), &d) == 0);
    }
    ~WsaGuard() { if (ok_) WSACleanup(); }
    bool ok() const { return ok_; }
private:
    bool ok_ = false;
};

// 用 _popen 同步执行命令并捕获 stdout
static std::string RunCommandCapture(const std::string& cmd) {
    std::string out;
    FILE* fp = _popen(cmd.c_str(), "r");
    if (!fp) return out;
    char buf[512];
    while (fgets(buf, sizeof(buf), fp)) {
        out.append(buf);
    }
    _pclose(fp);
    return out;
}

static std::string TrimCopy(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}
#endif

// 解析 mid360_config*.json 取出 host_net_info[0] + lidar_configs[0]
static bool ParseLidarNetInfo(const fs::path& livox_cfg, LidarNetInfo& out, std::string& err) {
    try {
        std::ifstream f(livox_cfg);
        if (!f.is_open()) { err = "无法打开文件"; return false; }
        json j; f >> j;

        if (!j.contains("MID360")) { err = "缺少 MID360 段"; return false; }
        const auto& m = j["MID360"];
        if (!m.contains("host_net_info") || !m["host_net_info"].is_array() || m["host_net_info"].empty()) {
            err = "缺少 MID360.host_net_info"; return false;
        }
        const auto& h = m["host_net_info"][0];

        if (h.contains("lidar_ip")) {
            if (h["lidar_ip"].is_array() && !h["lidar_ip"].empty())
                out.lidar_ip = h["lidar_ip"][0].get<std::string>();
            else if (h["lidar_ip"].is_string())
                out.lidar_ip = h["lidar_ip"].get<std::string>();
        }
        out.host_ip = h.value("host_ip", std::string{});
        out.cmd_data_port = h.value("cmd_data_port", 0);
        out.push_msg_port = h.value("push_msg_port", 0);
        out.point_data_port = h.value("point_data_port", 0);
        out.imu_data_port = h.value("imu_data_port", 0);
        out.log_data_port = h.value("log_data_port", 0);

        if (out.lidar_ip.empty() && j.contains("lidar_configs") && j["lidar_configs"].is_array()
            && !j["lidar_configs"].empty()) {
            out.lidar_ip = j["lidar_configs"][0].value("ip", std::string{});
        }

        if (out.lidar_ip.empty() || out.host_ip.empty()) {
            err = "lidar_ip 或 host_ip 为空"; return false;
        }
        return true;
    }
    catch (const std::exception& e) {
        err = e.what();
        return false;
    }
}

#ifdef _WIN32
// 试在 host_ip 上绑定一个临时 UDP socket（port=0），看主机是否拥有此 IP
static bool IsHostIpLocal(const std::string& host_ip) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = 0;
    if (InetPtonA(AF_INET, host_ip.c_str(), &addr.sin_addr) != 1) {
        closesocket(s);
        return false;
    }

    int rc = bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    closesocket(s);
    return rc == 0;
}

enum class PortProbeResult { Free, Busy, Denied };

static PortProbeResult ProbeUdpPort(const std::string& host_ip, uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return PortProbeResult::Denied;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (InetPtonA(AF_INET, host_ip.c_str(), &addr.sin_addr) != 1) {
        closesocket(s);
        return PortProbeResult::Denied;
    }

    int rc = bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    int err = (rc == 0) ? 0 : WSAGetLastError();
    closesocket(s);

    if (rc == 0) return PortProbeResult::Free;
    if (err == WSAEADDRINUSE) return PortProbeResult::Busy;
    return PortProbeResult::Denied;
}

static std::string GetProcessNameByPid(const std::string& pid) {
    std::string cmd = "tasklist /FI \"PID eq " + pid + "\" /NH /FO CSV 2>nul";
    std::string out = RunCommandCapture(cmd);
    // CSV: "name","pid","Session...","..."
    size_t q1 = out.find('"');
    if (q1 == std::string::npos) return "";
    size_t q2 = out.find('"', q1 + 1);
    if (q2 == std::string::npos) return "";
    return out.substr(q1 + 1, q2 - q1 - 1);
}

// 在 netstat -ano -p UDP 输出中找占着 :port 的进程 PID
static std::string FindUdpPortOwnerPid(uint16_t port) {
    std::string cmd = "netstat -ano -p UDP 2>nul";
    std::string out = RunCommandCapture(cmd);
    std::string needle = ":" + std::to_string(port);

    std::istringstream is(out);
    std::string line;
    while (std::getline(is, line)) {
        if (line.find(needle) == std::string::npos) continue;
        // 末列就是 PID
        size_t i = line.size();
        while (i > 0 && (line[i - 1] == ' ' || line[i - 1] == '\r' || line[i - 1] == '\n')) --i;
        size_t j = i;
        while (j > 0 && line[j - 1] >= '0' && line[j - 1] <= '9') --j;
        if (j < i) {
            std::string pid = line.substr(j, i - j);
            // 校验前一段是 UDP 行 (含 'UDP')
            if (line.find("UDP") != std::string::npos) return pid;
        }
    }
    return "";
}

// 调 ping 解析回包数，返回 true 表示至少有一个 reply
static bool PingHost(const std::string& ip, int timeout_ms, int& sent, int& replies) {
    sent = 0; replies = 0;
    std::string cmd = "ping -n 2 -w " + std::to_string(timeout_ms) + " " + ip + " 2>nul";
    std::string out = RunCommandCapture(cmd);
    // Windows 中文/英文 ping 输出关键字差异大；用通用的回包标记：
    //   英文: "Reply from <ip>:" 或 "Received = N"
    //   中文: "来自 <ip> 的回复" 或 "已接收 = N"
    // 这里同时用两种方法估算
    std::istringstream is(out);
    std::string line;
    while (std::getline(is, line)) {
        // 包含目标 ip 且不是请求行（含 "时间" 或 "time=" 或 "字节="/"bytes="）说明是回包
        if (line.find(ip) != std::string::npos) {
            if (line.find("TTL=") != std::string::npos || line.find("ttl=") != std::string::npos
                || line.find("time=") != std::string::npos
                || line.find("\xCA\xB1\xBC\xE4") != std::string::npos /* 时间 GBK */) {
                ++replies;
            }
        }
    }
    sent = 2;
    // 兜底：从 "Received = X" / "已接收 = X" 解析
    auto extract_num_after = [&](const std::string& key) -> int {
        size_t p = out.find(key);
        if (p == std::string::npos) return -1;
        p = out.find('=', p);
        if (p == std::string::npos) return -1;
        ++p;
        while (p < out.size() && (out[p] == ' ' || out[p] == '\t')) ++p;
        int v = 0; bool any = false;
        while (p < out.size() && out[p] >= '0' && out[p] <= '9') { v = v * 10 + (out[p] - '0'); ++p; any = true; }
        return any ? v : -1;
    };
    int rx_en = extract_num_after("Received");
    int rx_cn = extract_num_after("\xD2\xD1\xBD\xD3\xCA\xD5"); // 已接收 GBK
    if (rx_en >= 0) replies = rx_en;
    else if (rx_cn >= 0) replies = rx_cn;
    return replies > 0;
}
#endif

// 等待 LidarInfoChangeCallback 回调（握手成功）
static bool WaitForLidarOnline(int timeout_sec) {
    const int interval_ms = 100;
    int waited = 0;
    while (waited < timeout_sec * 1000) {
        if (g_lidar_online_count.load(std::memory_order_relaxed) > 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
        waited += interval_ms;
    }
    return false;
}

// 等待首包点云
static bool WaitForFirstPacket(int timeout_sec, uint64_t& packets_observed) {
    const int interval_ms = 100;
    int waited = 0;
    while (waited < timeout_sec * 1000) {
        packets_observed = g_packet_count.load(std::memory_order_relaxed);
        if (packets_observed > 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
        waited += interval_ms;
    }
    packets_observed = g_packet_count.load(std::memory_order_relaxed);
    return false;
}

// ---- 各 Check 函数 ----
static CheckItem CheckConfigFilesReadable(const fs::path& livox, const fs::path& zone) {
    CheckItem it; it.name = "配置文件读取";
    bool a = FileExists(livox);
    bool b = FileExists(zone);
    it.detail_lines.push_back(std::string("livox 配置 : ") + livox.string() + (a ? "  [存在]" : "  [缺失]"));
    it.detail_lines.push_back(std::string("zone  配置 : ") + zone.string() + (b ? "  [存在]" : "  [缺失]"));
    if (!a || !b) {
        it.status = CheckStatus::Fail;
        it.action_hint = "确认两份 json 与 livox_pcl_demo.exe 在同一目录，文件名拼写正确。";
    }
    return it;
}

static CheckItem CheckLidarNetParse(const fs::path& livox_cfg, LidarNetInfo& out) {
    CheckItem it; it.name = "解析雷达网络配置";
    std::string err;
    if (!ParseLidarNetInfo(livox_cfg, out, err)) {
        it.status = CheckStatus::Fail;
        it.detail_lines.push_back("解析失败：" + err);
        it.action_hint = "检查 mid360_config.json 的 MID360.host_net_info / lidar_configs 字段。";
        return it;
    }
    it.detail_lines.push_back("雷达 IP : " + out.lidar_ip);
    it.detail_lines.push_back("主机 IP : " + out.host_ip);
    char buf[160];
    std::snprintf(buf, sizeof(buf), "端口    : cmd=%u push=%u point=%u imu=%u log=%u",
        out.cmd_data_port, out.push_msg_port, out.point_data_port, out.imu_data_port, out.log_data_port);
    it.detail_lines.push_back(buf);
    return it;
}

#ifdef _WIN32
static CheckItem CheckHostInterface(const std::string& host_ip) {
    CheckItem it; it.name = "主机网卡 " + host_ip;
    if (IsHostIpLocal(host_ip)) {
        it.detail_lines.push_back("绑定测试通过：主机拥有该 IP。");
    } else {
        it.status = CheckStatus::Fail;
        it.detail_lines.push_back("无法绑定到 " + host_ip + " — 此 IP 不在本机任何网卡上。");
        it.action_hint = "运行 `ipconfig` 确认网卡 IP，或修改 mid360_config 里的 host_ip 与实际网卡匹配。";
    }
    return it;
}

static CheckItem CheckLidarReachable(const std::string& lidar_ip) {
    CheckItem it; it.name = "雷达连通性 ping " + lidar_ip;
    int sent = 0, replies = 0;
    PingHost(lidar_ip, 1000, sent, replies);
    char buf[96];
    std::snprintf(buf, sizeof(buf), "已发送=%d  已接收=%d", sent, replies);
    it.detail_lines.push_back(buf);
    if (replies == 0) {
        it.status = CheckStatus::Fail;
        it.action_hint = "雷达可能未上电 / 未连网线 / IP 不正确 / 不在同一子网。"
            "检查雷达电源指示灯，确认网线，确认 Viewer 2 中雷达 IP 与配置一致。";
    } else if (replies < sent) {
        it.status = CheckStatus::Warn;
        it.action_hint = "存在丢包，网络可能不稳。";
    }
    return it;
}

static CheckItem CheckUdpPorts(const LidarNetInfo& net) {
    CheckItem it; it.name = "UDP 端口可用性";

    struct PortEntry { const char* label; uint16_t port; };
    PortEntry entries[] = {
        {"cmd_data_port  ", net.cmd_data_port},
        {"push_msg_port  ", net.push_msg_port},
        {"point_data_port", net.point_data_port},
        {"imu_data_port  ", net.imu_data_port},
        {"log_data_port  ", net.log_data_port},
    };

    bool any_busy = false;
    std::string occupier_summary;

    for (auto& e : entries) {
        PortProbeResult r = ProbeUdpPort(net.host_ip, e.port);
        char line[256];
        if (r == PortProbeResult::Free) {
            std::snprintf(line, sizeof(line), "%s %u  [可用]", e.label, e.port);
            it.detail_lines.push_back(line);
        } else if (r == PortProbeResult::Busy) {
            any_busy = true;
            std::string pid = FindUdpPortOwnerPid(e.port);
            std::string name = pid.empty() ? std::string{} : GetProcessNameByPid(pid);
            if (!pid.empty()) {
                std::snprintf(line, sizeof(line), "%s %u  [被占用 PID %s%s%s]",
                    e.label, e.port, pid.c_str(),
                    name.empty() ? "" : ": ",
                    name.empty() ? "" : name.c_str());
                if (!name.empty() && occupier_summary.find(name) == std::string::npos) {
                    if (!occupier_summary.empty()) occupier_summary += ", ";
                    occupier_summary += name;
                }
            } else {
                std::snprintf(line, sizeof(line), "%s %u  [被占用]", e.label, e.port);
            }
            it.detail_lines.push_back(line);
        } else {
            any_busy = true;
            std::snprintf(line, sizeof(line), "%s %u  [拒绝绑定]", e.label, e.port);
            it.detail_lines.push_back(line);
        }
    }

    if (any_busy) {
        it.status = CheckStatus::Fail;
        if (occupier_summary.find("LivoxViewer") != std::string::npos) {
            it.action_hint = "关闭 Livox Viewer 2（任务管理器结束 LivoxViewer2.exe），它占用了 demo 需要的 UDP 端口。";
        } else if (!occupier_summary.empty()) {
            it.action_hint = "上述进程占用了 UDP 端口：" + occupier_summary
                + "。先关闭它们再启动 demo（任务管理器或 taskkill /F /PID xxx）。";
        } else {
            it.action_hint = "端口被占。运行 `netstat -ano -p UDP | findstr 5630` 查找占用进程后关闭。";
        }
    }
    return it;
}
#endif

static CheckItem CheckLidarOnline(int timeout_sec) {
    CheckItem it; it.name = "雷达 SDK 握手";
    bool ok = WaitForLidarOnline(timeout_sec);
    int count = g_lidar_online_count.load(std::memory_order_relaxed);
    char buf[128];
    std::snprintf(buf, sizeof(buf), "握手回调触发次数 = %d  (超时 %ds)", count, timeout_sec);
    it.detail_lines.push_back(buf);
    if (!ok) {
        it.status = CheckStatus::Fail;
        it.action_hint = "SDK 起来了但雷达没回握手包。常见原因：(1) Viewer 2 里 Lidar Info IP 设错（必须 = host_ip）；"
            "(2) 雷达端会话残留——拔电 5 秒重启雷达；(3) 防火墙拦截 push_msg_port 入站。";
    }
    return it;
}

static CheckItem CheckDataStream(int timeout_sec) {
    CheckItem it; it.name = "点云数据流";
    uint64_t pkts = 0;
    bool ok = WaitForFirstPacket(timeout_sec, pkts);
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%ds 内收到包 = %llu", timeout_sec, (unsigned long long)pkts);
    it.detail_lines.push_back(buf);
    if (!ok) {
        it.status = CheckStatus::Fail;
        it.action_hint = "握手成功但没收到点云数据。常见原因：(1) Viewer 2 里 Points IP / Point Cloud Port 配错；"
            "(2) 防火墙拦截 point_data_port 入站；(3) 雷达在低功耗或异常模式。";
    }
    return it;
}

static CheckItem CheckRedisConnection(bool enabled, bool connected,
    const std::string& host, int port, const std::string& channel) {
    CheckItem it; it.name = "Redis 连接";
    if (!enabled) {
        it.detail_lines.push_back("Redis 未启用 (zone_config.redis.enable=false)");
        return it;
    }
    char buf[256];
    std::snprintf(buf, sizeof(buf), "目标 %s:%d  channel=\"%s\"", host.c_str(), port, channel.c_str());
    it.detail_lines.push_back(buf);
    if (connected) {
        it.detail_lines.push_back("连接成功");
    } else {
        it.status = CheckStatus::Warn;
        it.detail_lines.push_back("连接失败（demo 会继续重试）");
        it.action_hint = "检查 Redis\\redis-server.exe 是否在 exe 目录、是否被防火墙拦截、端口 6379 是否被占。";
    }
    return it;
}

// ---- 报告输出 ----
static const char* StatusSymbol(CheckStatus s) {
    switch (s) {
    case CheckStatus::Pass: return "[ OK ]";
    case CheckStatus::Warn: return "[WARN]";
    case CheckStatus::Fail: return "[FAIL]";
    }
    return "[ ?? ]";
}

static const char* StatusText(CheckStatus s) {
    switch (s) {
    case CheckStatus::Pass: return "通过";
    case CheckStatus::Warn: return "警告";
    case CheckStatus::Fail: return "失败";
    }
    return "未知";
}

static void RenderReport(const SelfCheckReport& r, std::ostream& os) {
    os << "================================================\n";
    os << "            MID360 Demo 开机自检\n";
    os << "================================================\n";
    int idx = 1;
    int total = static_cast<int>(r.items.size());
    for (const auto& it : r.items) {
        char head[160];
        std::snprintf(head, sizeof(head), "[CHECK %d/%d] %s ", idx, total, it.name.c_str());
        std::string line = head;
        // 填充点至 50 列
        while (line.size() < 50) line += '.';
        line += " ";
        line += StatusSymbol(it.status);
        line += " ";
        line += StatusText(it.status);
        os << line << "\n";
        for (const auto& d : it.detail_lines) {
            os << "            " << d << "\n";
        }
        if (!it.action_hint.empty()) {
            os << "            -> " << it.action_hint << "\n";
        }
        ++idx;
    }
    os << "================================================\n";
    int fails = r.fail_count();
    int warns = r.warn_count();
    if (fails == 0 && warns == 0) {
        os << " 自检结果：全部通过 (" << total << "/" << total << ")\n";
    } else {
        os << " 自检结果：" << fails << " 项失败，" << warns << " 项警告";
        if (fails > 0) os << " — 终止启动";
        os << "\n";
    }
    os << "================================================\n";
}

// 将自检报告中的每项 FAIL / WARN 逐一通过 Logger 记入运行时日志
static void LogReportItems(const SelfCheckReport& r) {
    for (const auto& it : r.items) {
        if (it.status == CheckStatus::Fail) {
            Logger::Error("[自检] " + it.name + " — 失败");
            for (const auto& d : it.detail_lines) {
                Logger::Error("       " + d);
            }
            if (!it.action_hint.empty()) {
                Logger::Error("       -> " + it.action_hint);
            }
        } else if (it.status == CheckStatus::Warn) {
            Logger::Warn("[自检] " + it.name + " — 警告");
            for (const auto& d : it.detail_lines) {
                Logger::Warn("       " + d);
            }
            if (!it.action_hint.empty()) {
                Logger::Warn("       -> " + it.action_hint);
            }
        }
    }
}

static std::string TimestampForFilename() {
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &tm_buf);
    return buf;
}

static fs::path WriteReportToFile(const SelfCheckReport& r, const fs::path& exe_dir,
    const fs::path& livox_cfg) {
    std::string stem = "selfcheck";
    if (!livox_cfg.empty()) {
        std::string s = livox_cfg.stem().string();
        if (!s.empty()) stem += "_" + s;
    }
    fs::path log_dir = exe_dir / "log";
    fs::create_directories(log_dir);
    fs::path out_path = log_dir / (stem + "_" + TimestampForFilename() + ".log");
    std::ofstream f(out_path);
    if (f.is_open()) {
        RenderReport(r, f);
    }
    // 在运行时日志中记一笔引用，方便追溯
    Logger::RawFile("[自检] 自检报告已保存: " + out_path.string());
    return out_path;
}

// =========================
// main
// =========================
int main(int argc, const char* argv[]) {
    try {
        fs::path exe_dir = GetExeDir();

        // 启用 UTF-8 控制台输出（中文不乱码）
#ifdef _WIN32
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleCP(CP_UTF8);
#endif

        fs::path livox_cfg_path;
        fs::path zone_cfg_path;
        bool selfcheck_only = false;
        bool selfcheck_log_enabled = true;
        ResolveConfigPaths(argc, argv, livox_cfg_path, zone_cfg_path,
            selfcheck_only, selfcheck_log_enabled);

        // 初始化运行时日志（文件名带雷达标识，方便区分前后雷达）
        Logger::Init(exe_dir, livox_cfg_path.stem().string());

        PrintResolvedPaths(exe_dir, livox_cfg_path, zone_cfg_path);
        if (selfcheck_only) {
            Logger::Info("模式：--selfcheck-only (只跑自检，不进入可视化)");
        }

        if (!selfcheck_log_enabled) {
            Logger::Info("Self-check log file output disabled.");
        }

        if (!ValidateStartupFiles(livox_cfg_path, zone_cfg_path)) {
            Logger::Error("Startup files validation failed.");
            Logger::Shutdown();
            return -1;
        }

#ifdef _WIN32
        WsaGuard wsa_guard;
#endif

        SelfCheckReport report;
        LidarNetInfo net_info;

        // ---- Pre-SDK 自检 ----
        report.items.push_back(CheckConfigFilesReadable(livox_cfg_path, zone_cfg_path));
        report.items.push_back(CheckLidarNetParse(livox_cfg_path, net_info));
#ifdef _WIN32
        if (!net_info.host_ip.empty()) {
            report.items.push_back(CheckHostInterface(net_info.host_ip));
        }
        if (!net_info.lidar_ip.empty()) {
            report.items.push_back(CheckLidarReachable(net_info.lidar_ip));
        }
        if (!net_info.host_ip.empty() && net_info.cmd_data_port != 0) {
            report.items.push_back(CheckUdpPorts(net_info));
        }
#endif

        if (report.has_fatal()) {
            RenderReport(report, std::cerr);
            LogReportItems(report);
            if (selfcheck_log_enabled) {
                fs::path log_path = WriteReportToFile(report, exe_dir, livox_cfg_path);
                Logger::Info("自检日志：" + log_path.string());
            }
            Logger::Error("自检在 SDK 启动前已发现致命错误，终止启动。");
            Logger::Shutdown();
            return 1;
        }

        Config cfg;
        if (!LoadZoneConfig(zone_cfg_path.string(), cfg)) {
            return -1;
        }

        LoadTagFilterFromLivoxConfig(livox_cfg_path.string(), cfg);

        TryStartRedisServer(exe_dir);

        RedisPublisher redis_pub;
        redis_pub.InitFromConfig(cfg);
        bool redis_connected = false;
        if (cfg.redis_enable) {
            redis_connected = redis_pub.EnsureConnected();
        }

        RedisOdomSubscriber odom_sub;
        odom_sub.InitFromConfig(cfg);
        odom_sub.Start();

        if (!LivoxLidarSdkInit(livox_cfg_path.string().c_str())) {
            Logger::Error("Livox SDK Init Failed");
            CheckItem fail; fail.name = "Livox SDK 初始化";
            fail.status = CheckStatus::Fail;
            fail.detail_lines.push_back("LivoxLidarSdkInit 返回 false");
            fail.action_hint = "检查 mid360_config.json 格式、Livox SDK2 dll 是否齐全。";
            report.items.push_back(fail);
            RenderReport(report, std::cerr);
            LogReportItems(report);
            if (selfcheck_log_enabled) {
                fs::path log_path = WriteReportToFile(report, exe_dir, livox_cfg_path);
                Logger::Info("自检日志：" + log_path.string());
            }
            Logger::Shutdown();
            return 1;
        }

        SetLivoxLidarPointCloudCallBack(PointCloudCallback, nullptr);
        SetLivoxLidarInfoChangeCallback(LidarInfoChangeCallback, nullptr);

        if (!LivoxLidarSdkStart()) {
            Logger::Error("Livox SDK Start Failed");
            LivoxLidarSdkUninit();
            CheckItem fail; fail.name = "Livox SDK 启动";
            fail.status = CheckStatus::Fail;
            fail.detail_lines.push_back("LivoxLidarSdkStart 返回 false");
            report.items.push_back(fail);
            RenderReport(report, std::cerr);
            LogReportItems(report);
            if (selfcheck_log_enabled) {
                fs::path log_path = WriteReportToFile(report, exe_dir, livox_cfg_path);
                Logger::Info("自检日志：" + log_path.string());
            }
            Logger::Shutdown();
            return 1;
        }

        // ---- Post-SDK 自检 ----
        report.items.push_back(CheckLidarOnline(10));
        report.items.push_back(CheckDataStream(10));
        report.items.push_back(CheckRedisConnection(
            cfg.redis_enable, redis_connected,
            cfg.redis_host, cfg.redis_port, cfg.redis_channel));

        RenderReport(report, std::cout);
        LogReportItems(report);
        if (selfcheck_log_enabled) {
            fs::path log_path = WriteReportToFile(report, exe_dir, livox_cfg_path);
            Logger::Info("自检日志：" + log_path.string());
        }

        if (report.has_fatal()) {
            Logger::Error("自检发现致命错误，终止启动。");
            Logger::Shutdown();
            odom_sub.Stop();
            LivoxLidarSdkUninit();
            return 1;
        }

        if (selfcheck_only) {
            Logger::Info("--selfcheck-only 完成，退出。");
            Logger::Shutdown();
            odom_sub.Stop();
            LivoxLidarSdkUninit();
            return 0;
        }

        auto viewer = pcl::visualization::PCLVisualizer::Ptr(
            new pcl::visualization::PCLVisualizer("MID360 Zone Viewer"));
        viewer->setBackgroundColor(0, 0, 0);
        viewer->addCoordinateSystem(1.0);

        auto vis_cloud = ProcCloudT::Ptr(new ProcCloudT());
        viewer->addPointCloud<ProcPointT>(vis_cloud, "roi_cloud");
        viewer->setPointCloudRenderingProperties(
            pcl::visualization::PCL_VISUALIZER_POINT_SIZE, cfg.point_size, "roi_cloud");

        DrawZoneBoxes(viewer, cfg);

        auto last_print = std::chrono::steady_clock::now();
        auto last_process = std::chrono::steady_clock::now();
        auto last_render = std::chrono::steady_clock::now();
        auto last_shape_update = std::chrono::steady_clock::now();
        auto last_roi_debug_log = std::chrono::steady_clock::now();
        bool warned_world_frame_without_odom = false;

        std::string last_json_text;
        DetectionOutput publish_period_output;
        bool publish_period_has_output = false;
        bool last_published_had_obstacle = false;

        const int render_interval_ms = std::max(5, 1000 / std::max(1, cfg.viewer_fps_limit));
        const int process_interval_ms = 150;   // 50ms 时间窗
        const int shape_update_interval_ms = std::max(50, cfg.shape_update_interval_ms);

        while (!viewer->wasStopped()) {
            auto now = std::chrono::steady_clock::now();

            if (now - last_process >= std::chrono::milliseconds(process_interval_ms)) {
                if (g_has_new.load()) {
                    auto cloud_frame = TakeFrameCloudBySwap();
                    Odom2D odom_snapshot{};
                    const bool odom_available = GetLatestOdom(odom_snapshot);
                    const bool world_frame_requested = WantsWorldFrame(cfg.roi_frame);
                    const bool use_world_frame = world_frame_requested && odom_available;

                    if (world_frame_requested && !odom_available) {
                        if (!warned_world_frame_without_odom) {
                            Logger::Warn("roi.frame=world but no odom is available yet. "
                                "Falling back to robot frame for cropping and visualization.");
                            warned_world_frame_without_odom = true;
                        }
                    }
                    else {
                        warned_world_frame_without_odom = false;
                    }

                    auto raw_filtered = BuildFilteredRawCloud(
                        cloud_frame,
                        cfg,
                        odom_available ? &odom_snapshot : nullptr,
                        use_world_frame);
                    auto process_cloud = ConvertRawToProcessCloud(raw_filtered);
                    process_cloud = DownsampleProcessCloud(process_cloud, cfg);

                    if (cfg.debug_log_roi_counts) {
                        auto dbg_now = std::chrono::steady_clock::now();
                        const int iv = std::max(100, cfg.debug_log_roi_interval_ms);
                        if (dbg_now - last_roi_debug_log >= std::chrono::milliseconds(iv)) {
                            last_roi_debug_log = dbg_now;
                            std::ostringstream dbg;
                            dbg << "points raw_frame=" << cloud_frame->size()
                                << " after_roi_and_transform=" << raw_filtered->size()
                                << " after_voxel=" << process_cloud->size()
                                << " ref_frame=" << ReferenceFrameName(use_world_frame);
                            Logger::Debug(dbg.str());
                        }
                    }

                    DetectionOutput out = AnalyzeCloud(
                        process_cloud,
                        cfg,
                        odom_available ? &odom_snapshot : nullptr,
                        odom_available,
                        use_world_frame);

                    if (!publish_period_has_output || IsHigherRiskOutput(out, publish_period_output)) {
                        publish_period_output = out;
                        publish_period_has_output = true;
                    }

                    *vis_cloud = *process_cloud;
                    viewer->updatePointCloud<ProcPointT>(vis_cloud, "roi_cloud");

                    UpdateStatusText(viewer, out, cfg);

                    if (now - last_shape_update >= std::chrono::milliseconds(shape_update_interval_ms)) {
                        DrawClusterShapes(viewer, out, cfg);
                        last_shape_update = now;
                    }

                    if (now - last_print >= std::chrono::milliseconds(cfg.print_interval_ms)) {
                        try {
                            if (publish_period_has_output) {
                                DetectionOutput publish_out = publish_period_output;
                                SortClustersForStablePublish(publish_out);

                                json j = BuildOutputJson(publish_out);
                                std::string s = j.dump();

                                bool changed = (!cfg.print_only_when_changed || s != last_json_text);
                                bool allow_publish = true;
                                bool redis_publish_ok = false;

                                if (cfg.print_json_to_cmd && changed) {
                                    Logger::Info(s);
                                }

                                if (cfg.redis_enable) {
                                    const bool publish_has_obstacle = HasObstacle(publish_out);
                                    if (cfg.redis_publish_only_when_has_clusters &&
                                        !publish_has_obstacle && !last_published_had_obstacle) {
                                        allow_publish = false;
                                    }
                                    if (allow_publish && changed) {
                                        redis_publish_ok = redis_pub.PublishJson(s);
                                        if (redis_publish_ok) {
                                            last_published_had_obstacle = publish_has_obstacle;
                                        }
                                    }
                                }

                                if (changed && (!cfg.redis_enable || !allow_publish || redis_publish_ok)) {
                                    last_json_text = s;
                                }

                                publish_period_has_output = false;
                            }
                        }
                        catch (const std::exception& e) {
                            Logger::Warn("json dump/publish failed: " + std::string(e.what()));
                        }

                        last_print = now;
                    }
                }

                last_process = now;
            }

            if (now - last_render >= std::chrono::milliseconds(render_interval_ms)) {
                viewer->spinOnce(1, true);
                last_render = now;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        Logger::Info("Viewer was stopped, exiting main loop.");
        Logger::Shutdown();

        odom_sub.Stop();
        LivoxLidarSdkUninit();
        return 0;
    }
    catch (const std::exception& e) {
        Logger::Error(std::string("[EXCEPTION] ") + e.what());
        Logger::Shutdown();
        return -1;
    }
    catch (...) {
        Logger::Error("[EXCEPTION] Unknown exception");
        Logger::Shutdown();
        return -2;
    }
}
