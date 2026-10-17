# checkpoint58：恢复原 AUTO1 小段模型监视与段间交接（仅离线）

用户对57所列“两处局部代码修改及离线验证，不部署、不实机”明确回复“同意”。基线 `54657e3`。继续粗深度分段靠近→可靠几何中心冻结→RGB纠偏→原缓闭/接触确认/抬升的主线，不扩为CAN、量尺、重新标定、TF或力矩修改。

## 改动与边界

只改规范包 `grasp_lift_executor.cpp` 的 `ObserveLockedTarget` 及实际方法回归测试。

- 普通几何中心 AUTO1 的**已接受粗靠近小段**规划/输出监视，使用该段固定模型，不再等每个新RGB帧的RGBD/中心，也不消费新深度。原实时RGB身份、精确图戳TF、完整新鲜六轴反馈、预测时龄/行程边界继续执行；没有可靠种子仍拒绝，取消仍立即拒绝。
- **小段结束后的测量边界**先用原 `rgbd_observation::Declined` 和原三份可靠历史判断交接。即使检测器仍qualified，若已有原质量下降条件，也不再等无资格产出的新中心，而进入原 `FreezeReliableDepthModel`。质量未下降的新测量仍必须原同图精确中心，不借邻帧、不跳新图或重置时龄。
- 冻结路径仍检查当前RGB身份/反馈/精确TF，冻结原实际测量戳的同C/c_G；后续深度/中心不能重锁、刷新测量或种子时龄。没有三份可靠历史不伪造交接。
- **整份CPP除ObserveLockedTarget外逐字保持**：原轨迹输出/到位、最终三维两指、缓闭、接触、抬升、限位/碰撞等均未改。中心算法、资格阈值、.6秒预算、135.8mm指尖中点、TF、URDF、YAML、检测器、原入口、力矩及预算不改。

## 验证方法

私有原件 `/home/johnwick/brain_robot_logs/center_handoff_fix_20261018.lfzrOW/`，包含 `before_canonical/`、隔离 `pick/`、测试/Release构建树、完整原日志/XML、范围检查及报告。

1. 新增几何中心模式实际executor方法测试；旧 `PairMode` 夹具从“运动中”移到“段间测量边界”，原11项同图等待/拒绝断言不放宽。新增10项覆盖运动中弱深度/缺RGBD/未配对深度、下一段仍需精确中心、原质量交接、三份可靠历史、冻结不重锁、身份/反馈/RGB/TF/种子/取消/时龄行程保护。
2. 旧生产CPP＋8项定向测试先跑：8项/4失败/0错误，分别检出三种错误新测量依赖及交接标志未触发。`tests_red.xml`/完整日志保留；不把预期失败当已修复，也不把日志里正常“Grasp execution locked”当测试失败计数。
3. 首轮完整103项中102通过，唯一失败是新增TF故障夹具误用Buffer.clear：单独纯Buffer探针确认静态变换清前/清后仍可查（无ROS初始化/设备，rc0）。改夹具请求确实不存在的相机frame，原EXPECT_FALSE和生产精确TF检查不改；首轮失败XML/日志保留。最终完整回归**103项/0失败/0错误**，命令rc0/8.349355s；最终夹具重建rc0/199.269170s。Release单目标构建rc0/144.990714s，ELF SHA `e15a3d3627dc3335fa641c1d807ab264d832edd74ca6fd62ea5dc37fc23686da`，ldd返回0且无缺失依赖。方法测试 `-O0 -g0 -DNDEBUG`，生产目标另以原Release `-O3 -DNDEBUG`构建；不冒称同一优化设置。完整数值与未部署范围见 `verification.json`。
4. 原8项红测构建rc0/163.599405s。首轮修复后并行验证中的测试构建在300.414754s由限时器TERM、rc124；Release工具会话返回143，核实原进程消失且无目标ELF，原因未定，未当成功。原失败日志保留；确认不再存活后改串行、足额离线构建预算，不调整机器人运行超时或安全阈值。最终结果以报告为准。
5. 测试只在ROS域78使用合成内存RGB/反馈/TF，`auto_execute=false`、`real_grasp_enabled=false`，无驱动、SDK、真实相机或机械/夹爪动作。不是历史点云重建，不是物理抓取通过。

`verify_scope.py`检查只有上述两源路径改变、整个观察函数以外字节保持、运行源码/ELF和原入口保持、用户脏测试SHA保持。真实输入定位沿用57，不重采设备或重复93项之外的基础巡检。三技能限定拥有者、隔离修改、定向验证与证据，不引入执行门。

提交前 `git diff --cached --check` 检出展示用 `tests.diff` 的统一diff空白上下文行尾空格（rc2），未提交。仅将展示产物改用原生 `diff -U0` 重新生成；代码、测试预期、构建和回归结果均未改动。

## 发布状态与下一步

本轮仅将通过离线验证的两源文件和记录写入规范仓库；**不部署到运行目录**。运行执行器仍 `87ddb3d750b55b26bdba14cc75c82923de8741318442c46d4b7f8f7443ffd001`，运行源码仍 `c52ff7403ca3f904c2dc87c1ab3dad8ce224168027ce273d5ed86673a428c6d2`；原入口仍 `9f56f39a…`。直接运行原一键入口不会自动使用本修复。

下一先读本记录与 `verification.json`，明确后续部署范围获得许可后再备份/同步已验证产物；未经新实体许可不得启动试抓。56一次运动许可已用；历史未安全回位，不Disable/Reset，不按旧关节快照续动。完整靠近/实际夹实/抬升/放置返回仍未验证，不能报告总目标完成。

用户既有 `test_near_depth_wiring.py` SHA `cf1b8767eca54ebca4e47c4986b60a2c8c42e1ba66417652b16fbc83476618cd`保持。仅本地提交；origin/main积压历史全部版本的敏感/大文件审查未完成，未push。下一名代理第一条命令：`sha256sum /home/johnwick/piper_ws/src/brain_robot_pick_place/src/grasp_lift_executor.cpp /home/johnwick/piper_ws/build/brain_robot_pick_place/grasp_lift_executor`，区分规范新源码和未部署旧运行版。
