#pragma once

#include <string>
#include <mutex>
#include <fstream>
#include <filesystem>

namespace fs = std::filesystem;

// =========================
// 运行时日志器
// - WARN / ERROR 自动写入日志文件（log/ 目录）
// - INFO / DEBUG 仅控制台输出
// - 线程安全（互斥锁保护文件写入）
// =========================
class Logger {
public:
    enum class Level { Debug, Info, Warn, Error };

    // 初始化：创建 log 目录 + 打开日志文件
    // tag: 可选标识（如雷达配置名），会出现在文件名中
    static void Init(const fs::path& exeDir, const std::string& tag = "");

    // 关闭：刷新并关闭日志文件
    static void Shutdown();

    static void Debug(const std::string& msg);
    static void Info(const std::string& msg);
    static void Warn(const std::string& msg);
    static void Error(const std::string& msg);

    // 获取日志文件路径（供外部显示用）
    static fs::path LogFilePath();

    // 直接写入日志文件（不输出控制台，不加时间戳前缀）
    // 用于将自检报告、路径引用等元数据记入运行时日志
    static void RawFile(const std::string& text);

private:
    static void Write(Level level, const std::string& msg);
    static std::string LevelPrefix(Level level);
    static std::string Timestamp();
    static void ConsoleWrite(Level level, const std::string& line);

    static std::mutex   s_mutex;
    static std::ofstream s_file;
    static bool          s_initialized;
    static fs::path      s_logFilePath;
};
