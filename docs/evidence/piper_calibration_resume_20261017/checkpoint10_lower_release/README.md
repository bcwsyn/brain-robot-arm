# 已授权原路径下放并原位张爪

授权原话：**“允许原路径下放并原位张爪”**。仅这个范围，没有返回观测、搜索、再次抓取、失能或复位。

## 实机结果

- [上一轮抬升](../checkpoint09_lift30/README.md)的9个原Cartesian路点严格倒序，关节位置逐点差0，原时间参数反向后仍36.06452秒；原MoveIt逐点状态检查、原任务限位、适配器首点/连续性及原反馈检查通过。没有用新端点关节空间路径替代。
- 原反馈到位并停稳后，才通过原夹爪话题发布一次100mm请求；原adapter发80个有界帧、0.5N·m。真实开口36.6→99.4mm，张爪前后六轴q一致。
- [释放后原图](after_03.png)已查看：两指张开，方块留在棋盘格。抬升前的新03 A/B、抬升后和本次释放后的图片严格分开，不能作为旧A的新配对。
- 实际FK下降28.910688mm；相对抬升前模型末端位置误差为[.222817,.028513,.596086]mm。反馈经过模型推算，不是独立尺量或接触传感器。
- 原bag有1条臂轨迹、1条夹爪请求、2074条joint_commands、10493条反馈/10493条arm_status；80条含夹爪字段且目标100mm/effort .5N·m，所记录err_code均为0。
- 调用58.826987秒，包装器62.147398秒/rc0，所有自有源均退出rc0。没有硬件失能/Reset、USB-CAN恢复或生产改动。

## 证据和限制

[assessment.json](assessment.json)为摘要，[execution.json](execution.json)含原服务/轨迹/张爪时序，[planning_before_motion.json](planning_before_motion.json)含完整反向路径、逐点MoveIt有效性和原检查。单次调用见[run_authorized_lower_release.py](run_authorized_lower_release.py)，归档脚本见[package_lower_release.py](package_lower_release.py)；它们不是新的自动抓取入口，不授权重跑。

前SDK六秒rc0/59fresh，原静止通过；后SDK59fresh/六true/99.4mm/q峰峰0，完整rc2仍保留，原连续41fresh/4.013秒静止通过。末反馈q_mdeg为[1872,99533,-43121,-2696,10239,5236]。所有这些都是离散当时快照，不表示之后仍持续监测、也不替代用户手摆后的新状态。

18项生产/活动/二进制SHA与上一轮相同，生产源/模型/TF/TCP/各门冻结不变；前后哈希直读JSON在此。32原件的[runtime_originals.tar.gz](runtime_originals.tar.gz)为1,589,294B，逐件从归档回读校验SHA见[runtime_manifest.json](runtime_manifest.json)，保留完整bag、前后各5原彩图、SDK和真实返回。home原件未删，未提交ELF或推送。

## 下一步

本轮是真实下放/释放进展；上一轮是真实手摆夹持后的抬升验证，均不等于完整自主抓取。训练合格A仍2/5（02/新03）、独立07为1/1；剩余04/05/06，未拟合/部署。

已请用户准备new_pair04：相机安装/棋盘格保持不动，方块换新位置，托稳后按原手动切换失能示教方式摆两指，勿硬扳使能关节，并回复是否实际夹紧/仍贴桌。**请求尚非完成事实。** 全部自有控制/采集源已退，不自动使能、闭爪、返回观测A或重采旧03/07。下一真正需要的现场动作就是新训练位置手摆。
