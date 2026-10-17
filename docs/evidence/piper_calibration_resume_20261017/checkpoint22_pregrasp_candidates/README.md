# checkpoint22：预抓取失败整组同指尖候选已部署，原一键走完预抓取和下降，最终未闭爪

## 本轮结论

按用户“同意局部修复并实测”授权，仅修改原预抓取规划失败分支，复用同指尖小角度候选；没有改靠近算法、落点、TF、关节边界、碰撞或最终闭爪条件。**真实完成观测→SEARCH→ALIGN→GRASP_READY→13粗靠近段→全部76预抓取/下降路点；未闭爪/抬升，自主抓起仍0。**

本次原预抓取直接完整通过，新预抓取候选触发0，不能把真实进度归因于新分支。原下降先失败fraction=.750，既有下降局部Y-2°完整候选被选中。实际RGB发送84运动请求、76路点全部推进，含AUTOMATIC_RGB_DESCENT；本次细RGB局部轴候选未触发。

## 获批代码与验证

- 原 `TargetDirectedPointGraspAndLift` 保留默认pre优先，仅失败且实体自动冻结RGB模式下尝试Y -2/+2/-5/+5°；预路点角度渐增、下降路点保持完整候选角度，各路点原模型指尖位置不变。每个候选完整pre、从该末态完整descent、原边界检查都通过后，两个路点数组和两个计划同时选中，后续仍原RGB执行。不执行98.5%等部分计划。
- 新helper `TipAnchoredApproachCandidate`；新增3几何测试。20几何gtest通过，22既有接线pytest通过（本体.51秒）；6源码范围检查通过：owner以外CPP逐字节相同、原下降fallback及下游相同、header原函数相同、候选只pre失败、两完整计划检查先于选择、几何与plan成组。
- 实际helper编译输出与checkpoint21已完成原模型隔离规划候选逐点比较，0/-2/-5°位置最大差1.11e-16m、四元数≤2.29e-16。原URDF SHA `0b41516e87e9bafd2a1e9b2821666ac1f24e5641131b8062134520aae0326d82` 未变，复用有效隔离证据，不重复启动模型；不是实物精度验证。
- 定向构建两个目标rc0/120.591288秒；没有全工作区重编。CPP `7a7d87a0603dec9bc8ca1b3dd3b5043c52e3ca9fc527f95fe70d2d3a6258c496`，header `8bf8ac8fc7cb5b4fe8c95c1a2d7e76557c57664499f41465cd61e000ddca5ee3`，canonical/home一致。当前安装执行器ELF `3b69c9755a0db791d913856a90e70b6fefff9b9bfce0908e2aae136d709808a6`。
- 适配器仍checkpoint21的aa5ccbcf…，原脚本30e24f40…、launch9bd35a81…、task b0f50cfb…未改；旧99适配器/54执行器测试本轮未重跑，不称覆盖新增分支。

## 真正停止在哪里

最后路点75/76（从0计数）在1792215499.835740777到达；随后1792215499.837265004：`NEAR_RGB_REJECTED:LOCKED_TARGET_RGB_MISMATCH`，再报 `FAULT_AUTOMATIC_RGB_CAPTURE_UNCONFIRMED_NO_CLOSE`。

源码数据流：

1. 靠近 `LockedRgbCorrection` 调用 `ObserveLockedTarget(..., automatic_rgb_approach_enabled_)`，允许bounded RGB补偿。
2. 路点完成后 `FreshFaceInsideJaws` 再调用 `ObserveLockedTarget`，末参数缺省false。
3. `correction.norm() > visual_target_association_m_`（原task=.04m）即返回LOCKED_TARGET_RGB_MISMATCH，尚未执行最终中心覆盖及实际两指模型区域检查。

紧邻前帧日志估计残差.041957m，本次应用仍限.03m；实际拒绝帧/精确数值未打印，不把前帧冒充同帧。可以确定拒绝分支，但不能由此确定外参误差量或认为放开这条即可夹住。**没有JAW_CAPTURE几何结果，不能把复合FAULT解释为inside=false。**

最终原RGB仍完整看到紫色方块、两指在下方；bbox覆盖中心不等于紫色掩膜中心覆盖，更不等于真实两指已包围方块。最终故障近邻RGB没有采到同stamp原子RGBD行，保持缺失，不补造。继续先离线核对最终参考与原RGB执行的一致性；生产修复须另说明获批，不擅自删门/改TF或用旧15mm目测移动。

## 原入口、退出及原件

仅 `/home/johnwick/start_brain_robot_cube_real.sh`，AUTO1/GENTLE1/P4=0/DEPTH_ONLY0/STOP_AFTER_TARGET0。同boot if10原链路UP/ERROR-ACTIVE复用，已处理旧5条等于累计5；不重置/重载链路。原观测/对齐实际成功，粗段相机测距.488821→.401014m。

主脚本经核实pid85449/parent85448，主动TERM走原保持使能清理，rc143/包装293.137243秒，不是1800秒超时。记录器pid85552主动SIGINT，rc0/包装294.230377秒；1184RGB、1187框、873原子RGBD、699原点、86状态，无capture_complete行，不能称自然完成。CAN health0字节无守护触发，不承诺永不断流。最终自有控制源0；未Reset/Disable/刷写/使能失能切换。末帧反馈是历史记录，非现在实时状态。

- [实测结构化清单](run01_assessment.json)：状态、时间、全部粗段、最后反馈及同stamp记录、原图索引。
- [范围及部署](scope_review.json)、[几何契约](candidate_contract.json)、[运行前状态](preflight.json)。
- [最后路点附近原RGB](final_capture_failure_rgb.png)、[停止后原RGB](after_failure_rgb.png)，均未编辑。
- [原件压缩包](runtime_originals.tar.gz)：32个小日志/测试XML/分析脚本/原源码备份/完整frames.jsonl，957053字节；所有成员重开SHA核验。[逐文件manifest](manifest.json)。不含ELF、固件或完整PNG池。
- 私有根 `/home/johnwick/brain_robot_logs/pregrasp_attitude_candidates_20261017.4JUvU6`；未选PNG仍保留，不删除或把它们全塞Git。原图与latest反馈非硬件同步。诊断总耗时未知，不宣称提速。

## 回退与下一步

生产源码回退基准 **1fc9317**，仅恢复本轮CPP/header/test并同步home后定向构建；不回退用户其他dirty。私有 `grasp_lift_executor.before` 为旧ELF f287e312…；禁止用git reset --hard或全目录覆盖。

当前已批范围实施/实测完成。下一只读核对末段冻结点、RGB补偿点及最终夹持参考的关系，给出局部修复方案再获批，不重复CAN/限位基础检查。标定训练仍2/5、独立07 1/1，未验收；自主抓起0。本轮只本地Git，不push。
