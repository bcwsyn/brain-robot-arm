# checkpoint33：统一自动末段关联，并逆向定位CAN停流

用户明确批准按三步推进：局部统一关联，验证CAN连续反馈，再原入口实测；特别要求搜索资料、反查某个命令是否触发停流。代码回退 `70d6d12`，旧ELF和原件保存在 `/home/johnwick/brain_robot_logs/association_can_rootcause_20261017.QicLU9/`。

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
