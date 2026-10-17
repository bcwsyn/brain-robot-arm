# checkpoint50：固定图戳配对等待与可定位拒绝原因

用户批准范围：仅处理“同帧几何中心不可用”，先离线验证，不再实机。基线549f864。修改和部署完成，**代码侧89项方法测试通过，不代表实体抓取或49真实根因已验收**。

## 行为

- 固定本次检查所选RGB图戳，等待该戳RGB-D与中心缓存；后到新框不会改变本次图戳，也不会借用邻帧中心。只在原中心AUTO1、未冻结/非裁切且允许有限补偿路径生效。
- 等待释放缓存锁，10ms轮询，持续检查取消和原真实反馈；仍受原图戳/接收年龄及总等待0.60秒限制，等待后重算年龄，绝不重打时间戳或延长阈值。
- 配齐不等于接受：原参考配置、源点一致性1e-6m、边长与精确TF仍检查；不合格RGB-D保留原质量下降/模型预测处理，不强行合格。冻结末段、裁切恢复及非中心路线保持。
- 新日志区分CENTER_DECODE_INVALID、输入源年龄、RGBD_CACHE_MISSING/CENTER_CACHE_MISSING、PAIR_FRESHNESS_EXPIRED/ACTUAL_FEEDBACK_UNAVAILABLE/CANCELLED，以及中心检查的参考/帧/源年龄/接收年龄/边长/源点/精确TF分支，含选中图戳及TF异常原文。

49故障附近14条中心（含规划帧1792244558803298018）离线解码通过，规划帧与对应RGB-D的17个源字段完全一致；故障前出现1792244559005067811新框，但旁路缺项不证明执行器内部回调状态。49没有记录实际内部选中戳及拒绝分支；**本轮不能倒推断言49根因已确证为中心晚到**。

## 验证及部署

| 检查 | 结果 |
| --- | --- |
| Release配置 | rc0，38.962744s，-O3 -DNDEBUG |
| 实际方法测试＋执行器定向构建 | rc0，273.620878s |
| 新增11项PairWait方法测试 | rc0，11/11，1.162072s |
| 全部实际方法回归 | rc0，89/89，4.933664s；含原78，不重复计算子集 |
| 关键原方法逐字对照 | 13项相同 |
| 运行发布 | 旧SHA守卫、无目标ELF进程后备份/发布；五目标SHA一致 |
| 原21运行清单对照 | 仅执行器源码/测试CPP/执行器ELF三项变化，其余18保持 |
| 原入口/用户脏测试 | SHA保持，未覆盖用户改动 |
| 实机 | 未启动，无CAN/相机/SDK/driver或运动命令 |

新增用例覆盖两种消息晚到顺序、等待时新框到达仍固定原图戳、缺中心/邻帧拒绝、只用剩余图像年龄、反馈过期、取消、源点不符、中心接收过期、精确TF缺失及参考配置非法。测试调用实际ObserveLockedTarget/CenterForSurfaceLocked，内存反馈/TF/图像，real_grasp_enabled=false/auto_execute=false、隔离域78；不执行真实轨迹或夹爪调用。日志中的故意拒绝ERROR不是测试失败，以XML为准。

只修改执行器和对应测试两个代码路径，配置/入口/TF/QoS/力矩不变。GentleCloseGripper、CommandRealGripper、ExecuteArmTrajectory、RealTrajectoryWithinLimits、两种笛卡尔规划、FinishGraspAndLift、FreshFaceInsideJaws、CommitTerminalDepthLock、TargetDirectedPointGraspAndLift、CenterReferenceReady、ApproachAnchor、FrozenCenterInsideJaws逐字一致。

新ELF SHA：`6dd5afc4a2a53051ffcd448f95f8e2690abd86b044b4f74562a0ae129551ecad`。安装链接仍指向`/home/johnwick/piper_ws/build/brain_robot_pick_place/grasp_lift_executor`，原一键脚本不变。回退只恢复私有before中的旧执行器源码/测试/ELF及对应规范两文件，不全树reset。最初两个构建命令分别过早于configure完成(rc1)、target名拼错(rc2)，已更正，原失败日志保留；旧range-loop复制warning不扩修。

原件目录：`/home/johnwick/brain_robot_logs/same_frame_pair_fix_20261017.C8NRx2/`。此处保留构建日志、测试XML、发布核对及验证元数据；大日志/ELF不入Git。仅本地提交，未push。下一实机仍需明确授权及当时新鲜反馈，禁止凭本轮离线通过直接运动。
