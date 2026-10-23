# 已有杯子成果复用核验（2026-10-23）

上轮ROS原数据和模型对照是progress；本轮继续只读复用调查，无新标注、训练、生产改动、ROS/硬件访问或运动。尚未收到上轮本地标注/评测准备具体提案的用户回执，不把自动续作当批准。完整杯子目标active未完成。

## 实际找到的资源

遵守`simulation_cup/AGENTS.md`，只读源与已有原图，运行纯离线测试，不启动Gazebo、真实接口或仿真控制器。

- `simulation_cup/models/cup_yolov8n_seg_v2.pt`：项目Gazebo合成阶梯杯单类别分割模型，cup编号0。实际SHA256与README/provenance一致：`8f7afc15dd047edabc3fc0459e539e11220b19adbcc28c2da955aa07043cbeef`。
- `simulation_cup/models/yolov8n_seg_coco.pt`：官方预训练分割，cup编号41；SHA256 `a7cd8f929e1903d78a12a48efecab430209f18dc46cb96c3599a5980c63c423c`。
- `simulation_cup/src/brain_robot_pick_place/scripts/cup_perception.py`：学习掩膜、深度、K、世界相机变换计算夹持处直径/位置；假定单个直立杯、z=0桌面。原输入要求mask和深度同网格，不能直接用当前320×240 RGB mask套640×400原深度。
- `cup_width_estimation.py`：局部高度带的圆截面拟合、外壁选择、可见弧/残差与不确定度判断。数据不是仿真真值直径，但仍依赖经验证的桌面坐标、配准与有效表面。
- `adaptive_gripper_policy.py`：宽度及不确定度决定预开口；ContactForcePolicy要求两侧真实法向力N，不能将实体SDK电机Nm灌入，也不能移植其仿真力阈值替换原缓闭。
- `cup_geometry.py`是仿真空心杯模型生成器，含样品尺寸；只能作仿真，不把其75/63/200mm当当前实物尺寸。

## 已有分割模型的现场原图离线回放

复用6张有杯图（先前首图+原ROS五图）及1张无杯原图，imgsz640/conf.25，CPU一线程，类别从实际model.names按cup查找，不硬写41。原图不改、不重新采集。

| 模型 | 有杯图上出现至少一个cup框 | 无杯图框数 | 视觉核对 |
| --- | --- | --- | --- |
| 官方COCO分割 | 0/6 | 0 | 无cup预测 |
| 项目合成训练分割 | 6/6 | 1 | 代表图0/2/6的框/掩膜在棋盘、画面边缘或夹指附近，不是真杯子；其余输出坐标同类，不能当真阳性 |

重要：6/6仅是“有输出框的图数”，不是召回率。原首图真杯约在x180–260/y60–150，而模型框x249–275/y207–240在夹指/下缘；ROS图真杯在左侧，模型高置信框主要x113–131狭条、x0–12边缘及右侧。没有逐像素真值，不造IoU/mAP。此现场版本/数据下不能采用该模型；也不能仅据这些结果唯一归因为合成域差，因为训练Ultralytics8.3.203、当前8.4.184存在版本差异，尚未隔离验证。不得为凑成绩直接增减阈值或假定编号换0就成功。

原始输出与叠图在`/home/johnwick/brain_robot_logs/cup_baseline_20261023.JDqC39/existing_seg_comparison.json`及`cup_yolov8n_seg_v2.pt.sample{0,2,6}.jpg`；JSON保留逐图坐标/置信度/耗时/掩膜数/模型SHA。没有复制/覆盖原权重、改模型或上传。

## 几何与策略的局部测试

执行既有两文件：

```bash
PYTHONNOUSERSITE=1 PYTHONDONTWRITEBYTECODE=1 timeout -k 2s 30s \
 /usr/bin/python3 -m pytest --noconftest -q -p no:cacheprovider \
 simulation_cup/src/brain_robot_pick_place/test/test_cup_adaptation.py \
 simulation_cup/src/brain_robot_pick_place/test/test_adaptive_gripper_policy.py
```

实际20 passed/1.04s，rc0；完整输出`.../cup_baseline_20261023.JDqC39/reusable_geometry_tests.log`。覆盖合成不同直径/外壁与杯口区别、稀疏和小弧拒绝、开口范围与不确定度、仿真接触力反馈异常等。不是当前实物的杯径精度、真实力标定或抓取验收；生成几何仅pytest临时目录，无真实接口。

## 下一步范围

可优先复用几何算法/测试，不能直接采用目前误检的模型或仿真力控。主要瓶颈仍是现场杯子语义掩膜，次之是原RGB-depth标定配准与实际夹持参考接线。上轮已提本地独立视角样本标注/离线评测，需用户同意后再修改相关工具或模型；不先新写控制程序、不将颜色棋盘误框当杯子，也不重复相同失败模型回放。真实更多视角可优先从现有授权任务原图复用，不为此擅自动臂。

本轮无生产改动，无模型部署，不连接simulation硬件接口。Git既有锁与脏树仍未处理，不擅删锁/夹带提交，未推送。回退不涉及生产；仅停止使用本轮诊断结果即可，原始证据保留。

## 后续阻断审计

随后一次自动续作复核HEAD仍5a2ef4eb及上述已完成结果。前一轮属于真实复用调查/测试进展，不是活动测试等待；本轮仅核验无新算法进展。首次提出本地样本标注/离线评测准备、下一轮完成剩余已有成果调查、再本轮核验，连续三轮仍未有用户对具体修改范围的同意。可用原图和既有模型的有针对性核验已完成，不能重复推理制造进展；也不能把自动goal续作当修改许可。

现将完整目标标blocked（不是complete或用户暂停），仅待批准：本地整理已有现场原图、标注杯体/背景、按视角分组留出数据，并补独立离线评测工具；不上传Roboflow、不训练/部署新模型、不改生产抓取或操作机械臂。训练及接线另说明获准。总目标与全部实体验收项保持，获批准后从该数据准备步骤恢复；无需用户手动操作机械臂。Git锁仍是记录提交的独立未解问题，不冒充识别阻断。
