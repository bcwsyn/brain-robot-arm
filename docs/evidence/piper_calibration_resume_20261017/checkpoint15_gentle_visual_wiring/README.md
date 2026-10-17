# 普通视觉温和夹爪接线：48检查及构建通过，原一键实测进入粗靠近但未闭爪

## 授权、范围和回退

用户2026-10-17 11:09:26+08明确批准：“同意仅修改原启动脚本、launch和执行器的夹爪接线，复用真实反馈、0.5 N·m缓闭，然后实测原一键流程，不改靠近算法、TF或限位碰撞。”

生产仅修改原`brain_robot_arm/scripts/start_brain_robot_cube_real.sh`、原`cube_visual_search.launch.py`、原`grasp_lift_executor.cpp`，同步原home部署副本并只编执行器目标。默认`BRAIN_ROBOT_GENTLE_GRIPPER=1`，P4仍强制温和；普通路径接原真实CAN帧反馈/状态及adapter .5Nm，复用原`GentleCloseGripper`，不再追加旧闭到0等待。Nm不是指尖力N，也未宣称已标定杯子夹持力。

回退点为本轮父提交`c53c3b1`与私有`/home/johnwick/brain_robot_logs/gentle_visual_wiring_20261017.sk4q3H/before/`六份源及旧ELF。归档含六份文本备份，不含ELF；仅在用户要求时逐项恢复三源及对应部署/重编，禁止整仓reset或覆盖846项既有无关dirty。未改任务YAML、相机TF/TCP、限位/碰撞或缓闭policy。

## 检查与实际接线缺口

首版47检查通过、定向构建105.032秒/rc0。原一键实机参数实际为：driver `p4_gentle_gripper=true`、adapter `gripper_effort_nm=.5`、executor `gentle_gripper_enabled=true`，但**实际反馈参数仍为旧`/joint_states_feedback`**。CLI接线的静态检查不足以证明运行值；不把启动横幅的“真实反馈”当成证据。只读首次查询误用本机不存在的rclpy.parameter_client，后用Humble GetParameters服务得到上述实际值。

随后已正常停止原脚本，再在批准的同一夹爪接线范围内修正执行器：显式gentle模式固定使用原`/piper/gripper_feedback`并同步公开参数。最终48检查通过（1.37秒；包装3.557秒），包括17项接线/原函数不变检查与31项原P4检查；最终定向构建124.423816秒/rc0，活动ELF SHA `85263a99dba2032bbdb28f2ddd9a5fc214800a7eb6d5147f095a71cd343c0fb5`。

参数专用Node离线复核（无执行器、控制发布或设备）重现原YAML覆盖：构造绑定前旧聚合话题，set成功后真实话题，gentle=true；本地ROS网络socket EPERM警告与rc0都保留，不称实机消息流验证。**最终修订未重新进行实机验证**，不能把首版实测或参数离线测试冒称最终运行接线已验收。

## 原一键实际现象

命令仍是唯一`/home/johnwick/start_brain_robot_cube_real.sh`，显式AUTO=1/P4=0/GENTLE=1/DEPTH_ONLY=0/STOP_AFTER_TARGET=0，独立原日志目录`run01`。原脚本按既有规则在运动前处理5条历史gs_usb echo记录并复用随后RX增长的链路；这不是新CAN巡检/固件诊断。根57%、可用约33GB，原清理器删图片0个/0字节，未因磁盘不足中断。

完整日志证实：`[7/7] → PREPARE → SEARCH(OBSERVE_POSE_REACHED) → ALIGN → GRASP_READY → DEPTH_GUIDED_COARSE_APPROACH`。**粗靠近148次全为单点轨迹；测得彩色相机距离0.491811—0.491823m。** 记录到的99张粗靠近RGB所附六轴反馈峰峰均0rad，开口99.6mm；未进入CLOSING/LIFTING。原CAN日志309473帧，2A8夹爪反馈25569帧、开口恒99.6mm，159控制命令0；不以3A7为0否定实际2A8反馈。

代理发现错误话题后，仅TERM已核对的本次原脚本PID60357，由原cleanup停止输出/disarm/退源，不发DisableArm/Reset或零点运动。原rc143、170.954330秒，**不是超时、崩溃或完整抓取成功**。清理最后的“[完成]一键流程已停止”不等于任务成功。后续只读核对自有控制/相机/采集源均退出；六使能/开口是末次反馈，不宣称持续监控。

纠正反馈绑定后申请第二次原一键，审核在创建进程前拒绝：已知零位移粗靠近未解决，不应重复1800秒循环。run02没有启动，没有更换入口或拆分运动绕过。新的实机执行需新明确批准/可验证方案；本轮保持停止。

## 不改生产靠近代码的离线线索

原`DepthApproachAndFreezeTerminal`的`const auto ray = Eigen::Vector3d(...) - (fk * tool_to_camera).translation()`及`const auto shift = ray.normalized() * ...`保留了Eigen延迟表达式。归档`eigen_ray_lifetime.cpp`仅以合成身份变换隔离复现，无ROS/硬件：原写法AddressSanitizer报`stack-use-after-scope`/rc1；测试副本两处实体`Eigen::Vector3d`后`shift_norm=.008`/rc0。两者同为`-O1 -g -fsanitize=address -fno-omit-frame-pointer`，相同`ASAN_OPTIONS=detect_leaks=0`。首个实体向量测试虽然算出8mm，但LeakSanitizer因沙箱ptrace失败/rc1，原报告保留；后仅关闭与本问题无关的泄漏检查、保留地址/作用域检查作公平对照。

此处证明了原表达式存在生命周期缺陷，**不证明它是148次不动的唯一原因，也不证明修复能实体抓起**。原生产靠近函数逐字节未动；下一可向用户提出只物化两处向量、不改几何/门/TF/限位的最小修复，获批后才实施及新实测。本轮没有顺手修靠近，也没有新建安全门。

## 原件与交接

[assessment.json](assessment.json)区分初版实测/最终未实测/参数离线/合成ASAN。 [runtime_manifest.json](runtime_manifest.json)包含38原件逐成员SHA、8张直读见证及源路径；[runtime_originals.tar.gz](runtime_originals.tar.gz)2,740,670字节，逐成员回读验证。归档含全部原一键/CAN/视觉日志、完整帧索引、测试/构建/失败日志和两个测试源码；只选8张PNG直读/归档，其余32MiB限额采集保留私有源目录，没有伪称全部PNG均在Git。

原图：[观测时](observe_rgb.png)、[粗靠近初期](coarse_rgb.png)、[末次](last_rgb.png)；对应原16位深度与debug均已标注为不同产品，非同硬件同步，不改原像素。测试的全量日志可从归档还原，不向聊天输出海量原文。不提交编译产物、固件或新生产入口。

标定仍训练2/5、独立07 1/1；new04 B齐/A不合格，05/06待补。自主完整抓取仍0。权限首次误用旧只读请求的拒绝及按真实新授权复审通过，与第二次实机明确拒绝分开记录。下一改动/新实机需用户明确批准，不以本页归档或48检查替代完成目标。

提交前旧空索引锁11:03:09经两次身份/无Linux持有者核对后，移至私有`stale_index_lock_20261017_110309`保留，不删除索引/锁或整仓重置；它是Git元数据恢复，不是硬件链路恢复。只暂存本轮19个路径，原846项无关dirty不纳入。
