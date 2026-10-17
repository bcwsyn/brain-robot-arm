# checkpoint35：用户开始宿主跟踪后，同步一次非运动查询

## 宿主文件已收到（最新，替代下方等待状态）

用户已回复“已复制”，共享目录实际取得`usb_000001.etl`（7,004,160字节；SHA256 ceab9923a6d9f32091dfef9ae3c427995a44ad7caf6077e9d2ac7f8c23db97d5）。隔离解析确认日志17:44:27.480158–17:47:27.508329 UTC+08，180.028171秒，覆盖17:46:35查询；共24,053个容器记录（24,051个USB事件），文件头EventsLost0/BufferLost0，事件实际范围末17:47:17.705170。0丢失是ETW头部报告，不替代目标请求级验收。

Linux没有原生tracerpt/现成ETL模块；仅私有DlAUq1/etl_venv安装官方PyPI来源的dissect.etl3.14、dissect.cstruct4.7、dissect.util3.24、defusedxml0.7.1，未改系统/SDK/ROS或生产源码。初次直接API遍历把GUID字节序/Id与opcode及manifest差异暴露出来；按Windows GUID/Event Id修正选择后，自带USB manifest仍编译失败（AnsiString/HexInt32，40.721秒扫描），不把解码失败当USB无事件。本机尝试过将parser对象当实例读取_values导致AttributeError，已按实际header属性纠正；均是离线工具问题，不是设备错误。

`inspect_etl_header.py`只走容器/事件头，不调用故障payload解码；汇总为etl_header_summary.json，可复查范围/总数/丢失/3个实际USB provider。**宿主目标IN/OUT的请求状态尚未成功解码，不宣称VMware已被排除或确认根因。** 已核实[Fox-IT官方解析库](https://github.com/fox-it/dissect.etl)与[微软tracerpt说明](https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/tracerpt)。下一唯一需要用户在Windows离线转换已有ETL，不重采/重连/再查询：

```powershell
$piperShared = 'C:\ub\log\piper_host_etw_20261017_DlAUq1'
tracerpt "$piperShared\usb_000001.etl" -o "$piperShared\usb.xml" -of XML -export "$piperShared\usb_schema.man" -summary "$piperShared\usb_summary.txt"
```

只产生原共享Git忽略目录中的离线XML/schema/summary，无新实时采集/设备动作；不加-lr把未知schema强行最佳猜测。下一收到“转换完成”先读新文件与目标映射，不重新发版本查询。原ETL和XML等全宿主资料不得Git，公开只保留去身份结论/容器摘要及目标CAN限定证据。实际机械状态仍未知，CAN根治/实体任务未完成。

## 本轮结论

用户回复“一开始”，按上下文作为“已开始”处理，并立即说明这一解释；Windows ETW是否实际成功启动、是否覆盖下述时刻仍须收到ETL核验，不冒称已经宿主/来宾双侧证实。

北京时间2026-10-17 **17:46:35.058548**（09:46:35.058548Z），只执行一次官方SDK定义的版本读取：`cansend can0 4AF#0100000000000000`，rc0。同步限定USB-CAN观察20.000338562秒：USB OUT端点02提交1次、完成1次（status0/20字节），已解码0x4AF/DLC8/01加7个零；USB IN提交/完成新事件均0，can0 RX/TX均0，ifindex15保持，ERROR-ACTIVE及bus-off等错误计数0，不能当反馈正常或CAN线上ACK。

这次没有恢复/重绑/设备复位或SDK初始化。USB接收请求在本轮观察开始之前已存在时，其提交对新观察器不可见；**本轮pending_count0不等于内核接收池0**，不推翻33的30请求证据。无接收完成意味着没有新鲜实际姿态/使能/开口，第三步原一键不能启动。初始触发命令与设备/VM/CAN上游根因仍未知，未根治。

## 身份、观察边界和收尾

- 操作前核验1d50:606f、USB bus3/device009、3-2:1.0→can0/ifindex15，原1Mbps/.75/qlen1000保持；无竞争控制源（进程搜索曾匹配搜索自身命令行，不当机械臂进程）。
- 复用33已核对的`observe_usb_can.py`，`--seconds 20 --device 009`，只保存该USB-CAN数据，不保存相机/其他设备数据；不重新跑180秒。宿主新采集是这次再次唯一非运动读取的判别条件，不是无新条件重复恢复。
- 准备09:46:34.705570Z至收尾09:46:55.162515Z；观察器自然20秒结束rc0，不是外层超时或主动终止。usbmon全局events2/text_lost0；全部bus nreaders0后仅卸载本轮新增usbmon，rc0。原gs_usb/USB控制器不变。
- 0次Enable/Disable/Motion/JointCtrl/闭爪/ResetPiper/主从/固件写入，0次USB复位/重连。没有相机或抓取入口运行；65项关联离线测试与59d1c06继续复用，不再次构建充进展。

## 原件与宿主交接

来宾原件：`/home/johnwick/brain_robot_logs/host_etw_sync_20261017.DlAUq1/`，含完整query_result.json、限定USB JSONL、observer_stdout.log。本目录保存前两项副本，只含任务目标适配器，不含宿主整份日志。

已创建并以`git check-ignore -v`核实共享接收目录：`C:\ub\log\piper_host_etw_20261017_DlAUq1\`（来宾`/mnt/hgfs/ub/log/piper_host_etw_20261017_DlAUq1/`），由`.gitignore:20 **/log/`忽略。**宿主原ETL及其中其他设备信息不进Git，不自动公开**。

已请用户在原Windows PowerShell窗口执行：

```powershell
logman stop -n $piperTrace
logman delete -n $piperTrace
Copy-Item -Path "$piperDir\*.etl" -Destination 'C:\ub\log\piper_host_etw_20261017_DlAUq1\'
```

stop如因原3分钟限时已停止而失败，不重开采集；delete仅删除这次唯一命名的采集任务配置，不删除ETL。复制失败贴报错，不猜路径或重复查询。截止本记录定稿，来宾已结束、接收目录仍空；不能声称宿主采集已结束/已取得、亦不是持有活句柄的已验证等待。下一是读取用户复制的ETL、核查时间覆盖与丢事件/设备映射，再推因果；不得再发一条“补测”或无反馈运动。总诊断耗时未知，仅本地提交，未同步GitHub。
