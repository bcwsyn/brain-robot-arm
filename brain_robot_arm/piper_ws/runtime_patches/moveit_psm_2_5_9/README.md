# MoveIt 2.5.9 首帧场景锁补丁

`first_snapshot_lock.patch` 来自已验收运行工作区，仅对首次场景发布取得与后续发布循环一致的场景锁。
本次同步没有重新编译、安装系统包或操作设备。

局部运行库保存在本目录 `lib/`（本机已同步，Git 忽略）。原入口对以下 SHA-256 做硬核验：

- 局部 `libmoveit_planning_scene_monitor.so.2.5.9`：`7bcaa6a044fa6a366ffad3c2f463df81ca990418cc12db26343183b185cd32a2`
- 系统 `/opt/ros/humble/lib/libmoveit_planning_scene_monitor.so.2.5.9`：`844e7539c1fea6f2fd6ab6281f464bfedde7d739035b6efd9465712cb535532d`

从新机器复现时，需要取得相同版本的 MoveIt 源码、应用补丁并单独构建；不能覆盖系统库或静默跳过原入口校验。
不同构建环境的二进制哈希未必一致，需要独立核验后再明确更新版本绑定，而非为了启动直接改成任意哈希。
