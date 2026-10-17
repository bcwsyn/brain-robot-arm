# checkpoint62：实际通过模型冻结交接，57/64末段因RGB形状拒绝停止；收尾J5失能状态变化

用户对原AUTO1单次实机方案明确“确认进行”。基线 `bb37203`。已部署executor e15a3d36…/原入口9f56f39a…保持，无生产改动、重编译、重复部署或扩大阈值。本轮实际只按一次1，无r/2/0、无重试。

## 已执行与主线进展

私有完整原件 `/home/johnwick/brain_robot_logs/auto1_handoff_real_20261018.SYbmpE/`。两秒被动SDK只核实际状态：20/19fresh、高速100Hz/关节200Hz、六true、99.6mm，q=[−.361509456,1.149489824,−.827386364,.156385460,.439536468,−.175050540]rad。原采集器rc2摘要保留，未把标定3秒30样本静止判据额外用作启动门。原六轴范围/准备倍率.01/抓取.05/速度上限.189rad/s/加速度1rad/s²/0.5N·m不变，完整清单见authorization_and_safety.json及运行前输出。

实际入口 `AUTO_START=0/P4=0`，原视觉/驱动/MoveIt/adapter先就绪；看到本轮RGB紫色方块/深度/调试图后只发一次1。原根清理61%→61%，PNG删除0、journal释放0B；继承已经处理的历史echo19，当前仍19，原入口复用can0，**没有重配/重连**。记录器只订阅，上限500秒/256MiB；入口600秒墙钟上限、--foreground避免PTY旧问题。

- `1792258064.3766153`原11点/39.0771766秒观测轨迹已发布，真实反馈到位后原SEARCH/ALIGN/GRASP_READY，随后21段粗靠近。
- `1792258127.598719896`（01:28:47.598720+08）实测质量下降：当前同图RGBD qualified0、50样本、coverage.050260。新版本成功进入 `COARSE_RGBD_QUALITY_HANDOFF ... KEEP_LAST_RELIABLE_WORLD_MODEL`，没有重演56等待新中心导致的中途终止。
- 随即 `TERMINAL_RGBD_TARGET_FROZEN` / `QUALITY_DRIVEN_TERMINAL_MODEL_FROZEN`：保留图戳1792258126307146873的可靠模型，测量时range.343110m、日志base=(.458074351,−.109246590,.023370247)，来源年龄1.292466秒，不刷新成新深度。这里照录日志base字段，不冒称已标定的绝对中心验收。
- 原RGB细靠近继续约89秒，最后 `AUTOMATIC_RGB_STEP=146 waypoint=57/64 correction=.0521 LOCKED_RANGE_ESTIMATE_NOT_NEW_DEPTH`，运动命令90/131、循环146/195，**不是预算耗尽**。原最终捕获检查反复报 `AUTO1_PROJECTED_CAPTURE_REFERENCE_OUTSIDE_NO_CLOSE`，未授权闭爪。
- `1792258216.906479145`（01:30:16.906479+08）首个最终故障 `AUTOMATIC_RGB_FRESH_TARGET_UNAVAILABLE`；记录器状态时间1792258216.9083683。无闭爪/抬升/释放；完整目标未完成。

## 这次视觉停止的证据

现场原RGB仍有方块，raw_color_debug仍画出颜色候选框，qualified_color_bbox在故障前2秒7条仅1非空。执行器 `WaitApproachVisualBox` 需要更新的同帧合格原RGB框，或既有已知目标的裁切例外；这里方块未触及图像边界，空合格框不走裁切例外，.6秒等不到后退出。

原检测器 `publish_raw_color_observation` 的合格框是**独立原RGB形状检查，不依赖深度**。读取了现活动detector源、ShapeCriteria/qualified_color_shape、原cube_detector.yaml及launch，不能据深度调试图黑洞误称其拿深度重新挡住RGB。原阈值旋转矩形长宽比≤1.45、矩形填充≥.58、HSV125..160/S≥35/V≥45/morphology3。

对故障前已存原RGB离线按现有算法复算：1792258214909076901的aspect1.361396/rect.672992通过；1792258215909183281的aspect**1.564338**/rect.677742，1792258217109133983的aspect1.460000/rect.685586，均因长宽比超过1.45而不合格；目标框约[107,138,85,56]且完整在320×240内。这是Python OpenCV数值复算加原合格框为空/原代码分支证据，不当新C++回归或唯一排除所有调度混杂。当前可定位为近距离颜色轮廓形状门不稳定，不是SDK断流/缺新中心/预算耗尽，也不据此自动放宽阈值。

## 停止、独立J5事件与当前权限边界

首故障后没有新启动，代理中断入口PTY，终端rc130；没有将这个主动退出码冒称原自动分支自然退出。停止器实际调用原stop、stop_servo、disarm三服务，均success=true，然后只对本轮ROS_LOG_DIR进程TERM/KILL。其瞬时surviving列表保留；后续特权精确proc核对相关源0/不可读0/残留0，记录器rc0已退出。没有DisableArm、ResetPiper、回零、抬升、重试或重连。原CAN守护日志0B；末can0同ifindex19/1Mbps/.750、ERROR-ACTIVE、接口错误/丢帧0，不能据此宣称停流根治。

**重要：最终只读SDK不是六轴全true。** 01:31:48.368794+08最后快照高速100Hz/关节200Hz、20/19fresh、角度采样波动0、末速度全0；enabled=[true,true,true,true,**false**,true]，q=[.108554012,2.273354412,−.766541692,.731304812,**−1.319219944**,−.646021096]rad、夹爪99.4mm。最后记录ROS J5约−1.2001472，后SDK约−1.319219944，变化−.119072744rad，已低于原任务下界−1.2；两个窗口没有连续完整记录状态转变，不断言何时/谁/为何失能。当前J5不可按旧全true或旧q自动使能/运动。驱动正常KeyboardInterrupt/finally只有destroy/shutdown，相关Disable分支在显式false使能请求；本轮未调用它们，但不以此证明设备内部原因。

已明确通知用户不要靠近/触碰/重新使能；用户从安全距离答复**“静止的”**。保存operator_static_confirmation.json。此观察不等于可靠机械支撑、使能恢复或故障根因。保持控制栈退出，不自动重新使能、复位或再试抓；后续真实动作须先有针对J5新状态/真实起点的安全处理方案，不能直接沿用本轮试抓许可。

## 下一最小范围

主线交接修复已取得实体验证，不回退、不重复查CAN/标定/量尺。可继续离线审阅最后RGB形状变化及锁定身份的一致处理，先复算/定向测试，不直接把1.45放大或跳过三维夹持/原安全门；本轮没有新的修改授权。J5新状态作为必要安全阻断保留，但不擅自做供电/固件恢复或开闭动作。完整抓取/抬升/放置返回仍未验收，不标complete。

summary.json含事件/实际状态/复算；raw_originals.tar.gz无损保留本轮关键记录、原CAN/节点日志与所选原图，manifest逐成员SHA回读；完整图序列继续留私有原目录，未删除。模型135.8mm仍NOT_CALIBRATED/approved=false，用户脏测试cf1b8767…保持。仅本地提交，未push未经全量历史隐私审查的积压提交。
