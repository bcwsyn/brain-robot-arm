# 下一阶段：现场YOLOv8n杯子识别首测（2026-10-23）

## 用户方向与范围

用户报告已成功完成基本抓取，要求进入下一阶段，允许使用官方YOLOv8n预训练模型和Roboflow，并要求实机测试杯子识别。接收基本抓取成功为用户报告，本轮未取得/复核对应成功录像或日志，不用旧checkpoint104否定该新报告，也不宣称本轮完成抓取。当前只测试识别，不修改/替换现有抓取链或发送运动，不自动将紫色方块三维几何规则用于杯子。

按ros2-piper-debug先核真实来源，未启动ROS或CAN。Roboflow本轮未接入；没有云端图像上传或本地训练。代码变更仅独立离线测试脚本，不改生产检测器、控制器、TF/TCP、门/限位或一键入口。

## 现场采集

- 相机：Sonix Dabai_DC1，序列号CC1365304DG；使用`/dev/v4l/by-id/usb-Sonix_Technology_Co.__Ltd._Dabai_DC1_CC1365304DG-video-index0`，不是未经核对的`model(0)`。
- 宿主进程/设备占用核查无活动原相机/执行器，fuser无占用；保持当前320×240 YUYV，v4l2只采60帧，前后格式完全相同，不写曝光等控制。
- 本轮原始目录：`/home/johnwick/brain_robot_logs/cup_yolo_eval_20261023.r4nww5sl/`。`capture.json`含窗口时间、设备身份、原始SHA、原命令结果；`rgb.yuyv`及`frames/000.png`至`059.png`保留。仅窗口时间，不冒称逐帧传感器时间戳或实时端到端测试。
- 人工查看首/中/末原图：棋盘、紫色方块、线缆和夹指可见，未见杯子。不是60帧逐框真值标注，数据高度相关，不代表多场景样本。

## 推理与结果

独立虚拟环境`/home/johnwick/cup_yolo_eval_env/`，Ultralytics8.4.184、torch2.14.1+cpu、torchvision0.29.1+cpu。首次PyTorch安装受继承ROS PYTHONPATH影响出现缺typeguard依赖提示，保留安装log；后续安装和推理显式清空PYTHONPATH并禁用户site，不对系统/ROS补包。实际推理成功，不将提示隐去或当生产故障。

权重来自官方`https://github.com/ultralytics/assets/releases/download/v8.3.0/yolov8n.pt`，SHA256 `f59b3d833e2ff32e194b5bb8e08d211dc7c5bdf144b90d2c8412c47ccfc83b36`，留在独立环境，不提交Git。

参数：classes=[41]，启动时核model.names[41]=='cup'；conf=.25、IoU=.7、imgsz640、CPU两线程。只对保存的60张原图依次推理，预热一次单列，不在线改变相机分辨率。

| 指标 | 本轮结果 |
| --- | --- |
| 实际处理帧 | 60 |
| 输出cup框的帧 | 0 |
| 输出cup框帧比例 | 0/60（不是准确率或召回率） |
| 每帧推理调用耗时中位数 | 82.262ms |
| 每帧耗时P95 | 154.123ms |
| 精确率、召回率、mAP | 未测：缺有杯样本及逐帧真值 |

计时含每帧文件读取与后处理、不含采集/安装/预热；不是摄像头流FPS或端到端实时延迟。推理rc0；逐帧框/耗时及版本见`inference.json`，标注代表图`representative.jpg`。无框仅支持本批场景未检出杯子，不证明所有背景均无误检，更不能将置信度当识别率。

## 可复现命令与原件

独立脚本`/home/johnwick/cup_yolo_capture.py`、`/home/johnwick/cup_yolo_infer.py`均语法检查通过；前者仅有限RGB采集、后者仅读固定图片。无后台常驻、采集及推理命令已结束。

```bash
PYTHONPATH= PYTHONNOUSERSITE=1 \
YOLO_CONFIG_DIR=/home/johnwick/cup_yolo_eval_env/settings \
MPLCONFIGDIR=/home/johnwick/cup_yolo_eval_env/matplotlib OMP_NUM_THREADS=2 \
/home/johnwick/cup_yolo_eval_env/bin/python /home/johnwick/cup_yolo_infer.py \
  /home/johnwick/brain_robot_logs/cup_yolo_eval_20261023.r4nww5sl \
  --model /home/johnwick/cup_yolo_eval_env/yolov8n.pt
```

该已完成目录拒绝覆盖inference.json；重测用新采集目录，不删除旧结果。安装和推理日志分别在`/home/johnwick/cup_yolo_eval_install.log`、`cup_yolo_ultralytics_install.log`、`cup_yolo_eval_inference.log`。

## 下一步和记录边界

唯一现场数据缺口是当前画面没有杯子：已请用户将杯子放入当前相机视野并保持机械臂不动。收到后有限新采集，核对真值和框，统计实际漏检/误检、置信度和耗时；多距离/遮挡结果独立报告，不以单静态场景推断泛化。检测框不是抓取三维点，后续接深度/杯体几何须另说明并获准，不直接替换原方块算法。

仓库HEAD5a2ef4eb；既有脏树和`.git/index.lock`（0B，2026-10-18 02:08:43+08）仍存在，未删除锁或夹带他人改动，未提交/推送。回退只需停用这两个独立测试脚本/环境，生产无需回退；原件本轮不删除。

官方依据：[Predict输入/流式处理](https://docs.ultralytics.com/modes/predict/)、[官方COCO类别表](https://github.com/ultralytics/ultralytics/blob/main/ultralytics/cfg/datasets/coco.yaml)；可变文档，类别亦以实际加载模型核验。
