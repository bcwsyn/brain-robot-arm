# checkpoint36：Windows原生XML确认查询出站，接收请求的宿主建立时刻仍缺

## 结论

用户“转换完成”后，实际读取原共享目录的usb.xml（61,708,508字节）、usb_schema.man与usb_summary.txt。Windows原生转换和35容器扫描均为24,053记录、EventsLost0/BufferLost0；不是只检查文件存在。原始宿主文件全留Git忽略目录，不复制到公开证据。

已用VID/PID **1d50:606f** 的USBXHCI设备描述符唯一识别USB-CAN（一个设备、三次rundown快照），再用同设备UCX端点rundown将PipeHandle映射为EP02/EP81；不是拿相机EP81或“全局有流量”代替目标设备。

| 层级 | 此次证据 | 能证明什么 |
| --- | --- | --- |
| 来宾35 | 唯一0x4AF只读查询，Bo2提交/完成各1，20字节、status0 | 来宾确实提交了该CAN内容，不能当CAN线上ACK |
| Windows UCX | 目标EP02唯一提交/完成，长度均0x14=20；相同IRP/URB/Pipe身份，完成URB status0、NTSTATUS0；同宿主时间差约0.2ms | 出站并非只有来宾虚拟完成；Windows USB栈也完成了相应传输，但HeadersBusTrace无CAN负载，按唯一目标/长度/时段关联，不能声称宿主直接解码0x4AF |
| Windows目标EP81 | 三分钟窗口中新增IN提交0、IN完成0；其他设备仍有11618组bulk/interrupt提交与完成 | 目标接收没有新增完成，不是简单ROS/SDK解析问题；但接收池早于17:44采集启动，0新增提交**不能证明Windows没有既有读请求** |

目标并无窗口内断开/创建等新增事件；三次rundown不是三次USB重连。是否最初某运动命令触发、VMware漏转接收请求、适配器固件/物理CAN上游静默仍未分清，**没有根治，也没有第三步实体实测**。当前实际姿态/使能/开口无新鲜证据，不根据旧值操作。

## 时间、解析限制和复核

原生XML的SystemTime字符串带`+07:59`后缀，但其17:44:27.480158墙钟对应同ETL Header的09:44:27.480158Z。直接按该后缀转换会引入1分钟偏差。本分析明确以**同文件首Header墙钟→35的ETL UTC Header**作固定锚定，不改任何运行时钟/生产TF。宿主OUT提交/完成墙钟分别17:46:34.954769900、17:46:34.954969800；Python3.10精度截至微秒，约0.2ms。它比来宾查询17:46:35.058548早约104ms，跨时钟偏差未标定，不能把这个差当负转发时延或断言查询顺序错误。

`analyze_host_xml.py`以defusedxml流式读取整份本机原生XML，限定<=128MiB，正向识别设备/管道/方向/相同请求身份/全量数目后只输出去身份摘要，不导出宿主指针、串码、其他设备负载。可执行复查：

```bash
PIPER_ETL_PY=/home/johnwick/brain_robot_logs/host_etw_sync_20261017.DlAUq1/etl_venv/bin/python
"$PIPER_ETL_PY" analyze_host_xml.py /mnt/hgfs/ub/log/piper_host_etw_20261017_DlAUq1/usb.xml \
  --header ../checkpoint35_host_etw_sync/etl_header_summary.json \
  --guest ../checkpoint35_host_etw_sync/query_result.json --output NEW_PRIVATE_REPORT.json
"$PIPER_ETL_PY" test_host_xml.py -v
```

实际全量分析rc0，当前源码重跑与assessment.json完全一致；5个诊断单元测试通过（0.015s内部时间），涵盖原生十六进制/9位小数、同请求关联/显式锚定、方向错误/管道缺失/记录数不一致拒绝。这不是机器人执行门，也不是原65项抓取回归或实体验收。

初次创建新证据父目录被文件工具拒绝，明确mkdir后重试；mountpoint只说明ub子目录自身不是挂载点，不当共享失效/设备问题。初次Python3.10拒绝9位小数，已补转换；测试又发现1位小数兼容性问题，修复统一归一并保留负例。另一次尝试在原ETL未正确定位扩展区时直接找目标前缀返回空，**不当宿主无传输证据**，结论全部以Windows原生解码的描述符/请求为准。未改安装包源码、ROS/SDK或机器人生产代码。

原始文件SHA256：

- ETL：ceab9923a6d9f32091dfef9ae3c427995a44ad7caf6077e9d2ac7f8c23db97d5（35已记）
- XML：a86669fd8f458f3a61b18b5e600574cd1d21e4a231569c9c632d0c1f6e461440
- schema：8e5452cb5a1d83a3f0f1f070497b079cf855946bc31f4f53da4bbe9a3275cc63
- summary：4a46ddbb3be315349713b4bd21214586d45f0ebe7b846d573223a1582c1b6048

## 下一次只做有判别性的接收队列建立对照（尚未执行）

新资料说明仍缺“接收队列建立时的宿主记录”。已准备[Windows原生采集CMD](../../../../brain_robot_arm/scripts/capture_piper_host_usb.cmd)：用户管理员终端启动后立即显示READY，唯一会话/全新目录，3分钟独立自动停止、ETL循环上限64MiB，再自动原生转换XML/schema/summary并直接保存在共享`log/PiperUSB_Queue_*`（Git忽略）。它不改USB驱动/VM/VBS/执行策略，无下载、无CAN或机械臂指令；本机无Windows解释器，**仅静态范围检查通过，Windows运行尚未验证**。若设置失败会只清理自己已创建的会话；若用户关窗口，-rf仍限时，但转换/配置清理可能需要后续人工收尾，不能保证强制关闭仍自动导出。

用户回复READY后，来宾先开限定USB记录，再仅一次`can0 down/up`按**原配置**重建CAN适配器通道/接收队列，观察新增读请求与宿主UCX提交/完成/取消/错误。**不拔插USB、不重绑内核/重置全控制器、不ResetPiper/刷写/使能/运动，也不再发0x4AF**。CAN down内部会停适配器CAN通道（区别于机械臂复位），不得掩称完全无状态变化。此新条件用于定位请求交付，不把重启后暂时恢复当根治。

宿主可能聚合来宾URB，不能强求30:30；须看目标EP81是否有合理对应的建立记录，再分析完成/取消状态。若来宾新提交而宿主无对应（并核其他事件与采集覆盖有效），继续查VM转交；若宿主已有读请求但不完成，则转查适配器/CAN上游，不在ROS加缓存/忽略反馈掩盖。若恢复反馈，仍需真实连续性验证后才能原入口。当前没有执行此对照，未把计划算成功。

参考：[Linux v6.8 gs_usb源码](https://github.com/torvalds/linux/blob/v6.8/drivers/net/can/usb/gs_usb.c)中open设置ERROR_ACTIVE、提交接收URB、可选BERR报告和GET_STATE；说明软件状态/错误计数零不是独立的物理CAN健康证明。它不是Ubuntu6.8.0-138精确二进制源码；本轮未启用BERR或改任何CAN模式/参数。[微软Logman](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/how-to-capture-a-usb-event-trace)与[tracerpt](https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/tracerpt)支持只记录头和离线转换。总诊断耗时未知；35提交cfa384b，本轮仅本地提交，未同步GitHub。
