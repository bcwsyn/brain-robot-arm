# 杯子目标续作：运行基线与首张有杯图（2026-10-23）

上轮为目标制定/计划，未改变实体状态；本轮形成运行版本备份与新现场证据，属于实际进展。杯子完整目标仍active，未标完成或blocked。

## 当前生产基线，不冒充已验收成功基线

用户报告方块基本抓取成功；旧规范交接仍停checkpoint104，活动执行器已非该部署版本。因此备份实际运行件，不用旧文档替代当前版本，也不据备份宣称成功证据已核齐。

运行快照目录：`/home/johnwick/brain_robot_logs/cup_baseline_20261023.JDqC39/`。

- `active_grasp_baseline.tar.gz`保存原一键入口、实际执行器源码及ELF；SHA256 `c85f0484c9ceaeedd27b0ba74baa8842a1beeb4b161e047eda72e4874b30bfd6`。
- `active_grasp_config.tar.gz`保存运行brain_robot_ball_pick/config、原launch、原piper_jog_adapter；SHA256 `32b96bb56ef5dcdc1038ff8af3c4c26f8e330be3eb08fe8b8442792ae90d02bd`。
- 原入口规范/运行均`b78003166919fca18fbc284eca2ddf6d45532acde0d904c361cc9e2125d5c0f8`；实际ELF`3bb6e74d58b5db618557f1261d71e15708ca6e6be2edda07b5219ca8c1cfabdf`。文件SHA清单在`sha256.txt`。

这是本轮可恢复的有限运行快照，不是完整依赖/相机TF/driver验收清单；后续仍须关联成功录像/日志及全部生效配置，当前不改生产文件、不回退部署。

## 有杯图与模型证据

相机最初空闲，按既定CC1365304DG身份/320×240 YUYV采到完整单帧`current.yuyv`153600B，解码`current.png`。人工查看有黑色杯状物、棋盘与紫色方块。使用原独立YOLOv8n脚本及相同classes41/conf.25/imgsz640/CPU2线程，实际1帧/0杯框、调用耗时168.400ms，rc0；`inference.json`、`representative.jpg`保留。对该图观察到漏检，不外推总体召回率、不将该杯是否空/非易碎仅凭图判定。

随后60帧尝试在20秒超时，原件`cup_yolo_eval_20261023.rn915pm0/`保留，raw151552B不足完整一帧，禁止截取/填补当有效样本；`capture.json`实际failed，虽然旧诊断脚本未把failed映射非零进程退出，验收采用报告内容而非仅看rc0。未修改该脚本，也没有再盲采60帧。

5秒单帧对照得到VIDIOC_REQBUFS EBUSY，v4l2 CLI也返回0，依错误文本判断失败。宿主核查：并非残留自有采集，另一个原一键进程PID34529新启动了astra_camera和cam2image（34817）；/dev/video0由cam2image持有。该一键不是本轮启动，不终止/重启它、不抢设备或同时启动控制源。其原相机图像话题`/camera/color/image_raw`，UDP-only，ROS_LOCALHOST_ONLY=0；ROS_DOMAIN_ID未显式设置。

下一取新画面应订阅已存在ROS源/复用控制所有者的原始采集，不能再直接开/dev/video0。时序敏感实体任务运行时不并发重推理/重采集；本轮停止新增探测，保持原控制所有者权限。首完整有杯图仍有效，失败批不计有杯样本。

## 感知接入调查

规范`brain_robot_pick_place/src/cup_detector_node.cpp`虽名cup_detector，当前入口初始化的是HSV颜色分割及原RGB-D话题，不是YOLO。其默认cup_detector.yaml还注明Gazebo/red，不可直接用该配置替换生产cube_detector.yaml。真实原launch/config在brain_robot_ball_pick，而非同名pick_place路径；首次错路径查询ENOENT已纠正，不能据其判文件缺失。

先完成真实杯检测场景及与原RGB-D接口的适配设计，再说明并取得生产修改批准；不直接将41框/矩形中心当三维杯体夹持点，不套29mm方块。未用Roboflow/云上传，无本轮机械臂/夹爪/使能/失能/USB恢复命令。

Git HEAD5a2ef4eb，既有index.lock仍0B/2026-10-18，未擅删或声称提交。规范四文档既有未提交独立实体记录保持；本轮记录与原首测文档均待定向提交，不stage他人改动。回退只停用独立诊断；生产未改，无需恢复基线。完整目标及所有验收项保持未完成。
