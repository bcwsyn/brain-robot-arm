# checkpoint29：分离末段闭爪参考，原一键重复实测（进行中）

## 验证已完成，原入口实体复测待运行

- 四target定向构建rc0/355.26751秒；8消息+55真实执行器内存回放测试0失败，rc0/5.568411秒。两测试XML和原构建输出归档，不宣称全仓库测试通过。
- 7源码/配置canonical/home逐字节一致，安装ELF链接直接指向build；原入口/launch/adapter未改，更新后的SHA在deployment_verified.json。旧两ELF私有备份，源/配置回退cc78653。
- 实际新检测器、域78，三张真实成功RGB搭配**明确合成的均匀深度和内参**，仅验证彩色轮廓/字段，不用于深度精度或标定。闭前原中央点covered=0、新点=1；闭后和抬后新点均0。这个必要条件只在闭爪前使用，不要求闭后仍露出同一点。
- 首轮全零合成深度触发原配准早退，rc2，不能当新字段接线坏；第二轮通过闭前但回放误要求闭后也覆盖，rc2；修正测试适用阶段、保留全部实际消息后rc0/10.50567秒。没有为让回放过而修改生产输入门。
- 原GuardApproachView、AutomaticRgbApproach、ObserveLockedTarget、FinishGraspAndLift、GentleCloseGripper、RealTrajectoryWithinLimits、EnsureRealTopDownLanding逐函数与cc78653相同。新点不自动消除其他末段阻断，实际以本次原入口日志为准。

## 授权与目标

用户“确认，自动推进”，随后明确：“原本画面十字中心只是为了方便相机记录数据，之后的闭爪处我感觉需要定一个新的中心才行，其他的均同意”。

先用28成功数据核对最终判定，再原路径下放/张爪，原一键固定位置复测。不改相机TF/TCP、关节界/碰撞或靠近几何，不新增入口，不将经验点当标定。

## 本轮已经完成的实体准备

- 只读新SDK59fresh、六true/36.8mm；全窗rc2如实保留，J4比28末差.001605rad。
- 首次下放因原预RGB无帧停止、未发轨迹。一次V4L2有限采流超时rc124，不声称恢复了连续采流；随后原Astra→RGB启动重新取得三帧，原完整MoveIt/适配器下放rc0，实际反馈模型FK下降18.715844mm、水平约.216mm、夹爪保持36.8mm。
- 首个旧私有张爪调用器因SDK速度不为零/q恒定找不到三秒静止窗而提前退出，未发张爪。只将私有调用器改为原driver新鲜关节位置settled_feedback(3s)，原生产门不变；张爪实到99.4mm，六q变化0，所有源退出。

## 局部修改

成功原图bbox(138,159,68,79)，旧(160,120)不在方块内。新经验参考为(172,198)@320x240，uv(.5375,.825)。最终检查仍要求该点落在同一方块的真实完整彩色轮廓内，而不只是包围框；检测器/执行器需同参考、同图戳。保留原color_center_covered诊断和中央观测十字，新增独立参考坐标和覆盖字段，不偷偷更改旧字段语义。新十字仅绘于原彩色调试网格，不画到配准深度图。

三维两指夹持、身份关联、真实反馈和原限位碰撞未变。GuardApproachView仍保持原居中恢复，本轮不宣称已解决全部末段落点；只有实测能验证这个剩余部分。

改动仅原detector.cpp、executor.cpp、rgbd_observation.hpp、原cube_detector.yaml/cube_task_real.yaml、两项对应C++测试。其他既有dirty（尤其test_near_depth_wiring.py）保留不纳入。

## 状态与回退

当前构建/离线验证中，尚未运行本轮原一键复测，不预报自动夹起。私有记录`/home/johnwick/brain_robot_logs/one_key_repeat_20261017.GGJNvH/`；旧两ELF保留rollback目录，源码/配置回退cc78653。28真实夹起有效，但正式标定仍2/5训练+独立07 1/1未验收，不能缩小总目标或混配旧A。
