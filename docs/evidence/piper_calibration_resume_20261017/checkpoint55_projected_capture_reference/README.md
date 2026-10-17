# checkpoint55：普通 AUTO1 末段与闭爪复用同一指尖中点投影

记录时间2026-10-17 23:40+08。用户要求“不大幅度偏离主线，继续修复继续推进”。基线 `78a1348`；只修54已定位的末段旧固定彩色参考与中心路线不一致，不重开 CAN/USB、量尺、标定、TF、限位或力矩支线。本轮没有启动机械臂驱动、SDK、真实相机或原入口，没有运动、使能/失能、夹爪、重连或复位操作。

## 局部变更

- 普通几何中心 AUTO1：靠近末段的 RGB 参考由原 `ApproachAnchor()` 的指尖连线中点产生，按本次图戳精确 TF 转至原 depth optical frame，再复用原厂 D→C/内参/镜像/原 RGB 网格投影；不回退旧经验像素。现有路径插值与步数/行程预算不变。
- 冻结中心末段的视角修正看同一冻结几何中心 C，不再将可见表面点当 C；只绕既有 c_G 调姿，原表面仍用于身份，不改变锁点或另加插入量。
- 检测器复用原生产 HSV/形状筛选，增加同戳原 RGB 的选中方块填充轮廓 mono8；执行器以同戳、frame、尺寸和同框身份核对，并检查投影像素落在实际轮廓内。轮廓不是矩形框，也不是被动预览最大色块。缺图、邻帧、过期、错误来源或投影无效均拒绝闭爪；有限等待使用原新鲜度预算，不跳帧。
- 模型参考仍 `c_G=[0,0,0.1358]m`、显式未标定试验模式；不是实际标定验收。legacy/P4 固定参考路径保持。原 debug 图上的固定 `CAPTURE REF` 标记仍为 legacy 标记，普通中心模式以新执行器 `AUTO1_PROJECTED_CAPTURE` 日志为准。
- 原 `FreshColorCaptureReferenceCovered`（legacy）、`FrozenCenterInsideJaws`、最终三维检查后半段、缓闭、抬升、轨迹执行/限位及目标规划方法逐字不变。YAML、TF、URDF、c_G、碰撞、反馈阈值、0.5N·m、锁点、启动脚本与控制器不改。唯一代码路径为 detector CPP、executor CPP、实际方法测试 CPP。

## 已完成离线证据

私有原件 `/home/johnwick/brain_robot_logs/projected_capture_fix_20261017.kLa6sm/`。

1. 54停止后的原 RGB `1792249356172902515_rgb.png`（SHA `8df1f8f424354a4d5554bc0004916def2448df6f67363b66bcc36016f4e582b0`）：原框 xywh `[171,104,78,73]`，旧参考 `(172,198)` 在轮廓外；原模型与原静态标定投影同一 c_G 得浮点 `(215.466947730,130.876342466)`，按原像素取整合同得到 `(215,130)`，在轮廓内。`replay54.json` 保留数值；这是停止后图/静态模型重放，不冒充54故障同戳或物理夹持通过。
2. ROS 域78运行新实际 `cup_detector_node`，输入仅上述保存 RGB 和显式合成全零 depth 配对，不是新深度测量；实际同戳输出与复现的完整轮廓逐像素一致。新参考 covered=true、旧=false；自有 detector SIGINT退出rc0，驱动/SDK未启动。初次只发 RGB 的夹具没有满足原同步回调，rc1/旧日志保留；补合成配对后rc0，不据此改同步/QoS或认为生产断流。
3. 首次3目标 Release/O3定向编译rc0/452.993931s；保留原 range-loop copy warning。首次93方法测试rc1，8项暴露新增整数图戳默认 SYSTEM 与节点 ROS clock 类型不一致；按节点原 clock type 修正时间构造，未改阈值/伪造图戳或测试预期。原失败XML/日志保留。
4. 最终两目标 O3 构建rc0/390.940635s。域78实际方法93项全部通过（JUnit 93/0 failures/0 errors、7.489s；命令总8.147682s/rc0），包含原89+新增4项，未把初次失败/子集重复计入通过总数。编译/测试完整原日志均保留。
5. 发布前核本用户相关控制/相机节点0；其他用户243个进程仅核名称，本用户5个系统会话进程exe不可读但核其名称与cmd，限制如实保留，不把该盘点当新鲜机械反馈。最初进程检查遇`/proc/1/exe`、`/proc/1111/exe`权限拒绝时均在写入前退出；没有以无权限当节点不存在。按实际可读字段区分系统进程后，最终部署rc0，原脚本含完整测试/基线SHA/进程检查/备份。
6. `before_canonical/`保留规范旧3源，`before_runtime/`保留原运行3源+2 ELF；最终同步这3源+运行2 ELF，逐SHA/安装链接/依赖核验通过。新检测器ELF `e0901c3cde25833088893ca736d8f975f924ec2be9667d3a927197e075a27088`，新执行器ELF `87ddb3d750b55b26bdba14cc75c82923de8741318442c46d4b7f8f7443ffd001`；原一键脚本`9f56f39a…`、启动控制器`320985da…`保持，未覆盖运行树其他差异或测试/CMake。回退可从上述备份精确恢复本轮路径，勿重置工作区。

实际命令：`cmake --build .../build --target cup_detector_node grasp_lift_executor near_depth_executor_test -j 2`；clock修正后仅`--target grasp_lift_executor near_depth_executor_test -j 2`；`ROS_DOMAIN_ID=78 .../build/near_depth_executor_test --gtest_output=xml:.../method_tests_final.xml`；域78 `timeout -k 3s 25s python3 .../replay54_ros.py`；`python3 .../verify_scope.py`；`bash .../deploy.sh`及安装ELF的`ldd`。配置Release `-O3 -DNDEBUG`，ROS Humble，离线测试real_grasp_enabled/auto_execute均false，本机DDS通信权限不扩展为硬件授权。`verification.json`记录最终哈希和命令。

## 验证边界与下一步

新增4项实际方法测试覆盖：旧固定点不再参与普通中心模式、框内轮廓外仍拒绝、缺失/邻帧/过期/错误frame拒绝、标定/身份/真实反馈异常拒绝、彩色成功后原三维中心门仍能拒绝。离线成功不证明中心已物理对准、实际夹持参考标定合格或完整抓取成功。

下一只在用户批准一次实机后，使用原一键入口、当时真实反馈与原安全门做一次中心抓取验证；重点看新投影同戳轮廓门及原最终三维门，不原样重复54失败、不重开旁支。该次应满足允许夹持范围即结束靠近→原缓闭→接触核验→抬升，未夹实则原流程禁止抬升。下一名代理第一条命令：`sha256sum /home/johnwick/piper_ws/build/brain_robot_pick_place/{cup_detector_node,grasp_lift_executor}`，只核上列已部署版本，不重建；随后按批准范围读取当时真实反馈，未过原安全门不得运动。

工作树其他变化和用户脏测试 SHA `cf1b8767eca54ebca4e47c4986b60a2c8c42e1ba66417652b16fbc83476618cd` 保留。仅本地提交，目标 `origin=https://github.com/bcwsyn/brain-robot-arm.git` / `main`；历史待推送全量敏感/大文件审查未完成，未push、不冒称远程同步。完整任务仍未完成。
