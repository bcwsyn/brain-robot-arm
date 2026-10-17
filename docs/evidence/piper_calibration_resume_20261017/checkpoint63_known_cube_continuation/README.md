# checkpoint63：已锁定方块不再重复初识别形状门；仅源码/离线，未部署

用户明确“已经靠近后就一定是同一个方块了，不用质疑，不用那么严格”。本轮据此局部修改普通AUTO1冻结后的RGB连续靠近，不再因近距轮廓比例变化而要求重新初识别。基线 `2cb4a4f`；保持62的J5新状态安全边界，没有新硬件/相机/SDK采样或实机动作。私有原件 `/home/johnwick/brain_robot_logs/rgb_locked_identity_audit_20261018.xCm59f/`。

## 旧行为由原C++函数复现

对62保存的5张原RGB，用实际安装OpenCV4.5.4调用**未改动**的qualified_color_shape、Associated、Cropped函数。前三帧形状通过；后两帧aspect1.564338和1.4599998超过原1.45，但原颜色候选仍完整入镜、与前一已存帧按原Associated连续、并非裁切。旧WaitApproachVisualBox要求同帧qualified框或裁切恢复，故已知身份仍被初识别形状门重新否定。该原函数回放明确是保存帧之间的数值证据，不伪造未采集的5Hz raw_box回调或62同刻新深度。

## 最小完整修改：三个规范文件

1. `src/cup_detector_node.cpp`：增加独立raw_color_mask，严格使用现有raw_color_bbox选中的当前颜色轮廓、原图网格/图戳/同一HSV和原raw形态处理。没有目标就发布全零mask/空框；不拿旧像素、包围框填色或新深度造轮廓。原qualified框/mask、初次ShapeCriteria、on_images方法保持原样，1.45等初识别阈值未改。
2. `src/grasp_lift_executor.cpp`：只有已建立可靠中心/模型、已完成terminal freeze、原可靠seed/已知完整RGB存在、普通几何中心AUTO1且非粗靠近/P4时，允许沿用当前raw颜色轮廓，不再等待它重新满足初识别形状。ObserveLockedTarget与WaitApproachVisualBox一致；保留原实时RGB、反馈、精确图戳TF、已有连续性防跳转和预测年龄/行程边界，不能用此重新选择目标或刷新测量戳/几何中心。
3. `test/test_near_depth_executor.cpp`：新增11个实际方法回归，原103保留。初识别/无seed不能借raw启动；失去颜色/旧图/不完整反馈/缺精确TF仍拒绝；不会跳到另一位置重锁；同中心和测量戳不变。

**闭爪不是“有颜色框就闭”。** 使用上述raw轮廓时，FreshProjectedCaptureReferenceCovered改选独立raw mask缓存；原同帧/图戳/源frame/尺寸/编码/数据长度/原框边界一致性、投影像素必须真在轮廓内及实时反馈检查全部保留。缺mask、邻帧mask、错误frame/边界、轮廓内部空洞均不能授权；不把“像素在包围框中”当作覆盖。原FreshFaceInsideJaws、FrozenCenterInsideJaws、指尖中点ProjectedCaptureReference、中心来源、限位/轨迹执行方法逐字不变，原0.5N·m缓闭/夹实才抬升逻辑没有改动。

## 离线验证与真实边界

- 私有定向构建near_depth_executor_test与cup_detector_node，Release配置但显式-O0 -g0 -DNDEBUG，仅测试/隔离回放用途，202.896738秒/rc0；不是生产O3发布产物或已部署结果。
- 首轮114项113通过；唯一失败是新测试误清像素(100,100)，而原201px标定投影到200px图实际uv=.4975、像素(99,99)。日志明确覆盖仍在，修正测试清(99,99)，保留EXPECT_FALSE，不改生产投影/覆盖条件。重建162.168470秒/rc0；最终**114项、0失败、0错误**，JUnit9.187秒/命令9.565142秒/rc0。原失败XML/日志保留。
- 独立实际detector进程在隔离ROS域78，回放原合格帧、原长宽比失败帧及无目标黑图，同步深度明确为合成全零：3场景通过/4.274315秒/rc0。合格帧保留原qualified框；形变帧qualified框仍空（初识别阈值没改），新raw mask3215真实颜色像素与raw框精确匹配；无目标立即0像素/空框，不用旧像素。进程请求停止后rc0，未启动机械臂驱动/控制器/真实相机，也不声称全新检测器输入已能脱离同步器停帧运行。
- scope.json在同步规范源码前核了仅3文件变化、受保护方法/原头文件/CMake/用户脏测试不变；该报告canonical baseline是同步前的历史状态，不在同步后误用旧baseline重复断言。runtime executor源码仍5e0a0de4…/ELF e15a3d36…，detector源码仍d524560a…/ELF e0901c3c…，入口9f56f39a…及用户脏测试cf1b8767…保持；未复制任何运行文件。
- 配置尚未生成时误提前发起一次build，报could not load cache/rc1；原configure会话81158确实仍在运行，等待其rc0后才启动实际构建，不当编译失败/机器人故障。默认沙箱命名空间看不到其他调用进程，随后只读提升确认对应cmake/cc1plus仍活，未因此重启构建。

规范源码已同步三文件；旧源码在before_canonical/及基线Git保留。当前**未部署、未实机、未正式标定、未抓起**，不将114项/合成回放当实体抓取完成。三技能用于原拥有者接线、只改冻结后用途和同帧mask完整性，不扩展CAN、TF、限位、力矩、量尺/标定支线。

下一若部署，须只备份同步这两组件的源码与经发布构建验证的ELF/安装指向，不自动运行；本轮没有生产O3 executor发布产物，不能只复制测试二进制。62末J5=false/−1.319219944rad与用户“静止的”仅历史状态，未证可靠支撑或使能恢复，不能沿旧试抓许可自动使能/回位/试抓/失能/Reset。完整抓取、抬升、放置返回未验收，不complete。仅本地提交，未push未经全量历史隐私审查的积压提交。
