# checkpoint37：新接收请求已到Windows，仍无数据返回

## 结论

用户回复“已开始”后，在已启动的Windows采集窗口内，仅将`can0`按原配置down/up一次；无CAN控制帧、无版本查询、无机械臂运动。双方记录均完整：来宾旧30读请求取消、新30读请求提交；Windows UCX也取消旧30请求并提交新30个EP81读请求，新请求在宿主剩余约51.287秒窗口内没有完成。**本轮“新接收请求没有转交到Windows USB栈”不符合证据，但未证明适配器损坏，也没有完全排除宿主控制器/USB传输路径；根因未定、没有根治、没有原入口实体复测。**

| 观测层 | 实际结果 | 限制 |
| --- | --- | --- |
| 来宾usbmon，30.000259秒 | 旧IN完成30，均status=-2/length0；新IN提交30，末pending30；成功接收0，CAN OUT0；text_lost0 | down导致的旧请求取消不是恢复数据；新请求长度24字节 |
| Windows UCX，180.027075秒 | 旧IN取消30，URB 0xc0010000/NTSTATUS 0xC0000120；新IN提交30，30个唯一请求身份，后续匹配完成0 | 新请求长度32字节，不因VM两侧长度不同就断言损坏；不要求普遍30:30 |
| 目标USB EP0 | 4组control提交/完成，完成URB status0/NTSTATUS0 | 是USB控制传输成功，不是CAN ACK；HeadersBusTrace无payload，不能直接验证MODE结构内容 |
| can0 | ifindex15/USB3-2:1.0前后相同，1Mbps/sample-point .75/qlen1000/原模式相同；RX0→0、TX0→0、tx_dropped0→2 | 2个丢弃保留，不隐藏；没有新CAN OUT，不能将该计数直接当本轮发了2帧，也不凭它定位根因 |

Windows EP0 setup依次为MODE(bRequest2/OUT8)、TIMESTAMP(bRequest6/IN4)、BITTIMING(bRequest1/OUT20)、MODE(OUT8)，与Linux gs_usb停通道/启动流程相符。通道停启不是完全只读：驱动会停适配器CAN通道再启动；**不是ResetPiper、不是USBDEVFS_RESET、不是内核重绑/全控制器重置**。USB control IN也成功，不能把目标称作整个USB设备彻底无响应；bulk数据通路和物理CAN仍须分开。

## 时间、完整性与原件

- 宿主ETL：2026-10-17 **18:04:48.549063–18:07:48.576138 UTC+08**，1285记录；EventsLost0/BufferLost0。Windows脚本已实际完成自动转换，非仅静态检查；XML完整闭合并全量解析，记录数与ETL一致，不需用户再次复制/转换。
- 来宾down调用18:06:57.355112–.416908；up调用18:06:57.416925–.430620，均rc0；观察器18:06:57附近开始，30.000259秒自然rc0。原配置相同不代表机械状态新鲜。
- 宿主旧取消墙钟18:06:57.2338109–.2340253，新提交18:06:57.2879758–.2891997；**先旧取消、后新提交**。新请求身份与旧取消身份集合交集0，未把旧取消计作新读完成。最后新提交至ETL结束51.286937秒，窗口内无新读完成。
- 沿用36的显式同文件Header墙钟→UTC锚定：原生XML仍带不一致的`+07:59`后缀。两机时钟未标定，宿主记录比来宾up早约128ms不当负延迟。Header脚本的历史字段名`query_utc`在此明确表示**can0 up调用时间**，没有发CAN查询。
- 来宾私有原件：`/home/johnwick/brain_robot_logs/receive_queue_etw_20261017.vlv28zs4/`。期间普通用户读取尚未移交所有权的root观察目录曾permission denied，观察未受影响；完成后正确移交所有权，不能当设备错误。
- 宿主原始ETL/XML/schema/summary：`/mnt/hgfs/ub/log/PiperUSB_Queue_14231_16374/`，Git忽略，不复制到公开证据。大小与四个完整SHA256见[assessment.json](assessment.json)。公开仅目标去身份摘要、控制setup字段/返回码；无宿主指针、串码、其他USB负载。

精确操作和原ip快照见[queue_cycle_result.json](queue_cycle_result.json)；全目标bulk摘要见[host_assessment.json](host_assessment.json)，控制setup与唯一身份计数见[host_queue_detail.json](host_queue_detail.json)。观察器只读，但本次通道停启已明确获批。68个来宾USB事件/text_lost0；所有bus读者0后仅卸本轮加载的usbmon，rc0。无SDK初始化、ROS/相机/控制器启动、Enable/Disable/JointCtrl/Reset/刷写或USB拔插；原65项关联回归及生产部署保持，未重复构建充当实体结果。

离线复核复用35的`inspect_etl_header.py`与36的`analyze_host_xml.py`（未改源码）：以本目录`queue_cycle_result.json`的`up_before_utc`作为历史`query_before_utc`参数，读取同宿主ETL/XML，按目标描述符/端点映射匹配。报告将bulk相对时间字段重命名为`relative_to_guest_up_s_not_latency`并更正本实验限制；与先前“唯一OUT查询”解释不同。30条新IN均32字节/URB pending0x40000000，旧取消均0字节/上述取消状态；新IN0成功完成不是通过词语搜索得到。

实际再次全量解析与归档host_assessment全部保留原生字段一致；5份JSON解析、原配置/零CAN/清理断言通过，`git diff --check`通过，宿主原件Git忽略验证通过。最后精确进程查询无piper_single_ctrl/cansend/cangen；组合诊断命令的末rc1来自`ps -C`无匹配，不是XML复核失败。

## 下一步与停止边界

已经补上36缺失的“接收队列建立时的宿主证据”。当前不能仅修ROS/SDK缓存或重复同一down/up来解决，也不能据此直接关闭VBS/Hyper-V、切USB控制器或刷固件。宿主已接收请求仍不等于物理链路产生了CAN数据，初次停流是否受历史命令触发也未证。

下一有判别性的建议是**同一适配器/同一CAN线在原生Linux（非VM、非WSL）上只接收对照**，或使用已知正常的独立CAN观察设备核对总线是否发帧；这涉及新的现场设备/主机切换，需要先确认用户具备条件及机械支撑/供电安排，**尚未授权、尚未执行，不要求用户现在断电/拔线/重启**。先问是否有原生Linux电脑或Ubuntu启动盘，再给对应最短步骤。无新鲜机械状态，原一键、闭爪/抬升/回位仍不执行；正式标定与完整一键目标没有缩小或完成。

来源：[Linux v6.8 gs_usb](https://github.com/torvalds/linux/blob/v6.8/drivers/net/can/usb/gs_usb.c)用于识别MODE/TIMESTAMP/BITTIMING及停启行为，不冒称精确Ubuntu内核二进制；[微软NTSTATUS表](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref/596a1078-e883-4972-9bbc-49e60bebca55)确认0xC0000120为取消，不当新读故障。依仓库PiPER/summary-first技能，只做本轮有新条件的有限对照；生产程序/安全门未改。诊断总耗时未知，观察器时间不是总诊断时间。

本轮基线commit `a4451c8`，main/origin=`https://github.com/bcwsyn/brain-robot-arm.git`。历史全部待推送提交的隐私/大文件审查尚未完成，复用既有同步阻断，不自动push或改写历史；本轮仅本地提交，未同步GitHub。
