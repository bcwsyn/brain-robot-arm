# 下降朝向候选已部署；原入口复测在CAN激活失败，未运动

## 授权与实现

用户明确“同意在原下降预检失败时尝试小范围朝向候选，可以一直到合适为止”。仅解除此分支冻结：原下降成功路径优先，失败后在普通实体自动RGB/冻结目标模式逐级尝试工具局部Y的`-2°,+2°,-5°,+5°`，首个完整MoveIt/原连续性/限位/碰撞通过的解才选。候选只规划，不执行半段、不手改关节点、不无限重复同一失败。若这组仍无解，可继续有证据的小范围求解，不解释为任意扩角或扩关节范围。

生产仅两处所有者改动：

- `target_directed_grasp.hpp`新增纯`TipAnchoredDescentCandidate`：保持原最终模型指尖点，沿原预抓取指尖至最终点直线渐变朝向，重算腕部位置，沿用5mm/0.02rad分段；原`TargetDirectedApproach`及其他函数逐字节保持。
- `TargetDirectedPointGraspAndLift`下降失败分支调用原完整路径和限位检查，**选中的descent_waypoints与descent_plan一起交原AutomaticRgbApproach**，避免预检与RGB执行追不同名义朝向。原相机纠偏、可达姿态推进、真实反馈、最终两指/中心与温和闭爪保持。

脚本/launch/task、TF/TCP、目标、原预抓取、P4与仿真不变；两行生命周期和温和接线保留。CPP源/活动SHA `6a26858019ee716ee367cd837e6c5d20161eda1847c756bf866668309db07d7c`，header SHA `4178246128cc8c32c130be848d6a1a1cf4efea2fbd0e36e45f2902c3de412cc0`。

## 离线/构建：不当实机成功

| 检验 | 结果 |
| --- | --- |
| 原几何gtest含3项新增 | 17/17，编译rc0/5.528876秒，运行rc0/包装0.014562秒 |
| 既有near-depth/P4接线/中心测试 | 22/22，rc0/包装0.878695秒；用户既有dirty测试仅运行、未修改或暂存 |
| 实际生产helper编译及契约 | rc0/包装3.092503秒；CPP只有下降失败分支变化，header其他函数不变 |
| 旧隔离证据复用条件 | URDF0b41516e…/task b0f50cfb…SHA一致；实际C++四种候选与旧几何逐点最大差约7.97e-17m、朝向<1e-12rad |
| 复用旧MoveIt结果，未重复启动 | -2°/-5°完整且原界内，+2°/+5°未通；保留失败，不择优隐瞒 |
| 原目标定向构建 | `cmake --build /home/johnwick/piper_ws/build/brain_robot_pick_place --target grasp_lift_executor -j2`，rc0/96.878010秒 |

安装路径解析到同一build ELF，SHA `133a12cc77e653d3db5a726fd03092d0572cdc22736dec45721b5205bc8042e4`。无全量构建或新依赖。极小误差只是模型数值一致，不是物理精度；旧隔离场景无实际桌面、原四元数未落日志而采用重建的限制保持，不能由此称实物必能夹住。

## 原一键这次发生了什么

唯一入口仍`/home/johnwick/start_brain_robot_cube_real.sh`，AUTO1/P4=0/GENTLE1/DEPTH_ONLY0/STOP_AFTER_TARGET0；脚本30e24f40…与launch9bd35a81…源/活动一致。新LOG_DIR仅隔离证据，不是新启动程序。

运行前2秒计数ifindex9、RX/TX delta0、elapsed2.008242秒；宿主只读查询UP/ERROR-ACTIVE/1Mbps/0.75/qlen1000。普通沙箱netlink拒绝仅权限限制，已受审宿主只读核验，不当硬件错误。

原入口完成原磁盘维护（57%、可用32954MB，图片删除0、journal回收0B，APT缓存清理大小未知），到`[1/7]`原echo恢复：down→设时序/队列→up返回`RTNETLINK answers: No such device`，原脚本失败退出。**rc1/45.319386秒，非1800秒超时**，包装器退出后自有组SIGTERM清理保留。尚无driver/camera/visual日志，启动顺序证明在这些源前失败；无六轴/夹爪命令、Disable/Reset或固件操作，**没到新候选分支，不能称实机验证通过**。

本轮两项诊断更正：

1. **“5个未处理”不是5条新错误。** 原marker按LOG_DIR存储，新目录无marker；上一轮实际运动run01 marker=5，当前内核累计仍5。代理最初“新异常”表述不准，新目录重放了历史累计。确实因此尝试原重配，不隐瞒；没有顺手改启动脚本或复制未经核验的跨boot计数。
2. **up的ENODEV不等于当前sysfs接口消失。** 最终宿主查询同ifindex9 can0仍存在、DOWN/STOPPED，RX23965361/TX58631，USB1d50:606f仍枚举3-2。先前“can0消失”推论撤回；阻断准确描述为已枚举驱动不能UP，运行前已无新反馈。不能据此说用户动接口、硬件损坏或新朝向代码导致停流。

原35811句柄已终结，最终自有执行器/MoveIt/Servo/RSP查询0；未再次USB重载/xHCI重绑/盲重试或启动相机。当前真实关节/使能未知。本轮证据目录首次由apply_patch自动建父失败，宿主确认挂载rw/父777后仅mkdir精确新目录成功，再apply_patch；不chmod或归因Git索引损坏。

## 证据、回退、下一步

[run_status.json](run_status.json)、[candidate_contract.json](candidate_contract.json)、[manifest.json](manifest.json)及原件归档保存程序/退出/源SHA/原一键失败/回退源。无新图像是因为根本未启动相机或运动，不是漏采动作。未提交ELF/固件或其他用户dirty。

逐项回退父`711e8a5`的两生产文件，同步home源/定向重编；私有`/home/johnwick/brain_robot_logs/descent_attitude_candidates_20261017.p6If6q/`保存原源/测试及旧ELF1c5436ca…，不整仓reset、不回退原两行生命周期或温和接线。

下一恢复USB-CAN实际接收后，从新鲜反馈走同一原入口续测；本候选新授权无须重复索取。若需现场，只请求VMware USB-CAN重连，不要求移动/失能/重启机械臂或动相机/方块。新LOG_DIR须核对同boot已处理历史状态，不能将旧5条误当新错误；正式修marker作用域是另一启动脚本变更，须另说明获批，未混入本轮。

标定仍训练2/5+独立07 1/1、六组未验收、生产TF冻结、自主完整抓取0。完整本轮总耗时未知，不宣称提速。Git只本地、不推送。
