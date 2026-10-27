# 杯子本地标注、评测与有限微调（2026-10-23）

## 授权与范围

用户在目标末补充“需要我同意的我均同意，不要询问我”，解除前轮修改批准阻断，目标active续作。采用surgical-change和ros2-piper-debug；本轮仅新增独立离线数据工具/测试并对本地副本训练。不上传Roboflow、不替换生产检测器或权重、不改抓取入口/TF/TCP/限位/碰撞/闭爪参数，不启动控制或发送运动。后续本目标内具体修改先说明再执行，不重复要求同一批准；不扩大为云端图像上传或绕过检查。

## 数据来源和实际标注

从已有`/home/johnwick/brain_robot_logs/mainline_three_cycles_20261023.AcJ66W/cycle{1,2}/cycle*_0.db3`只读导出原RGB，20秒间隔，分别9和7张。新export_cup_review_frames.py使用sqlite mode=ro、原Image序列化/stride解码，不启动ROS节点或设备；16张逐图已查看，不把仅按时间抽样自动当不同视角。

根目录`/home/johnwick/brain_robot_logs/cup_baseline_20261023.JDqC39/`保留`cycle1_review`、`cycle2_review`原PNG、原戳/帧ID/SHA清单。选择3张不同视角训练有杯原图（cycle1的000/005/006）+1张原无杯背景；val为cycle2的005，test为006，不将同姿态连续5张随机拆分。人工框覆盖可见杯体，边界约±3px，是图像标注，不是三维中心。

精确路径、框、SHA和划分见`reviewed_cup_annotations.json`，生成YOLO数据目录`pilot_dataset`。仅三正一负训练、单正验证、单正留出，仍同物体/背景/安装；不能推断多杯/跨场景泛化，也没有未见背景的负验证。

新cup_dataset_review.py检查SHA、路径重复、同视角组/相同内容跨split、显式人工审阅、presence与框一致及框边界，导出单类cup=0数据，不覆盖已有目录。其匹配函数用IoU≥.5的一对一对应，背景框计FP、重复框不多计TP。新evaluate_cup_detector.py动态取实际cup类别，只读原图、输出逐框结果/叠图和split指标，不连接设备/发布控制话题。

实际11项unittest通过（0.020s），涵盖错误背景框、重复框、空背景、漏检、哈希/分组泄漏、非数值/越界及不覆盖。测试是工具层，不是模型或实物抓取成功。

## 训练及被保留的首轮中止

第一训练进程刚启动时，控制任务核验结果显示另一原一键仍在，代理不应把核验和启动连在同一工具编排而未检查结果。发现后仅对身份核验匹配的自有训练PID47797发送TERM，工具143，未终止原控制；`pilot_train.log`保留，不算完成训练。

随后宿主确认旧执行器46190已退出，重试命令先pgrep核无活动grasp_lift_exec才启动。低优先级nice15/CPU一线程/180秒总限，Ultralytics网络同步及第三方日志开关关闭，继承ROS PYTHONPATH清空，隔离环境不改系统。

官方yolov8n.pt起点；40epochs/imgsz320/batch4/workers0/freeze10/AdamW lr.002/seed20261023/mosaic0/translate.15/scale.3/degrees15。实际40轮训练累计19.681秒，进程rc0，原参数、日志、results.csv及best/last权重在`pilot_train_retry/`。最终框架验证单图P=.963/R=1/mAP50=.995，不能作为总体识别率或验收，尤其样本极少。

## 独立逐框检查结果

本轮evaluate工具对best在conf.25、imgsz320、IoU匹配.5评估；叠图已查看val/test/背景，日志`pilot_evaluation/evaluation.json`保留逐框与真值。

| split | 图数 | TP | FP | FN | Precision | Recall |
| --- | --- | --- | --- | --- | --- | --- |
| train | 4 | 3 | 9 | 0 | .25 | 1 |
| val | 1 | 1 | 3 | 0 | .25 | 1 |
| test | 1 | 1 | 2 | 0 | .3333 | 1 |

相比原模型完全漏检，现在框已覆盖真杯，但仍有夹指/背景误检及重复框；候选明确不合格，不上线、不触发靠近/闭爪。框架metrics与这里固定conf/IoU的计数口径不同，不隐去差异。test已用于诊断后，不再把后续针对其结果调参的成绩称新独立留出验证。

下一利用原bag运动区间更多不同视角，补夹指/线缆/棋盘难负样本，预先冻结新的验证组并审阅；不靠提高阈值掩盖误检或用不受约束黑色分割替代语义。检测框尚不是可靠表面mask，RGB-D杯体拟合/原链路接线与真实抓取仍待，不能将本地有限微调当完整目标完成。

## Git锁恢复与回退

旧`.git/index.lock`inode853、0B、修改时间2026-10-18 02:08:43，宿主Linux fuser无持有者/无git进程、元数据保持后，已改名保存在`.git/index.lock.stale-cup-20261023`，未删除、未重建索引。Linux检查不覆盖Windows宿主进程，此处依据五天不变旧空锁做有界可恢复隔离。暂存起点空，后续仅加入杯子任务文件，不夹带既有846类脏树/他人实体修改。锁恢复不代表识别或实体问题已解决。

本轮生产未部署，回退只停用新离线工具和候选权重；不恢复整目录或覆盖其他人的原控制改动。所有原图与失败日志保留，未推送GitHub。最终提交hash/检查以实际Git输出为准。

实际提交收尾：首次索引备注补丁因缺上下文被git apply拒绝，未暂存；其后空索引commit返回1，不冒充成功。改用基于原索引字节的精确备注构造，11个新增工具/证据与CODEX_TASK_PROMPT独立备注已暂存；处理CODEX_HANDOFF前新index.lock出现（inode7513，0B，2026-10-23 15:48:14），该步128。它不是已隔离的旧inode853，Linux未见git进程不足以确认Windows宿主无写入者，因此未再次移除。当前无commit、无推送，12暂存路径均本轮文件，不含生产源码；其他三文档备注与本段补充尚在工作树。下一先核新锁生命周期再完成定向提交，不重复清理新锁或重置索引。

官方训练参数参考：[Ultralytics Train](https://docs.ultralytics.com/modes/train/)。不因参考示例使用新模型而替换本任务YOLOv8n起点。
