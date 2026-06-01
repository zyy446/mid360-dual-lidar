# Redis 配置修改指南

> 本文档列出 Livox MID360 项目中所有需要修改 Redis 连接信息的位置，方便快速适配环境。

# 在上位机上测试
redis-cli -h 192.168.123.2 -p 6379 PING

---

## 一、需要修改的配置文件

### 1. `zone_config_1.json`（后雷达配置）

**文件路径**：`release_pkg_snapshot_*/zone_config_1.json` 或 `livox_pcl_demo/config/zone_config_1.json`

#### 1.1 Redis 发布者配置（发布聚类数据）

```json
"redis": {
  "enable": true,
  "host": "127.0.0.1",          // ← 修改为 Redis 服务器 IP
  "port": 6379,                 // ← 修改为 Redis 端口
  "username": "",               // ← 修改为 Redis 用户名（Redis 6.0+ ACL）
  "password": "",               // ← 修改为 Redis 密码
  "db": 0,                      // ← 修改为 Redis 数据库编号
  "channel": "mid360:rear:clusters",  // ← 修改为指定的发布频道名
  "publish_only_when_has_clusters": false,
  "connect_timeout_ms": 1000,
  "reconnect_interval_ms": 1000
}
```

#### 1.2 Odom 订阅者配置（订阅里程计数据）

```json
"odom": {
  "enable": true,
  "redis_host": "127.0.0.1",    // ← 修改为 Redis 服务器 IP
  "redis_port": 6379,           // ← 修改为 Redis 端口
  "redis_username": "",         // ← 修改为 Redis 用户名
  "redis_password": "",         // ← 修改为 Redis 密码
  "redis_db": 0,                // ← 修改为 Redis 数据库编号
  "redis_channel": "robot:odom:2d",   // ← 修改为里程计频道名
  "reconnect_interval_ms": 1000,
  "require_for_fusion": false,
  "buffer_ms": 5000
}
```

---

### 2. `zone_config_2.json`（前雷达配置）

**文件路径**：`release_pkg_snapshot_*/zone_config_2.json` 或 `livox_pcl_demo/config/zone_config_2.json`

#### 2.1 Redis 发布者配置

```json
"redis": {
  "enable": true,
  "host": "127.0.0.1",          // ← 修改为 Redis 服务器 IP
  "port": 6379,                 // ← 修改为 Redis 端口
  "username": "",               // ← 修改为 Redis 用户名
  "password": "",               // ← 修改为 Redis 密码
  "db": 0,                      // ← 修改为 Redis 数据库编号
  "channel": "mid360:front:clusters", // ← 修改为指定的发布频道名（注意与前/后雷达区分）
  "publish_only_when_has_clusters": false,
  "connect_timeout_ms": 1000,
  "reconnect_interval_ms": 1000
}
```

#### 2.2 Odom 订阅者配置

```json
"odom": {
  "enable": true,
  "redis_host": "127.0.0.1",    // ← 修改为 Redis 服务器 IP
  "redis_port": 6379,           // ← 修改为 Redis 端口
  "redis_username": "",         // ← 修改为 Redis 用户名
  "redis_password": "",         // ← 修改为 Redis 密码
  "redis_db": 0,                // ← 修改为 Redis 数据库编号
  "redis_channel": "robot:odom:2d",   // ← 修改为里程计频道名
  "reconnect_interval_ms": 1000,
  "require_for_fusion": false,
  "buffer_ms": 5000
}
```

---

## 二、配置项说明

| 配置项 | 用途 | 默认值 | 说明 |
|--------|------|--------|------|
| `host` / `redis_host` | Redis 服务器地址 | `127.0.0.1` | 提供的 Redis 服务器 IP 或域名 |
| `port` / `redis_port` | Redis 端口 | `6379` |  Redis 服务端口 |
| `username` / `redis_username` | Redis 用户名 | `""`（空） | Redis 6.0+ ACL 认证需要，旧版本留空 |
| `password` / `redis_password` | Redis 密码 | `""`（空） | 提供的 Redis 密码，无密码留空 |
| `db` / `redis_db` | 数据库编号 | `0` | Redis 逻辑数据库编号（0-15） |
| `channel` / `redis_channel` | 频道名 | `mid360:rear:clusters` / `robot:odom:2d` | 发布/订阅的 Redis PubSub 频道 |
| `enable` | 功能开关 | `true` | 设为 `false` 可禁用该 Redis 功能 |

---

## 三、代码中的 Redis 连接逻辑

### 3.1 源码位置

所有 Redis 配置加载逻辑位于：
- **`livox_pcl_demo/main.cpp`** 第 787-813 行（配置解析）
- **`livox_pcl_demo/main.cpp`** 第 996-1132 行（`RedisPublisher` 类）
- **`livox_pcl_demo/main.cpp`** 第 1134-1346 行（`RedisOdomSubscriber` 类）
- **`livox_pcl_demo/redis_subscriber/main.cpp`**（独立订阅工具）

### 3.2 认证逻辑

代码中的 Redis 认证流程（`main.cpp` 第 1043-1065 行）：

```cpp
if (!password_.empty()) {
    if (!username_.empty()) {
        // Redis 6.0+ ACL 认证: AUTH username password
        redisCommand(ctx_, "AUTH %s %s", username_.c_str(), password_.c_str());
    }
    else {
        // 传统密码认证: AUTH password
        redisCommand(ctx_, "AUTH %s", password_.c_str());
    }
}
```

**注意**：
- 如果使用 **Redis 6.0 以下版本**，只需填 `password`，`username` 留空
- 如果使用 **Redis 6.0+ ACL**，需同时填 `username` 和 `password`
- 如果 Redis **无密码**，`username` 和 `password` 都留空

### 3.3 默认继承行为

如果 `zone_config.json` 中**没有 `odom` 配置段**，代码会自动继承 `redis` 段的配置（`main.cpp` 第 895-901 行）：

```cpp
if (!j.contains("odom")) {
    cfg.odom_redis_host = cfg.redis_host;
    cfg.odom_redis_port = cfg.redis_port;
    cfg.odom_redis_username = cfg.redis_username;
    cfg.odom_redis_password = cfg.redis_password;
    cfg.odom_redis_db = cfg.redis_db;
}
```

**如果 odom 和发布者使用同一个 Redis 服务器，可以省略 `odom` 配置段。**

---

## 四、快速修改清单

当需要适配 Redis 环境时，按以下清单修改：

### 步骤 1：确认 Redis 信息

向获取以下信息：
- [ ] Redis 服务器 IP/域名：`_______________`
- [ ] Redis 端口：`_______________`
- [ ] Redis 用户名（如有）：`_______________`
- [ ] Redis 密码：`_______________`
- [ ] Redis 数据库编号：`_______________`
- [ ] 聚类数据发布频道名：`_______________`
- [ ] 里程计订阅频道名：`_______________`

### 步骤 2：修改配置文件

| 文件 | 修改位置 | 修改内容 |
|------|----------|----------|
| `zone_config_1.json` | `"redis"` 段 | host, port, username, password, db, channel |
| `zone_config_1.json` | `"odom"` 段 | redis_host, redis_port, redis_username, redis_password, redis_db, redis_channel |
| `zone_config_2.json` | `"redis"` 段 | host, port, username, password, db, channel |
| `zone_config_2.json` | `"odom"` 段 | redis_host, redis_port, redis_username, redis_password, redis_db, redis_channel |

### 步骤 3：验证连接

运行程序后检查控制台输出：

```
[REDIS] Connected to 127.0.0.1:6379, db=0, channel=mid360:rear:clusters
[ODOM] Subscribed channel: robot:odom:2d @ 127.0.0.1:6379 db=0
```

- 看到 `[REDIS] Connected` 表示发布者连接成功
- 看到 `[ODOM] Subscribed` 表示订阅者连接成功
- 如果出现 `[REDIS] AUTH failed` 或 `[REDIS] connect error`，检查用户名/密码/IP/端口

---

## 五、独立订阅工具

项目提供了一个独立的 Redis 订阅工具用于调试：

**源码**：`livox_pcl_demo/redis_subscriber/main.cpp`

**使用方式**：
```bash
redis_subscriber.exe [host] [port] [channel_pattern] [username] [password]
```

**示例**：
```bash
# 本地无密码
redis_subscriber.exe 127.0.0.1 6379 "mid360:*"

# 远程有密码
redis_subscriber.exe 192.168.1.100 6379 "mid360:*" myuser mypassword
```

---

## 八、Redis 数据字段结构（发布与接收）

> 本节说明：如何修改发送/接收的字段、增减字段、验证字段结构。

---

### 8.1 当前发送的字段结构（聚类数据发布）

**代码位置**：`livox_pcl_demo/main.cpp` 第 955-994 行，`BuildOutputJson` 函数

**当前发布的完整 JSON 格式**：

```json
{
  "timestamp_ms": 1234567890,
  "frame_id": "world",
  "roi_frame": {
    "requested": "world",
    "resolved": "world"
  },
  "trigger": {
    "zone": "danger",
    "display_name": "danger",
    "trigger_code": "EMERGENCY_STOP",
    "coding": 1
  },
  "cluster_count": 2,
  "nearest_obstacle_distance_m": 0.85,
  "odom": {
    "available": true,
    "x": 1.2,
    "y": 0.5,
    "yaw": 0.78,
    "age_ms": 15.3
  },
  "clusters": [
    {
      "id": 1,
      "zone": "danger",
      "zone_display": "danger",
      "point_count": 42,
      "center_lidar": { "x": 0.5, "y": 0.1, "z": 0.3 },
      "center_robot": { "x": 0.5, "y": 0.1, "z": 0.3 },
      "center_world": { "x": 1.7, "y": 0.6, "z": 0.3 },
      "distance_center_m": 0.59,
      "distance_nearest_m": 0.45
    },
    {
      "id": 2,
      "zone": "warning",
      "zone_display": "warning",
      "point_count": 18,
      "center_lidar": { "x": 1.2, "y": -0.3, "z": 0.2 },
      "center_robot": { "x": 1.2, "y": -0.3, "z": 0.2 },
      "center_world": { "x": 2.4, "y": 0.2, "z": 0.2 },
      "distance_center_m": 1.24,
      "distance_nearest_m": 1.10
    }
  ]
}
```

**字段对照表（发布端）**：

| 顶级字段 | 类型 | 说明 | 对应结构体 | 代码行 |
|----------|------|------|-----------|--------|
| `timestamp_ms` | `uint64` | 时间戳（毫秒） | `DetectionOutput::timestamp_ms` | 957 |
| `frame_id` | `string` | 坐标系标识 | `DetectionOutput::frame_id` | 958 |
| `roi_frame` | `object` | ROI 坐标系信息 | `DetectionOutput::roi_frame_requested/resolved` | 959-962 |
| `trigger` | `object` | 触发区域信息 | `DetectionOutput::trigger_*` | 963-968 |
| `cluster_count` | `int` | 聚类数量 | `DetectionOutput::cluster_count` | 969 |
| `nearest_obstacle_distance_m` | `float` | 最近障碍距离 | `DetectionOutput::nearest_obstacle_distance_m` | 970 |
| `odom` | `object` | 里程计信息 | `DetectionOutput::odom_*` | 971-977 |
| `clusters` | `array` | 聚类数组 | `DetectionOutput::clusters` | 979-992 |

**clusters 数组中每个对象的字段**：

| 字段 | 类型 | 说明 | 对应结构体 | 代码行 |
|------|------|------|-----------|--------|
| `id` | `int` | 聚类 ID | `ClusterResult::id` | 982 |
| `zone` | `string` | 区域名称 | `ClusterResult::zone` | 983 |
| `zone_display` | `string` | 区域显示名称 | `ClusterResult::zone_display` | 984 |
| `point_count` | `int` | 点云数量 | `ClusterResult::point_count` | 985 |
| `center_lidar` | `{x,y,z}` | 聚类中心（雷达系） | `ClusterResult::center_lidar` | 986 |
| `center_robot` | `{x,y,z}` | 聚类中心（车体系） | `ClusterResult::center_robot` | 987 |
| `center_world` | `{x,y,z}` | 聚类中心（世界系） | `ClusterResult::center_world` | 988 |
| `distance_center_m` | `float` | 到中心距离 | `ClusterResult::distance_center_m` | 989 |
| `distance_nearest_m` | `float` | 到最近点距离 | `ClusterResult::distance_nearest_m` | 990 |

---

### 8.2 当前接收的字段结构（里程计订阅）

**代码位置**：`livox_pcl_demo/main.cpp` 第 1253-1286 行，`ParseOdomJson` 函数

**期望接收的 odom JSON 格式**：

```json
{
  "timestamp_ns": 1234567890123456,
  "x": 1.2,
  "y": 0.5,
  "yaw": 0.78
}
```

**或者用四元数表示朝向**：

```json
{
  "timestamp_ns": 1234567890123456,
  "x": 1.2,
  "y": 0.5,
  "qz": 0.382,
  "qw": 0.924
}
```

**接收字段解析规则**（`ParseOdomJson`）：

| 字段 | 类型 | 必需？ | 默认值 | 说明 | 代码行 |
|------|------|--------|--------|------|--------|
| `timestamp_ns` | `uint64` | 否 | 当前时间 | 时间戳（纳秒） | 1263 |
| `x` | `double` | 否 | `0.0` | 里程计 x 位置 | 1264 |
| `y` | `double` | 否 | `0.0` | 里程计 y 位置 | 1265 |
| `yaw` | `double` | 二选一 | `0.0` | 偏航角（弧度），优先使用 | 1267-1268 |
| `qz` + `qw` | `double` | 二选一 | 计算 yaw | 四元数 z/w 分量，替代 yaw | 1270-1273 |

**解析优先级**：
1. 如果有 `yaw` → 直接使用
2. 否则如果有 `qz` 和 `qw` → `yaw = 2 * atan2(qz, qw)`
3. 否则 → `yaw = 0.0`

---

### 8.3 如何增加发送字段

**步骤**：

1. **在结构体中添加成员**

   打开 `livox_pcl_demo/main.cpp`，在对应结构体中添加字段：

   ```cpp
   // 例如：给 ClusterResult 增加一个 velocity 字段
   struct ClusterResult {
       // ... 原有字段 ...
       float velocity_ms = 0.f;  // ← 新增
   };
   ```

2. **在分析函数中计算该值**

   找到 `AnalyzeCloud` 函数（第 1663 行起），在聚类处理逻辑中赋值：

   ```cpp
   cr.velocity_ms = /* 你的计算逻辑 */;
   ```

3. **在 BuildOutputJson 中序列化**

   找到 `BuildOutputJson` 函数（第 955 行），在 clusters 循环中添加：

   ```cpp
   j["clusters"].push_back({
       {"id", c.id},
       // ... 原有字段 ...
       {"velocity_ms", c.velocity_ms}  // ← 新增
   });
   ```

4. **重新编译**

   VS2022 中重新生成解决方案即可。

**示例：增加一个全局字段 `robot_speed`**

```cpp
// 步骤1：在 DetectionOutput 中加字段
struct DetectionOutput {
    // ... 原有 ...
    float robot_speed_ms = 0.f;  // ← 新增
};

// 步骤2：在 main 循环中赋值（~1980 行附近）
out.robot_speed_ms = /* 从 odom 或其他来源计算 */;

// 步骤3：在 BuildOutputJson 中加输出
json BuildOutputJson(const DetectionOutput& out) {
    json j;
    // ... 原有字段 ...
    j["robot_speed_ms"] = out.robot_speed_ms;  // ← 新增
    return j;
}
```

---

### 8.4 如何删除发送字段

**步骤**：

1. **在 BuildOutputJson 中删除对应行**

   例如删除 `odom` 字段，删除第 971-977 行：

   ```cpp
   // 删除这段：
   j["odom"] = {
       {"available", out.odom_available},
       {"x", out.odom_x},
       {"y", out.odom_y},
       {"yaw", out.odom_yaw},
       {"age_ms", out.odom_age_ms}
   };
   ```

2. **（可选）在结构体中保留或删除字段**

   如果不再需要该数据，可以一并删除 `DetectionOutput` 中的对应成员。如果其他逻辑还在用，只删 JSON 序列化即可。

3. **重新编译**

---

### 8.5 如何修改发送字段名/类型

**示例：把 `coding` 改名为 `risk_level`**

```cpp
// 修改前（第 967 行）：
j["trigger"] = {
    {"zone", out.trigger_zone},
    {"display_name", out.trigger_display},
    {"trigger_code", out.trigger_code},
    {"coding", out.trigger_priority}  // ← 旧字段名
};

// 修改后：
j["trigger"] = {
    {"zone", out.trigger_zone},
    {"display_name", out.trigger_display},
    {"trigger_code", out.trigger_code},
    {"risk_level", out.trigger_priority}  // ← 新字段名
};
```

**示例：把 `cluster_count` 从 int 改为 string**

```cpp
// 修改前（第 969 行）：
j["cluster_count"] = out.cluster_count;

// 修改后：
j["cluster_count"] = std::to_string(out.cluster_count);
```

---

### 8.6 如何修改接收字段（里程计订阅）

**代码位置**：`livox_pcl_demo/main.cpp` 第 1253-1286 行 `ParseOdomJson` 函数

#### 8.6.1 增加接收字段

1. **在 Odom2D 结构体中添加成员**

   ```cpp
   struct Odom2D {
       uint64_t timestamp_ns = 0;
       double x = 0.0;
       double y = 0.0;
       double yaw = 0.0;
       double vx = 0.0;      // ← 新增：x 方向速度
       double vy = 0.0;      // ← 新增：y 方向速度
       bool valid = false;
   };
   ```

2. **在 ParseOdomJson 中解析**

   ```cpp
   static bool ParseOdomJson(const std::string& s, Odom2D& odom) {
       json j;
       try { j = json::parse(s); }
       catch (...) { return false; }

       try {
           odom.timestamp_ns = j.value("timestamp_ns", NowSteadyNs());
           odom.x = j.value("x", 0.0);
           odom.y = j.value("y", 0.0);
           // ... 原有 yaw 解析 ...
           odom.vx = j.value("vx", 0.0);  // ← 新增
           odom.vy = j.value("vy", 0.0);  // ← 新增
           odom.valid = true;
           return true;
       }
       catch (...) { return false; }
   }
   ```

3. **在使用的地方读取**

   搜索 `g_latest_odom` 或 `odom_snapshot` 的使用位置，读取新增字段。

#### 8.6.2 增加必填字段校验

当前 `ParseOdomJson` 所有字段都有默认值，是**宽容解析**。如果要改为**严格校验**：

```cpp
static bool ParseOdomJson(const std::string& s, Odom2D& odom) {
    json j;
    try { j = json::parse(s); }
    catch (...) { return false; }

    try {
        // 严格模式：必填字段
        if (!j.contains("x") || !j.contains("y")) {
            std::cerr << "[ODOM] Missing required fields: x, y\n";
            return false;
        }

        odom.timestamp_ns = j.value("timestamp_ns", NowSteadyNs());
        odom.x = j["x"].get<double>();  // 用 [] + get 强制取值
        odom.y = j["y"].get<double>();
        // ...
        odom.valid = true;
        return true;
    }
    catch (const std::exception& e) {
        std::cerr << "[ODOM] Parse failed: " << e.what() << "\n";
        return false;
    }
}
```

---

### 8.7 如何验证接收的字段结构

#### 方法一：使用 redis_subscriber 工具直接查看

```bash
# 订阅聚类数据频道，查看实际收到的 JSON
redis_subscriber.exe 127.0.0.1 6379 "mid360:*"
```

工具会在控制台格式化输出所有收到的字段，适合快速验证。

#### 方法二：在代码中打印原始 JSON

在 `ParseOdomJson` 函数开头加日志：

```cpp
static bool ParseOdomJson(const std::string& s, Odom2D& odom) {
    // 打印原始 JSON（调试用）
    std::cout << "[ODOM DEBUG] Raw JSON: " << s << std::endl;

    json j;
    try { j = json::parse(s); }
    catch (...) {
        std::cerr << "[ODOM] JSON parse failed\n";
        return false;
    }

    // 打印解析后的字段
    std::cout << "[ODOM DEBUG] Parsed: x=" << j.value("x", -999.0)
              << " y=" << j.value("y", -999.0)
              << " yaw=" << (j.contains("yaw") ? std::to_string(j["yaw"].get<double>()) : "N/A")
              << std::endl;

    // ... 原有解析逻辑 ...
}
```

#### 方法三：使用 redis-cli 手动发送测试数据

```bash
# 打开 redis-cli，手动发送测试数据，验证程序是否能正确接收
redis-cli -h 127.0.0.1 -p 6379

# 发送标准格式
PUBLISH robot:odom:2d '{"timestamp_ns":123456,"x":1.5,"y":0.8,"yaw":0.5}'

# 发送四元数格式
PUBLISH robot:odom:2d '{"timestamp_ns":123456,"x":1.5,"y":0.8,"qz":0.2,"qw":0.98}'

# 发送缺少字段的格式（测试容错）
PUBLISH robot:odom:2d '{"x":1.5,"y":0.8}'
```

#### 方法四：添加字段白名单校验

在 `ParseOdomJson` 中增加白名单检查，确保只接收预期字段：

```cpp
static bool ParseOdomJson(const std::string& s, Odom2D& odom) {
    json j;
    try { j = json::parse(s); }
    catch (...) { return false; }

    // 字段白名单
    static const std::set<std::string> allowed_keys = {
        "timestamp_ns", "x", "y", "yaw", "qz", "qw"
    };

    for (auto it = j.begin(); it != j.end(); ++it) {
        if (allowed_keys.find(it.key()) == allowed_keys.end()) {
            std::cerr << "[ODOM WARN] Unexpected field: " << it.key() << "\n";
            // 可选：拒绝包含未知字段的数据
            // return false;
        }
    }

    // ... 原有解析逻辑 ...
}
```

---

### 8.8 字段修改速查表

| 操作 | 修改位置 | 涉及函数/结构 | 需要重新编译？ |
|------|----------|--------------|---------------|
| 增加发送字段 | `main.cpp` | `DetectionOutput`/`ClusterResult` + `BuildOutputJson` | ✅ |
| 删除发送字段 | `main.cpp` | `BuildOutputJson` | ✅ |
| 修改发送字段名 | `main.cpp` | `BuildOutputJson` 中的键名 | ✅ |
| 修改发送字段类型 | `main.cpp` | 结构体成员类型 + `BuildOutputJson` | ✅ |
| 增加接收字段 | `main.cpp` | `Odom2D` + `ParseOdomJson` | ✅ |
| 修改接收字段名 | `main.cpp` | `ParseOdomJson` 中的 `j.contains/j.value` | ✅ |
| 严格校验接收字段 | `main.cpp` | `ParseOdomJson` 添加 `j.contains` 检查 | ✅ |
| 验证接收字段结构 | 代码日志 / `redis_subscriber` / `redis-cli` | - | ❌（仅调试） |

---

## 九、常见问题

### Q6:  Redis 没有密码，怎么配置？
```json
"redis": {
  "username": "",
  "password": ""
}
```
两个字段都留空即可。

### Q7: 使用 Redis 5.x，不支持 username 怎么办？
```json
"redis": {
  "username": "",
  "password": "your_password_here"
}
```
`username` 留空，只填 `password`。

### Q8: 如何禁用 Redis 功能？
```json
"redis": {
  "enable": false
}
```
将 `enable` 设为 `false` 即可完全跳过 Redis 连接。

### Q9: 前雷达和后雷达可以用不同的 Redis 服务器吗？
可以。`zone_config_1.json` 和 `zone_config_2.json` 是独立的配置文件，可以分别配置不同的 Redis 地址。

### Q10: 聚类发布和里程计订阅可以用不同的 Redis 服务器吗？
可以。`redis` 段和 `odom` 段是独立的配置，可以指向不同的 Redis 实例。

### Q11: 改了字段后客户端收不到数据怎么办？

按以下顺序排查：
1. 用 `redis_subscriber.exe` 确认程序确实在发布数据
2. 用 `redis-cli MONITOR` 查看 Redis 收到的 PUBLISH 命令
3. 检查 `channel` 名称是否和订阅的一致
4. 检查 JSON 格式是否合法（用 `json.dumps()` 或在线校验工具）
5. 确认 `redis_enable` 为 `true`

### Q12: 发送的 odom 数据格式和我们预期的不一样怎么办？

修改 `ParseOdomJson` 函数适配格式。例如用 `"position_x"` 而不是 `"x"`：

```cpp
// 适配字段名
odom.x = j.value("position_x", j.value("x", 0.0));
odom.y = j.value("position_y", j.value("y", 0.0));
odom.yaw = j.value("heading", j.value("yaw", 0.0));
```

### Q13: 如何只发布部分聚类字段给（减少数据量）？

在 `BuildOutputJson` 中删除不需要的字段即可。例如只发布 id、zone 和 center_robot：

```cpp
j["clusters"].push_back({
    {"id", c.id},
    {"zone", c.zone},
    {"center_robot", {{"x", c.center_robot.x}, {"y", c.center_robot.y}, {"z", c.center_robot.z}}}
});
```

---

## 十、配置文件完整示例

```json
{
  "redis": {
    "enable": true,
    "host": "192.168.10.50",
    "port": 6380,
    "username": "livox_user",
    "password": "SecureP@ss123",
    "db": 2,
    "channel": "livox:mid360:rear:clusters",
    "publish_only_when_has_clusters": true,
    "connect_timeout_ms": 2000,
    "reconnect_interval_ms": 3000
  },
  "odom": {
    "enable": true,
    "redis_host": "192.168.10.50",
    "redis_port": 6380,
    "redis_username": "odom_user",
    "redis_password": "OdomP@ss456",
    "redis_db": 3,
    "redis_channel": "robot:odom:2d:rear",
    "reconnect_interval_ms": 2000,
    "require_for_fusion": false,
    "buffer_ms": 5000
  }
}
```
