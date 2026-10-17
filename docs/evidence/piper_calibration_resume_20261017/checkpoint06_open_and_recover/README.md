# 同点示教前：实际张爪及一次新停流恢复

2026-10-17 09:21 +08:00，前序`4d52784`。用户已确认 **“始终未移动，现在可到场配合”**。当前仅为标定新A的同点B准备，不是自主抓取或标定验收。

## 实际张爪

原`open_existing_workflow.py`/原driver→adapter；只改私有运行目录/授权描述及调用已有`p4_gentle_gripper=true`，生产源码/原门不变。原10秒SDK完整rc2但原静止连续[1,85)84样本/8.336831秒通过。原enable接管后，单次100mm/.5Nm夹爪请求；握手为实测25700μm而非零，set_zero=0。

反馈 **25.7→99.4mm** 达原±3mm容差和原1.7秒观察，随后软件disarm成功。86条六轴保持目标相对真实起点最大变化0；bag1658条feedback、86条joint_commands、1条gripper请求，未记录臂轨迹话题，无新六轴姿态/观测/失能/Reset。不能把“没有新臂轨迹”写成“没有六轴命令”。

**原完整流程仍失败：** disarm后约0.32秒CAN停流，后SDK0fresh；流程rc2/33.014519秒。driver按原2秒退出宽限后−9，其他源退出，所有真实失败保留，不能说优雅退出或整套通过。

## 这次新停流的软件恢复

当前USBdev8/if8是用户真实重新附加后的接口，此次已完成张爪，与此前旧接口/启动前失败状态不同。控制源全退后，仅一次原单接口端点核验/gs_usb释放重绑：finally恢复driver，原CAN参数，**if9四秒RX+9704/TX0/error0**。

设备GET_STATUS可读；端点GET_STATUS EPIPE，halt仍未知，未CLEAR_HALT。没有USB设备reset、模块/控制器/相机重建。不能以重绑成功唯一断言故障根因。后原被动SDK59fresh，末六true、**99.4mm**、q与新A/张爪前相同；全窗rc2不改。末态是离散实际反馈，不是持续监测。

## 现在需要的下一步

已向用户请求：保持方块和棋盘格原位，托稳后按原熟悉示教方式切换到可手摆状态，把两指摆同一方块两侧，完成后告知。**未收到完成/实际夹紧事实，B尚无。** 不远程悬空失能、不让用户硬拖使能关节、不自动闭爪；不用旧观测q冒充B。无需再重连或重新张爪。

## 原件与冻结

`runtime_originals.tar.gz`：25原件120,588字节，含完整SQLite ROS bag、SDK各窗、日志、执行脚本和一次恢复。`runtime_manifest.json`每成员SHA回读通过；ELF探针仅home保留不入Git。`execution.json`/`interface_recovery.json`/`assessment.json`供直接阅读。8生产源及活动binary61c8e5d…保持，新A/heldout保留，未拟合/部署/改TF/TCP/靠近/门，物理成功0；Git仅本地。
