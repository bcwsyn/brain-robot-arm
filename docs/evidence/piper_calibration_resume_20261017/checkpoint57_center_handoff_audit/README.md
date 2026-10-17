# checkpoint57：中心资格与原模型交接的离线定位

2026-10-18 00:25+08，基线 `36c0a94`。本轮没有生产代码修改、部署、设备连接、ROS 节点启动或真实运动；56 的一次实机授权已用尽。目标仍是粗深度分段靠近→可靠几何中心冻结→RGB纠偏→原缓闭/确认夹实再抬升，不恢复 CAN/量尺支线。

## 实际原件与复现

私有原件 `/home/johnwick/brain_robot_logs/center_handoff_audit_20261018.hb8LD2/` 保存 `audit.py`、`decline_probe.cpp`、生成报告 `audit.json`；输入复用56的 `capture/frames.jsonl` 与 `logs/visual_stack.log`。

- 故障 RGB 戳 `1792252774818140264` 的独立旁路 RGBD：qualified=true，samples=27，coverage=0.025793650793650792，span=0.081730769230769232。
- 直接调用当前真实 `cube_center_node.center_observation`，同帧同frame的**仅头部哨兵云**，mock云解析器禁止调用：原函数必然先报 `Insufficient same-frame measured support`，云解析调用0。不是重建历史点云，不证明历史云是否交付/实际DEBUG拒绝分支。
- 从执行器日志取最后3个实际接受的 `NEAR_RGB_SCALE_SEED`，不是任取相邻中心：戳 `1792252772618270553`/`1792252773618095349`/`1792252774418431563`，samples=1454/1427/1515，coverage=.889370933/.820202020/.866935484，span=.961538462/1/.841346154。
- 编译仅包含原 `rgbd_observation.hpp` 的纯C++探针，把上述真实质量输入原 `Declined`，结果true。没有ROS初始化、发布器、控制客户端或设备访问。
- 初次g++缺 `rosidl_typesupport_interface` include失败rc1；随后Python因探针未生成失败rc1。仅补编译命令include，g++与实际audit最终均rc0；没有改依赖/生产源码。

## 实际拥有者与衔接缺口

源/运行 `grasp_lift_executor.cpp` SHA均 `c52ff7403ca3f904c2dc87c1ab3dad8ce224168027ce273d5ed86673a428c6d2`；中心节点SHA均 `6a2f2063ac1ffbed530edaa35bc3dc22d0c5681b9d51f067353781a1a5f07a91`。

1. `ObserveLockedTarget` 先等同图中心，才执行原质量下降判断；qualified不代表符合中心的≥100点/≥.5覆盖要求，等待不能补足这份观测。
2. 原质量交接还排除了 `coarse_motion_in_progress_`。56失败在COARSE20已发布后的监视中，不仅是段间缺口。
3. `DepthApproachAndFreezeTerminal` 本来明确要求“本小段锁定测量；下一段取深度，而非每个运动监视tick”；但新配对/中心分支仍在运动监视时要求新帧中心，与原分工冲突。
4. 原 `FreezeReliableDepthModel` 已具备保留真实旧测量戳、验证当前RGB身份/反馈/精确TF、冻结同C/c_G后不再重锁的路径。不要新造中心或把旧深度改新戳，也不能把二维框内等同真实夹持成功。

这是当前资格契约/分支顺序的可复现缺口，不是完整轨迹重放或实机修复验收。历史点云传输是否同时存在其他异常仍未知，不据此另开采集支线。

## 下一项范围

向用户说明局部修复范围并获批后，只改原AUTO1交接拥有者及定向回归：运动中保持本小段模型并沿原实时RGB/反馈/精确TF监视；段间先作原质量交接判断，再按需等新中心；通过原可靠历史/身份/反馈检查才冻结并进入原RGB细靠近。优先复现几何中心模式，不能只跑legacy模式旧测试。

保留原算法/资格阈值、.6秒预算、测量戳、指尖中点135.8mm、TF、限位/碰撞、力矩、最终三维两指/接触/完整周期。未获下一次实体许可，不启动原入口。生产修复、部署及物理抓取均未完成。

本轮技能使工作限定为同一失败戳的原函数/原策略复现；无额外基础巡检。仅本地提交，origin/main积压历史全部版本敏感/大文件审查未完成，不push。用户 `test_near_depth_wiring.py` 既有脏改保持。
