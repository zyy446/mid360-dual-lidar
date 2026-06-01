#include "logger.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

#include <chrono>
#include <ctime>
#include <iostream>
#include <sstream>

// =========================
// 静态成员
// =========================
std::mutex       Logger::s_mutex;
std::ofstream    Logger::s_file;
bool             Logger::s_initialized = false;
fs::path         Logger::s_logFilePath;

// =========================
// 工具函数
// =========================
static std::string NowLocalStr() {
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_buf);
    return buf;
}

static std::string NowFileStr() {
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

static const char* LevelLabel(Logger::Level lv) {
    switch (lv) {
    case Logger::Level::Debug: return "DEBUG";
    case Logger::Level::Info:  return "INFO ";
    case Logger::Level::Warn:  return "WARN ";
    case Logger::Level::Error: return "ERROR";
    }
    return "?????";
}

// =========================
// 公开接口
// =========================
void Logger::Init(const fs::path& exeDir, const std::string& tag) {
    std::lock_guard<std::mutex> lk(s_mutex);
    if (s_initialized) return;

    fs::path logDir = exeDir / "log";
    std::error_code ec;
    fs::create_directories(logDir, ec);

    std::string prefix = "runtime";
    if (!tag.empty()) {
        prefix += "_" + tag;
    }
    s_logFilePath = logDir / (prefix + "_" + NowFileStr() + ".log");
    s_file.open(s_logFilePath, std::ios::out | std::ios::app);
    if (s_file.is_open()) {
        // 写入 UTF-8 BOM 以便记事本正确识别
        s_file << "\xEF\xBB\xBF";
        s_file << "[" << NowLocalStr() << "] [INFO ] === 日志会话开始 ===\n";
        s_file.flush();
    }

    s_initialized = true;

    // 在控制台公布日志文件路径，方便用户定位
    std::cout << "[INFO] 运行时日志: " << s_logFilePath.string() << std::endl;
    if (!s_file.is_open()) {
        std::cerr << "[WARN] 无法创建日志文件: " << s_logFilePath.string() << std::endl;
    }
}

void Logger::Shutdown() {
    std::lock_guard<std::mutex> lk(s_mutex);
    if (s_file.is_open()) {
        s_file << "[" << NowLocalStr() << "] [INFO ] === 日志会话结束 ===\n";
        s_file.flush();
        s_file.close();
    }
    s_initialized = false;
}

void Logger::Debug(const std::string& msg) { Write(Level::Debug, msg); }
void Logger::Info(const std::string& msg)  { Write(Level::Info,  msg); }
void Logger::Warn(const std::string& msg)  { Write(Level::Warn,  msg); }
void Logger::Error(const std::string& msg) { Write(Level::Error, msg); }

fs::path Logger::LogFilePath() {
    std::lock_guard<std::mutex> lk(s_mutex);
    return s_logFilePath;
}

void Logger::RawFile(const std::string& text) {
    std::lock_guard<std::mutex> lk(s_mutex);
    if (s_file.is_open()) {
        s_file << text << "\n";
        s_file.flush();
    }
}

// =========================
// 内部实现
// =========================
void Logger::Write(Level level, const std::string& msg) {
    std::string ts = NowLocalStr();
    std::string line = "[" + ts + "] [" + LevelLabel(level) + "] " + msg;

    // 控制台输出
    ConsoleWrite(level, line);

    // WARN / ERROR 落盘
    if (level == Level::Warn || level == Level::Error) {
        std::lock_guard<std::mutex> lk(s_mutex);
        if (s_file.is_open()) {
            s_file << line << "\n";
            s_file.flush();
        }
    }
}

void Logger::ConsoleWrite(Level level, const std::string& line) {
    if (level == Level::Warn || level == Level::Error) {
        std::cerr << line << std::endl;
    } else {
        std::cout << line << std::endl;
    }
}
