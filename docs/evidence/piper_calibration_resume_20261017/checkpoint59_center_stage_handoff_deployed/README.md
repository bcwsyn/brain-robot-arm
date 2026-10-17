# checkpoint59：获准部署阶段交接修复，不启动设备或实机

2026-10-18 01:05:36.554570–01:05:38.534714+08，基线 `6b72592`（代码 `a340371`）。用户对“仅备份/替换运行executor源码和程序、核安装指向；不启动设备、不运动、不操作夹爪”回复“确认”，部署授权缺口解除，不等于新实体试验许可。

## 已执行

复用58已验证产物和103项/0失败/0错误，不重复编译或回归。私有原件 `/home/johnwick/brain_robot_logs/center_handoff_deploy_20261018.7YhqDs/` 保存实际 `deploy.py`、`deployment.json` 与 `before_runtime/` 两份原文件备份。

1. 核规范/隔离源码SHA一致，新ELF与58Release报告一致；核旧运行源码/ELF、原入口/检测器/控制器/用户脏测试SHA均为已知基线。
2. 复用原入口的实际加载顺序：Humble→piper_ros→piper_ws→ros2_ws，`ament_index_python.get_package_prefix`确认 `brain_robot_pick_place` 仍解析到 `/home/johnwick/piper_ws/install/brain_robot_pick_place`。仅加载环境、读资源索引，不初始化ROS节点/设备。
3. 替换前两次查相关运行进程，匹配项为空。243个其他UID进程仅核comm；本用户5个系统进程exe不可读，按comm/参数token核对，限制保留，不当机械反馈或全系统命令行完备证明。不停止或杀进程。
4. 备份旧运行源码和ELF并校验原SHA，再逐文件用同目录临时文件+原子rename替换**仅以下两路径**，没有同步运行测试、CMake、配置、TF或其他二进制。

| 路径 | 旧SHA前缀 | 新SHA |
| --- | --- | --- |
| `/home/johnwick/piper_ws/src/brain_robot_pick_place/src/grasp_lift_executor.cpp` | `c52ff740…` | `5e0a0de45ed15598e37d0bfcc050ef56f6307d043813dedf9c4e034e71804212` |
| `/home/johnwick/piper_ws/build/brain_robot_pick_place/grasp_lift_executor` | `87ddb3d7…` | `e15a3d3627dc3335fa641c1d807ab264d832edd74ca6fd62ea5dc37fc23686da` |

5. 原安装路径 `/home/johnwick/piper_ws/install/brain_robot_pick_place/lib/brain_robot_pick_place/grasp_lift_executor` 仍为指向该build产物的原符号链接；经安装路径读到新ELF同SHA，替换前后ldd均rc0/无缺失。脚本执行rc0，报告success=true/phase=verified。

## 保持不变与验证边界

原入口 `9f56f39a…`、controller `320985da…`、detector `e0901c3c…`、用户脏测试 `cf1b8767…` 均保持。新版本继续原中点135.8mm、同C/c_G、精确图戳/真实反馈、原TF/限位/碰撞/力矩/最终三维两指/缓闭/接触门。

没有SDK/驱动/相机/ROS节点或原入口启动，没有CAN接口恢复、运动、夹爪、使能/失能、Reset或真实抓取。本轮只证明**部署内容及入口指向正确**，不证明新鲜反馈、场景、物理夹持或完整周期成功。58报告里的runtime_modified=false/deployed=false是当时的历史状态；当前部署状态以59 deployment.json为准，不再运行58“旧运行版保持”检查来误判部署失败。

恢复旧版的原文件位于私有 `before_runtime/grasp_lift_executor.cpp` 与 `before_runtime/grasp_lift_executor`，原SHA见58/本轮脚本。回退也须先确认当前匹配与无相关运行控制进程，不能盲覆盖或在运行中执行；本轮未回退。

下一仅在获得新的实体试验批准后，按原入口、当时真实反馈和原安全门验证一次“粗小段→冻结可靠中心→RGB细靠近→允许夹持即原缓闭→接触确认才抬升”。不重编译/重复部署、不展开CAN/量尺支线。56许可已用，历史末状态不是实时反馈/安全回位；没有新许可不实机，不Disable/Reset。完整目标仍未验收。

三技能使本轮限定原入口路径、精确两文件备份/部署和有界验证，未重做103项或基础设备巡检。仅本地提交，origin/main积压历史全量敏感/大文件审查未完成，不push。下一名代理第一条命令：`sha256sum /home/johnwick/piper_ws/install/brain_robot_pick_place/lib/brain_robot_pick_place/grasp_lift_executor`，应为新e15a3d36…，不要再次部署旧版。
