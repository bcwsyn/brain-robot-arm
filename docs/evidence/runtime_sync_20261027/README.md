# 2026-10-27 已验收运行版同步到规范仓库

## 当前结论

用户要求把实际运行工作区完整同步回唯一规范仓库。本轮只同步和离线核验，没有运行一键入口、设备节点、CAN 恢复、使能、运动、张闭爪或失能；以下实机成功来自已经存在的两轮原始验收记录，不是本轮重做。

最新架构文档为 [v0.65](../../../brain_robot_arm/piper_ws/CONTINUOUS_OPERATION_ARCHITECTURE_REVIEW.md)，2026-10-27 更新。固定已成功的方块 AUTO1、一键入口、分阶段恢复与回零五倍速，下一阶段适配空水杯；不继续追加专门标定或稳定性机制作为进入下一阶段的前提。杯子抓取尚未部署或验收。

## 同步范围与来源

`sync_manifest.json` 逐项给出 440 个来源文件、规范路径、同步前/后 SHA-256、字节数和差异；其中 72 项需要复制。没有使用 `--delete`，没有删除仓库独有文件。

| 实际来源 | 规范路径 |
| --- | --- |
| `/home/johnwick/piper_ws/src/` 两个应用包 | `brain_robot_arm/piper_ws/src/` |
| `/home/johnwick/piper_ros/src/` | `brain_robot_arm/vendor/piper_ros/src/` |
| `/home/johnwick/ros2_ws/src/astra_camera/` | `brain_robot_arm/ros2_ws/src/ros2_astra_camera/astra/src/astra_camera/` |
| `/home/johnwick/ros2_ws/src/astra_camera_msgs/` | 同上 `astra_camera_msgs/` |
| 唯一入口及其 13 个启动/握手/恢复/清理依赖 | `brain_robot_arm/scripts/` |
| 两份最新运行审查/恢复文档 | `brain_robot_arm/piper_ws/` |
| 实际 MoveIt 局部补丁与配套库 | `brain_robot_arm/piper_ws/runtime_patches/` |

排除 `.git`、Python/pytest 缓存、临时 `.bak*`。不复制 build/install/log 树、录包、固件、ML 权重。原库和两份正式 ELF 作为**必需运行制品**单独保存，不把它们混入构建缓存或伪称 Git 源码。

唯一源码清单差异是应用包 CMake：保留规范仓库已有 `cup_yolo_node.py` 安装和对应离线测试两行，其余与运行来源一致。这是保留尚未部署的杯子只读工具，不改变方块默认启动/运动逻辑。原运行源码和二进制没有反向覆盖。

## 已有实机证据

- `reset5x/final_review.json`：原入口整轮 339.353 秒、exit=0，记录真实夹起、放回、张爪、撤离、回零和失能；粗阶段 `fresh_reacquire`、冻结后 `frozen_model` 各恢复一次。回零实际 24.381 秒，名义五倍速；原适配器限速及几何关节点未变。
- `return_recovery/final_review.json`：上一轮整轮 415.069 秒、exit=0，放回撤离后真实回零 CAN 中断，接续原回零后收尾。
- 两轮原图、事件/反馈数据、原控制台文本及分析程序分别保留；文件来源和哈希见 `evidence_manifest.json`。`deployment_result.json`、`candidate_verification.json` 中的 `actual_trial_passed:false` 是部署时历史状态，不能覆盖随后 `final_review.json` 的实测结果，也不能删改原文件冒充全程通过。
- 两轮均不证明长期可靠率。失能后 J5 分别落定约 21.1°/20.6°，不能声称失能后仍保持精确零点。
- 本轮同步前，最新 `baseline_manifest.json` 的 10 项源/配置/ELF 指纹全部匹配实际来源。

## 制品、构建与复现边界

源码、配置、完整审查、验收文件、关键图像和清单纳入 Git。大运行制品在本机规范目录存在，但由局部 `.gitignore` 排除：

- `brain_robot_arm/piper_ws/runtime_artifacts/accepted_20261027/`：已验收执行器及视觉控制器 ELF。
- `brain_robot_arm/piper_ws/runtime_patches/moveit_psm_2_5_9/lib/`：原入口绑定的局部 MoveIt 库。源码补丁和两个必要库的 SHA 说明纳入 Git。
- PiPER 的本地 `libnative_rx.so`（约22KB）与 `native_rx.cpp` 均已同步并纳入Git，因它是驱动实际包数据，不是海量构建缓存；跨环境仍须核对ABI，不宜盲用旧二进制。源是纯 C++ SocketCAN 接收桥，可在对应源码目录以 `g++ -std=c++17 -O2 -shared -fPIC -pthread native_rx.cpp -o libnative_rx.so` 构建；不同工具链不保证原二进制哈希相同。

旧 `install_piper_cube_pick.sh` 是早期安装器，尚不覆盖新握手/恢复依赖和局部 MoveIt 库，不能把单独运行它当作恢复本基线。恢复应按清单完整同步应用包、驱动/相机修改、入口及旁置依赖、局部库，按实际 ROS 2 Humble 工作区构建，再核验清单和入口预检。**本次没有验证全新机器从零部署，不能声称 git clone 即可运行。**

唯一实体入口仍是 `/home/johnwick/start_brain_robot_cube_real.sh`，验收命令记录在 `reset5x/baseline_manifest.json`；本次没有创建新的实体启动入口。运行文档里的旧计划和绝对日志路径保留为历史，新接手先读本页与 v0.65 顶部。

## 回退与提交边界

本轮逐项核验：439项与来源字节完全一致，1项CMake仅保留上述两行；154份Python、5份Shell、36份YAML、2份JSON、12份package.xml语法/解析检查通过。定向回归106过、1败；失败是旧 `test_only_outer_reset_completion_wait_changed` 把当前实际入口与10月24日前快照比较，仅归一化一个函数，不能容纳后来已批准的回零恢复。它直接读取运行入口而非本次副本，原部署核验也已注明历史快照测试先前失败。本次不改测试掩盖结果，不把它称全绿；详 `verification.json`。

所有被覆盖规范文件的同步前版本保存在 `/home/johnwick/brain_robot_logs/canonical_sync_20261027.mbd1fxw3/before/`，原运行工作区及既有日志未改。仓库独有杯子文件和其他用户改动保留；只提交清单定义的运行工作区源码映射（包含供应商源树既有文件）及先前杯子检查点，映射之外的vendor/仿真改动不暂存。

暂存范围290文件（503个选定路径中，其余与HEAD相同），不是本轮新改290件算法；包含运行工作区此前尚未进入规范Git的源文件。`git diff --check` 在22份原样供应商/相机源文件报告61个既有空白问题，结果如实记录，不为了样式检查改变已核对的运行指纹。旧空索引锁在本机无持有者、四天元数据未变及主索引无用户暂存后，可恢复地改名为 `.git/index.lock.stale-sync-20261027-mbd1fxw3`，旧索引另存同步证据目录；没有删除或重建索引。

本页配套 `verification.json` 记录本轮离线验证，`sync_manifest.json` 记录 440 项逐文件匹配。Git 提交号取实际提交输出，不预填成功；本次不推送 GitHub。
