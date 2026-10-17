# 用户新请求：粗定位对齐后重采，再靠近夹取

## 最新完整核对更正：下方新采集模式提案已撤回、未实施

进一步读取原执行器发现，`TargetDirectedPointGraspAndLift`约3030已先调用`DepthApproachAndFreezeTerminal`约2953：沿实测射线微步粗靠近、真实反馈停稳、新鲜同物体RGB-D、保留3可靠同帧模型；质量下降或到预抓取几何时，`FreezeReliableDepthModel`→`CommitTerminalDepthLock`冻结可靠数据，再按已有同步转向/RGB末段继续。活动binary61c8e5d确有`COARSE_DEPTH_STEP`、`COARSE_RGBD_QUALITY_HANDOFF`、`DEPTH_QUALITY_DECLINED`。用户建议的粗细策略已经有，不需要另加模式。下方仅查GRASP_READY而提出独立采集模式的初步方案保留作历史，**不能照它实施**。

真正未衔接的是普通视觉路径与已实测温和夹爪：执行器约3493只有P4调用`GentleCloseGripper`，普通直接`CommandRealGripper(false)`闭到0；约357只有P4订阅真实夹爪状态，脚本普通gentle_driver=false，launch普通effort1.0/反馈聚合话题。温和policy需要实际帧`/piper/gripper_feedback`、状态与.5Nm，不能仅替换一个函数遗漏接口。

**更正后的待用户批准范围**：原启动脚本+原launch+原执行器三处局部接线及定向测试，让普通视觉试跑显式复用既有gentle驱动握手/真实反馈与状态/.5Nm/温和闭爪，温和分支不走旧闭到0等待。原P4、粗细靠近、相机TF/TCP、目标/限位/碰撞不改，不新写算法或入口。批准后先定向验证再沿原一键试跑；当前无代码修改/部署/新SDK、ROS或实机动作。标定/夹持参考仍未验收，不承诺重采自动消除偏差。

---

## 以下为初步提案历史（4652453），后续已撤回

本轮是现有代码/配置检查与待批准的最小实现方案，**没有代码修改、部署、SDK/ROS/相机启动或机械臂运动**。18生产源/活动/二进制SHA仍与[checkpoint13](../checkpoint13_lift100_correct_observe/actual_production_SHA_after.json)相同；60个历史粗中心候选不等于60个合格标定帧，也不是此刻新鲜任务目标。

## 两套判定不能混用

用户明确要求根据粗数据先对齐，停稳后采更详细数据再靠近/夹取。原P0的800面点、20好帧和桌面环质检用于标定采集；不应自动阻止原视觉对齐，但不合格数据仍不能写成已通过六组标定。实际运行继续沿原目标真实性/反馈/限位/碰撞条件，不改生产TF/TCP或捏造夹持参考点。

## 原入口当前的缺口

- `brain_robot_arm/scripts/start_brain_robot_cube_real.sh`默认AUTO_START=1，原观测/搜索之后等待整抓，没有“对齐后重采”阶段。
- `grasp_lift_executor.cpp`约523只在构造取`auto_execute`，约849收到GRASP_READY且true便启动worker；未发现动态参数回调。因此启动后`ros2 param set ... auto_execute false`不能当可靠阶段控制。
- `STOP_AFTER_TARGET_ACQUIRED`是在ALIGN前停止，不是对齐后；P4只规划/只夹爪不是此需求。不能用这些现存分支混报成功。
- 原脚本约973普通分支`p4_gentle_driver=false`，只有P4启用既有gentle握手；原launch适配器effort也区分.5/1.0。不能为赶进度直接回到未分阶段的普通自动闭爪。

## 待用户同意的改法

仅原启动脚本及原`cube_visual_search.launch.py`增加默认关闭的对齐采集模式（拟`BRAIN_ROBOT_ALIGN_CAPTURE_ONLY=1`），并补定向测试：

1. 模式在构造时抑制执行器自动接抓，复用既有温和驱动握手，不闭爪。
2. 自动沿原visual controller→MoveIt→adapter到GRASP_READY，不等用户按1，不混用ALIGN前停止。
3. 停稳，原停止调用/保持使能全开；原采集器读取当前RGB-D/逐帧真实关节/时间戳，复用已经活动的相机，不重复开相机或改目标阈值。
4. 默认完整流程保持不变，不改C++靠近、反馈/限位/碰撞、生产TF/TCP。详细信息到手后核对同一目标/实际夹持参考，再沿原完整规划和温和夹爪进入靠近、闭合和实际抬升验证；不是承诺重采自动解决安装/TCP偏差。

当前只等待上述**局部代码改法**的同意，不要求用户重启、重连或重摆，未实现/运行新模式。训练合格仍2/5、独立07 1/1，new04 B完整/A待合格，05/06未补，自主完整抓取0。原默认观察位不变，J4正界永久1.20保留。用户同意后先针对性离线测试，再实测第一阶段，所有状态分账记录。
