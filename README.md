# MID360 双雷达避障 Demo

基于 Livox SDK2 的 MID360 激光雷达点云处理程序，支持双雷达（前/后）障碍物检测、多区域划分、Redis 发布订阅。

## 功能特性

- 双 MID360 雷达同步接入（前后各一）
- 点云预处理：ROI 裁剪、体素降采样、盲区过滤
- 欧几里得聚类 + 多区域（Zone）划分
- 障碍物检测结果通过 Redis 实时发布
- 支持 odom 里程计订阅（world 坐标系变换）
- 开机自检系统：9 项诊断检查，自动生成自检报告
- 运行时日志：WARN / ERROR 自动落盘，中文不乱码
- PCL 可视化窗口

---

## 克隆后编译流程

### 环境要求

| 依赖 | 版本 | 说明 |
|---|---|---|
| Visual Studio | 2019 或 2022 | 勾选"使用 C++ 的桌面开发"工作负载 |
| CMake | ≥ 3.16 | VS 自带或独立安装 |
| vcpkg | 最新 | C++ 包管理器 |
| Windows SDK | 10.0.19041+ | VS 安装时自带 |

### 1. 安装 vcpkg 及依赖库

```bash
# 克隆 vcpkg 到 D 盘（路径可自定，需与 make.bat 中的 VCPKG_TOOLCHAIN 一致）
git clone https://github.com/microsoft/vcpkg.git D:/vcpkg/vcpkg-master/vcpkg-master
cd D:/vcpkg/vcpkg-master/vcpkg-master
.\bootstrap-vcpkg.bat

# 安装依赖（耗时较长，约 30-60 分钟）
.\vcpkg install pcl:x64-windows nlohmann-json:x64-windows hiredis:x64-windows
```

### 2. 编译 Livox SDK2（静态库）

```bash
cd Livox-SDK2-master\Livox-SDK2-master
mkdir build
cd build
cmake .. -G "Visual Studio 17 2022" -A x64
cmake --build . --config Release
```

> 如用 VS2019，将 `Visual Studio 17 2022` 改为 `Visual Studio 16 2019`。

### 3. 编译主程序

```bash
cd livox_pcl_demo
make.bat
```

编译成功后，`build\Release\livox_pcl_demo.exe` 即为可执行文件。

### 4. 打包发布（可选）

```bash
pack.bat v1.0
```

会在上级目录生成 `release_pkg_v1.0_YYYYMMDD\`，包含 exe + DLL + 配置 + Redis，可直接拷贝到目标机器运行。

---

## 部署到目标机器

1. 将 `release_pkg_*/` 整个目录拷贝到目标 Windows 机器
2. 安装 VC++ Runtime（只需一次）：双击 `vc_redist.x64.exe` 或从 [微软官网](https://aka.ms/vs/17/release/vc_redist.x64.exe) 下载
3. 修改 `mid360_config*.json` 中的雷达 IP 和目标机器网卡 IP
4. 修改 `zone_config_*.json` 中的 Redis 连接信息
5. 双击 `run.bat` 启动

---

## 命令行参数

| 参数 | 作用 |
|---|---|
| `mid360_config.json zone_config.json` | 指定配置文件（位置参数） |
| `--selfcheck-only` / `--selfcheck` | 仅跑开机自检，完成后退出 |
| `--selfcheck-no-log` / `--no-selfcheck-log` | 禁用自检日志文件（控制台仍输出） |

---

## 日志文件

程序运行后会在 exe 同级目录下的 `log/` 目录生成：

| 文件 | 说明 |
|---|---|
| `runtime_mid360_configX_YYYYMMDD_HHMMSS.log` | 运行时日志，所有 WARN/ERROR 逐条记录，带雷达标识 |
| `selfcheck_mid360_configX_YYYYMMDD_HHMMSS.log` | 开机自检诊断报告（仅自检模式或未加 `--selfcheck-no-log` 时生成） |

---

## 项目结构

```
├── livox_pcl_demo/          # 主程序源码
│   ├── main.cpp             # 主程序（~2800 行）
│   ├── logger.h / logger.cpp # 运行时日志模块
│   ├── CMakeLists.txt
│   ├── config/              # 配置文件模板
│   ├── Redis/               # Redis Server（Windows 版）
│   ├── make.bat             # 编译脚本
│   ├── pack.bat             # 打包发布脚本
│   └── once.bat             # 开发调试一键启动
├── Livox-SDK2-master/       # Livox SDK2 源码
├── release_pkg_snapshot_*/  # 发布包快照
└── remote_upper_redis_dual_demo/  # 远程 Redis 双雷达示例
```
