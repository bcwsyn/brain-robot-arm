# 一次获准的 VMware xHCI 重绑（2026-10-17）

前序：`783f07d` / checkpoint03。用户回复 **“允许这一次控制器重建”**；此次许可已使用，不待批准，不自动重复。

## 实际动作与结果

- 精确 `0000:03:00.0`，`15ad:077a`，`xhci_hcd`：unbind/bind 各一次，finally 恢复驱动。无控制/采集 owner，未见目标树 USB 存储。
- 原 CAN 序列 `003F001E5246570520323934` 再枚举为 `can0` / ifindex7。DOWN 时恢复原 1Mbps / sample-point0.75 / txqueuelen1000 并 UP；ERROR-ACTIVE。
- 同接口 4 秒 RX0、TX0、错误增量0：接收未恢复。整体重绑和计数耗时7.373秒，恢复脚本rc2；不是驱动未恢复。
- 原 `collect_calibration_sdk.py` 被动接收六秒：0 fresh，rc2，error null。wrapper6.412秒/未超时；默认零关节/false使能/零开口不作为实体状态。
- 首次包装器因 root 私有目录权限在子进程启动前失败，改为同 root 上下文后只实际采一次；没有第二次控制器恢复。
- 相机 `2bc5:0657`、`2bc5:0557` / `CC1365304DG` 均重新枚举。**未启动或核验图像流。** 内核窗口命令rc0但输出空，不能声称排除内核问题。
- 本次无机器人 CAN 控制命令、使能/失能、开闭夹爪、运动、Reset、刷写、TF/TCP/靠近算法修改。8生产源/活动二进制SHA不变。

## 数据与下一步

`report.json` 保存具体argv、返回码、原USB身份和计数；`assessment.json` 保存边界、冻结核验及后续。`runtime_originals.tar.gz` 7成员，10,182字节，含重现脚本/完整被动SDK样本，按 `runtime_manifest.json` 每成员SHA回读。所有原件保留home，本包不含ELF或全进程参数。

当前只恢复USB枚举，没有恢复CAN反馈，当前q/使能/开口未知。新A保留，同点B仍缺，未拟合/部署，真实抓取0。已批准客机恢复没有恢复收帧；需待外部USB-CAN重新附加或实体链路干预可操作后继续验证，不在用户无法操作时反复请求相同VMware操作，不自动重启机械臂或再重建控制器。根因未唯一确认，不能据此断言硬件损坏或磁盘原因。

仅本地Git；未推送。冻结和原5fit+独立1heldout标定目标不变。
