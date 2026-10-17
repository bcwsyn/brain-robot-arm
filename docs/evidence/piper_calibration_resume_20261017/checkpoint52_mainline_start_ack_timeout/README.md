# checkpoint52：恢复后单次实机，准备运动已发生，启动确认响应超时后停止

用户“我已恢复，尽快进行实机测试”。仅一次原入口键1；没有生产修改、P4、重试、Reset或Disable。断流根因仍搁置，本轮未触发CAN守护，不能据此声称根治。中心抓取尚未完成。

## 实测结果

- 用户重连产生can0 ifindex19，初始DOWN/STOPPED、无新鲜反馈。只按原配置启用1Mbps/采样点0.75/txqueue1000；没有down/up旧接口、sysfs重绑或USB复位。随后被动SDK六秒60/60fresh，末六使能/速度零/开口99.6mm。原全窗静止false/rc2如实保留，不充作标定验收。
- 同一已部署执行器6dd5afc4…、原入口30e24f40…，AUTO_START=0。当前RGB及debug已人工查看后，仅键1一次。22:34:03.664+08进入PREPARE，原适配器接受16点、57.700391秒的回观测轨迹，**实际发生六轴位移**，不是“未运动的启动失败”。
- 22:34:03.764，ROS服务端明确记录`failed to send response to /visual_search_controller/start (timeout): client will not receive response`。入口未得到success，报“视觉复位/搜索启动失败”。直接失败在服务启动确认环节；底层为何发送响应超时尚未查明，不等同57.7秒运动超过30秒CLI等待，也不归因CAN/中心算法。
- 入口报失败后没有自动取消已接收轨迹。代理调用原stop/stop_servo/disarm，三者success；22:34:53.778控制器STOPPED并发布2点hold，随后disarm，再清理本轮专属进程。原入口会话rc1。未确认到达观测位，未进入SEARCH/ALIGN/中心靠近，未闭爪、抬升、释放。
- 停止后六秒SDK60/60fresh、静止检查true、rc0/errornull。22:35:22.430末q(rad)=[-0.164322480,0.995145312,-1.190029680,0.066496528,1.068165896,-0.048407100]，六使能/速度零/开口99.6mm。关节确有位移，未到目标；不是安全回位/失能条件证明。末原图紫块仍在桌面、两指张开。

## 范围及收尾

原服务调用路径`start_visual_sequence()`先调用`/visual_search_controller/start`，收到success后才等待观测到位；服务端是在发布准备轨迹后发送响应失败。因此本轮没有检验几何中心抓取效果，不能将其说成中心门回归或已修复。下一最小处理项是这个启动确认失败及失败后取消的入口问题，先离线核实/说明修改范围，不擅自再实机或开CAN根因支线，不放宽TF、反馈、限位、力矩等保护。

采用ros2-piper-debug核实原入口、运行ELF和真实轨迹/服务事件；summary-first-diagnostics只读已保存的有界记录，不另启CAN根因采集、重做标定或编译。捕获流计数见assessment.json，不表示逐帧人工查看。图像/原生深度/JSONL、原日志及CAN原件均私有保留，manifest给出大小与SHA。当前参考仍model_fingertip_midpoint_experiment/c_G=[0,0,0.1358]m/approved=false，不修改或冒充正式标定通过。

原图片维护临时保留16384MiB，删除0PNG，journal释放0B；没有清理新旧证据。原stop服务后，仅按本轮ROS_LOG_DIR清理专属进程，TERM后必要KILL如实记录，不触及其他源；沙箱内/proc初查权限不足的空结果不作完成依据，获准检查确认owned_ros为空。记录器PID171464精确SIGINT，rc0；最后再次核实控制与记录器均退出。最终SDK两条发送路径禁止。未回位、未复位或失能，不凭此快照继续运动。

私有原件：`/home/johnwick/brain_robot_logs/mainline_real_once_20261017.NZvz3q/`。本目录仅精简证据和两张代表图。源码/配置/ELF和用户脏测试SHA均保持；只本地提交，不push。
