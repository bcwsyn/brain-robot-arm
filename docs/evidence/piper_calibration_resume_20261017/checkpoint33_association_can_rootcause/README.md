# checkpoint33：统一自动末段关联，并逆向定位CAN停流

用户明确批准按三步推进：局部统一关联，验证CAN连续反馈，再原入口实测；特别要求搜索资料、反查某个命令是否触发停流。代码回退 `70d6d12`，旧ELF和原件保存在 `/home/johnwick/brain_robot_logs/association_can_rootcause_20261017.QicLU9/`。

## 本轮最终结论（优先于下方调查计划）

1. **关联修复完成，实体未验**：代码已提交 `59d1c06`，65项实际C++方法测试0失败（rc0/5.701249秒），两target构建rc0/256.72144秒；两源home/canonical一致，活动ELF SHA5b435ecb…。仅原最终关联调用模式与对应测试，原10方法和5生产路径未变；三维仍消费原锁点，外部TCP/全自动验收未因此通过。
2. **CAN尚未根治，得到新的反事实证据**：第一段精确接口重绑后按原配置UP，ifindex14只得21帧便停，约180秒RX21/TX0固定；本轮没有控制/SDK/相机发送源，已观测USB CAN OUT为空，但最初usbmon丢13事件，不能精算未完成请求数或证明初期全部USB OUT均未遗漏。收到旧0x156/echo4回显，不是本轮新指令。只说明当前坏状态不需要新运动命令维持，不排除历史诱因/固件残留队列。
3. **与设备级复位对照后仍不恢复**：仅 `/dev/bus/usb/003/009` 的USBDEVFS_RESET rc0/0.721879秒，机械臂/全USB控制器未复位，未刷写/失能；can0 DOWN期间换独立USB观察，再原1Mbps/.75/qlen1000 UP。ifindex15的第二个约180秒窗：RX0/TX0，30个bulk IN请求已提交、0完成，无新增usbmon丢事件，无USB CAN OUT。说明不是只缺SDK解析，也不是当前内核没有接收请求；仍无法区分设备/虚拟USB交付与机械臂CAN上游静默。
4. **单次非运动查询有真实出站证据**：第二窗口结束后，按官方SDK `SearchPiperFirmwareVersion` 原定义，仅一次 `cansend can0 4AF#0100000000000000`，rc0。USB Bo2已捕获该ID/8字节并完成status0/length20；此后仍0个USB IN完成、无echo或版本反馈、netdev TX仍0。USB完成不等于CAN线上ACK，`cansend` rc0不当机械臂响应成功。没有使能、JointCtrl、MotionCtrl、Reset、MasterSlave或写固件。
5. **未盲清端点/未重置全控制器**：USB标准GET_STATUS读取81/02两端点均EBUSY，被内核占用拒绝，halt状态仍未知；未因此解绑、CLEAR_HALT或再复位。一次PyUSB导入发现未安装，未装包，改用本机头文件定义的标准只读ioctl；静态objdump有debug CRC警告，未把片段当本机精确源码证明。
6. **第三步原入口没有运行**：当前没有新鲜六轴/使能/开口反馈，不启动运动、相机或闭爪。真正初始触发命令仍未知，不能报告硬件坏/VMware唯一根因或“根治成功”。下一需要宿主最新vmware.log覆盖2026-10-17约17:24–17:33（UTC+08），按同刻USB证据继续反查；已查共享reference/附件无可用当前vmware.log，不再要求贴旧日志或无条件重连。恢复连续性后方可原入口验证本次关联改动。

两只读USB记录器均主动INT（约389.946秒、326.799秒），非自然900/600秒结束。所有控制/相机/采集/观察器均退出；确认全部bus读者0后仅卸载本轮新增usbmon模块，gs_usb仍在。当前实际机械姿态/使能未知，不把旧快照或SDK默认零当当前；没有Disable/ResetPiper。原SDK/驱动/脚本/TF/限位/碰撞配置未改。

观测器只按USB bulk事件解码CAN数据；控制S事件里的setup token不是通用status/length，不能拿原始占位字段`s/41`当返回状态或长度。第一段丢失限制已保留，第二段无新增丢失；时间是本机接收观察，非总线硬件精确时戳。原件和SHA、`run_result.json`、两180秒报告、唯一查询USB证据见归档。总诊断耗时未知，不宣称提速；历史推送审查未完成，仅本地提交、未同步GitHub。

下一名代理首条建议：先读取本目录assessment与run_result（归档内）及新宿主日志，**不要先重跑启动脚本或机械臂复位**。无新证据不重复两段已完成的零发送试验。

## 已批准最小修改

仅 `FreshFaceInsideJaws` 在原自动冻结目标细靠近阶段，复用 `ObserveLockedTarget` 已有的有界RGB补偿关联模式，与靠近口径一致。原锁定三维点/尺寸不更新，预测种子和时间不重置；同帧真实轮廓覆盖、三维两指捕获、反馈、精确TF、限位/碰撞/预算/0.5N·m均保留，预览和其他模式仍严格。只改CPP和实际方法测试，不新建运动入口。10个原方法和原entry/launch/两YAML/adapter逐项不变已核对；新增用例验证>40mm关联残差可进入原夹持计算，但实际点在两指外、覆盖失败、身份突变或预算耗尽仍拒绝。定向构建/回归中，未称实体成功。

## 逆向调查当前事实

- checkpoint32两次原始接收流分别在1792227410与1792227800附近停止，原守护和停止指令在后，不能倒因为果说守护造成最初断流。
- 两次总线停在ERROR-ACTIVE且接口计数不再增长，fresh SDK也停；仅SDK读线程退出不足以解释内核计数停流。当前USB电源control=on、autosuspend=-1000、runtime=active，根盘59%/31GB可用，bus-off/restart计数0。这些有限事实不证明物理链路永久正常。
- 本机6.8.0-138 gs_usb历史有错误长度/echo/xHCI事件，但32两次停流附近没有新内核错误行；不能把16:33短帧和更早xHCI错误冒充16:56/17:03同一事件。厂商SDK issue109与本机现象不完全相同：其bus-off/线程停，不能直接套用。
- 实际SDK使用can_encapsulation_v0_4_0，两分离套接字 `local_loopback=False`。旧candump没有本机控制帧，**不等于没有发送**。0x1C0..1C3来自接收路径，当前未核实其具体协议语义，不能误标为“本机最后发送的命令”；初步称反馈已在此收窄。需直接USB OUT证据补齐。
- 仅加载usbmon观测模块，不替换驱动、不刷写任何固件。只读脚本 `observe_usb_can.py` 限定bus3/device009，不保存相机或其他设备数据；记录USB OUT的CAN ID/末20帧及接收URB完成状态/未完成请求数。它本身不发USB请求或CAN帧。开始前0事件不证明接收URB原本为0，因为未观察到既有请求的提交。

## 区分原因的试验

构建结束后，在全部控制/相机源退出状态，单次精确gs_usb接口恢复并原固定can0配置，然后观察180秒，**不启动SDK初始化/运动/相机、不发CAN控制帧**。USB观测同时核对零CAN发送和RX增长；若零TX仍停流，排除本次运动命令作为必要条件；若持续，下一再对照相机与原入口负载，不能立即宣称根治。若完成请求出错并不再补充，偏向内核URB池；若请求仍挂起但无完成，问题在USB交付路径/设备侧，需进一步证据。保留观测丢失/监测开销限制，不仅凭重连成功定根因。

## 上游资料与适用限制

- [PiPER SDK issue109](https://github.com/agilexrobotics/piper_sdk/issues/109)：用户报告CAN错误后线程退出及恢复缺失；维护者建议isOk判断无数据。它不是本机ERROR-ACTIVE/内核RX冻结的充分解释。
- [Linux v6.8 gs_usb源码](https://github.com/torvalds/linux/blob/v6.8/drivers/net/can/usb/gs_usb.c)：接收回调对错误完成可能不重提交URB；上游基线不是Ubuntu138精确二进制的逐行证明，需实际USB证据。
- [candleLight issue207](https://github.com/candle-usb/candleLight_fw/issues/207)：重USB负载时设备端列表损坏；该案例主要是TX停而RX仍可用，与本机全RX停不同，只作候选。不得据此刷写适配器或机械臂。
- [Broadcom虚拟xHCI说明](https://knowledge.broadcom.com/external/article?legacyId=2041591)：虚拟xHCI支持多种USB速度，并非USB-CAN必须改2.0。旧Workstation9兼容文章不能当当前版本特定故障修复；不因此再改VM兼容性/重置整个控制器。

当前只有关联离线改动和只读调查；新鲜反馈、连续性、原入口实体结果均待。每步分账，诊断总耗时未知，不承诺“搜索到类似问题=已根治”。历史推送审查尚未完成，仅本地记录，不称GitHub已同步。
