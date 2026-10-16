# CAN已由代理软件恢复：精确接口重绑成功，无需本次宿主人工重连

2026-10-16 23:58，基线`3e8adc2`（包含994688c实体断点和随后独立技能更新）。用户明确要求“自己查找资料先尝试解决”。本轮没有运动、开闭、使能、失能、机械臂复位或生产代码修改；不自动扩大成候选抓取。**此前“这次必须人工宿主重连”的判断过早，现由本轮实际成功结果更新；用户无需执行此前的重连请求。** 不把一次恢复当主动运行永不再掉线。

## 实际结果

- 初始新增skill的counter_probe独立4秒：同boot/ifindex3，RX/TX增量均0；USB-CAN仍为1d50:606f、`3-2:1.0`、`/dev/bus/usb/003/003`，接口UP/ERROR-ACTIVE/1Mbps/.75/1000。`initial_observation_transcription.json`明确是从终端输出转录的选定值，不冒充原始日志逐字节捕获。
- `vmware-toolbox-cmd device list`真实rc0/0字节，未提供可精确控制USB-CAN的设备名；没有猜RPC/设备名、改VMX/宿主安全设置或动相机。只核对共享目录有限范围，未发现可用当前宿主VMX/log，旧13:23宿主日志不作本次23:31证据。
- 初次只读USB GET_STATUS：设备控制端成功rc2；端点0x81/0x02均EBUSY/errno16，说明查询被驱动所有权挡住，端点halt是unknown，不是false，也不是因sudo失败（sudo -n true为0）。
- 在确认无控制owner且精确身份未变后，**一次**只解绑`/sys/bus/usb/drivers/gs_usb`里的`3-2:1.0`，读取端点，再在finally重新绑定。没有USBDEVFS_RESET、模块卸载/重载、xHCI/Hub/相机解绑或向机械臂发送CAN数据帧。
- 释放驱动后，两端点GET_STATUS返回EPIPE/errno32、halt仍unknown；**没有执行CLEAR_HALT**。该EPIPE是本次控制请求失败，不能直接解释为bulk端点暂停或故障根因。程序顶层rc0只表示逐项查询结束，具体查询错误在JSON内，不能当全查询成功。
- 精确rebind rc0；原USB设备bus/dev身份不变，netdev由ifindex3重建为4。只激活新DOWN接口至原1Mbps/sample-point .75/txqueuelen1000。4.027秒探针新接口RX增长**9708**、TX0，`receiving:true`，全部命令rc0。整个恢复窗口4.488秒，包含4秒观察，不是宣称整轮仅4秒。
- 随后原被动SDK6秒取得**58fresh**，末q=`[-.049872396,1.652784112,-1.009274952,.044953188,.778944376,.088894624]`rad、末六轴使能true/速度0，夹爪**25.7mm**/使能true/故障false；高速100Hz/关节200Hz是SDK聚合率，不证明每轴连续率。整个SDK静止质量rc2（2个非零速度样本，q峰峰0），没有改门、重复采到通过或用末速度0替换全窗rc2。
- 后续同新ifindex4的被动快照RX再增446156、TX仍0，进一步证实不是只有枚举/一帧；这些离散端点不证明全时无间隙。绝不跨旧3/新4相减计数或将计数重置当零接收。

## 资料依据与判断边界

[Linux 6.8 USB API](https://docs.kernel.org/6.8/driver-api/usb/usb.html)区分GET_STATUS与只针对确实halt端点的清除；[USBFS实现](https://raw.githubusercontent.com/torvalds/linux/v6.8/drivers/usb/core/devio.c)涉及接口所有权核验。它们支持先读后有条件处理，而不是见停流就盲清所有USB端点。本次没有取得有效halt位，清除分支没有触发。

[gs_usb v6.8](https://raw.githubusercontent.com/torvalds/linux/v6.8/drivers/net/can/usb/gs_usb.c)的收发与接口生命周期给出了重建接收上下文的依据。这里只是上游参考，不冒称字节等同本机Ubuntu6.8.0-138模块（srcversion8816C9DF18E27FB66F64D7D）。实际证实的是此状态下“精确接口释放/重绑＋固定配置激活”恢复了数据；不能唯一确定是URB、设备队列、虚拟透传或其他环节，更不能说已经证明设备曾halt或机械臂硬件坏。

[VMware Tools官方源码](https://github.com/vmware/open-vm-tools/blob/master/open-vm-tools/toolbox/toolbox-cmd.c)、本机12.3.5 help/list与[官方USB连接说明](https://knowledge.broadcom.com/external/article/343950/automatically-connecting-usb-devices-at.html)用于核对可用控制入口，不编造任意来宾USB重连RPC。[官方Workstation排障](https://knowledge.broadcom.com/external/article/315312/problems-using-some-usb-devices-in-a-vir.html)的quirks/重启方案未自动应用，不修改VM硬件或宿主注册表/安全功能。

历史guest reset/模块重载失败原件仍保留，不改写成成功；它们也不能推成“所有新停流状态永远不可能软件恢复”。本次差异是先证实控制端仍响应、接口占用阻止状态核验，再在所有实体源已退出时对单一接口做一次有边界实验。不是恢复循环，不把普通UP或无新内核日志当稳定。

## 下一步从哪里继续

本轮没有重新张爪/靠近/搜索。新鲜夹爪25.7mm，距原25mm空夹目标约0.7mm，原EMPTY判据容差0.3mm；因此不能补写“缓闭已完整通过/夹住”。最后实际新目标响应尚未实测，不凭这个差直接改零点、力矩或容差。已有994688c的悲观25.7mm模型负例可复用，避免再编相同模型或盲重做全张爪。

接续先沿新鲜实际末态核对原缓闭收尾，不重走观测/SEARCH、不用旧25.8mm帧，不重采标定或恢复腕部Octomap。RGB-PnP任务参考仍未采用。确需新的局部控制改动/动作时遵循当前用户自主推进许可的原范围与修改前具体说明，不把本次CAN恢复变成默认自动重连/自动使能恢复运动。

本轮没有构建/部署生产程序。`unchanged_production.json`核对原executor/launch/入口/任务/检测/adapter/driver及原缓闭头文件/测试与活动副本，binary仍61c8e5d185a0778960f591cd63dc35fa731db40e1f4989a6999db327d1996cf5。所有临时探针均退出，未启动driver/MoveIt/Servo/相机；没有复位/DisableArm或需额外撤销的配置，已恢复原CAN参数。

## 原件、验证与复现限制

- 运行根`/home/johnwick/brain_robot_logs/piper_can_recovery_review_20261016.cXdIhH`。14原件121998bytes/逐字节SHA回读，原SDK/恢复逐步骤/源码/官方链接保留；ELF仅home、原件不删除。README/.gitattributes/manifest是额外说明文件。
- `endpoint_status.json`来自初版只读探针；归档最终C源码增加了显式“仅确认halt才清除”选项，不能说两版源码字节相同。最终版本执行了本次接口实验，没有任何clear触发。编译`gcc -std=c11 -D_POSIX_C_SOURCE=200809L -O2 -Wall -Wextra -Werror`通过，实际查询/重绑/接收结果为真机接口级验证，不是机器人运动成功。
- 新skill的两个助手实际用于计数、限定命令、日志/JSON字段；`error_words`匹配JSON的`error`字段不当故障数，始终看原rc/errno和语义。原观察窗口未缩水，无无限candump/echo、没有为省输出删证据。
- 仅明确恢复步骤4.488秒、SDK wrapper6.568秒可测；搜索/审阅/编译等未完整单独计时，不造总提速。有限wrapper没有超时/强杀，SDK子rc2照存，不当零样本。
- **归档工具源码仅供审阅，不要直接在Git证据目录执行并覆盖原件。** 真需复现应先复制到新的私有runtime目录，重新核实USB身份、控制源全部退出、权限与当前接收状态；此脚本只匹配本次3-2:1.0，不自动猜其他设备。已健康链路不得拿它作巡检反复重绑，进行中机械臂不得直接重绑/自动恢复动作。
- Git仅本地，原远端分叉/历史发布审查不变，不推送、不纳入846项无关dirty或原始宿主私有日志。本轮人工重连请求已解除，不再继续等待它。
