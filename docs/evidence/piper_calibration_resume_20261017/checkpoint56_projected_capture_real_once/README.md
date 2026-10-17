# checkpoint56：唯一实机完成观测及粗靠近，同帧中心缺失触发原软件停止，未到新彩色门

记录：2026-10-18 00:05+08；动作发生于10月17日23:58–23:59。基线`fc031ec`。用户明确“同意，仅实机一次”，并只观察确认“静止，没有抖动或异常声音”。保持原AUTO1显式未标定模型指尖连线中点c_G=[0,0,.1358]m；不P4、不把模型试验当正式标定，旧六组数据不重新作为该试验前置项。本轮没有生产代码/配置/TF/限位/力矩修改、重新编译或重复部署。

## 启动前事实与纠正

- 两次6秒只接收SDK均发送双路径禁止。首个60/58fresh、全窗rc2，有J6 -19及J1 +11 mrad/s脉冲；第二60/59fresh、全窗rc2，有J4 +80、J6 -92/+93等脉冲，六轴q全窗范围均0。原始false/异常保留，不把目视静止或末帧0改成通过。
- 代理一度误将“整6秒全部静止”当启动门，增加了不该有的前置阻断。随后核仓库`PIper_DECISIONS.md`2026-10-15 19:56原决策与归档调用，复用**连续≥3秒、≥30样本**、原`summarize`不变：首份原始SDK索引[19,60)有41fresh/4.013953924秒，速度原阈值≤1 mrad/s、q范围0，连续窗true。第二份无连续窗及整窗false均照存；未改SDK、阈值、末样本结尾条件或生产门。不要把辅助整窗bool重新加为新门。
- 重新启动原控制器后，额外2秒只接收快照只核当时高速戳/频率、六轴使能和q，不作静止测试：20fresh，高速戳1792252650.6781056/100Hz、关节200Hz、六true、99.6mm。其时长不足3秒的static=false保留，不能列为第三次失败静止试验，也不替代上面的原连续窗。
- 原入口首次调用因代理设置`PYTHONNOUSERSITE=1`却没补本机site-packages，使驱动导入`can`失败，尚未打开SDK连接、未按启动键/未运动。保留`startup_env_failure/`原日志及空采集；该次入口rc1。一个离线导入检查也因`set -u`与ROS setup未绑定变量失败，去掉该调用层条件后导入通过。仅修启动命令`PYTHONPATH`，无源修改/依赖安装，不冒称设备故障或第二次真实试验。
- 首次正常入口的旧echo处理器记录19个历史未处理事件，执行原can0 down/up/原1Mbps/.75配置（非USB复位），之后复用有流接口。更正调用环境时原已处理计数随本轮日志保留，第二次未重复恢复。不能宣称全轮“没有接口恢复”，也不展开已搁置CAN根因。两次启动图片保留临时16384MiB，均删除0PNG/journal0B；根60%。

## 唯一真实动作与失败点

修正后原命令：`PYTHONNOUSERSITE=1 PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=/usr/lib/python3/dist-packages:/home/johnwick/.local/lib/python3.10/site-packages:... DISK_CAPTURE_IMAGE_LIMIT_MB=16384 BRAIN_ROBOT_AUTO_START=0 BRAIN_ROBOT_LOG_DIR=.../logs timeout --foreground -k 5s 600s /home/johnwick/start_brain_robot_cube_real.sh`。先看当前原RGB及真实q，再仅键1一次；53启动确认修复及55两新ELF直接复用，未按r/2/0、无Reset。

- 23:58:20.243+08 PREPARE，原15点/52.5秒计划被原adapter接受；实际q朝原观测目标变化。23:59:12.336 OBSERVE_POSE_REACHED→SEARCH/ALIGN，23:59:13.264 GRASP_READY。真实100mm张爪使用原温和0.5N·m；没有闭爪。
- 原粗靠近发布COARSE_0–20共21段，中心同帧PAIR_READY共53次。第20段原5点/0.4秒轨迹已发，后续输出/到位等待中的`observation_ok()`检查固定RGB戳 **1792252774818140264**。
- 23:59:35.419原`PAIR_FRESHNESS_EXPIRED pending=CENTER_CACHE_MISSING`：图龄0.601042秒、receipt_age0.556702秒、等待0.540592秒，原0.6秒界未改。`ExecuteArmTrajectory()`的原软件停止发布true并请求adapter disarm；主控23:59:35.432通用`EOG_OR_EXTERNAL_EMERGENCY_STOP`，执行器23:59:35.473 `FAULT_TERMINAL_DEPTH_STAGE_FAILED`。不是已经证实由操作者按急停、CAN断流或新彩色参考失败造成。
- 独立记录器收到该戳RGB-D且qualified=true，但没有同戳几何中心；前一帧1792252774618090536与后一帧1792252775018171604均有合格中心，后一帧中心在拒绝前已到旁路。**不能用后一帧中心填本帧**。既有中心节点配对/计算异常仅DEBUG输出，本轮没有selected_face_points原件，尚不能区分输入配对/几何拒绝/新鲜度/队列传输原因，不把缺中心直接归因executor晚到竞态。
- 尚未冻结进入末段、新`AUTO1_PROJECTED_CAPTURE`/`AUTO1_CAPTURE_`门未执行；所以55修复的实机效果**仍未验证**。无闭爪/抬升/释放/安全返回，不计完整自动抓取验收成功。

## 停止、末态、证据

原stop/stop_servo/disarm三服务CLI rc0/success，00:00:06.440 STOPPED；按精确本轮ROS_LOG_DIR TERM/必要KILL（包括首次环境失败残留CLI），未发硬件Disable/Reset。cleanup初查存在短时残PID，后续`post_cleanup.json`确认原PID及同ROS_LOG_DIR所有者均空；原入口会话rc1来自故障后清理，不当原入口自身完整监督通过。记录器精确SIGINT rc0。入口仍没打印观测完成，主控日志实际已到位，监督完整性未冒称通过。

末只接收SDK6秒60/60fresh、q范围0，整窗静止false/rc2仍保留，原连续窗也无，不据末帧0改true。00:00:58.970末q(rad)=[-.361509456,1.149489824,-.827386364,.156385460,.439536468,-.175050540]，六true、末速度0、开口99.6mm。末原RGB中紫块仍垫上、两指张开；这些是末次历史证据，不作未来新鲜反馈。没有安全返回，保持使能，不让操作者伸手测量或重摆。

私有原件`/home/johnwick/brain_robot_logs/projected_capture_real_once_20261017.sJlr1B/`含全部SDK、原RGB/depth/mask/debug、JSONL、源日志及CAN记录。旁路记录208RGB/185mask/789RGBD/424中心等是程序计数，非逐帧人工审阅；实际查看启动与末次RGB。旁路仅增加新mask的限频保存，无控制发布、500秒/256MiB上限；没有给生产添加新门。全部原失败保留，未删除坏帧。

实际新ELF SHA：detector `e0901c3c…`、grasp `87ddb3d7…`，原入口`9f56f39a…`、controller`320985da…`、用户脏测试`cf1b8767…`保持。93离线测试是55既有证据，本轮不重复运行或将其当物理成功。技能用于有限诊断、精确故障/安全退出和复用已验版本；没有更改DDS/QoS/TF或原门。

下一只离线定位上述**一个图戳**的RGB-D/selected_face_points→中心缺口；先补可定位的配对/拒绝原因，再提出局部修复范围，不改指尖参考、不补邻帧、不加预算、不重开CAN/量尺/旧06支线，不再次原样实机。下一名代理第一条命令可读`sed -n '60,145p' /home/johnwick/piper_ws/src/brain_robot_pick_place/scripts/cube_center_node.py`；需要新采集或第二次运动先说明具体范围获批。本次一次运动许可已用。

总目标正式实际参考/六组5fit+1heldout≤10mm及完整自动释放返回仍未完成，保持active。仅本地提交；目标origin=https://github.com/bcwsyn/brain-robot-arm.git/main，历史全部待推送敏感/大文件审查未完成，未push、不称已同步。
