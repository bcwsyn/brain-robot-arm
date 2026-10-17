# checkpoint64：已知方块连续跟踪修复已部署；没有启动设备或运动

2026-10-18，基线955e6aa。上轮完成三文件局部修复、114实际方法回归及3检测器回放。本轮先准备正式构建；用户随后明确“同意，仅部署”检测器和执行器，不启动设备、不运动、不操作夹爪。本轮无新的生产算法、参数、TF、限位或力矩修改。

## 构建与验证

复用63的私有pick源码，两CPP、测试、CMake及全部本地include共15输入与规范SHA一致。原四层setup后，`cmake -S <63的pick> -B <本轮build> -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF '-DCMAKE_CXX_FLAGS_RELEASE=-O3 -DNDEBUG'`：configure rc0/9.962352秒。`cmake --build <build> --target grasp_lift_executor cup_detector_node --parallel 1`：rc0/262.960646秒，两个Built/无错误警告。flags.make确认-O3；候选ELF/ldd通过。会话19178及特权只读进程核实同一编译仍活，未因观察超时重启。复用63的114/0失败/0错误和3回放，不冒称本轮O3套件实跑或实物成功。

新执行器ELF `2b3d5c6a5d70541b6bbb45734129e69703cb4727d1b72180823462052c410135`，检测器 `284ef601a2492208833e6342ac93ce995c355be092b43551bbe13f64d5c8e87a`。原入口启动brain_robot_ball_pick的两launch，执行组件属brain_robot_pick_place，安装链接即原runtime build；不需要新入口。最初误查pick_place的visual launch不存在，随后核对原入口纠正包归属，不是运行缺文件。

## 实际部署与保留失败

首轮deploy.log/deployment.json rc1，在备份/替换前因运行CMake不等于规范而停止，mutated_runtime_paths=[]。完整diff证实恰少BUILD_TESTING内start_acknowledgement_test的两行注册，全部正式target定义相同。没有同步/修改运行CMake；第二轮精确核两行差、运行CMake SHA03e44cd5…，全部编译头文件与运行副本也一致；首次失败报告/日志保留。不是忽略未知生产差异。

02:04:35.796607–36.978514+08，deployment_attempt2.json success=true/verified，wrapper rc0/1.234638秒。三次/proc相关运行进程匹配0；其他UID240项仅comm、本用户5个系统exe不可读用comm/token核对，限制如实留报告。先备份/核旧四文件，再预存/核新四文件，替换、读回安装SHA/链接/ldd通过。仅写入runtime `src/brain_robot_pick_place/src/{grasp_lift_executor,cup_detector_node}.cpp` 和 `build/brain_robot_pick_place/{grasp_lift_executor,cup_detector_node}`；新源9f3e12f0…/0fedbd81…。入口9f56f39a…、controller320985da…、两launch/YAML、运行CMake、用户脏测试cf1b8767…保持，不复制测试/头文件/配置。

verification.json是**部署前**候选清单，deployed=false/运行未变是当时事实；当前部署状态以deployment_attempt2.json及本节为准，不据旧报告重复发布。私有 `/home/johnwick/brain_robot_logs/known_cube_release_20261018.JlJ4Fa/` 中before_runtime保留旧两CPP/执行器e15a3d36…/检测器e0901c3c…。明确要求回退时须无活控制源、成对还原两个组件，不动配置；本轮未回退。raw_evidence.tar.gz保存构建/flags/验证脚本/两轮部署报告日志/最终部署脚本/旧源码，逐成员SHA回读；ELF仅私有备份与构建树，不入Git。

## 仍未验收

本轮无ROS节点、驱动、SDK、真实相机、CAN采集或原入口启动，无运动/使能失能/Reset/夹爪命令。62末J5=false/−1.319219944rad与用户静止见证仍是历史，未证当前支撑或恢复；仅部署许可不授权恢复或新试抓。完整夹取、夹实抬升、释放返回未验收，不complete。ROS/PiPER、有界诊断及手术式规则用于原入口/复用验证/只四文件，不扩大CAN/相机/量尺标定支线。

下一先核installed执行器SHA2b3d5c6a…，不要重编译或部署；取得针对J5新状态的实体处理/新试验范围后才可继续，不自动使能、回位、失能或抓取。仅本地提交，未同步GitHub，积压历史全部版本敏感/大文件审查未完成，未push。
