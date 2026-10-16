# 新B准备未张爪；单端口重建后未枚举，控制器级范围待批准

2026-10-17，基线49b1ce1。用户已明确“已到现场，可以配合”，并说明原手摆方式是“托稳后手动切换失能摆位”；不再等到场确认。但这两句不是已实际失能、夹紧或方块未移动的事实确认。新A仍是checkpoint01的60/60合格候选，没有新B，不变更原5fit/1heldout或标定验收。

## 实体准备结果

初6秒原只读SDK rc0、59fresh/六true/速度0、夹爪25.7mm、实际q保持上一轮。动作前[清单](motion_brief.json)记录原位100mm张爪、六轴目标保持当前q、原限位及标称0.5N·m。复用历史open-only工具，仅更新当前SHA基线、日志与包装器路径/本次授权描述；原driver和原adapter，不另写控制器或生产入口。

原10秒SDK有既有3秒静止子窗（整窗rc2如实存），启动原driver/adapter后，/enable_srv true返回False，driver记录feedback lost。未arm、未发100mm请求，包内SQLite独立计数确认**关节指令、夹爪请求、臂轨迹均0**。不能说已张爪、失能、夹紧或零物理风险；使能服务本身及driver启动可有CAN协议帧，不能说整轮CAN TX为0。wrapper rc2/24.338秒，driver按旧工具2秒退出宽限后−9，非全部优雅退出。所有本轮实体源已退，没有DisableArm/Reset/刷写、闭爪/抬升/观测/搜索。

历史open-only工具没有指定原驱动已有的p4_gentle_gripper=true，默认是false。本次没有夹爪命令，因此未触发那个默认零目标清错握手；**不能把此参数遗漏说成CAN停流根因**。未来重试必须复用当前原入口已有的true参数及真实反馈握手，避免旧工具默认值；不需要改driver源码。本轮没有实际重试或发送该握手。

## 已做的不同层级恢复，失败保留且不循环

| 动作 | 结果 | 恢复/边界 |
| --- | --- | --- |
| 新停流核验 | if4四秒RX/TX增量0，driver反馈丢失 | 不是普通链路巡检或SDK默认值；初counter值来自工具终端，不冒充另存原件 |
| 复用已验证精确接口重绑 | if4→5，重绑/固定1Mbps/.75/1000激活成功，四秒RX0 | 无控制owner；端点halt未知/没有clear_halt；本次没恢复，旧成功记录不改写 |
| 仅3-2设备authorized0→1 | if5→6，重新授权成功，四秒RX0 | 不动全局authorized_default；finally恢复authorized=1，无臂命令 |
| 仅CAN的usb3-port2 disable→enable | 内核移除device3-2，10秒未重新枚举 | port启用恢复、其他USB身份不变；peer4-2无设备，相机位于port4；不重载Hub/xHCI |
| 后续原目标复核 | device3-2/can0仍缺、内核只有本轮disconnect，无待完成枚举证据 | 没有因为观察超时就重新运行恢复；只复查同一目标状态 |
| 只读根Hub port2状态 | [raw03010000](root_port_status.json)：connected/enabled/power均true，change0、Linux无子设备 | GET_PORT_STATUS，不是Hub/机械臂Reset；虚拟端口已连接不等于Linux设备已建立 |

**当前设备节点消失发生在本轮端口重建后，不能归责为用户没插或没恢复接口。** disable写成功但读回0，虚拟供电/事件语义未完全确认；本轮不是已证明物理断电重置了USB适配器。所有可逆设置已恢复：设备授权在移除前为1、端口disable=0。没有改相机/Hub/控制器设置，不能保证本轮Linux端口重建等同宿主VMware断接。

新内核另有精确接口重绑时一次Unexpected unused echo id0；可能是旧发送回显，不能据此唯一确定全部停流根因。相关原日志、各步rc、身份和USB差异都在归档内。

## 官方依据与没有做的动作

- [Linux设备授权接口](https://cdn.kernel.org/doc/html/latest/usb/authorization.html)支持单设备授权开关，不保证恢复任意USB故障。本轮仅3-2，无全局安全设置修改。
- [Linux端口disable接口](https://docs.kernel.org/6.0/admin-guide/abi-testing.html)说明端口可用性/供电语义取决于设备；本轮实际读回与枚举结果分别记录，不把写成功当恢复成功。
- [v6.8 port.c](https://github.com/torvalds/linux/blob/v6.8/drivers/usb/core/port.c)及[hub.c](https://github.com/torvalds/linux/blob/v6.8/drivers/usb/core/hub.c)用于解释端口事件：当前USB2端口单独C_RESET不会直接设置connect_change，因此没有再盲做普通port RESET、USBDEVFS_RESET或重演模块/固件实验。上游源码是参考，不冒称与本机Ubuntu二进制完全一致；完整参考源码仅留home，未提交。

用户对宿主USB重连回复“你自己解决，我无法操作”，不是已完成重连。尚未改VMX、宿主注册表/安全、PCI/xHCI、整Hub或相机；没有猜VMware RPC或外部主机凭据。

## 下一可用方案需要明确扩大范围

只读已定位VMware虚拟xHCI0000:03:00.0，class0c0330/vendor15ad:077a、roots usb3/usb4。其下除缺失CAN外有相机、Hub及虚拟USB HID，未见USB存储类。重绑该控制器会临时重连这些设备，因此**超出此前只动USB-CAN、不动相机的范围，已请求明确批准，尚未执行**。不需要用户操作宿主窗口；批准后代理可做一次精确控制器重建/finally恢复，重新核验CAN和原相机身份，仍不自动运行抓取或失能。拒绝/未答前不自行扩大。

当前新鲜姿态/使能/开口未知，只能引用停流前末值，不能用旧六true、25.7mm或SDK默认零值继续动作。请保持方块/板不动，暂不切换失能或手摆；CAN恢复后再沿原示教流程完成新B。原A、旧02/07、原配对计数/生产冻结不变。

## 证据、回退与隐私

[assessment.json](assessment.json)、[接口结果](interface_rebind.json)、[端口结果](port_reenumeration.json)、[根端口只读状态](root_port_status.json)。[归档](runtime_originals.tar.gz)/[清单](runtime_manifest.json)：32成员31,623bytes逐成员SHA回读；原SDK、SQLite bag、全部失败/源码/参数/命令均保留，无ELF。recovery02报告中一段完整ps参数可能含无关隐私，**只对这一字段做明确脱敏**，原字节SHA及私有路径留证，不能称该成员无损；原私有文件未删除，其余成员原字节一致。

冻结规范/活动8项源码、原binary61c8e5d…再次核验不变，没构建/部署生产或改TF/TCP/门/限位。Git仅本轮文档和独立证据、本地提交，不推送，不纳入840项既有tracked改动。恢复探针不是安装的自动重连服务，不在活动动作中自动恢复轨迹。物理抓取成功仍0。
