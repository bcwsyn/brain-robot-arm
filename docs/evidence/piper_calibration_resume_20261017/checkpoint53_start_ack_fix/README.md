# checkpoint53：启动响应与失败取消局部修复，28项离线通过，原运行入口已更新

用户对“只离线处理启动确认与失败取消，不改中心/参考点/安全门，实测另行批准”回答确认。本轮未启动ROS节点、驱动、相机或SDK，没有设备、使能/失能、运动、CAN恢复或根因实验。上一轮52是实体失败，不因本次离线通过改写为成功。

## 已证原因及最小修复

52在发布准备轨迹后约100ms，`/visual_search_controller/start`发送响应返回TIMEOUT。实际安装的Humble `/opt/ros/humble/include/rclcpp/rclcpp/service.hpp:480`显示默认`send_response`对TIMEOUT仅告警并返回，不撤销已经启动的工作；`/opt/ros/humble/include/rcl/rcl/service.h`说明TIMEOUT表示响应reader尚未ready。这支持响应发送/准备启动顺序的缺口，不证明为何当时reader未ready、不归因CAN或中心算法，也不是57.7秒轨迹超过30秒CLI等待。

只改两个拥有者：

1. 原`~/start`采用Humble支持的deferred-response回调：仍只调用原HandleStart一次，保留配置/使能/新鲜反馈/状态等检查，先准备原响应但暂不启动prepare worker；显式发送原请求ID的同一响应。仅TIMEOUT可再发同一响应，最多3次；成功才启动一次原prepare worker。非TIMEOUT立即失败；三次仍失败则设置cancel、清请求并调用原StopLocked/MoveGroup stop，原因START_ACK_FAILED。不重发启动请求、不借状态/诊断当成功、不改DDS/QoS、反馈阈值或轨迹完成判断。拒绝的请求不启动，也不由服务端取消其他已在运行的序列。`resume_current_pose`保持原默认行为。
2. 原脚本保留30秒确认期限和原观测到位检查，保存CLI真实返回码/错误文本；确认失败不能说“未运动”。手动键1失败与自动模式一样非零退出、触发原stop/stop_servo/disarm及专属进程清理、保持硬件使能，不停留菜单或自动重试。启动CLI和cleanup三停止CLI增加2秒KILL宽限，避免TERM不退出阻塞收尾；不复位/失能。观测失败/超时仍失败，响应成功不替代实际到位。

中心/指尖中点、grasp_lift_executor、TF、YAML、轨迹规划/限位、速度/力矩及夹持门未改。43个其他shell函数逐字保持，控制器PrepareWorker及其后运动方法未改；HandleStart仅增加默认false的延迟启动选项。

## 离线验证与部署

- `bash -n`阶段版及实际入口均rc0。
- 原启动脚本回归扩为21项，0失败/错误；涵盖原成功/准备失败、非零调用即使带success文本仍失败、START_ACK_FAILED、观测超时不重发请求、实际手动键1分支走原完整停止清理、重复INT/TERM清理等。所有ROS/kill副作用均mock，不启动实机。
- 新C++实际共用响应策略7项，0失败：即时成功、reader前两次未ready第三次成功且只启动一次、三次失败零启动并取消、非TIMEOUT不重试、拒绝不影响其他序列、发送异常与worker创建异常。此为策略故障注入，不冒称实际DDS根因复现或真实硬件通过。21+7=28，规范仓库复跑21项不另计新增总数。
- 隔离Release `-O3 -DNDEBUG`配置rc0；只构建visual_search_controller和start_acknowledgement_test，rc0/88.624293秒，不全量重编抓取栈。未构建/启动实际控制节点进行ROS集成或实机验证。
- 无活动控制进程时，先备份旧版，再仅更新原入口脚本、控制器CPP、新头和控制器ELF四文件；SHA逐一一致。入口SHA9f56f39a…，控制器ELF320985da…，安装链接仍指向原build目标，依赖解析通过；抓取ELF仍6dd5afc4…，用户脏测试仍cf1b8767…。
- 同步前发现home目录startup测试是较旧副本，停止整组复制并保留原SHA fe44a876…，没有覆盖该差异，也没有改home CMake或其他测试。新测试/CMake登记在规范仓库及隔离构建；原运行仅更新所需四文件。旧运行备份在私有before_runtime，未删除文件或启动设备。

私有原件：`/home/johnwick/brain_robot_logs/start_ack_fix_20261017.DWpAgp/`，含完整构建/测试日志、XML、源diff、范围核对、旧版备份；Git仅摘要/manifest，不收二进制或整个构建树。新恢复材料与28项测试不证明实际抓起、正式标定或CAN根治。下一若用户批准一次实测，沿同一原入口核当时新鲜反馈/画面后测试，不再部署旧版，不盲复用52姿态。仅本地提交，历史推送审查未完成，未push。
