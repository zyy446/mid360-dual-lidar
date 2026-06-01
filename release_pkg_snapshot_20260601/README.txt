MID360 Release Package - Deployment Guide
============================================================

1. First-time setup
--------------------
Install Visual C++ Redistributable x64 ONCE on the target PC:
  - Double-click vc_redist.x64.exe in this directory (admin rights required).

2. Configure Redis connection
-----------------------------
Edit zone_config_1.json and zone_config_2.json:
  "redis": {
    "host":     "127.0.0.1",   // change to your Redis host
    "port":     6379,
    "username": "",
    "password": "",
    "channel":  "mid360:rear:clusters"  or  "mid360:front:clusters"
  }

3. Launch
---------
Double-click run.bat. Two cmd windows will open:
  - MID360-1 (rear)
  - MID360-2 (front)
Redis server is auto-started by the main process from Redis\redis-server.exe.

4. Troubleshooting
------------------
- "MSVCP140.dll missing" or "VCRUNTIME140.dll missing":
    install vc_redist.x64.exe (step 1).
- "Cannot connect to LiDAR":
    check IP fields in mid360_config1.json / mid360_config2.json.
- "Redis connect timeout":
    check zone_config_*.json redis.host/port; check firewall.
- "Window flashes and closes":
    open cmd, cd to this dir, run livox_pcl_demo.exe directly to see the error.

5. Channel mapping
------------------
MID360-1 -> publishes to channel from zone_config_1.json (default mid360:rear:clusters)
MID360-2 -> publishes to channel from zone_config_2.json (default mid360:front:clusters)
