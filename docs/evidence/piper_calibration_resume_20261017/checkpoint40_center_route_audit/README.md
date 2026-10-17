# checkpoint40：几何中心语义未接入实际AUTO1；表面门修正提案撤回

## 后续离线数据契约审计：不直接翻P4，不拿轻量记录冒充标定

基线0898bba；原中心估计器已完整审阅（面拟合、完整方形边界及朝内半边长），原工具参考报告5个输入SHA核验一致，未重拟合或看留出中心。本轮没有设备/ROS/相机/SDK/生产修改。

- 原39轻量记录保存268张RGB，其中117张有近时深度（记录器限定差<40ms），但未保存CameraInfo JSON/YAML，关节明确标记latest_feedback_not_image_time，未保存精确同帧TF。它们可供诊断，**不能直接作为原正式估计器/配对采集完整输入**；不为通过而填历史Info/默认TF或将最近q改名同戳q。并非断言图像永远不可回算，而是不把未证实元数据伪造为合格标定。
- 从实际launch AST只提取原_p4_overrides，显式合成中心字典/无文件设备读取验证：默认关闭返回空覆盖；P4中心默认plan_only=true、stop_after_observe=true、auto_release_after_lift=false。加源码确认FinishGraspAndLift仅非P4运行FreshFaceInsideJaws，6断言通过。只翻P4会改变原工作流/跳过普通最终检查，不是接通普通AUTO1的合格修复。合成probe不当实机或真实中心验证。
- 两现有训练隐含c_G=(23.265,-12.311,134.908)mm与(15.120,11.454,127.503)mm、间距26.190216mm；对任意单一c，由三角不等式max(|a−c|,|b−c|)≥|a−b|/2=13.095108mm。**这是固定候选一致性的条件下界，不是外部绝对误差/留出误差，也不证明10mm目标不可能。** 不采用均值/选单组为已标定TCP；仍训练2/5+独立07，未用留出拟合。

正确数据契约：完整实测面/法线→C=面中心−外法线×边长/2；与工具内夹持参考c_G明确分离；t=C−R*c_G；同一C/c_G用于规划和新鲜两指检查，不能再加旧surface insertion/第二次半边长。保留原观测搜索、同帧/身份/反馈/界碰撞/力矩、缓闭及释放返回，缺合格中心/参考不静默退回表面/自由端/旧快照。此契约不是已实现的新门或已验收标定。

已向用户请求**具体局部离线修改**：在同原AUTO1中复用面拟合中心，贯通规划和最终两指语义；标定通过并获批前不部署、不实机、不翻P4。目前尚未答复，不视为授权。无现场操作要求；若无新授权/数据，不能靠自动目标续轮解冻。上一轮40为有效定位进展，本轮新增数据充分性、原P4行为及参考一致性审计，不是活设备作业等待。

复核脚本audit_center_contract.py只读固定记录、原函数AST和已有训练摘要，结果center_contract_audit.json；其--output拒绝覆盖旧结果。下一若复核，使用新的私有输出路径：python3 <本目录>/audit_center_contract.py --raw /home/johnwick/brain_robot_logs/original_association_verify_20261017.rhs6a6to --output /tmp/NEW_UNIQUE_CENTER_CONTRACT.json。完整目标仍未完成，不重复已有测试/原一键失败试验或生产变更。仅本地未推送，历史全部待推送审查仍未完成。

## 最新结论：用户纠正优先

用户明确提醒：“不是说了目标不是表面而是经过计算后的几何中心吗”。约定目标是重建的方块体积/几何中心，不是可见表面点，也不是图像轮廓中心。代理此前只根据8mm表面门容差提出“达到原surface insertion才提前闭爪”不充分，**该提案已撤回，未获批准、未实施**。不得将本次反问当作同意修改门或真机授权。

已追实际入口、发布者、回调、目标锁定、执行器分支和39实测日志：

1. 普通AUTO1：cup_detector_node输出彩色轮廓中心在测得深度处的点；target_point_camera回调仅做精确图像戳TF，没有面法线/半边长重建中心；随后冻结为locked_target_reference_。
2. 原配置target_directed_grasp_enabled=true、automatic_rgb_approach_enabled=true，实际走TargetDirectedPointGraspAndLift。39日志明确“surface=(.4596,-.1109,.0243), insertion=.0120, pre_waypoints=57, descent_waypoints=8”，不是几何中心路线。
3. **已有中心实现存在，但仅显式P4分支消费**：prepare_p4_center_target.py导出p4_cube_center_v1，包含center_base_m及grasp_center_tool_m；launch仅BRAIN_ROBOT_P4_OPEN_LOOP=1才读此配置，P4OpenLoopGraspAndLift选择CenterDirectedApproach。正常PointGraspAndLift的非P4分支不会走这个调用。公式是t=C−R*c_G，中心不能再加旧surface insertion/半边长。
4. 因此“代码里已实现中心目标”和“普通一键实际消费中心目标”不是同一件事。当前证据证明后者**没有接好**；不能继续把表面路径运行说成中心路径已验证。

### 精确源码定位

- launch cube_visual_search.launch.py:19–69：_p4_overrides显式模式/目标schema/c_G。
- grasp_lift_executor.cpp:186–238：普通目标回调仅TF；967：P4/普通分流；1116–1154：中心只在P4选择CenterDirectedApproach；3133–3180：普通TargetDirected取surface并算入爪；3381：普通top-down路由；4663–4774：最终仍是FaceInsideJawCapture。
- cup_detector_node.cpp:784–925：轮廓矩中心、color_center_at_depth_z和输出；不是面法线体积中心估计。
- prepare_p4_center_target.py已完整审阅：复用已有面拟合报告，按当帧实际q变换中心；导出是STATIC_SNAPSHOT，手摆工具内参考为NOT_CALIBRATED_TCP候选，07禁止用于拟合。不能直接复用旧目标到当前方块，不能只翻P4开关就声称普通自动链已修复。

上述规范/home部署关键SHA与39一致（assessment列出），生产代码0改；未重建/重跑不变的65方法回归。

## 先前8mm容差分析：保留事实，不再作为当前修复方向

活动/规范同SHA的grasp_geometry.hpp中FaceInsideJawCapture默认depth_slack=.008，要求face.z<=tip+.008，并不要求指尖已越过表面。39首个inside=true点face.z=.1396、tip=.1358m，即仍在模型指尖前约3.8mm；这是日志舍入数值，不是外部实测深度。

replay_capture_depth.cpp直接包含未改生产头，无ROS/CAN依赖。编译rc0、运行rc0、9断言通过：本次点默认true/零slack反事实false（横向条件仍满足）、前一次拒绝点、8mm边界、8.01mm越界、12mm内插、横越界及NaN。只解释旧表面路径的软件准入，不证明唯一物理空夹原因，更不构成补15.8mm或执行剩余4路点的许可。landing检查last_goal，也不是独立实物TCP。

同决策帧按打印double秒与原始纳秒在1µs内唯一匹配，真实记录戳1792233612877172207；日志3612.877172232有double显示精度差，不捏造纳秒相等。原qualified=true/capture_covered1/center_covered0保留。经已批准固定G←depth变换，新深度点为(.045117,.012131,.165244)m，原锁点(.0057,-.0053,.1396)m，差50.151mm。Astra源e916a451…/库7dfeab6f…和task YAML未变，固定变换历史来源在assessment；没有新采latest TF。

但同帧仅40深度样本、coverage=.0057867、span=.0186567、MAD0，不能选新点当独立中心真值/静默替换冻结锁点或改TF。相机安装9fit+1heldout批准部署保持；实际夹持参考仍训练2/5+独立07，未验收。本次空夹数据不加入合格训练，未使用留出调参。

## 再现、边界与下一步

本轮只读已有文件/离线编译运行，无SDK/ROS/设备/相机/运动/生产配置修改。私有目录：/home/johnwick/brain_robot_logs/capture_depth_review_20261017.HhhdDA；大原件复用39，不删除任何数据。源码/有效配置SHA、逐条件和同帧原字段见assessment.json与source_log_excerpts.txt。C++二进制不入Git。

~~~bash
piper_depth_review_dir=$(mktemp -d /tmp/piper-capture-depth.XXXXXX)
c++ -std=c++17 -O2 -Wall -Wextra -Werror \
  -I /mnt/hgfs/ub/brain_robot_arm/piper_ws/src/brain_robot_pick_place/include \
  /mnt/hgfs/ub/docs/evidence/piper_calibration_resume_20261017/checkpoint40_center_route_audit/replay_capture_depth.cpp \
  -o "$piper_depth_review_dir/replay"
python3 /mnt/hgfs/ub/docs/evidence/piper_calibration_resume_20261017/checkpoint40_center_route_audit/review_capture_depth.py \
  --raw /home/johnwick/brain_robot_logs/original_association_verify_20261017.rhs6a6to \
  --out "$piper_depth_review_dir" --compiled-replay "$piper_depth_review_dir/replay"
~~~

下一应围绕**已有中心计算→同一个中心C→工具内实际夹持参考c_G→普通AUTO1规划/最终判定**提出最小接线范围，而不是只改旧表面门。保持原单入口、反馈/图戳/身份/限位/碰撞/TF/力矩；不双重加半边长，不用自由指尖冒充夹持中心，不照抄未标定候选。先核数据有效性及离线接口后说明新范围获批，当前不实施/部署/真机，不直接切P4或复用过期中心。

39末25.3mm/六true/未安全回位只是历史快照；本轮无新状态，不据旧q动臂或失能。完整5fit+1heldout/10mm、原一键同位3次至少1次实际夹起等总目标保持未完成。基线6fd1041，按两调试技能固定数据追owner、区分模型/实体，无节时测量；仅本地提交，历史全部待推送审查未完成，未同步GitHub。下一代理第一步读本页及用户最新中心语义要求，不沿已撤回8mm提案实施。
