# 新手摆已到位，尚未夹紧：两次原入口调用

2026-10-17 09:35 +08:00。用户新回复 **“已摆好，但尚未夹紧”**，已解除旧三轮手摆阻断，未调用goal blocked。新A同点事实保留，不要求重摆/重连。

## 实际状态

新实q_mdeg `[1872,98829,-43430,-2772,9987,5235]`，不是旧观测q。末原被动SDK59fresh、六q峰峰0、静止通过rc0，六轴使能true、夹爪99.4mm、速度0。**没有实际夹紧，不能算B完成/接触或抓取。** 此为末离散反馈，不是持续监测。

## 原入口真实失败

1. 第一轮：代理启用PYTHONNOUSERSITE但漏既有python-can导入路径，driver报ModuleNotFoundError，原入口rc1/75.524074秒；没到夹爪命令。原脚本对累计5个未处理echo执行can0 down/up并恢复收帧，非新USB/控制器重绑。保留原日志目录`original_control_logs_import_failed`；后INT尝试发现该原进程已终止，没有实际发送成功。
2. 第二轮：仅补调用PYTHONPATH（系统包优先、用户site追加，can导入成功/NumPy1.21.5），不安装/升级包或改DDS/源码。同链原marker延续，未重复旧echo处理。原入口达到7/7、TF/反馈/原图首帧就绪，但仅夹爪分支首stop_servo终端应答失败；服务器记录`failed to send response ... (timeout): client will not receive response`。rc1/73.766022秒。未到enable/arm/test、没有GripperCtrl调用。不能把服务应答超时唯一归因DDS或硬件。

第二轮原CAN见证114089行/5,247,702B，该记录窗口150—157/159计数均0。启动0.08秒反馈短缺自行恢复；清理ExternalShutdownException原样保留，不作新故障根因。3秒只读RGB见证时逢清理，0图，不证明相机或目标异常。

## 当前等待的局部批准

仅建议改原脚本`run_p4_gripper_test`首stop_servo CLI应答等待 **6→18秒**，并打印真实返回。执行器内部3秒、原反馈/限位/碰撞、0.5N·m缓闭、相机TF/TCP和六轴目标保持。**已提问，尚未批准/未修改/未再次实测。** 不提前解除冻结或另写close-only控制。

批准后才做该处最小修改/验证/原入口重试，再核物理接触和同点B。没有批准时不继续开闭/运动/失能。新A/独立heldout保留，标定和真实抓取仍未完成。

## 原件

`runtime_originals.tar.gz`：64成员639,755字节，完整CAN/SDK/原入口/driver/ROS日志、只读见证和归档脚本；按`runtime_manifest.json`逐成员SHA回读。两个原入口日志同时松散保存（`.txt`避免日志忽略规则）；`assessment.json`含状态及边界。未删除原数据，原维护输出PNG删除0。8生产源与活动binary61c8e5d…SHA未变，未部署候选、未推送GitHub。
