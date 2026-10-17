# checkpoint20：获批RGB局部轴候选已部署；原入口本次停在更早的ALIGN

## 结论与授权边界

用户明确“同意”上一轮提出的仅在原 `ExecuteVisualPose` 冻结后RGB单步规划失败处增加同指尖局部X/Y候选，先验证再原入口实测。本次已完成这项修改、定向构建、部署和一次原入口试验。**未完成自主抓取；新增候选本次未触发，不能称其已实机验证。**

未修改原启动脚本/launch/YAML、相机TF/TCP、12关节边界、碰撞、深度切换、粗靠近或最终夹持/闭爪条件；未执行ResetPiper、MasterSlaveConfig、刷写、失能或新基本运动程序。仍为2/5合格训练组+独立07 1/1，标定未验收、生产外参未更新，自主成功0。

## 最小实现及离线验证

- 原正常规划和原同轴比例候选优先；失败后仅冻结细RGB阶段尝试局部工具X/Y轴-2/+2/-5/+5°。改变朝向时补偿模型link6原点以保持**同一请求指尖点**，不是直接修改J4/J5或扩大限位。
- 每候选仍须原完整MoveIt路径与RealTrajectoryWithinLimits通过；再原样经过1°/8mm/.08rad已检查前缀、相机行程、真实反馈/停稳。选中可达朝向标志及实际完成端点沿已有推进机制回传，不追不可达的原朝向。
- 新helper/实际owner测试共增加104行，两处生产/测试文件；54项实际执行器离线gtest全部通过（XML time3.455s、包装4.054114s，域78，auto_execute/real_grasp关闭、无设备），22项现有接线测试通过（pytest .72s、包装3.029373s）。测试初始化时“execution locked”是预期锁定，不是54项失败。
- 14项源码对照通过（修正为匹配方法定义后复核），包括原粗靠近、全段几何、最终夹持、缓闭、执行和ExecuteVisualPose规划后全部检查原样未改。`scope.log`为首版检查，`scope_verified_definitions.log`才是方法定义匹配的最终结论。
- 定向构建两个目标 `near_depth_executor_test grasp_lift_executor -j1`，rc0/205.752255s；1条测试范围循环复制Vector3d警告，未影响编译或测试，未为非故障再发起构建。实际新source `0a42e1824d04e7f853b4c72d2a5f33871fce2d265cac25d1542e3cb8d61bf8a4`，活动ELF `f287e312afd371b1522dd01af4f57df9a1a56bc8d389ca136aec36adc9727e99`；home源与规范源一致、安装ELF解析到本轮build目标。
- 旧checkpoint19隔离候选的局部旋转公式与新helper一致，原URDF/边界与本轮未改；复用其模型可达证据，未重复隔离规划。它不替代新鲜反馈、真实环境碰撞或此次候选实际执行。

## 实际运行与停止

入口仍 `/home/johnwick/start_brain_robot_cube_real.sh`，AUTO1/GENTLE1/P4=0/DEPTH_ONLY0/STOP_AFTER_TARGET0，运行目录`run01`。原脚本SHA30e24f40…、launch9bd35a81…、任务b0f50cfb…均保持；详见deployment_review.json。

同boot efdf87b5…/if10，can0已UP/ERROR-ACTIVE、1Mbps/.75。当前dmesg累计5与前轮已处理5一致，仅继承同boot旧marker5，不掩盖新增错误。没有USB重载/重新配置或另一CAN控制源；单次接口快照不冒称RX增长，原入口负责新鲜反馈验证。

原[7/7]启动通过，真实14点观测轨迹后：

- 1792213594.641923687：`SEARCH (OBSERVE_POSE_REACHED)`。
- 1792213594.685934741：`ALIGN (TARGET_ACQUIRED)`。
- 此后未见GRASP_READY、COARSE_DEPTH_STEP或AUTOMATIC_RGB_STEP，新增LOCAL候选0。原彩色图方块完整可见但在中心上方，不能称对齐/两指包围或闭爪通过。
- 最后约60秒289张带近邻反馈RGB中六轴峰峰均0；新鲜反馈时间戳仍推进。`can_health.log`和`camera_health.log`为空（无守护触发，不是所有流永不间断的保证）。
- 只TERM已核实主PID76013/父76012，原cleanup经`STOPPED (USER_STOP)`停止输出/退出，保持使能，原入口rc143/326.178725s，**主动停止，不是1800秒超时、CAN守护或系统FAULT**。全源退出经提升上下文只读进程核验，无剩余本轮控制/采集源。不将最后反馈说成持续监测；未闭爪/抬升。

## 新阻断：Jog在发，适配器仍输出旧保持点

4.002891秒只读同时订阅实际3话题，未发送命令：

| 路径 | 收到 | 结果 |
| --- | ---: | --- |
| `/servo_node/delta_joint_cmds` | 80 | J1约-.134rad/s、J5-.135rad/s，持续非零 |
| `/joint_commands` | 199 | 六轴绝对目标峰峰全0 |
| `/joint_states` | 776 | 六轴反馈峰峰全0，源戳持续推进，开口99.6mm |

固定命令与真实反馈最大差J2=.00165718rad，J4=.00052332、J5=.00043610rad；详见alignment_probe_summary.json。此文件是工具实际汇总输出的结构化整理，未保存该短探针的776条逐样本，不能冒称独立原始bag。取证帧索引另保留1210帧的原近邻反馈和原始戳。

原代码链支持原因：`HandleSearchLocked`获取目标时`CancelPlannedSearchLocked→PublishHoldTrajectoryLocked`发两点同位100ms停车轨迹，原日志也记录两次2点接收；适配器`_apply_trajectory::at_endpoint`要求目标及真实反馈都在**1e-4rad**才结束，即使保持点已实际稳定。`_tick`只在`trajectory_active=false`时积分Jog，所以真实微小稳态残差可让停车轨迹一直压住ALIGN。

停设备后使用原适配器及原测试内存fixture，以保存的绝对命令重建保持目标：200次新鲜非零Jog仍保持该点；将**合成**反馈改为精确目标后，保持结束、下一tick J1/J5可积分。rc0/包装.577110s；无ROS初始化/硬件访问/生产修改。重建目标取自实际输出，**不是录到原两点轨迹的逐bit回放，也未直接读取运行时内部trajectory变量**；因此是源码+实测+隔离支持的原因，不声称排除所有底层因素。未因几条TF暂时外推警告归咎通用DDS或修改TF。

## 下一步（新代码范围仍待用户同意）

仅修原适配器“停车保持轨迹→新鲜非零对齐Jog”的接管：仅已结束的同位保持轨迹、真实反馈在现有控制器0.01rad到位容差内时交还Jog，从真实姿态续积分；普通移动轨迹的原到位/限位/反馈规则不变。先离线复核保持、普通运动、过期反馈、零Jog，再原入口复测本轮RGB候选。**这不在本轮仅RGB失败分支批准内，当前未实施、部署或自动重跑。** 不绕过适配器、不直接J1/J5、不改TF/负限位/抓取门，不要求用户重连接口。

## 资料与回退

- 私有完整目录：`/home/johnwick/brain_robot_logs/rgb_axis_candidates_20261017.JdMXG6/`；当前前置回退Git4af45d6，原源/测试/四文档和旧ELF133a12cc…备份齐全。回退需同时核对规范源、home部署源、活动ELF，不只改一处文件；本轮没有执行回退。
- 记录器300秒/256MiB上限，本次由**图片容量**结束：268425976B <268435456B，rc0/285.976816s；1210RGB、477debug、843RGB-D观测，完整帧索引入归档。不是300秒满时长或连续视频，RGB/反馈非硬件同步。未删除旧资料，磁盘事前home33GB可用/57%。
- 3阶段选中RGB及已有近邻原16位深度均逐字节复制并校验，剩余完整PNG私有保留、未全入Git。`runtime_originals.tar.gz`含31个日志/源备份/测试/脚本/JSON/完整帧索引，1213557B；重开逐成员SHA一致，无ELF/固件。`manifest.json`列公开产物大小/SHA。
- 完整诊断总耗时未知，以上均具体子命令包装/测试时间，不累加为端到端提速结论。Git仅本轮6路径代码/文档及本证据，其他已有dirty保留，不推送。
