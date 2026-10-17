# 手摆夹持后的30mm抬升验证

用户明确授权：**“允许仅抬升30mm”**。完成后现场确认：**“已离开支撑面，稳定夹住”**。

本轮仅验证前轮手摆夹持＋原缓闭后的夹持能力，不是自主搜索/靠近/抓取成功。完整自主抓取成功数仍为0，标定仍有三个训练位置待补。

## 执行与结果

- 从本次新鲜反馈/FK起点，沿base_link Z向上30mm，保持朝向和夹爪开口。原MoveIt完整Cartesian fraction=1、9点、限位/碰撞检查通过，完整原几何不变，仅原时间参数放慢50倍，规划时长36.06452秒。
- 原MoveIt/model/adapter launch及10个原helpers复用；通过`/brain_robot_grasp/arm_trajectory`输出给原`piper_jog_adapter`，不直发SDK关节命令。原driver `auto_enable=false`、已有`p4_gentle_gripper=true`。没有新生产修改、旧目标追踪或自动抓取入口。
- 一条轨迹、1933条六轴命令（夹爪字段0）、9802个反馈。没有夹爪命令，实际开口始终36.6mm。9802个arm_status记录中err_code均为0。
- 实际关节反馈经FK计算位移 **[-0.0882,-0.0054,+29.5068]mm**，朝向变化约0.0958°；这是模型结果，不是独立计量。
- [抬升前原图](before_03.png)和[抬升后原图](after_03.png)已实际查看，全部前后各5张原图保留。方块与夹指相对稳定、背景变化，现场离桌确认另列，不能用eye-in-hand画面不变单独证明抓起。
- 原调用59.210417秒，外包装62.250261秒/rc0。相机、bag、原MoveIt/adapter源清理rc0；driver按原2秒清理宽限后SIGKILL/-9，未隐藏。没有硬件失能、复位、松爪、下降、自动返回或CAN/USB恢复。

## 证据及限制

[assessment.json](assessment.json)汇总原返回码、接收/命令计数、末真实反馈、原始失败及批准范围；[execution.json](execution.json)含完整服务/轨迹事件和前后原图戳/q；[规划](planning_before_motion.json)与[原Cartesian返回](original_cartesian_response.json)保留全部路径/时间。

普通沙箱第一次SDK访问因CAN socket EPERM失败，随后提权原被动SDK能够读到59个新鲜样本，不归因CAN失联。前窗完整rc2，但原连续34样本/3.310秒静止通过。末SDK也是rc2/59fresh，q峰峰0、末六true/36.6mm/无夹爪故障，但零星速度非0且**不存在原3秒30样本静止子窗**；不称该SDK静止验收通过。原执行阶段的反馈停稳通过与SDK整窗结果分别记录，无连续监测承诺。

[生产SHA前](actual_production_SHA_before.json)/[后](actual_production_SHA_after.json)核对18个规范/活动/二进制路径全部不变；另两个collector SHA文件只检查四个采集源，不冒充全部生产冻结检查。没有改生产TF/TCP、靠近算法/门或限位。

私有单次调用[run_authorized_lift.py](run_authorized_lift.py)及[离线封装脚本](package_lift.py)供审计，不能不经新授权直接再次运行。[runtime_originals.tar.gz](runtime_originals.tar.gz)保留36原件，包括完整bag、原SDK、原日志及图像；[runtime_manifest.json](runtime_manifest.json)逐成员SHA已全部从归档回读核验。没有删除home原件或提交ELF。

## 标定及下一步

抬升前的新03 A/B已封存在`485632c`的[checkpoint08](../checkpoint08_confirmed_pair03/README.md)。本次物体位置变化是采样后的独立事件，后帧不再配旧A、不修改原标定数据。训练合格A仍2/5、独立heldout07为1/1，缺04/05/06，未拟合/部署。

当前保持抬升末位，夹爪未松开，所有本次自有源已退出。仅抬升许可不包含下降/张爪/返回；下一实际动作应先明确下放至支撑面和释放范围，不能让用户直接重摆悬空夹持物。不自动失能，不以本轮验证替代自主抓取或最终安全返回流程。
