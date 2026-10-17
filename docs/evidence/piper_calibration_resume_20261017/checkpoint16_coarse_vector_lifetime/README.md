# 两行向量生命周期修复：实机零位移消失，下一阻断为下降规划87.5%

## 本轮授权与精确修改

用户明确批准：“同意下一步仅修复两处向量生命周期，先离线确认非零位移，再按原入口复测，不改几何策略、TF或原有门控。”该新授权解除checkpoint15中这两行修复/新条件复测的待批准状态，不授权继续原样无效循环或修改其他靠近逻辑。

生产**仅原grasp_lift_executor.cpp两行**：DepthApproachAndFreezeTerminal中的ray、shift从const auto改为const Eigen::Vector3d；原表达式、8mm/1°、GuardApproachView、CorrectedPoseStep、目标、相机TF/TCP、限位碰撞与完整路径判断一字未改。原脚本/launch/夹爪policy不变。源SHA `2c77da9ea6f87c57f226367044dd107bea3342d7a474656544533c887ffb0a43`，原home源同SHA。

回退到父`e4b8943`的这一文件及对应home源/重编即可，不回退前一轮已批准温和接线。私有`/home/johnwick/brain_robot_logs/coarse_vector_lifetime_20261017.6gvZGA/before/`保存原源4bc31242…及旧ELF85263a99…；归档含两份文本备份，不提交ELF。禁止整仓reset、覆盖用户无关改动或顺手改限位。

## 离线与构建，不冒称实机

[offline_regression.json](offline_regression.json)：verify_coarse_vectors.py先断言after精确等于before两处类型替换，再抽取实际生产表达式连用原CorrectedPoseStep。ASAN6例全为朝目标8mm、编译/运行rc0，5.686819秒。含一条历史同戳真实相机点与两个合成方向，两配置分支；身份变换仅数值回归，**不是实际机器人FK、完整MoveIt规划或新鲜任务目标**。原写法失败已在checkpoint15封存，本轮不再重复旧失败。

仅重编原grasp_lift_executor目标143.607945秒/rc0。活动ELF SHA `1c5436ca0dc61f6b49dd525793601ab74977bb2bc228fb47499d1c423329c141`。源码/活动副本/回退分别记录；colcon覆盖包警告不是编译失败。

## 原一键实机结果

原入口仍为`/home/johnwick/start_brain_robot_cube_real.sh`，AUTO1/P4=0/GENTLE1/DEPTH_ONLY0/STOP_AFTER_TARGET0，原日志run01；无新入口或基础运动程序。实际参数与消息已核对：

| 项目 | 实际结果 |
| --- | --- |
| driver p4_gentle_gripper | true |
| adapter gripper_effort_nm | 0.5（不是指尖力N） |
| executor gentle_gripper_enabled | true |
| executor gripper_feedback_topic | **/piper/gripper_feedback** |
| 只读1.501496秒消息 | 201条真实夹爪帧，200条状态；原戳递增、状态64、开口99.6mm |

因此checkpoint15的最终真实反馈绑定本轮已在运行中验证，但**普通路径缓闭/接触尚未运行，不能称完整夹爪抓取验收**。

原流程到OBSERVE_POSE_REACHED/SEARCH/ALIGN/GRASP_READY后，14次粗靠近全部为**5点轨迹**，不再是单点零位移。原测距从0.487809m降至0.394012m（减少93.797mm，不当作指尖外部计量）。粗阶段原CAN反馈六轴实际delta为`[-.110891508,.087063004,.339687012,.106547952,-.451032064,-.132487180] rad`，不是只凭命令/规划宣称运动。详见[run_analysis.json](run_analysis.json)的原戳/前后原反馈。

2A5/2A6/2A7对应三组关节反馈，按原SDK/driver的mdeg/1000×.017444解码；各轴异步到达，不伪称同硬件时刻。被动CAN保留区间1792209926.372143—1792210038.715699，268135帧、2A8反馈22149帧，开口99.6mm恒定。被动日志159记录0不证明driver未调用：原driver日志确有100000/.5Nm张爪调用，TX可见性未独立验证。未闭爪结论来自抓取阶段/原代码与命令日志，不用159零计数替代。

## 当前真正的两个阻断（按时间分开）

1. **先发生下降规划失败。** 质量在约39cm已下降，原机制冻结最近可靠世界模型，再计算原同步转向预抓取。预抓取21点只是完整规划通过，随后下降仅fraction=.875、error_code=1，原完整路径要求拒绝；状态FAULT_TARGET_DIRECTED_DESCENT_PLAN_FAILED。**预抓取、下降、闭爪、抬升均未执行**，只有14次粗靠近实际执行。不能把87.5%说成已实际下降87.5%，也不能说已确认IK -31。
2. **约25秒后CAN停流触发原守护退出。** driver在1792210039.256900报反馈丢失，can_health在12:07:22报CAN_RX_STALLED_3S，原守护发布原停止并TERM主脚本，原cleanup退源。rc143/174.555801秒；不是包装1800秒超时、不是代理再次手动TERM、不是完整成功，也没有Reset/Disable。下降失败早于这次停流，不能全部归咎CAN。

下降PLAN_START是**计划中的未来预抓取末姿态**，不是当前实测姿态。其J3=-1.395738969493rad，距原任务下界-1.4rad仅0.00426103rad；这是下一离线可达性核对线索，**不是已经证明撞限位或允许放宽限位**。原task SHA `b0f50cfb97a40363e598bd29bc458823ccf2fba580f710e7fb4e1c50131b5558`，可从父e4b8943取同一规范配置；未提交备用任务YAML。下一先只读核对同一目标/原边界下最后段的IK/碰撞/可达朝向，不直接重复实机或改门/TF。

## 图像与数据完整性限制

[before_motion_rgb.png](before_motion_rgb.png)与[after_fault_rgb.png](after_fault_rgb.png)分别是动作前/失败后原RGB，另有原16位深度与debug；产品类型明确、不同戳只作近邻配对，不称硬件同步。两个有界只读采集窗口**都没有覆盖12.8秒实际粗靠近过程**：首窗达到16MiB上限提前结束，后窗只收到失败后7帧，控制栈退源后自然到期。此空窗如实保留，实际运动由原CAN反馈与原轨迹/测距日志交叉证实，不伪造移动过程照片。

首采集19.123540秒、16,571,224字节；末窗94.900965秒（包含初始化/清理）、1,031,729字节，原90秒时限。归档包含两个完整帧索引，直读选6图，其余PNG仍私有保留。后续获批实测应以一个足够覆盖启动与动作的有界窗口取证，不为补录像重复本轮动作，不改生产采集/控制逻辑。

[runtime_manifest.json](runtime_manifest.json)保存32原件逐成员SHA、6图与归档SHA；[runtime_originals.tar.gz](runtime_originals.tar.gz)2,339,439字节，全部成员回读核验。包含实际源表达式回归源码/结果、构建、原一键/视觉/driver/CAN/守护日志、只读参数证明及原源备份；不含ELF/固件。

当前所有自有控制和采集源均已退出；最后原逻辑要求保持使能，但停流后没有新鲜姿态，**不把末次反馈称当前实时状态**。没有新CAN恢复、刷写/Reset、自动重试、放宽门/限位或失能。标定仍训练2/5+独立07 1/1、生产TF/TCP未变，自主完整抓取0。本轮只修获批两处，余下阶段未完成，记录不代替抓起。
